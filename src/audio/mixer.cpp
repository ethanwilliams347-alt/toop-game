#include "audio/mixer.h"

#include <algorithm>
#include <cmath>

namespace audio {

namespace {

constexpr float TAU = 6.28318531f;
constexpr float RATE_F = static_cast<float>(Mixer::RATE);

// How often a voice's cutoff is worked out again, in samples of its own age and not
// of the buffer, so the size of the buffer cannot be heard. It takes an exp and a
// sqrt, which is too much to do for every sample and inaudible at this spacing.
constexpr int CONTROL = 32;

constexpr int samples(float seconds) { return static_cast<int>(seconds * RATE_F); }

constexpr int TAIL = samples(0.005f);  // the end of every sound, straight down to 0
constexpr int CLEAR = samples(0.010f);
constexpr float MASTER_STEP = 1.0f / (0.100f * RATE_F);
constexpr float BED_STEP = 1.0f / RATE_F;

constexpr float RAIN_CUTOFF = 3500.0f;
constexpr float RAIN_GAIN = 0.10f;

// -1 to 1.
float white(uint32_t& rng) {
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return static_cast<float>(rng >> 8) * (2.0f / 16777216.0f) - 1.0f;
}

// A one-pole low-pass at `cut`: how far it follows its input each sample, and what to
// multiply the result by so noise comes out about as loud whatever the cutoff is.
// Without that a landing's low rumble is all but silent beside a splash.
float follow_at(float cut) { return 1.0f - std::exp(-TAU * cut / RATE_F); }
float makeup_at(float follow) { return 0.5f * std::sqrt((2.0f - follow) / follow); }

}  // namespace

float Mixer::Glide::next(float most) {
    now += std::clamp(want - now, -most, most);
    return now;
}

float Mixer::loudness(const Voice& v) {
    // The envelope is whole until the attack is over, so one that is slow to start
    // counts as what it will be and does not lose its place before it is heard.
    return std::hypot(v.left, v.right) * v.envelope;
}

void Mixer::play(const Play& p) {
    if (p.sound == Sound::None || p.gain <= 0.0f) return;
    const Recipe& r = recipe_of(p.sound);

    Voice v;
    v.sound = p.sound;
    // Equal power, so a sound is as loud at the side as in the middle.
    const float angle = (std::clamp(p.pan, -1.0f, 1.0f) + 1.0f) * TAU / 8.0f;
    const float level = r.gain * std::min(p.gain, 1.0f);
    // Never below 0, which the cosine of a float quarter turn is by a hair.
    v.left = level * std::max(0.0f, std::cos(angle));
    v.right = level * std::sin(angle);
    v.length = samples(r.seconds);
    v.attack = samples(r.attack);
    v.rng = p.seed ? p.seed : 1;  // xorshift never leaves 0
    const auto n = static_cast<float>(v.length);
    v.decay = std::exp(-5.0f / static_cast<float>(v.length - v.attack));
    if (r.tone > 0.0f) {
        v.turn = r.hz0 * p.pitch / RATE_F;
        v.turn_glide = std::pow(r.hz1 / r.hz0, 1.0f / n);
    }
    if (r.noise > 0.0f) {
        v.cut = r.cut0 * p.pitch;
        v.cut_glide = std::pow(r.cut1 / r.cut0, static_cast<float>(CONTROL) / n);
    }

    Voice* place = &voices_[0];
    for (Voice& o : voices_) {
        if (o.sound == Sound::None) {
            place = &o;
            break;
        }
        if (loudness(o) < loudness(*place)) place = &o;
    }
    if (place->sound != Sound::None && loudness(*place) >= loudness(v)) return;
    *place = v;
}

void Mixer::set_master(float level) { master_.want = std::clamp(level, 0.0f, 1.0f); }

void Mixer::set_bed(Bed bed, float level) {
    beds_[static_cast<size_t>(bed)].want = std::clamp(level, 0.0f, 1.0f);
}

void Mixer::clear() {
    for (Voice& v : voices_)
        if (v.sound != Sound::None && v.fade == 0) v.fade = CLEAR;
}

int Mixer::voices() const {
    return static_cast<int>(std::count_if(voices_.begin(), voices_.end(),
                                          [](const Voice& v) { return v.sound != Sound::None; }));
}

float Mixer::sample(Voice& v) {
    const Recipe& r = recipe_of(v.sound);
    float out = 0.0f;
    if (r.tone > 0.0f) {
        out += r.tone * std::sin(TAU * v.phase);
        v.phase += v.turn;
        v.phase -= std::floor(v.phase);
        v.turn *= v.turn_glide;
    }
    if (r.noise > 0.0f) {
        if (v.at % CONTROL == 0) {
            v.follow = follow_at(v.cut);
            v.makeup = makeup_at(v.follow);
            v.cut *= v.cut_glide;
        }
        v.low += v.follow * (white(v.rng) - v.low);
        out += r.noise * v.makeup * v.low;
    }

    out *= v.envelope;
    if (v.at < v.attack)
        out *= static_cast<float>(v.at) / static_cast<float>(v.attack);
    else
        v.envelope *= v.decay;
    const int left = v.length - v.at;
    if (left < TAIL) out *= static_cast<float>(left) / static_cast<float>(TAIL);
    if (v.fade > 0) {
        out *= static_cast<float>(v.fade) / static_cast<float>(CLEAR);
        if (--v.fade == 0) v.length = v.at;  // over, with the check below
    }
    if (++v.at >= v.length) v.sound = Sound::None;
    return out;
}

void Mixer::mix(float* stereo, int frames) {
    static const float RAIN_FOLLOW = follow_at(RAIN_CUTOFF);
    static const float RAIN_LEVEL = RAIN_GAIN * makeup_at(RAIN_FOLLOW);
    static const float RELEASE = std::exp(-1.0f / (0.150f * RATE_F));

    for (int i = 0; i < frames; ++i) {
        std::array<float, 2> out{};
        for (Voice& v : voices_) {
            if (v.sound == Sound::None) continue;
            const float s = sample(v);
            out[0] += s * v.left;
            out[1] += s * v.right;
        }

        const float rain = beds_[static_cast<size_t>(Bed::Rain)].next(BED_STEP);
        if (rain > 0.0f) {
            for (size_t ear = 0; ear < 2; ++ear) {
                rain_low_[ear] += RAIN_FOLLOW * (white(rain_rng_[ear]) - rain_low_[ear]);
                out[ear] += rain * RAIN_LEVEL * rain_low_[ear];
            }
        }

        const float master = master_.next(MASTER_STEP);
        // Both ears turned down together, or a loud sound on one side would pull the
        // rest of the world over to the other. Down at once and back over a moment.
        peak_ = std::max({peak_ * RELEASE, std::abs(out[0]) * master, std::abs(out[1]) * master});
        const float level = peak_ > CEILING ? master * CEILING / peak_ : master;
        stereo[2 * i] = out[0] * level;
        stereo[2 * i + 1] = out[1] * level;
    }
}

}  // namespace audio
