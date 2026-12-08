// SPDX-License-Identifier: GPL-2.0-or-later
// Implements the core's Linux host hooks for framebuffer writes, palettes, LEDs, frame
// presentation, and 8271 mounting.

#include <SDL3/SDL.h>
#include <algorithm>
#include <cstdarg>
#include "Host.h"
#include "Disc8271.h"
#include "DiscInfo.h"

Model MachineType = Model::B;
LEDType LEDs{};
BeebWin* mainWin = nullptr;

static bool frameIsTeletext = false;

// Report a core message through the host and record fatal startup errors.
MessageResult BeebWin::Report(MessageType type, const char* format, ...)
{
    va_list args;
    va_start(args, format);
    SDL_LogMessageV(SDL_LOG_CATEGORY_APPLICATION,
                    type == MessageType::Error ? SDL_LOG_PRIORITY_ERROR : SDL_LOG_PRIORITY_WARN,
                    format, args);
    va_end(args);
    if (type == MessageType::Error) failed = true;
    return MessageResult::No;
}

// Return the backing buffer offset used for a requested scanline.
int BeebWin::LineOffset(int y) const
{
    return std::clamp<long>(y * BEEBEM_BITMAP_WIDTH + ScreenAdjust,
                            0, MAX_VIDEO_SCAN_LINES * BEEBEM_BITMAP_WIDTH);
}

// Return an indexed framebuffer row for the core's eight-pixel writes.
EightUChars* BeebWin::GetLinePtr(int y)
{
    return reinterpret_cast<EightUChars*>(screen.data() + LineOffset(y));
}

// Return an indexed framebuffer row for the core's sixteen-pixel writes.
SixteenUChars* BeebWin::GetLinePtr16(int y)
{
    return reinterpret_cast<SixteenUChars*>(screen.data() + LineOffset(y));
}

// Fill a horizontal run in the guest framebuffer.
void BeebWin::doHorizLine(int color, int y, int x, int width)
{
    if (TeletextEnabled) y /= TeletextStyle;
    const long offset = y * BEEBEM_BITMAP_WIDTH + x + ScreenAdjust + (TeletextEnabled ? 36 : 0);
    if (offset >= 0 && width > 0 && offset + width <= 500 * BEEBEM_BITMAP_WIDTH)
        std::memset(screen.data() + offset, color, width);
}

// XOR a horizontal run to invert the selected colour bits.
void BeebWin::doInvHorizLine(int color, int y, int x, int width)
{
    if (TeletextEnabled) y /= TeletextStyle;
    const long offset = y * BEEBEM_BITMAP_WIDTH + x + ScreenAdjust + (TeletextEnabled ? 36 : 0);
    if (offset >= 0 && width > 0 && offset + width <= 500 * BEEBEM_BITMAP_WIDTH) {
        for (int i = 0; i < width; ++i)
            screen[offset + i] ^= color;
    }
}

// Build the base colours, brightness levels for motion blur, and LED colours.
std::array<unsigned, 68> BeebWin::MakePalette(MonitorType monitor)
{
    constexpr int intensities[] = {100, 88, 75, 62, 50, 38, 25, 12};
    std::array<unsigned, 68> colors{};
    for (unsigned i = 0; i < 64; ++i) {
        double red = (i & 1) != 0;
        double green = (i & 2) != 0;
        double blue = (i & 4) != 0;
        switch (monitor) {
        case MonitorType::BW: red = green = blue = 0.299 * red + 0.587 * green + 0.114 * blue; break;
        case MonitorType::Amber: green *= 0.8; blue *= 0.1; break;
        case MonitorType::Green: red *= 0.2; green *= 0.9; blue *= 0.1; break;
        case MonitorType::RGB: break;
        }
        const double gain = intensities[i / 8] * 2.55;
        colors[i] = 0xff000000 | (static_cast<unsigned>(red * gain + 0.5) << 16) |
                                 (static_cast<unsigned>(green * gain + 0.5) << 8) |
                                 static_cast<unsigned>(blue * gain + 0.5);
    }
    colors[64] = 0xff500000;
    colors[65] = 0xffff0000;
    colors[66] = 0xff005000;
    colors[67] = 0xff00ff00;
    return colors;
}

// Rebuild the palette for the chosen monitor colour mode.
void BeebWin::SetMonitor(MonitorType monitor)
{
    palette = MakePalette(monitor);
}

// Update the persistence setting and clear previous frame history.
void BeebWin::SetMotionBlur(int frames)
{
    blurStep = frames ? 8 / frames : 0;
    blur.fill(0);
}

// Queue an indicator colour at the supplied screen position.
void BeebWin::doLED(int x, bool on)
{
    const int color = 64 + ((x >= 100 && greenDiscLEDs) ? 2 : 0) + (on ? 1 : 0);
    if (x >= 0 && x + 8 <= BEEBEM_BITMAP_WIDTH)
        std::fill_n(pendingLEDs.begin() + x, 8, static_cast<unsigned char>(color));
}

// Report whether the most recently submitted frame was Mode 7.
bool BeebWin::FrameIsTeletext() const
{
    return frameIsTeletext;
}

// Convert the current indexed scanlines to RGBA and present the frame.
void BeebWin::UpdateLines(int first, int count)
{
    if (failed) return;
    // Video.cpp submits Mode 7 from row 0 and bitmap modes from row 32 or 40.
    frameIsTeletext = first == 0;
    const int width = frameIsTeletext ? 552 : static_cast<int>(ActualScreenWidth);
    first = std::clamp(first, 0, BEEBEM_BITMAP_HEIGHT);
    count = std::clamp(count, 0, BEEBEM_BITMAP_HEIGHT - first);
    if (count == 0) return;
    for (int y = 0; y < count; ++y) {
        for (int x = 0; x < width; ++x) {
            int index = screen[(first + y) * BEEBEM_BITMAP_WIDTH + x] & 7;
            const int offset = y * BEEBEM_BITMAP_WIDTH + x;
            if (blurStep) {
                auto& previous = blur[offset];
                const int age = previous ? previous + 8 * blurStep : 0;
                previous = index ? index : age < 64 ? age : 0;
                index = previous;
            }
            if (y == count - 2 && pendingLEDs[x]) index = pendingLEDs[x];
            rgba[offset] = palette[index];
            visiblePixels |= index != 0;
        }
    }
    pendingLEDs.fill(0);
    // The Qt frontend consumes the frame through this callback; SDL otherwise presents it here.
    if (presentFrame) {
        presentFrame(rgba.data(), width, count);
        ++frames;
        return;
    }

    const SDL_Rect pixels{0, 0, width, count};
    const SDL_FRect source{0, 0, static_cast<float>(width), static_cast<float>(count)};
    if (!SDL_UpdateTexture(texture, &pixels, rgba.data(), BEEBEM_BITMAP_WIDTH * sizeof(unsigned)) ||
        !SDL_RenderClear(renderer) || !SDL_RenderTexture(renderer, texture, &source, nullptr) ||
        !SDL_RenderPresent(renderer)) {
        Report(MessageType::Error, "SDL rendering failed: %s", SDL_GetError());
        return;
    }
    ++frames;
}

// Replace an 8271 drive's media and mount it write-protected.
bool BeebWin::Load8271DiscImage(const char* path, int drive, int tracks, DiscType type)
{
    if (std::strlen(path) >= sizeof(DiscInfo[drive].FileName) ||
        Replace8271DiscImage(path, drive, tracks, type) != Disc8271Result::Success)
        return false;

    DiscInfo[drive].Loaded = true;
    DiscInfo[drive].Type = type;
    SDL_strlcpy(DiscInfo[drive].FileName, path, sizeof(DiscInfo[drive].FileName));
    DiscWriteEnable(drive, false);
    SDL_Log("Mounted drive %d read-only: %s", drive, path);
    return true;
}
