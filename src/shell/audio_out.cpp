#include "shell/audio_out.h"

#include <cstdio>

namespace shell {

namespace {

// SDL holds this only around the callback, so a frame that has to wait for it waits
// for one buffer to be mixed at the most.
class Locked {
public:
    explicit Locked(SDL_AudioDeviceID device) : device_(device) { SDL_LockAudioDevice(device_); }
    ~Locked() { SDL_UnlockAudioDevice(device_); }
    Locked(const Locked&) = delete;
    Locked& operator=(const Locked&) = delete;

private:
    SDL_AudioDeviceID device_;
};

}  // namespace

void AudioOut::open() {
    // Its own subsystem and not another flag on the game's SDL_Init, whose failure ends
    // the program.
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) < 0) {
        std::fprintf(stderr, "No sound: %s\n", SDL_GetError());
        return;
    }
    subsystem_ = true;

    SDL_AudioSpec want{};
    want.freq = audio::Mixer::RATE;
    want.format = AUDIO_F32SYS;
    want.channels = 2;
    want.samples = 512;  // about 11 ms
    want.callback = give;
    want.userdata = this;
    // No changes allowed: SDL converts to whatever the device really takes, and the
    // mixer only ever makes one kind of sample.
    device_ = SDL_OpenAudioDevice(nullptr, 0, &want, nullptr, 0);
    if (device_ == 0) {
        std::fprintf(stderr, "No sound: %s\n", SDL_GetError());
        close();
        return;
    }
    SDL_PauseAudioDevice(device_, 0);
}

void AudioOut::close() {
    if (device_ != 0) SDL_CloseAudioDevice(device_);
    device_ = 0;
    if (subsystem_) SDL_QuitSubSystem(SDL_INIT_AUDIO);
    subsystem_ = false;
}

void SDLCALL AudioOut::give(void* self, Uint8* stream, int bytes) {
    constexpr int FRAME = 2 * static_cast<int>(sizeof(float));
    static_cast<AudioOut*>(self)->mixer_.mix(reinterpret_cast<float*>(stream), bytes / FRAME);
}

void AudioOut::play(std::span<const audio::Play> plays) {
    if (device_ == 0 || plays.empty()) return;
    const Locked lock(device_);
    for (const audio::Play& p : plays) mixer_.play(p);
}

void AudioOut::set_master(float level) {
    if (device_ == 0 || level == master_) return;
    master_ = level;
    const Locked lock(device_);
    mixer_.set_master(level);
}

void AudioOut::set_bed(audio::Bed bed, float level) {
    float& last = beds_[static_cast<size_t>(bed)];
    if (device_ == 0 || level == last) return;
    last = level;
    const Locked lock(device_);
    mixer_.set_bed(bed, level);
}

void AudioOut::clear() {
    if (device_ == 0) return;
    const Locked lock(device_);
    mixer_.clear();
}

}  // namespace shell
