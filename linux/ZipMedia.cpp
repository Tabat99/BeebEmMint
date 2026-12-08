// SPDX-License-Identifier: GPL-2.0-or-later
// Uses libarchive to list, validate, and extract floppy, tape, and hard-drive ZIP members.

#include "ZipMedia.h"

#include <archive.h>
#include <archive_entry.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace ZipMedia {
namespace {

constexpr std::int64_t MiB = 1024 * 1024;
constexpr std::size_t MaxMembers = 4096;

using Reader = std::unique_ptr<archive, decltype(&archive_read_free)>;

// Turn a libarchive failure into a message for the ZIP worker.
void Check(archive* reader, int status)
{
    if (status == ARCHIVE_OK) return;
    const auto* error = archive_error_string(reader);
    throw std::runtime_error(error ? error : "Could not read the ZIP archive.");
}

// Open a regular file with the seekable ZIP reader.
Reader Open(const std::filesystem::path& path, Kind kind)
{
    if (!std::filesystem::is_regular_file(path))
        throw std::runtime_error("Choose a readable ZIP file.");
    if (kind != Kind::HardDrive && std::filesystem::file_size(path) > 256 * MiB)
        throw std::runtime_error("ZIP archives for discs and tapes are limited to 256 MiB.");

    Reader reader(archive_read_new(), archive_read_free);
    if (!reader) throw std::runtime_error("Could not allocate a ZIP reader.");
    Check(reader.get(), archive_read_support_format_zip_seekable(reader.get()));
    Check(reader.get(), archive_read_open_filename(reader.get(), path.c_str(), 65536));
    return reader;
}

// Cap the number of entries even when the archive contains mostly unrelated files.
bool Next(archive* reader, archive_entry*& entry, std::size_t index)
{
    const int status = archive_read_next_header(reader, &entry);
    if (status == ARCHIVE_EOF) return false;
    Check(reader, status);
    if (index >= MaxMembers) throw std::runtime_error("The ZIP contains too many entries.");
    return true;
}

// Normalise ASCII letters for case-insensitive image filenames.
std::string Lower(std::string text)
{
    for (char& c : text)
        if (c >= 'A' && c <= 'Z') c = c - 'A' + 'a';
    return text;
}

const std::set<std::string> HardDriveNames = [] {
    std::set<std::string> names{"sasi0.dat"};
    for (const char n : std::string_view("0123")) {
        names.insert(std::string("scsi") + n + ".dat");
        names.insert(std::string("scsi") + n + ".dsc");
        names.insert(std::string("ide") + n + ".dat");
    }
    return names;
}();

// Normalise ZIP member separators and check the name, file type and size before extraction.
std::string Name(archive_entry* entry, Kind kind)
{
    const char* raw = archive_entry_pathname_utf8(entry);
    if (!raw) raw = archive_entry_pathname(entry);
    if (!raw) return {};
    std::string name(raw);
    std::replace(name.begin(), name.end(), '\\', '/');
    const std::filesystem::path path(name);
    const auto filename = path.filename().string();

    std::int64_t maximum = 32 * MiB;
    if (kind == Kind::HardDrive) {
        if (HardDriveNames.count(Lower(filename)) == 0) return {};
        maximum = Lower(path.extension().string()) == ".dat" ? 512 * MiB : 4096;
    } else {
        const auto extension = Lower(path.extension().string());
        static const std::set<std::string> discs{".ssd", ".dsd", ".fsd", ".adf", ".adl", ".img"};
        static const std::set<std::string> tapes{".uef", ".csw"};
        if ((kind == Kind::Tape ? tapes : discs).count(extension) == 0) return {};
    }

    const auto size = archive_entry_size(entry);
    const bool valid = archive_entry_filetype(entry) == AE_IFREG &&
        !archive_entry_hardlink(entry) && archive_entry_is_encrypted(entry) == 0 &&
        archive_entry_size_is_set(entry) && size >= 0 && size <= maximum &&
        (kind == Kind::HardDrive || size > 0) &&
        name.size() <= 512 && filename.size() <= 200 && !path.is_absolute() &&
        !path.empty() && path.begin()->string().back() != ':' &&
        *path.begin() != "__MACOSX" &&
        std::none_of(path.begin(), path.end(), [](const auto& part) { return part == ".."; }) &&
        std::none_of(name.begin(), name.end(), [](unsigned char c) { return c < 32; });
    if (valid) return name;
    if (kind == Kind::HardDrive)
        throw std::runtime_error("Invalid, encrypted or oversized hard drive image: " + name);
    return {};
}

// Stream one validated ZIP member into a new file.
void Write(archive* reader, const std::filesystem::path& path, std::int64_t expected)
{
    // Create only a new file and check the decompressed size against the ZIP header.
    const auto closeFile = [](std::FILE* file) { std::fclose(file); };
    std::unique_ptr<std::FILE, decltype(closeFile)> file(std::fopen(path.c_str(), "wbx"), closeFile);
    if (!file) throw std::runtime_error("Could not create the extracted image: " + path.string());
    std::array<char, 65536> bytes;
    std::int64_t total = 0;
    for (;;) {
        const auto count = archive_read_data(reader, bytes.data(), bytes.size());
        if (count == 0) break;
        if (count < 0) Check(reader, static_cast<int>(count));
        if (count > expected - total)
            throw std::runtime_error("The ZIP member exceeds its declared size.");
        if (std::fwrite(bytes.data(), 1, count, file.get()) != static_cast<std::size_t>(count))
            throw std::runtime_error("Could not write the extracted image.");
        total += count;
    }
    if (total != expected)
        throw std::runtime_error("The ZIP member could not be read completely.");
    if (std::fclose(file.release()) != 0)
        throw std::runtime_error("Could not finish writing the extracted image.");
}

}

// List the supported members and retain their archive positions.
std::vector<Member> List(const std::filesystem::path& path, Kind kind)
{
    const auto reader = Open(path, kind);
    std::vector<Member> members;
    archive_entry* entry = nullptr;
    for (std::size_t index = 0; Next(reader.get(), entry, index); ++index) {
        auto name = Name(entry, kind);
        if (!name.empty()) members.push_back({index, std::move(name)});
    }
    return members;
}

// Locate the selected member by index and name, then extract it to a new path.
void Extract(const std::filesystem::path& path, Kind kind, const Member& member,
             const std::filesystem::path& target)
{
    const auto reader = Open(path, kind);
    archive_entry* entry = nullptr;
    for (std::size_t index = 0; Next(reader.get(), entry, index); ++index) {
        if (index == member.index && Name(entry, kind) == member.name && !member.name.empty()) {
            Write(reader.get(), target, archive_entry_size(entry));
            return;
        }
    }
    throw std::runtime_error("The selected ZIP member is unavailable.");
}

// Index images by the filenames expected by the emulator and pair them with their descriptors.
void ImportHardDrives(const std::filesystem::path& path, const std::filesystem::path& directory)
{
    const auto members = List(path, Kind::HardDrive);
    std::map<std::string, Member> drives;
    for (const auto& member : members) {
        const auto filename = Lower(std::filesystem::path(member.name).filename().string());
        if (!drives.emplace(filename, member).second)
            throw std::runtime_error("More than one file matches " + filename);
    }
    bool found = false;
    for (const auto& [name, member] : drives) {
        if (std::filesystem::path(name).extension() != ".dat") continue;
        found = true;
        Extract(path, Kind::HardDrive, member, directory / name);
        auto descriptor = drives.find(name.substr(0, name.size() - 4) + ".dsc");
        if (descriptor != drives.end())
            Extract(path, Kind::HardDrive, descriptor->second, directory / descriptor->first);
    }
    if (!found) throw std::runtime_error("The ZIP contains no BeebEm SCSI, SASI or IDE images.");
}

}
