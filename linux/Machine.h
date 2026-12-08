// SPDX-License-Identifier: GPL-2.0-or-later
// Declares the shared Linux machine lifecycle, floppy controller, and audio interfaces used
// by both frontends.

#pragma once
#include <filesystem>
#include <string>
#include "6502core.h"
#include "Model.h"

class BeebWin;
class RomConfigFile;

// Build the ROM profile used when no custom startup configuration is supplied.
RomConfigFile DefaultMachineRomConfig();

// Initialise the machine and its devices using the supplied runtime and user-data paths.
bool BootMachine(BeebWin& host, const std::filesystem::path& data,
                 const std::filesystem::path& userData = {}, const RomConfigFile* startupRoms = nullptr);
// Execute a bounded slice of emulated CPU time.
int RunMachineBatch(const BeebWin& host, CPUStopCheck stop = nullptr, void* context = nullptr);
// Check that the boot screen is visible and the guest echoed the test key.
bool CheckBoot(const BeebWin& host);
// Validate and mount a floppy image using the active controller.
bool MountDisc(BeebWin& host, const char* path, int drive, std::string* error = nullptr);
// Release the mounted image once the controller is ready for a media change.
bool EjectDisc(int drive);
// Find an enabled Acorn ADFS ROM bank for Master 128 disc boot.
int FindMasterAdfsRom();
// Check that the active floppy controller is ready for a media change.
bool CanChangeFloppyMedia();
enum class ModelBFdc { Native8271, Acorn, Watford, Opus };
extern ModelBFdc ModelBFloppyController;
// Report whether the model and board choice use a WD1770 controller.
bool UsesWd1770(Model model);
// Set the floppy register addresses and polarity for the selected hardware.
void ConfigureFloppyController();
// Reset the controller selected by the current machine configuration.
void ResetFloppyController();

// Owns the shared sound device for the lifetime of a frontend session.
class MachineAudio {
public:
    // Start SDL audio and initialise the emulator sound output.
    MachineAudio();
    // Stop the emulator sound output and release the SDL audio subsystem.
    ~MachineAudio();
    // Prevent copying the SDL audio session.
    MachineAudio(const MachineAudio&) = delete;
    // Prevent copy assignment of the SDL audio session.
    MachineAudio& operator=(const MachineAudio&) = delete;
};
