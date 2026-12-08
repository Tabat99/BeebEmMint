// SPDX-License-Identifier: GPL-2.0-or-later
// Defines the Linux BeebWin interface that the shared core uses for rendering, reporting,
// printing, and host device callbacks.

#pragma once
#include <array>
#include <cstdio>
#include <functional>
#include <cstring>
#include <string>
#include <sys/types.h>
#include "Port.h"
#include "Model.h"
#include "MonitorType.h"
#include "Video.h"
#include "DiscType.h"

constexpr int MAX_PATH = 4096;
constexpr int BEEBEM_BITMAP_WIDTH = 800;
constexpr int BEEBEM_BITMAP_HEIGHT = 512;
enum class MessageType { Error, Warning, Info, Question };
enum class MessageResult { Yes, No };
union EightUChars { unsigned char data[8]; EightByteType eightbyte; };
union SixteenUChars { unsigned char data[16]; EightByteType eightbytes[2]; };
struct LEDType {
    bool ShiftLock, CapsLock, Motor, FloppyDisc[2], HDisc[4], ShowDisc, ShowKB;
};
extern LEDType LEDs;
extern Model MachineType;

struct SDL_Renderer;
struct SDL_Texture;

enum class DebugType;

// Linux implementation of the host interface used by the shared BeebEm core.
class BeebWin {
public:
    std::string dataPath;
    std::string userPath;
    SDL_Renderer* renderer = nullptr;
    SDL_Texture* texture = nullptr;
    std::function<void(const unsigned*, int, int)> presentFrame;
    std::function<void(const unsigned char*, int, unsigned)> captureAudio;
    unsigned frames = 0;
    bool visiblePixels = false;
    bool failed = false;
    bool m_ShiftBooted = false;

    // Return the root path for the user's ROMs, media, and settings files.
    const char* GetUserDataPath() const { return userPath.c_str(); }
    // Return the runtime directory for bundled application assets.
    const char* GetAppPath() const { return dataPath.c_str(); }
    // Report a core message through the host and record fatal startup errors.
    MessageResult Report(MessageType, const char*, ...);
    // Tell the core that this host accepts every emulated frame.
    bool StartOfFrame() const { return true; }
    // Convert the current indexed scanlines to RGBA and present the frame.
    void UpdateLines(int first, int count);
    // Report whether the most recently submitted frame was Mode 7.
    bool FrameIsTeletext() const;
    // Return an indexed framebuffer row for the core's eight-pixel writes.
    EightUChars* GetLinePtr(int y);
    // Return an indexed framebuffer row for the core's sixteen-pixel writes.
    SixteenUChars* GetLinePtr16(int y);
    // Fill a horizontal run in the guest framebuffer.
    void doHorizLine(int color, int y, int x, int width);
    // XOR a horizontal run to invert the selected colour bits.
    void doInvHorizLine(int color, int y, int x, int width);
    // Queue an indicator colour at the supplied screen position.
    void doLED(int x, bool on);
    // Rebuild the palette for the chosen monitor colour mode.
    void SetMonitor(MonitorType monitor);
    // Update the persistence setting and clear previous frame history.
    void SetMotionBlur(int frames);
    bool greenDiscLEDs = false;
    std::function<void(unsigned char)> printerOutput;
    std::function<void(DebugType, const char*)> debugTrace;
    // Forward one guest printer byte to the active host output handler.
    void PrintChar(unsigned char value) { if (printerOutput) printerOutput(value); }
    // Read the drive-control bits using the selected expansion board's mapping.
    unsigned char GetDriveControl() const;
    // Translate board-specific drive-control bits and write them to the controller.
    void SetDriveControl(unsigned char value);
    // Replace an 8271 drive's media and mount it write-protected.
    bool Load8271DiscImage(const char*, int drive, int tracks, DiscType);

private:
    // Return the backing buffer offset used for a requested scanline.
    int LineOffset(int y) const;
    alignas(16) std::array<unsigned char, 800 * 514> screen{};
    std::array<unsigned, 800 * 512> rgba{};
    std::array<unsigned char, 800 * 512> blur{};
    std::array<unsigned char, 800> pendingLEDs{};
    std::array<unsigned, 68> palette = MakePalette(MonitorType::RGB);
    int blurStep = 0;
    // Build monitor colours and their persistence levels, plus the LED colours.
    static std::array<unsigned, 68> MakePalette(MonitorType monitor);
};
extern BeebWin* mainWin;
