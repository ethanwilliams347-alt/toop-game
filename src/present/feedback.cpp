#include "present/feedback.h"

#include <algorithm>
#include <cmath>
#include "physics/material.h"

namespace present {

namespace {

// A number in [0, 1) that depends on nothing but what it is asked for. Its own and
// not physics/random.h's: those streams belong to the simulation.
float noise(uint64_t a, uint64_t b, uint64_t c) {
    uint64_t h = a * 0x9E3779B97F4A7C15ull ^ (b + 0x632BE59BD9B4E019ull) * 0xD6E8FEB86659FD93ull ^
                 (c + 1) * 0xC2B2AE3D27D4EB4Full;
    h = (h ^ (h >> 32)) * 0xD6E8FEB86659FD93ull;
    h = (h ^ (h >> 32)) * 0xD6E8FEB86659FD93ull;
    h ^= h >> 32;
    return static_cast<float>(h >> 40) / static_cast<float>(1u << 24);
}

float ease(float from, float to, uint64_t step) {
    constexpr uint64_t N = Feedback::SHAKE_STEPS;
    const float t = static_cast<float>(step % N) / static_cast<float>(N);
    return from + (to - from) * t * t * (3.0f - 2.0f * t);
}

// Eases from one point to the next every SHAKE_STEPS, `step` steps into a shake
// that began on step `start`.
//
// Up and down by turns, starting at its full reach upwards, which is the ground
// dropping: the blow is in the first frame and the same for every slab. Points
// drawn at random gave the same landing one pixel of shake or four, depending on
// when it fell. Up, because near the bottom of the world the view has nowhere
// further down to go. Sideways they are random, since nothing says which way.
float heave(uint64_t start, uint64_t step) {
    const auto point = [&](uint64_t n) {
        return (n % 2 == 0 ? -1.0f : 1.0f) * (n == 0 ? 1.0f : 0.6f + 0.4f * noise(start, n, 0));
    };
    return ease(point(step / Feedback::SHAKE_STEPS), point(step / Feedback::SHAKE_STEPS + 1), step);
}
float sway(uint64_t start, uint64_t step) {
    const auto point = [&](uint64_t n) { return 2.0f * noise(start, n, 1) - 1.0f; };
    return ease(point(step / Feedback::SHAKE_STEPS), point(step / Feedback::SHAKE_STEPS + 1), step);
}

bool open(const Grid& grid, int x, int y) {
    return grid.get_element(x, y).type == ElementType::Empty;
}

}  // namespace

float strength(const Reaction& r, int amount) {
    if (r.floor <= 0.0f) return 1.0f;
    const float a = static_cast<float>(amount);
    if (a <= r.floor) return 0.0f;
    return std::min(1.0f, std::log(a / r.floor) / std::log(r.full / r.floor));
}

float falloff(float distance) {
    return std::clamp((FELT_NOT_AT_ALL - distance) / (FELT_NOT_AT_ALL - FELT_WHOLE), 0.0f, 1.0f);
}

float heard_at(float distance) {
    return std::clamp((HEARD_NOT_AT_ALL - distance) / (HEARD_NOT_AT_ALL - HEARD_WHOLE), 0.0f, 1.0f);
}

void Feedback::step(const Run& run, float x, float y) {
    fly(run.grid);
    heard_used_ = 0;
    trauma_ = std::max(0.0f, trauma_ - TRAUMA_DECAY);
    if (trauma_ == 0.0f) began_ = run.grid.steps();

    int index = 0;
    for (const Event& e : run.events()) {
        const Reaction& r = reaction_to(e.kind);
        const float s = strength(r, e.a) * falloff(std::hypot(static_cast<float>(e.x) - x,
                                                              static_cast<float>(e.y) - y));
        trauma_ = std::min(1.0f, trauma_ + r.shake * s);
        hear(run.grid.steps(), e, index, r, x, y);
        burst(run.grid, e, index++, r, s);
    }
    hold_back_repeats(run.grid.steps());

    was_ = now_;
    const uint64_t step = run.grid.steps() - began_;
    const float reach = SHAKE_CELLS * trauma_ * trauma_;
    // Half as far sideways: what shakes the ground here falls on it.
    now_ = reach > 0.0f ? Offset{0.5f * reach * sway(began_, step), reach * heave(began_, step)}
                        : Offset{};
}

Feedback::Offset Feedback::shake(float alpha) const {
    return {was_.x + (now_.x - was_.x) * alpha, was_.y + (now_.y - was_.y) * alpha};
}

void Feedback::hear(uint64_t step, const Event& e, int event, const Reaction& r, float x, float y) {
    const float worth = strength(r, e.a);
    const float dx = static_cast<float>(e.x) - x;
    audio::Play p;
    p.sound = r.sound;
    // From 0.3 up: what is worth a sound at all has to be one that can be heard.
    p.gain = worth > 0.0f
                 ? (0.3f + 0.7f * worth) * heard_at(std::hypot(dx, static_cast<float>(e.y) - y))
                 : 0.0f;
    if (p.sound == audio::Sound::None || p.gain <= 0.0f) return;

    // Never right over to one side, which in headphones is a sound inside one ear.
    p.pan = 0.7f * std::clamp(dx / 160.0f, -1.0f, 1.0f);
    // Heavier is lower, and no two are quite the same.
    const auto index = static_cast<uint64_t>(event);
    const float weight = r.floor > 0.0f ? 1.2f - 0.4f * worth : 1.0f;
    p.pitch = weight * (0.94f + 0.12f * noise(step, index, 8));
    p.seed = 1 + static_cast<uint32_t>(noise(step, index, 9) * static_cast<float>(1u << 24));

    for (int i = 0; i < heard_used_; ++i) {
        audio::Play& same = heard_[static_cast<size_t>(i)];
        if (same.sound != p.sound) continue;
        if (p.gain > same.gain) same = p;
        return;
    }
    heard_[static_cast<size_t>(heard_used_++)] = p;
}

// A sound waits out its recipe's gap before it starts again, unless this one is louder
// than the one it is waiting on: the crumbs of a collapse often land a step or two
// before the slab, and must not be what it sounds like.
void Feedback::hold_back_repeats(uint64_t step) {
    int kept = 0;
    for (int i = 0; i < heard_used_; ++i) {
        const audio::Play p = heard_[static_cast<size_t>(i)];
        Told& told = told_[static_cast<size_t>(p.sound)];
        if (step < told.until && p.gain <= told.gain) continue;
        told = {step + static_cast<uint64_t>(audio::recipe_of(p.sound).gap), p.gain};
        heard_[static_cast<size_t>(kept++)] = p;
    }
    heard_used_ = kept;
}

void Feedback::fly(const Grid& grid) {
    // What the air leaves of a speck's speed each step, so a puff spreads and stops.
    constexpr float AIR = 0.92f;
    for (int i = 0; i < used_;) {
        Speck& p = specks_[static_cast<size_t>(i)];
        p.prev_x = p.x;
        p.prev_y = p.y;
        p.vx *= AIR;
        p.vy = p.vy * AIR + p.gravity;
        p.x += p.vx;
        p.y += p.vy;
        // Gone when it is old, and when it meets anything: dust in front of a wall
        // it should have settled on reads as a fault in the wall.
        if (++p.age >= p.life ||
            !open(grid, static_cast<int>(std::floor(p.x)), static_cast<int>(std::floor(p.y)))) {
            p = specks_[static_cast<size_t>(--used_)];
            continue;
        }
        ++i;
    }
}

void Feedback::burst(const Grid& grid, const Event& e, int event, const Reaction& r,
                     float strength) {
    const int count = static_cast<int>(std::lround(static_cast<float>(r.count) * strength));
    if (count <= 0) return;
    const ElementType type = r.tint == ElementType::Count ? static_cast<ElementType>(e.b) : r.tint;
    const uint32_t color = material_of(type).color;
    const bool rises = r.gravity < 0.0f;

    for (int k = 0; k < count && used_ < CAPACITY; ++k) {
        const auto roll = [&](uint64_t what) {
            return noise(grid.steps(), static_cast<uint64_t>(event) * 64 + static_cast<uint64_t>(k),
                         what);
        };
        // From the nearest open cell. An event is told at a point in or against the
        // thing it happened to: embers come off the top of what caught, and dust
        // out from under the two ends of what came down.
        const int side = k % 2 == 0 ? 1 : -1;
        int x = e.x, y = e.y;
        if (rises) {
            constexpr int UP = 12;
            x += static_cast<int>(roll(0) * 5.0f) - 2;
            for (int n = 0; n < UP && !open(grid, x, y); ++n) --y;
        } else {
            constexpr int ALONG = 96, HEADROOM = 6;
            if (e.kind == Event::Kind::PieceLanded) --y;  // it met the floor; this is above it
            // Clear of it overhead as well: the ends of most things are rounded, and
            // dust let go in the undercut met the piece again on its first step.
            const auto clear = [&](int cx) {
                for (int up = 0; up < HEADROOM; ++up)
                    if (!open(grid, cx, y - up)) return false;
                return true;
            };
            for (int n = 0; n < ALONG && !clear(x); ++n) x += side;
            y -= static_cast<int>(roll(7) * 2.0f);
        }
        if (!open(grid, x, y)) continue;

        const float out = r.speed / static_cast<float>(fx::STEPS_PER_SECOND);
        Speck p;
        p.x = p.prev_x = static_cast<float>(x) + roll(1);
        p.y = p.prev_y = static_cast<float>(y) + roll(2);
        p.vx = rises ? out * (roll(3) - 0.5f)
                     : out * static_cast<float>(side) * (0.3f + 0.7f * roll(3));
        p.vy = -out * (0.4f + 0.6f * roll(4));
        p.gravity = r.gravity;
        p.life = 20 + static_cast<int>(roll(5) * 21.0f);
        p.type = type;
        // A shade either way, as the cells have.
        const float shade = 0.88f + 0.24f * roll(6);
        for (int shift = 0; shift <= 16; shift += 8) {
            const float v = static_cast<float>((color >> shift) & 0xFFu) * shade;
            p.color |= static_cast<uint32_t>(std::min(255.0f, v)) << shift;
        }
        specks_[static_cast<size_t>(used_++)] = p;
    }
}

void Feedback::paint(float alpha, std::vector<frame::SprayDrop>& out) const {
    for (int i = 0; i < used_; ++i) {
        const Speck& p = specks_[static_cast<size_t>(i)];
        constexpr float MOST = 200.0f;  // never quite solid: it is dust and not a cell
        const float left = 1.0f - static_cast<float>(p.age) / static_cast<float>(p.life);
        out.push_back({p.prev_x + (p.x - p.prev_x) * alpha, p.prev_y + (p.y - p.prev_y) * alpha,
                       (static_cast<uint32_t>(MOST * left) << 24) | p.color, p.type});
    }
}

}  // namespace present
