// SPDX-License-Identifier: GPL-2.0-or-later
// Defines host debugger stepping rules, including ROM and OS filtering and a limit on
// skipped instructions.

#pragma once

#include "6502core.h"

enum class DebuggerStepResult { Complete, Breakpoint, Limit };

// Check whether an address belongs to a region included in debugger stepping.
inline bool IsDebuggerStepAddress(int address, bool includeRom, bool includeOs)
{
    return address < 0x8000 || address >= 0xfc00 ||
           (address < 0xc000 ? includeRom : includeOs);
}

// Count only the instructions in the regions selected for stepping. Stop at
// the next selected address, or earlier if a breakpoint or device fires.
inline DebuggerStepResult StepDebuggerHost(int count, bool includeRom, bool includeOs,
                                          CPUStopCheck stop, void* context)
{
    constexpr int maxInstructions = 100000;
    for (int executed = 0; executed <= maxInstructions; ++executed) {
        if (executed && stop && stop(context)) return DebuggerStepResult::Breakpoint;
        const bool selected = IsDebuggerStepAddress(ProgramCounter, includeRom, includeOs);
        if (count == 0 && selected) return DebuggerStepResult::Complete;
        if (executed == maxInstructions) break;
        if (selected) --count;
        Exec6502Instruction(1);
    }
    return DebuggerStepResult::Limit;
}
