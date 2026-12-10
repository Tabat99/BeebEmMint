// SPDX-License-Identifier: GPL-2.0-or-later
// Paged RAM on the 1 MHz bus, allocated a page at a time.
#pragma once

#include <array>
#include <cstdint>
#include <map>

namespace JimRam {

enum class Card { None, Ram64K, Ram16M, Ram4G };

inline constexpr int PageRegister = 0xfcff;
inline constexpr int Window = 0xfd00;
inline constexpr int PageSize = 256;
inline constexpr int LegacyCapacity = 256 * PageSize;
using PageData = std::array<unsigned char, PageSize>;
inline Card Active = Card::None;
inline std::uint32_t Page = 0;
inline std::map<std::uint32_t, PageData> Pages;

// Return the number of implemented paging registers.
constexpr int RegisterCount(Card card) { return static_cast<int>(card); }

// Report whether this board decodes the address as a paging register.
inline bool IsPageRegister(int address)
{
    return address <= PageRegister && address > PageRegister - RegisterCount(Active);
}

// Reset the latch while preserving RAM across a BBC reset.
inline void Reset() { Page = 0; }

// Switch boards as a power cycle.
inline void Select(Card card)
{
    if (card == Active) return;
    Pages.clear();
    Reset();
    Active = card;
}

// Read one byte of the page latch.
inline unsigned char ReadPageRegister(int address)
{
    return Page >> (8 * (PageRegister - address));
}

// Replace one byte of the page latch.
inline void WritePageRegister(int address, unsigned char value)
{
    const int shift = 8 * (PageRegister - address);
    Page = (Page & ~(0xffu << shift)) | (std::uint32_t(value) << shift);
}

// Unallocated pages read as zero.
inline unsigned char Read(int address)
{
    const auto page = Pages.find(Page);
    return page == Pages.end() ? 0 : page->second[address - Window];
}

// Allocate on the first non-zero write to a page.
inline void Write(int address, unsigned char value)
{
    const auto page = Pages.find(Page);
    if (page != Pages.end())
        page->second[address - Window] = value;
    else if (value)
        Pages[Page][address - Window] = value;
}

}
