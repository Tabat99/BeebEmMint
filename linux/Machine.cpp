// SPDX-License-Identifier: GPL-2.0-or-later
// Initialises the shared emulator, runs bounded CPU batches, and routes floppy and audio
// operations to the selected devices.

#include <SDL3/SDL.h>
#include <string_view>
#include "Host.h"
#include "Machine.h"
#include "6502core.h"
#include "AtoDConv.h"
#include "BeebMem.h"
#include "Disc8271.h"
#include "Disc1770.h"
#include "DiscInfo.h"
#include "Rtc.h"
#include "Sound.h"
#include "Serial.h"
#include "SysVia.h"
#include "UserVia.h"

// Register mappings from BeebEm's Acorn, Watford and Opus extension boards.
ModelBFdc ModelBFloppyController = ModelBFdc::Native8271;

// Build the ROM profile used when no custom startup configuration is supplied.
RomConfigFile DefaultMachineRomConfig()
{
    RomConfigFile config;
    config.UseDefaults();
    for (int slot = 1; slot <= ROM_BANK_COUNT; ++slot)
        config.SetFileName(Model::B, slot, BANK_EMPTY);
    config.SetFileName(Model::B, 0, "BBC/OS12.rom");
    config.SetFileName(Model::B, 1, "BBC/BASIC2.rom");
    config.SetFileName(Model::B, 2, "BBC/DNFS.rom");
    config.SetFileName(Model::BPlus, ROM_BANK_COUNT - 13, BANK_EMPTY);
    return config;
}

// Set up the host paths before loading the ROMs, then initialise the emulated devices.
bool BootMachine(BeebWin& host, const std::filesystem::path& data,
                 const std::filesystem::path& userData, const RomConfigFile* startupRoms)
{
    mainWin = &host;
    host.dataPath = data.string();
    host.userPath = (userData.empty() ? data / "UserData" : userData).string();
    if (!BuildMode7Font((data / "Teletext.fnt").c_str())) {
        host.Report(MessageType::Error, "Cannot load Teletext.fnt from %s", host.dataPath.c_str());
        return false;
    }

    ConfigureFloppyController();
    BasicHardwareOnly = false;
    RomConfig = startupRoms ? *startupRoms : DefaultMachineRomConfig();
    BeebMemInit(true, false);
    if (host.failed) return false;
    Init6502Core();
    SysVIAReset();
    UserVIAReset();
    ResetFloppyController();
    VideoInit();
    SerialReset();
    AtoDInit();
    return true;
}

// Run a bounded slice of guest time and account for the core's cycle counter wrapping.
int RunMachineBatch(const BeebWin& host, CPUStopCheck stop, void* context)
{
    constexpr int cyclesPerTick = 10000;
    const auto start = TotalCycles;
    auto elapsed = [&] {
        return TotalCycles >= start ? TotalCycles - start : TotalCycles + CycleCountWrap - start;
    };
    while (elapsed() < cyclesPerTick && !host.failed && !(stop && stop(context)))
        Exec6502Instruction(1024, stop, context);
    return elapsed();
}

// Check that the boot screen is visible and the guest echoed the test key.
bool CheckBoot(const BeebWin& host)
{
    bool banner = false;
    bool echo = false;
    for (int line = 0; line < CRTC_VerticalDisplayed; ++line) {
        char text[256];
        VideoGetText(text, line);
        const std::string_view row(text);
        banner |= row.find("BBC Computer") != std::string_view::npos;
        echo |= row.find(">A") != std::string_view::npos;
    }
    SDL_Log("Rendered %u frames, boot banner %s, keyboard echo %s",
            host.frames, banner ? "found" : "missing", echo ? "found" : "missing");
    return host.visiblePixels && banner && echo;
}

// Translate between the core's controller bits and the selected expansion board's wiring.
unsigned char BeebWin::GetDriveControl() const
{
    const auto value = ReadFDCControlReg();
    if (MachineType == Model::B) {
        if (ModelBFloppyController == ModelBFdc::Watford)
            return ((value & 2) << 1) | ((value & 0x10) >> 3) | ((value & 0x20) >> 5);
        if (ModelBFloppyController == ModelBFdc::Opus)
            return ((value & 2) >> 1) | ((value & 0x10) >> 3) | ((~value & 0x20) << 1);
    }
    return (value & 3) | ((value & 0x30) >> 2);
}

// Translate board-specific drive-control bits and write them to the controller.
void BeebWin::SetDriveControl(unsigned char value)
{
    if (MachineType == Model::B && ModelBFloppyController == ModelBFdc::Watford)
        WriteFDCControlReg((value & 4 ? 2 : 1) | ((value & 2) << 3) | ((value & 1) << 5));
    else if (MachineType == Model::B && ModelBFloppyController == ModelBFdc::Opus)
        WriteFDCControlReg((value & 1 ? 2 : 1) | ((value & 2) << 3) | ((~value & 0x40) >> 1));
    else
        WriteFDCControlReg((value & 3) | ((value & 0x0c) << 2));
}

// Report whether the model and board choice use a WD1770 controller.
bool UsesWd1770(Model model)
{
    return model == Model::BPlus || model == Model::Master128 ||
           (model == Model::B && ModelBFloppyController != ModelBFdc::Native8271);
}

// Select the controller addresses and signal polarity for the current model and board.
void ConfigureFloppyController()
{
    NativeFDC = !UsesWd1770(MachineType);
    const bool opus = MachineType == Model::B && ModelBFloppyController == ModelBFdc::Opus;
    EFDCAddr = MachineType == Model::Master128 ? 0xfe28 : opus ? 0xfe80 : 0xfe84;
    EDCAddr = MachineType == Model::Master128 ? 0xfe24 : opus ? 0xfe84 : 0xfe80;
    InvertTR00 = MachineType == Model::B && ModelBFloppyController == ModelBFdc::Watford;
}

// Reset the controller selected by the current machine configuration.
void ResetFloppyController()
{
    ConfigureFloppyController();
    if (NativeFDC) Disc8271Reset();
    else Reset1770();
}

// Check that the active floppy controller is ready for a media change.
bool CanChangeFloppyMedia()
{
    return NativeFDC ? Disc8271CanChangeMedia() : CanChange1770Media();
}

// Validate the image and controller before replacing the mounted image.
bool MountDisc(BeebWin& host, const char* path, int drive, std::string* error)
{
    const auto fail = [error](const std::string& message) {
        if (error) *error = message;
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "%s", message.c_str());
        return false;
    };
    if (MachineType == Model::MasterET) return fail("Master ET has no floppy controller.");
    const auto ext = std::filesystem::path(path).extension().string();
    DiscType type;
    if (SDL_strcasecmp(ext.c_str(), ".ssd") == 0) type = DiscType::SSD;
    else if (SDL_strcasecmp(ext.c_str(), ".dsd") == 0) type = DiscType::DSD;
    else if (SDL_strcasecmp(ext.c_str(), ".fsd") == 0) type = DiscType::FSD;
    else if (SDL_strcasecmp(ext.c_str(), ".adf") == 0 ||
             SDL_strcasecmp(ext.c_str(), ".adl") == 0) type = DiscType::ADFS;
    else if (SDL_strcasecmp(ext.c_str(), ".img") == 0) type = DiscType::IMG;
    else return fail("Choose an SSD, DSD, FSD, ADF, ADL or Master 512 IMG disc image.");
    if (NativeFDC && type == DiscType::ADFS)
        return fail("ADFS disc images require a WD1770 floppy controller.");

    if (NativeFDC && type == DiscType::IMG)
        return fail("Master 512 IMG disc images require a WD1770 floppy controller.");

    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec))
        return fail("Cannot open disc image: " + std::string(path));
    if (!CanChangeFloppyMedia())
        return fail("The floppy controller is busy. Try again after the disc activity finishes.");
    const auto absolute = std::filesystem::absolute(path, ec);
    if (ec) return fail("Cannot resolve disc image: " + std::string(path));
    if (NativeFDC) {
        if (!host.Load8271DiscImage(absolute.c_str(), drive, 80, type))
            return fail("Cannot load disc image: " + std::string(path));
    } else {
        if (type == DiscType::FSD) return fail("The 1770 accepts SSD, DSD, ADF, ADL and Master 512 IMG images.");
        const auto filename = absolute.string();
        if (filename.size() >= sizeof(DiscInfo[drive].FileName))
            return fail("The disc image path is too long.");
        if (Load1770DiscImage(filename.c_str(), drive, type, true) == Disc1770Result::Failed)
            return fail((type == DiscType::ADFS ? "Cannot load ADFS S, M or L disc image: " :
                                                "Cannot load disc image: ") + std::string(path));
        std::strcpy(DiscInfo[drive].FileName, filename.c_str());
        DiscInfo[drive].Loaded = true;
    }
    return true;
}

// Find an enabled Acorn ADFS ROM bank for Master 128 disc boot.
int FindMasterAdfsRom()
{
    for (int bank = ROM_BANK_COUNT - 1; bank >= 0; --bank) {
        const int enabled = RTCGetData(Model::Master128, 20 + bank / 8);
        RomInfo rom{};
        if ((enabled & (1 << (bank % 8))) && ReadRomInfo(bank, &rom) &&
            (std::string_view(rom.Title) == "Acorn ADFS" || std::string_view(rom.Title) == "ADFS"))
            return bank;
    }
    return -1;
}

// Release the mounted image once the controller is ready for a media change.
bool EjectDisc(int drive)
{
    if (!CanChangeFloppyMedia()) return false;
    if (NativeFDC) {
        FreeDiscImage(drive);
        DiscWriteEnable(drive, false);
    } else {
        Close1770Disc(drive);
    }
    DiscInfo[drive] = {};
    return true;
}

// Start SDL audio and initialise the emulator sound output.
MachineAudio::MachineAudio()
{
    if (SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        SoundChipReset();
        SoundInit();
        SwitchOnSound();
    } else {
        SDL_LogWarn(SDL_LOG_CATEGORY_AUDIO, "Sound output unavailable: %s", SDL_GetError());
    }
}

// Stop the emulator sound output and release the SDL audio subsystem.
MachineAudio::~MachineAudio()
{
    SoundReset();
}
