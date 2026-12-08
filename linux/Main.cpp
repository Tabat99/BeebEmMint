// SPDX-License-Identifier: GPL-2.0-or-later
// Runs the standalone SDL frontend and its Model B boot and keyboard smoke test.

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <filesystem>
#include <memory>
#include <string_view>
#include "Host.h"
#include "6502core.h"
#include "Disc8271.h"
#include "SysVia.h"
#include "Machine.h"
#include "Keyboard.h"

namespace {
// Translate SDL key events into changes to the guest keyboard matrix.
void UpdateKey(const SDL_KeyboardEvent& event)
{
    if (event.repeat) return;
    const auto code = event.scancode;
    if (code == SDL_SCANCODE_F12) {
        if (event.down) {
            Init6502Core();
            Disc8271Reset();
        }
        return;
    }
    const bool* state = SDL_GetKeyboardState(nullptr);
    if (code == SDL_SCANCODE_LSHIFT || code == SDL_SCANCODE_RSHIFT) {
        (state[SDL_SCANCODE_LSHIFT] || state[SDL_SCANCODE_RSHIFT] ? BeebKeyDown : BeebKeyUp)(0, 0);
        return;
    }
    if (code == SDL_SCANCODE_LCTRL || code == SDL_SCANCODE_RCTRL) {
        (state[SDL_SCANCODE_LCTRL] || state[SDL_SCANCODE_RCTRL] ? BeebKeyDown : BeebKeyUp)(0, 1);
        return;
    }
    if (code == SDL_SCANCODE_BACKSPACE || code == SDL_SCANCODE_DELETE) {
        (state[SDL_SCANCODE_BACKSPACE] || state[SDL_SCANCODE_DELETE] ? BeebKeyDown : BeebKeyUp)(5, 9);
        return;
    }
    for (const Key& key : keys) {
        if (key.code == code) {
            (event.down ? BeebKeyDown : BeebKeyUp)(key.row, key.column);
            return;
        }
    }
}

// Release SDL resources when the frontend exits.
struct SDLSession { ~SDLSession() { SDL_Quit(); } };

// The standalone SDL frontend also provides a headless Model B boot check.
int Run(bool smoke, const char* disc)
{
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "x11,wayland");
    SDLSession session;
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        SDL_LogError(SDL_LOG_CATEGORY_VIDEO, "%s", SDL_GetError());
        return 1;
    }

    std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> window(
        SDL_CreateWindow("BeebEmMint", 800, 600, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY),
        SDL_DestroyWindow);
    std::unique_ptr<SDL_Renderer, decltype(&SDL_DestroyRenderer)> renderer(
        window ? SDL_CreateRenderer(window.get(), nullptr) : nullptr, SDL_DestroyRenderer);
    if (!renderer ||
        !SDL_SetRenderLogicalPresentation(renderer.get(), 800, 600, SDL_LOGICAL_PRESENTATION_LETTERBOX)) {
        SDL_LogError(SDL_LOG_CATEGORY_VIDEO, "%s", SDL_GetError());
        return 1;
    }

    std::unique_ptr<SDL_Texture, decltype(&SDL_DestroyTexture)> texture(
        SDL_CreateTexture(renderer.get(), SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING,
                          BEEBEM_BITMAP_WIDTH, BEEBEM_BITMAP_HEIGHT), SDL_DestroyTexture);
    if (!texture || !SDL_SetTextureScaleMode(texture.get(), SDL_SCALEMODE_NEAREST)) {
        SDL_LogError(SDL_LOG_CATEGORY_VIDEO, "%s", SDL_GetError());
        return 1;
    }

    auto host = std::make_unique<BeebWin>();
    mainWin = host.get();
    host->renderer = renderer.get();
    host->texture = texture.get();
    const char* base = SDL_GetBasePath();
    if (!base) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "%s", SDL_GetError());
        return 1;
    }
    if (!BootMachine(*host, std::filesystem::path(base) / "data")) return 1;
    if (disc && !MountDisc(*host, disc, 0)) return 1;
    MachineAudio audio;
    SDL_Log("BeebEmMint using %s / %s", SDL_GetCurrentVideoDriver(), SDL_GetRendererName(renderer.get()));

    constexpr unsigned bootFrames = 250;
    constexpr unsigned testFrames = bootFrames + 12;
    unsigned smokeKeyStage = 0;
    bool running = true;
    Uint64 deadline = SDL_GetTicksNS();
    while (running && !host->failed && (!smoke || host->frames < testFrames)) {
        if (smoke && ((smokeKeyStage == 0 && host->frames >= bootFrames) ||
                      (smokeKeyStage == 1 && host->frames >= bootFrames + 4))) {
            SDL_Event key{};
            key.type = smokeKeyStage == 0 ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
            key.key.scancode = SDL_SCANCODE_A;
            key.key.down = smokeKeyStage == 0;
            if (!SDL_PushEvent(&key)) return 1;
            ++smokeKeyStage;
        }
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            switch (event.type) {
            case SDL_EVENT_QUIT: running = false; break;
            case SDL_EVENT_KEY_DOWN:
            case SDL_EVENT_KEY_UP: UpdateKey(event.key); break;
            case SDL_EVENT_WINDOW_FOCUS_LOST: BeebReleaseAllKeys(); break;
            default: break;
            }
        }
        if (!running) break;

        const auto cycles = RunMachineBatch(*host);

        if (!smoke) {
            const Uint64 now = SDL_GetTicksNS();
            deadline += static_cast<Uint64>(cycles) * 500;
            if (deadline > now) SDL_DelayNS(deadline - now);
            if (now > deadline + 50 * SDL_NS_PER_MS) deadline = now;
        }
    }
    FreeDiscImage(0);
    if (smoke) {
        if (host->frames < testFrames || !CheckBoot(*host)) return 1;
    }
    return host->failed ? 1 : 0;
}
}

// Read SDL launch arguments and run the selected startup mode.
int main(int argc, char** argv)
{
    if (argc == 2 && std::string_view(argv[1]) == "--help") {
        std::puts("Usage: BeebEmMint [disc.ssd|disc.dsd|disc.fsd|disc.adf|disc.adl]\nF12: BBC BREAK");
        return 0;
    }
    const bool smoke = argc >= 2 && std::string_view(argv[1]) == "--smoke-test";
    const int discIndex = smoke ? 2 : 1;
    if (argc > discIndex + 1 || (argc > discIndex && argv[discIndex][0] == '-')) {
        std::fputs("See BeebEmMint --help\n", stderr);
        return 2;
    }
    return Run(smoke, argc > discIndex ? argv[discIndex] : nullptr);
}
