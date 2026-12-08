// SPDX-License-Identifier: GPL-2.0-or-later
// Declares the native ZIP media interface shared by the frontend's import workflows.

#pragma once

#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

namespace ZipMedia {

enum class Kind { Disc, Tape, HardDrive };

// Keep the entry index so the picker can distinguish members with identical names.
struct Member {
    std::size_t index;
    std::string name;
};

// List the supported members and retain their archive positions.
std::vector<Member> List(const std::filesystem::path& path, Kind kind);
// Locate the selected member by index and name, then extract it to a new path.
void Extract(const std::filesystem::path& path, Kind kind, const Member& member,
             const std::filesystem::path& target);
// Extract the recognised hard-drive images and matching descriptors into staging.
void ImportHardDrives(const std::filesystem::path& path, const std::filesystem::path& directory);

}
