// SPDX-License-Identifier: GPL-2.0-or-later
// Defines a reversible swap between two typed characters and parses the command-line
// spelling.

#pragma once

#include <string_view>

struct KeySwap {
    char first = 0;
    char second = 0;

    // A zero result tells the keyboard handler to keep the original binding.
    char Target(unsigned source) const
    {
        if (!first) return 0;
        if (source == static_cast<unsigned char>(first)) return second;
        if (source == static_cast<unsigned char>(second)) return first;
        return 0;
    }
};

inline constexpr KeySwap ApostropheColonSwap{'\'', ':'};

// Parse a symmetric swap between two printable BBC keyboard characters.
inline bool ParseKeySwap(std::string_view value, KeySwap& swap)
{
    if (value == "apostrophe:colon" || value == "colon:apostrophe") {
        swap = ApostropheColonSwap;
        return true;
    }
    if (value.size() != 3 || value[1] != ':' || value[0] == value[2] ||
        value[0] < ' ' || value[0] > '~' || value[2] < ' ' || value[2] > '~')
        return false;
    swap = {value[0], value[2]};
    return true;
}
