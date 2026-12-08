// SPDX-License-Identifier: GPL-2.0-or-later
// Declares the frontend's common control and debugger interface for Acorn ARM and Sprow ARM
// second processors.

#pragma once

#include <array>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <functional>

class CArm;
class CSprowCoPro;
// Replace the active Sprow ARM with a prepared processor.
void InstallSprowArm(std::unique_ptr<CSprowCoPro> processor);
// Write the active Sprow ARM's state to the snapshot stream.
void SaveSprowArmState(FILE* file);
// Replace the active Acorn ARM with a prepared processor.
void InstallAcornArm(std::unique_ptr<CArm> processor);
// Write the active Acorn ARM's state to the snapshot stream.
void SaveAcornArmState(FILE* file);

// Initialise an Acorn ARM processor using the supplied boot ROM.
bool LoadAcornArmBootRom(const char* path);
// Initialise a Sprow ARM processor using the supplied boot ROM.
bool LoadSprowBootRom(const char* path);
// Common debugger register view for the two ARM implementations.
struct ArmTubeRegisters {
    std::array<uint32_t, 16> values;
    uint32_t address;
    uint32_t status;
};

// Read the selected ARM variant's registers into the common debugger view.
bool ReadArmTubeRegisters(ArmTubeRegisters& registers);
// Reset the Tube link and the selected ARM processor.
void ResetArmTube(bool cold);
// Advance the selected ARM according to the number of elapsed host cycles.
void RunArmTube(int hostCycles);
// Advance the selected ARM by one debugger step.
bool StepArmTube();
// Return the next instruction address of the active ARM.
uint32_t ArmTubeNextAddress();
extern std::function<bool()> ArmTubeStopCheck;
