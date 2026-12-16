#pragma once
#include <array>
#include <cstdint>
#include "audio/sound.h"

// Every sound in the air, added up into samples.
//
// No device, no clock, no lock, and nothing allocated: mix() is called from the audio
// device's own thread (shell/audio_out.h, which holds the lock), where waiting for
// anything is a gap in the sound. That also makes it a function of what it was asked
// to play and how many samples it has given, so audio_test checks it on buffers.
namespace audio {

class Mixer {
public:
    static constexpr int RATE = 48000;
    // Past this many at once nothing more is told apart, and the quietest gives way.
    static constexpr int VOICES = 24;
    // No sample leaves louder than this, however much is going on: a collapse starts
    // a dozen landings within a few steps of each other.
    static constexpr float CEILING = 0.8f;

    void play(const Play& p);
    // 0 to 1, over everything. Glides, because a step in level is a click.
    void set_master(float level);
    // How hard `bed` is going, 0 to 1. Glides over a second: weather does not switch.
    void set_bed(Bed bed, float level);
    // Lets go of every sound at once, for a world that is gone. Beds stay, since the
    // next world's weather is theirs to follow.
    void clear();

    // Writes `frames` pairs of samples, left then right.
    void mix(float* stereo, int frames);

    int voices() const;

private:
    struct Voice {
        Sound sound = Sound::None;  // None: free
        float left = 0.0f, right = 0.0f;
        int at = 0, length = 0, attack = 0;  // samples
        int fade = 0;                        // samples left to live after clear(), or 0
        uint32_t rng = 1;
        float envelope = 1.0f, decay = 1.0f;
        float phase = 0.0f, turn = 0.0f, turn_glide = 1.0f;  // turns, per sample
        float cut = 0.0f, cut_glide = 1.0f;                  // Hz; glide per CONTROL samples
        float follow = 0.0f, makeup = 0.0f;                  // the low-pass at `cut`
        float low = 0.0f;
    };
    struct Glide {
        float now = 0.0f, want = 0.0f;
        float next(float most);
    };

    static float loudness(const Voice& v);
    static float sample(Voice& v);

    std::array<Voice, VOICES> voices_{};
    Glide master_{1.0f, 1.0f};
    std::array<Glide, static_cast<size_t>(Bed::Count)> beds_{};
    // The rain's noise, a stream for each ear: the same noise in both is a hiss in the
    // middle of the head, and rain is all round.
    std::array<uint32_t, 2> rain_rng_{0x9E3779B9u, 0x7F4A7C15u};
    std::array<float, 2> rain_low_{};
    float peak_ = 0.0f;
};

}  // namespace audio
