#pragma once
#include <SDL.h>
#include <span>
#include "audio/mixer.h"

namespace shell {

// The audio device, with a Mixer behind it.
//
// Everything here works with no device: a machine with no speakers, or a driver that
// will not open, plays the game in silence, having said so once on stderr. So open()
// returns nothing to check.
//
// The device asks for samples on a thread of its own rather than being fed a queue by
// the frame loop. A queue has to hold more than the longest frame there will ever be,
// which is that much delay on every sound, and a longer frame is still a gap.
class AudioOut {
public:
    AudioOut() = default;
    ~AudioOut() { close(); }
    AudioOut(const AudioOut&) = delete;
    AudioOut& operator=(const AudioOut&) = delete;

    void open();
    // Before SDL_Quit.
    void close();

    void play(std::span<const audio::Play> plays);
    void set_master(float level);
    void set_bed(audio::Bed bed, float level);
    void clear();

private:
    static void SDLCALL give(void* self, Uint8* stream, int bytes);

    audio::Mixer mixer_;  // the device thread's too: only under the device lock
    SDL_AudioDeviceID device_ = 0;
    bool subsystem_ = false;
    // What was last asked for, so that asking for the same every frame takes no lock.
    float master_ = -1.0f;
    float beds_[static_cast<size_t>(audio::Bed::Count)] = {};
};

}  // namespace shell
