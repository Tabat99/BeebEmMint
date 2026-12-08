// SPDX-License-Identifier: GPL-2.0-or-later
// Tracks guest screen output while Shift-Boot hides the startup display.

#pragma once

#include <string>
#include <string_view>
#include <utility>

// Detects when Shift-Boot has produced enough output to reveal the emulator screen.
class DiscBootDisplay {
public:
    // Start hiding boot output and clear earlier screen observations.
    void Start()
    {
        active = true;
        ResetObservation();
    }

    // Report whether the disc boot screen is still hidden.
    bool Active() const { return active; }

    // End boot-screen suppression and report whether it was active.
    bool Reveal()
    {
        if (!active) return false;
        active = false;
        return true;
    }

    // Discard the previous frame and text samples before observing new output.
    void ResetObservation()
    {
        graphicsFrames = 0;
        previousOutput.clear();
    }

    // A bare BASIC prompt can appear while the disc is still starting.
    bool ObserveTeletext(std::string text)
    {
        if (!active) return false;
        graphicsFrames = 0;
        if (!text.empty() && text == previousOutput)
            return Reveal();
        previousOutput = std::move(text);
        return false;
    }

    // Reveal the screen after several consecutive graphics frames with output.
    bool ObserveGraphics(bool output)
    {
        previousOutput.clear();
        // The first scanout after a mode change can still contain the old screen.
        graphicsFrames = output ? graphicsFrames + 1 : 0;
        return graphicsFrames >= 3 && Reveal();
    }

    // Recognise a filing-system error that should be revealed immediately.
    static bool IsBootError(std::string_view text)
    {
        for (const std::string_view error : {"Bad ", "Disc fault", "Disk fault", "Drive not ready",
                "File not found", "Not found", "No disc", "Escape"}) {
            if (text.substr(0, error.size()) == error) return true;
        }
        return false;
    }

    // Recognise routine MOS and filing-system banners shown during startup.
    static bool IsStartupText(std::string_view text)
    {
        if (text == "BASIC" || text == "ADFS") return true;
        for (const std::string_view banner : {"BBC Computer", "BBC Micro INTEGRA-B", "Acorn OS",
                "Acorn MOS", "Acorn TUBE", "Acorn DFS", "Acorn 1770 DFS", "Acorn ADFS", "Econet Station"}) {
            if (text.substr(0, banner.size()) == banner) return true;
        }
        return false;
    }

private:
    bool active = false;
    int graphicsFrames = 0;
    std::string previousOutput;
};
