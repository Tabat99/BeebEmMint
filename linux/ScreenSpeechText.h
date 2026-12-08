// SPDX-License-Identifier: GPL-2.0-or-later
// Converts printable BBC VDU output to phrases for the host text-to-speech engine.

#pragma once

#include <string>
#include <utility>

// Collects printable BBC VDU output for speech and consumes control-code parameters.
class ScreenSpeechText {
public:
    // Process a guest VDU byte and return any completed text ready for speech.
    std::string Consume(unsigned char value)
    {
        if (parameters) {
            --parameters;
            return {};
        }
        if (value < 32) {
            static constexpr unsigned lengths[32] = {
                0,1,0,0,0,0,0,0, 0,0,0,0,0,0,0,0,
                0,1,2,5,0,0,1,9, 8,5,0,0,4,4,0,2,
            };
            parameters = lengths[value];
            if (value == 6) outputEnabled = true;
            if (value == 21) outputEnabled = false;
            if (value == 8 && !line.empty()) line.pop_back();
            if (value == 10 || value == 12 || value == 13 || value == 21 || value == 22)
                return Flush();
            return {};
        }
        if (!outputEnabled || value > 126) return {};
        line.push_back(static_cast<char>(value));
        if (value == '.' || value == '!' || value == '?' || line.size() >= 256)
            return Flush();
        return {};
    }

    // Return the buffered speech text and clear it.
    std::string Flush() { return std::exchange(line, {}); }

private:
    unsigned parameters = 0;
    bool outputEnabled = true;
    std::string line;
};
