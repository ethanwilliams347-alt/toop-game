#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

// The sounds the game can make, and how each is made.
//
// Every one is synthesised from its row here: a sine that glides, and noise through
// a low-pass that glides, under one envelope. They are placeholders, and a table of
// numbers is the cheapest kind to have: nothing to load, nothing to ship, and a
// sound is tuned by changing its row. A recording would replace a row's synthesis
// and nothing that asks for the sound.
//
// Which event makes which sound is present/feedback.h's. Header-only and std-only, so
// the layers that name a sound need not link the mixer that plays it.
namespace audio {

enum class Sound : uint8_t {
    None,
    Loose,  // an arrow leaves the bow
    ArrowHit,
    ArrowStick,
    Kill,
    Windup,
    Slam,
    Hurt,
    Died,
    Dig,
    Goal,
    Loosen,  // a piece comes away
    Land,
    Splash,
    Ignite,
    Douse,
    Count
};

struct Recipe {
    Sound sound;
    float seconds, attack;
    float gain;  // of the whole sound at its loudest, before Play::gain
    // Share of the sine, and the frequency it glides from and to.
    float tone, hz0, hz1;
    // Share of the noise, and the cutoff it glides from and to.
    float noise, cut0, cut1;
    // Simulation steps before this sound may start again (present/feedback.h). What
    // happens every few steps while a button is held is otherwise a buzz.
    int gap;
};

inline constexpr std::array<Recipe, static_cast<size_t>(Sound::Count)> RECIPES = {{
    // clang-format off
    // sound              s     attack  gain   tone  hz0     hz1     noise cut0     cut1     gap
    {Sound::None,         0.0f,  0.0f,   0.0f,  0.0f, 0.0f,   0.0f,   0.0f, 0.0f,    0.0f,    0},
    {Sound::Loose,        0.12f, 0.002f, 0.12f, 0.5f, 320.0f, 180.0f, 0.5f, 2500.0f, 800.0f,  4},
    {Sound::ArrowHit,     0.12f, 0.001f, 0.18f, 0.5f, 180.0f, 90.0f,  0.5f, 1200.0f, 400.0f,  3},
    {Sound::ArrowStick,   0.09f, 0.001f, 0.13f, 0.6f, 420.0f, 300.0f, 0.4f, 3000.0f, 900.0f,  3},
    {Sound::Kill,         0.60f, 0.005f, 0.22f, 0.6f, 150.0f, 55.0f,  0.4f, 700.0f,  200.0f,  6},
    {Sound::Windup,       0.45f, 0.200f, 0.14f, 0.5f, 70.0f,  110.0f, 0.5f, 300.0f,  700.0f,  12},
    {Sound::Slam,         0.70f, 0.002f, 0.40f, 0.7f, 75.0f,  38.0f,  0.3f, 500.0f,  120.0f,  6},
    {Sound::Hurt,         0.20f, 0.002f, 0.22f, 0.6f, 210.0f, 120.0f, 0.4f, 900.0f,  300.0f,  8},
    {Sound::Died,         1.40f, 0.010f, 0.28f, 0.8f, 160.0f, 50.0f,  0.2f, 500.0f,  100.0f,  0},
    {Sound::Dig,          0.07f, 0.001f, 0.09f, 0.2f, 240.0f, 160.0f, 0.8f, 1800.0f, 700.0f,  6},
    {Sound::Goal,         1.20f, 0.010f, 0.20f, 1.0f, 523.0f, 523.0f, 0.0f, 0.0f,    0.0f,    0},
    {Sound::Loosen,       0.35f, 0.010f, 0.16f, 0.2f, 110.0f, 70.0f,  0.8f, 900.0f,  250.0f,  8},
    {Sound::Land,         0.55f, 0.002f, 0.38f, 0.6f, 85.0f,  42.0f,  0.4f, 600.0f,  140.0f,  4},
    {Sound::Splash,       0.50f, 0.008f, 0.26f, 0.1f, 260.0f, 120.0f, 0.9f, 2200.0f, 500.0f,  5},
    {Sound::Ignite,       0.40f, 0.050f, 0.14f, 0.0f, 0.0f,   0.0f,   1.0f, 700.0f,  1800.0f, 10},
    {Sound::Douse,        0.60f, 0.010f, 0.13f, 0.0f, 0.0f,   0.0f,   1.0f, 5000.0f, 1800.0f, 10},
    // clang-format on
}};

constexpr bool every_sound_has_its_recipe() {
    for (size_t i = 0; i < RECIPES.size(); ++i) {
        const Recipe& r = RECIPES[i];
        if (r.sound != static_cast<Sound>(i)) return false;
        if (i == 0) continue;
        if (r.seconds <= r.attack || r.gain <= 0.0f) return false;
        // A glide is a ratio, so neither end of one that is heard may be 0.
        if (r.tone > 0.0f && (r.hz0 <= 0.0f || r.hz1 <= 0.0f)) return false;
        if (r.noise > 0.0f && (r.cut0 <= 0.0f || r.cut1 <= 0.0f)) return false;
    }
    return true;
}
static_assert(every_sound_has_its_recipe(),
              "RECIPES needs one row per Sound, in the enum's order, each of them audible");

constexpr const Recipe& recipe_of(Sound s) { return RECIPES[static_cast<size_t>(s)]; }

// One sound to start.
struct Play {
    Sound sound = Sound::None;
    float gain = 0.0f;    // 0 to 1
    float pan = 0.0f;     // -1 left to 1 right
    float pitch = 1.0f;   // multiplies every frequency in the recipe
    uint32_t seed = 1;    // of its noise, so the same event sounds the same replayed
};

// What goes on for as long as it is true, instead of being started.
enum class Bed : uint8_t { Rain, Count };

}  // namespace audio
