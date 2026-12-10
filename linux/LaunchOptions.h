// SPDX-License-Identifier: GPL-2.0-or-later
// Parses command-line switches and launch configuration files into the startup settings
// used by the frontend.

#pragma once

#include <array>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "KeySwap.h"
#include "JimRam.h"
#include "Model.h"
#include "RomConfigFile.h"
#include "Tube.h"

// A sideways bank can hold a ROM, be set to RAM, or keep its configured assignment.
struct LaunchBank {
    std::string rom;
    bool ram = false;
    // Report whether this launch explicitly overrides the bank.
    bool Assigned() const { return ram || !rom.empty(); }
};

struct LaunchOptions {
    Model model = Model::B;
    TubeDevice tube = TubeDevice::None;
    int station = 0;
    bool econet = false;
    JimRam::Card jimRam = JimRam::Card::None;
    bool help = false;
    bool smoke = false;
    bool boot = false;
    bool discOnly = false;
    bool bootSkip = false;
    std::optional<bool> amx;
    KeySwap keySwap;
    std::array<LaunchBank, ROM_BANK_COUNT> banks{};
    std::string media;
    std::string drive1Media;
    std::string script;
};

// Accept decimal bank numbers and single hex letters A through F.
inline int ParseSidewaysBank(std::string_view text)
{
    if (text.size() == 1) {
        if (text.front() >= 'A' && text.front() <= 'F') return text.front() - 'A' + 10;
        if (text.front() >= 'a' && text.front() <= 'f') return text.front() - 'a' + 10;
    }
    if (text.empty()) return -1;
    int bank = -1;
    const auto end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, bank);
    return result.ec == std::errc{} && result.ptr == end && bank >= 0 && bank < ROM_BANK_COUNT
        ? bank : -1;
}

// Parse a ROM assignment or a list of sideways RAM banks.
inline std::string ParseLaunchBanks(std::string_view option, std::string_view value,
                                    std::array<LaunchBank, ROM_BANK_COUNT>& banks)
{
    const bool ram = option == "--ram";
    const auto firstComma = value.find(',');
    if (!ram && (firstComma == std::string_view::npos || firstComma + 1 == value.size()))
        return "--rom requires a bank and path in <slot>,<path> form.";

    for (;;) {
        const auto comma = value.find(',');
        const auto slot = value.substr(0, comma);
        const int bank = ParseSidewaysBank(slot);
        if (bank < 0)
            return std::string(option) + " expects a sideways bank 0–15 or A–F; got '" + std::string(slot) + "'.";
        if (banks[bank].Assigned())
            return "Sideways bank " + std::to_string(bank) + " is assigned more than once.";
        if (!ram) {
            banks[bank].rom = value.substr(comma + 1);
            return {};
        }
        banks[bank].ram = true;
        if (comma == std::string_view::npos) return {};
        value.remove_prefix(comma + 1);
    }
}

// Apply launch switches and resolve media paths against their source directory.
inline std::string ParseLaunchArguments(const std::vector<std::string_view>& args, LaunchOptions& options,
                                        const std::filesystem::path& base = {})
{
    constexpr std::pair<std::string_view, Model> models[] = {
        {"b", Model::B}, {"integra-b", Model::IntegraB}, {"b-plus", Model::BPlus},
        {"master128", Model::Master128}, {"master-et", Model::MasterET},
    };
    constexpr std::pair<std::string_view, TubeDevice> tubes[] = {
        {"none", TubeDevice::None}, {"65c02", TubeDevice::Acorn65C02}, {"acorn-z80", TubeDevice::AcornZ80}, {"torch-z80", TubeDevice::TorchZ80},
        {"master512", TubeDevice::Master512CoPro},
        {"acorn-arm", TubeDevice::AcornArm}, {"sprow-arm", TubeDevice::SprowArm},
    };
    const auto select = [](const auto& choices, std::string_view value, auto& result) {
        for (const auto& [name, choice] : choices) {
            if (name != value) continue;
            result = choice;
            return true;
        }
        return false;
    };

    const auto resolvePath = [&base](std::string_view value) -> std::string {
        if (value.empty() || base.empty()) return std::string(value);
        return (base / std::filesystem::path(value)).string();
    };
    bool positional = false;
    bool mediaSet = false;
    bool drive1Set = false;
    bool scriptSet = false;
    bool keySwapSet = false;
    std::array<LaunchBank, ROM_BANK_COUNT> banks{};
    for (std::size_t i = 0; i < args.size(); ++i) {
        const auto argument = args[i];
        if (!positional && argument == "--") {
            positional = true;
        } else if (positional || argument.empty() || argument.front() != '-') {
            if (mediaSet) return "Specify only one media file.";
            if (argument.empty()) return "The media file path is empty.";
            mediaSet = true;
            options.media = resolvePath(argument);
            options.boot = false;
            options.discOnly = false;
        } else if (argument == "--help" || argument == "-h") {
            options.help = true;
        } else if (argument == "--smoke-test") {
            if (!base.empty() || args.size() != 1) return "--smoke-test takes no other arguments.";
            options.smoke = true;
        } else if (argument == "--amx" || argument == "--no-amx") {
            options.amx = argument == "--amx";
        } else if (argument == "--jim-ram64k" || argument == "--jim-ram16m" ||
                   argument == "--jim-ram4g") {
            options.jimRam = argument == "--jim-ram64k" ? JimRam::Card::Ram64K :
                             argument == "--jim-ram16m" ? JimRam::Card::Ram16M : JimRam::Card::Ram4G;
        } else if (argument == "--bootskip") {
            options.bootSkip = true;
        } else if (argument == "--keyswap") {
            if (keySwapSet) return "Specify only one --keyswap pair.";
            keySwapSet = true;
            if (i + 1 == args.size() || !ParseKeySwap(args[++i], options.keySwap))
                return "--keyswap requires two different printable ASCII characters in c1:c2 form.";
        } else if (argument == "--rom" || argument == "--ram") {
            if (i + 1 == args.size() || (args[i + 1].empty() || args[i + 1].front() == '-')) return std::string(argument) + " requires a value.";
            const auto error = ParseLaunchBanks(argument, args[++i], banks);
            if (!error.empty()) return error;
        } else if (argument == "--econet") {
            options.econet = true;
        } else if (argument == "--model" || argument == "--tube" || argument == "--station" ||
                   argument == "--run" || argument == "--drive0" || argument == "--drive1" || argument == "--exec") {
            if (i + 1 == args.size() || (args[i + 1].empty() || args[i + 1].front() == '-')) return std::string(argument) + " requires a value.";
            const std::string_view value(args[++i]);
            if (argument == "--model") {
                if (!select(models, value, options.model)) return "Unknown BBC model: " + std::string(value);
            } else if (argument == "--tube") {
                if (!select(tubes, value, options.tube)) return "Unknown second processor: " + std::string(value);
            } else if (argument == "--station") {
                const auto end = value.data() + value.size();
                const auto result = std::from_chars(value.data(), end, options.station);
                if (result.ec != std::errc{} || result.ptr != end || options.station < 1 || options.station > 254)
                    return "Econet station must be an integer from 1 to 254.";
                options.econet = true;
            } else if (argument == "--exec") {
                if (scriptSet) return "Specify only one startup script.";
                scriptSet = true;
                options.script = resolvePath(value);
            } else if (argument == "--drive1") {
                if (drive1Set) return "Specify only one disc image for --drive1.";
                drive1Set = true;
                options.drive1Media = resolvePath(value);
            } else {
                if (mediaSet) return "Specify only one of a media file, --drive0, or --run.";
                mediaSet = true;
                options.media = resolvePath(value);
                options.boot = argument == "--run";
                options.discOnly = true;
            }
        } else if (argument == "--autoconfig") {
            return "--autoconfig must be the first argument and cannot appear inside a configuration file.";
        } else {
            return "Unknown option: " + std::string(argument);
        }
    }

    for (std::size_t i = 0; i < banks.size(); ++i) {
        if (!banks[i].Assigned()) continue;
        banks[i].rom = resolvePath(banks[i].rom);
        options.banks[i] = std::move(banks[i]);
    }
    return {};
}

// Split a config line into arguments while keeping quoted paths together.
inline bool TokenizeLaunchConfigLine(std::string_view line, std::vector<std::string>& tokens)
{
    std::string token;
    char quote = 0;
    bool started = false;
    for (std::size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (!quote && c == '#' && !started) break;
        if (!quote && (c == ' ' || c == '\t' || c == '\r')) {
            if (started) tokens.push_back(std::move(token));
            token.clear();
            started = false;
            continue;
        }
        started = true;
        if (c == quote) {
            quote = 0;
        } else if (!quote && (c == '"' || c == '\'')) {
            quote = c;
        } else if (c == '\\' && quote != '\'' && i + 1 < line.size() &&
                   (!quote || line[i + 1] == '"' || line[i + 1] == '\\')) {
            token.push_back(line[++i]);
        } else {
            token.push_back(c);
        }
    }
    if (quote) return false;
    if (started) tokens.push_back(std::move(token));
    return true;
}

// Apply the config file first, then let later command-line options override it.
inline std::string ParseLaunchOptions(int argc, char* const* argv, LaunchOptions& options)
{
    int first = 1;
    if (argc > 1 && std::string_view(argv[1]) == "--autoconfig") {
        if (argc < 3 || !argv[2][0] || std::string_view(argv[2]).front() == '-')
            return "--autoconfig requires a configuration file path.";

        std::error_code pathError;
        const auto path = std::filesystem::absolute(argv[2], pathError);
        if (pathError || !std::filesystem::is_regular_file(path, pathError))
            return "Cannot open configuration file: " + std::string(argv[2]);
        std::ifstream file(path, std::ios::binary);
        if (!file) return "Cannot open configuration file: " + path.string();

        std::vector<std::string> tokens;
        std::string line;
        std::size_t lineNumber = 0;
        while (std::getline(file, line)) {
            ++lineNumber;
            if (lineNumber == 1 && line.compare(0, 3, "\xef\xbb\xbf") == 0) line.erase(0, 3);
            if (line.find('\0') != std::string::npos || !TokenizeLaunchConfigLine(line, tokens))
                return path.string() + ":" + std::to_string(lineNumber) +
                       ": expected text with balanced quotes.";
        }
        if (!file.eof()) return "Cannot read configuration file: " + path.string();

        const std::vector<std::string_view> configArgs(tokens.begin(), tokens.end());
        const auto error = ParseLaunchArguments(configArgs, options, path.parent_path());
        if (!error.empty()) return path.string() + ": " + error;
        first = 3;
    }

    const std::vector<std::string_view> cliArgs(argv + first, argv + argc);
    if (first == 3 && cliArgs.size() == 1 && cliArgs[0] == "--smoke-test")
        return "--smoke-test takes no other arguments.";
    const auto error = ParseLaunchArguments(cliArgs, options);
    if (!error.empty()) return error;
    if (options.bootSkip && !options.boot && !options.help)
        return "--bootskip requires --run <disc>.";
    if (options.tube == TubeDevice::Master512CoPro && options.model != Model::Master128)
        return "Master 512 requires BBC Master 128 (--model master128).";
    return {};
}
