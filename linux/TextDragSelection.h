// SPDX-License-Identifier: GPL-2.0-or-later
// Maps pointer positions to teletext cells and converts a selected range into clipboard
// text.

#pragma once

#include <algorithm>
#include <string>
#include <string_view>

// Describe the teletext cell grid in emulated screen coordinates.
struct TextSelectionGrid {
    int x = 0;
    int y = 0;
    int columns = 0;
    int rows = 0;
    int rowHeight = 20;
    static constexpr int columnWidth = 12;

    // Check whether guest pixel coordinates hit the text grid.
    bool Contains(double px, double py) const
    {
        return px >= x && px < x + columns * columnWidth &&
               py >= y && py < y + rows * rowHeight;
    }

    // Convert a point to a cell index, clamping it to the grid edges.
    int Cell(double px, double py) const
    {
        const int column = std::clamp(int((px - x) / columnWidth), 0, columns - 1);
        const int row = std::clamp(int((py - y) / rowHeight), 0, rows - 1);
        return row * columns + column;
    }
};

// Copy an inclusive range of cells in screen order, trimming trailing spaces on each row.
template<class ReadRow>
std::string CopyTextCells(int first, int last, int columns, ReadRow readRow)
{
    if (first > last) std::swap(first, last);
    std::string result;
    for (int row = first / columns; row <= last / columns; ++row) {
        const int start = row == first / columns ? first % columns : 0;
        const int end = row == last / columns ? last % columns + 1 : columns;
        const std::string buffer = readRow(row);
        std::string_view text(buffer);
        if (start < int(text.size())) {
            text = text.substr(start, end - start);
            const auto final = text.find_last_not_of(' ');
            if (final != std::string_view::npos) result.append(text.substr(0, final + 1));
        }
        if (row != last / columns) result += '\n';
    }
    return result;
}
