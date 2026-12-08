// SPDX-License-Identifier: GPL-2.0-or-later
// Owns the Acorn ARM and Sprow ARM processor instances and connects them to Tube timing,
// resets, snapshots, and the debugger.

#include "ArmTube.h"
#include "Arm.h"
#include "SprowCoPro.h"
#include "Tube.h"
#include "UefState.h"

#include <memory>

namespace {
std::unique_ptr<CArm> arm;
std::unique_ptr<CSprowCoPro> sprow;
}

// Prepare the new processor before replacing the active one.
bool LoadAcornArmBootRom(const char* path)
{
    auto processor = std::make_unique<CArm>();
    if (processor->init(path) != CArm::InitResult::Success) return false;
    InstallAcornArm(std::move(processor));
    return true;
}

// Replace the active Acorn ARM with a prepared processor.
void InstallAcornArm(std::unique_ptr<CArm> processor)
{
    arm = std::move(processor);
}

// Write the active Acorn ARM's state to the snapshot stream.
void SaveAcornArmState(FILE* file)
{
    if (!arm) throw UEFStateResult::WriteFailed;
    arm->SaveMintState(file);
}

// Initialise a Sprow ARM processor using the supplied boot ROM.
bool LoadSprowBootRom(const char* path)
{
    auto processor = std::make_unique<CSprowCoPro>();
    if (processor->Init(path) != CSprowCoPro::InitResult::Success) return false;
    InstallSprowArm(std::move(processor));
    return true;
}

// Replace the active Sprow ARM with a prepared processor.
void InstallSprowArm(std::unique_ptr<CSprowCoPro> processor)
{
    sprow = std::move(processor);
}

// Write the active Sprow ARM's state to the snapshot stream.
void SaveSprowArmState(FILE* file)
{
    if (!sprow) throw UEFStateResult::WriteFailed;
    sprow->SaveMintState(file);
}

// Read the selected ARM variant's registers into the common debugger view.
bool ReadArmTubeRegisters(ArmTubeRegisters& registers)
{
    if (TubeType == TubeDevice::AcornArm && arm)
        arm->ReadRegisters(registers.values.data(), registers.address, registers.status);
    else if (TubeType == TubeDevice::SprowArm && sprow)
        sprow->ReadRegisters(registers.values.data(), registers.address, registers.status);
    else
        return false;
    return true;
}

// Reset the Tube link along with the processor. The cold path also resets processor memory.
void ResetArmTube(bool cold)
{
    R1Status = 0;
    ResetTube();
    if (TubeType == TubeDevice::AcornArm && arm) {
        if (cold) arm->ColdReset();
        else arm->reset();
    } else if (TubeType == TubeDevice::SprowArm && sprow) {
        if (cold) sprow->ColdReset();
        else sprow->Reset();
    }
}

std::function<bool()> ArmTubeStopCheck;

// Return the next instruction address of the active ARM.
uint32_t ArmTubeNextAddress()
{
    if (TubeType == TubeDevice::AcornArm && arm) return arm->NextInstructionAddress();
    if (TubeType == TubeDevice::SprowArm && sprow) return sprow->NextInstructionAddress();
    return 0;
}

// The debugger advances the selected ARM by one instruction at a time.
bool StepArmTube()
{
    if (TubeType == TubeDevice::AcornArm && arm) arm->exec(1);
    else if (TubeType == TubeDevice::SprowArm && sprow) sprow->Execute(3);
    else return false;
    return true;
}

// Advance the selected ARM according to the number of elapsed host cycles.
void RunArmTube(int hostCycles)
{
    if (TubeType == TubeDevice::AcornArm && arm) {
        const int instructions = hostCycles * 4; // 8 MHz ARM1, 2 MHz host.
        if (!ArmTubeStopCheck) arm->exec(instructions);
        else {
            for (int instruction = 0; instruction < instructions && !ArmTubeStopCheck(); ++instruction)
                arm->exec(1);
        }
    } else if (TubeType == TubeDevice::SprowArm && sprow) {
        const auto stop = [] { return ArmTubeStopCheck(); };
        sprow->Execute(hostCycles * 32, ArmTubeStopCheck ? +stop : nullptr); // 64 MHz ARM7TDMI.
    }
}
