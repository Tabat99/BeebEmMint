// SPDX-License-Identifier: GPL-2.0-or-later
// Bridges core debugger callbacks to the Linux frontend and supplies compatibility stubs
// for unsupported hooks.

#include "Host.h"
#include "6502core.h"
#include "Debug.h"
#include "Disc1770.h"
#include "Serial.h"
#include <cstdarg>

// Forward core debugger messages to the active Linux frontend.
bool DebugEnabled = false;
std::function<void(const char*)> DebugInfoOutput;

// Send a debug message to the frontend when an output callback is installed.
void DebugDisplayInfo(const char* info)
{
    if (DebugInfoOutput) DebugInfoOutput(info);
}

// Format a message and forward it to the debugger output callback.
void DebugDisplayInfoF(const char* format, ...)
{
    if (!DebugInfoOutput) return;
    char message[512];
    va_list args;
    va_start(args, format);
    std::vsnprintf(message, sizeof message, format, args);
    va_end(args);
    DebugDisplayInfo(message);
}
// Forward eligible device trace events to the active frontend.
void DebugDisplayTrace(DebugType type, bool host, const char* message)
{
    if ((host || type == DebugType::Tube) && mainWin && mainWin->debugTrace) mainWin->debugTrace(type, message);
}

// Format and forward an eligible host or Tube device trace.
void DebugDisplayTraceF(DebugType type, bool host, const char* format, ...)
{
    if ((!host && type != DebugType::Tube) || !mainWin || !mainWin->debugTrace) return;
    char message[512];
    va_list args;
    va_start(args, format);
    std::vsnprintf(message, sizeof message, format, args);
    va_end(args);
    DebugDisplayTrace(type, host, message);
}
// The Linux debugger leaves the upstream memory-map hooks unimplemented.
void DebugInitMemoryMaps() {}
// Report that loading an upstream debugger memory map is unsupported.
bool DebugLoadMemoryMap(const char*, int) { return false; }

CycleCountT IP232RxTrigger = CycleCountTMax;

