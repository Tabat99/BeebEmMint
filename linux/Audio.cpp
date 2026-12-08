// SPDX-License-Identifier: GPL-2.0-or-later
// Adapts BeebEm's SoundStreamer interface to SDL audio playback and limits the amount of
// queued sound.

#include <SDL3/SDL.h>
#include <algorithm>
#include <memory>
#include "SoundStreamer.h"

std::vector<SoundStreamer*> SoundStreamer::m_streamers;
// Register the streamer so global pause and resume can reach it.
SoundStreamer::SoundStreamer() { m_streamers.push_back(this); }
// Remove the destroyed streamer from the global control list.
SoundStreamer::~SoundStreamer()
{
    m_streamers.erase(std::remove(m_streamers.begin(), m_streamers.end(), this), m_streamers.end());
}
// Resume playback on every registered sound streamer.
void SoundStreamer::PlayAll() { for (auto* stream : m_streamers) stream->Play(); }
// Pause playback on every registered sound streamer.
void SoundStreamer::PauseAll() { for (auto* stream : m_streamers) stream->Pause(); }

namespace {
// Adapts the core SoundStreamer interface to SDL's host audio stream.
class SDLAudio final : public SoundStreamer {
public:
    // Destroy the SDL audio stream and release its playback device.
    ~SDLAudio() override { if (stream) SDL_DestroyAudioStream(stream); }

    // Open the SDL playback stream using the requested PCM format.
    bool Init(std::size_t rate, std::size_t bits, std::size_t channels) override
    {
        if ((bits != 8 && bits != 16) || (channels != 1 && channels != 2)) return false;
        const SDL_AudioSpec format{bits == 8 ? SDL_AUDIO_U8 : SDL_AUDIO_S16,
                                   static_cast<int>(channels), static_cast<int>(rate)};
        framesPerBuffer = rate / 50;
        bytesPerBuffer = static_cast<int>(framesPerBuffer * channels * (bits / 8));
        stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &format, nullptr, nullptr);
        return stream && SDL_ResumeAudioStreamDevice(stream);
    }

    // Return the number of sample frames accepted in each buffer.
    std::size_t BufferSize() const override { return framesPerBuffer; }
    // Resume this SDL playback stream.
    void Play() override { SDL_ResumeAudioStreamDevice(stream); }
    // Pause this SDL playback stream.
    void Pause() override { SDL_PauseAudioStreamDevice(stream); }
    // Queue a buffer of PCM samples for host playback.
    void Stream(const void* samples) override
    {
        // Bound queue growth when the device is paused or clock rates drift.
        if (SDL_GetAudioStreamQueued(stream) < 5 * bytesPerBuffer)
            SDL_PutAudioStreamData(stream, samples, bytesPerBuffer);
    }

private:
    SDL_AudioStream* stream = nullptr;
    std::size_t framesPerBuffer = 0;
    int bytesPerBuffer = 0;
};
}

// The core owns the returned streamer and deletes it when the device closes.
SoundStreamer* CreateSoundStreamer(int rate, int bits, int channels)
{
    auto stream = std::make_unique<SDLAudio>();
    if (!stream->Init(rate, bits, channels)) {
        SDL_LogWarn(SDL_LOG_CATEGORY_AUDIO, "Sound output unavailable: %s", SDL_GetError());
        return nullptr;
    }
    return stream.release();
}
