// SPDX-License-Identifier: GPL-2.0-or-later
// Emulates 64 KiB of paged RAM on the BBC's 1 MHz expansion bus.
#pragma once

#include <array>

namespace JimRam {

inline constexpr int PageRegister = 0xfcff;
inline constexpr int Window = 0xfd00;
inline constexpr int PageSize = 256;
inline constexpr int Capacity = 256 * PageSize;

inline bool Enabled = false;
inline unsigned char Page = 0;
inline std::array<unsigned char, Capacity> Memory{};

// Reset the page latch. The expansion stays powered across a BBC reset.
inline void Reset() { Page = 0; }

// Power-cycle the expansion when it is switched on.
inline void Enable(bool enabled)
{
    if (enabled && !Enabled) {
        Memory.fill(0);
        Reset();
    }
    Enabled = enabled;
}

// Return the RAM location mapped at this address by the current page latch.
inline unsigned char& Byte(int address)
{
    return Memory[Page * PageSize + (address - Window)];
}

}
