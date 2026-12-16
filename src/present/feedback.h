#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>
#include "game/run.h"
#include "physics/element.h"
#include "render/frame.h"

// What an event feels like: the camera's shake and a little dust.
//
// One table, one row per Event::Kind, so "what happens on screen when a slab
// lands" has one answer in one place and a new kind of event does not compile
// until it has been given one. Most rows are zero on purpose. This is a quiet
// game, and a reaction to everything is a reaction to nothing.
//
// Presentation only. It reads a const Run after each step and nothing reads it
// back, so it may use floats. All of it comes from the world's step count and what
// the step reported -- no clock, no shared random state -- so a recording replayed
// to the same step shows the same dust in the same places.
namespace present {

struct Reaction {
    Event::Kind kind;
    // Trauma added at full strength, 0 to 1. The shake is its square.
    float shake;
    // Event::a at which it is first felt and at which it is felt in full, on a log
    // scale: a slab weighs a hundred crates and must not shake a hundred times as
    // hard. A `floor` of 0 means always in full.
    float floor, full;
    // Specks at full strength, how fast they leave (cells a second), and how they
    // fall (cells a step per step; negative rises).
    int count;
    float speed;
    float gravity;
    // Whose colour they are; Count for the event's own material (Event::b).
    ElementType tint;
    // A sound and a hold would each be a column here.
};

// Dust and not gravel: about a thirteenth of the gravity a loose body falls under, so
// it hangs where the body's own pull would have it back on the ground in a blink.
inline constexpr float DUST_GRAVITY = 1.0f / 60.0f;

inline constexpr std::array<Reaction, static_cast<size_t>(Event::Kind::Count)> REACTIONS_TO = {{
    // clang-format off
    // kind                         shake  floor    full     count speed  gravity        tint
    {Event::Kind::ArrowLoosed,      0.00f, 0.0f,    0.0f,    0,    0.0f,  0.0f,          ElementType::Count},
    {Event::Kind::ArrowHit,         0.00f, 0.0f,    0.0f,    0,    0.0f,  0.0f,          ElementType::Count},
    {Event::Kind::ArrowStuck,       0.00f, 0.0f,    0.0f,    0,    0.0f,  0.0f,          ElementType::Count},
    {Event::Kind::EnemyKilled,      0.00f, 0.0f,    0.0f,    0,    0.0f,  0.0f,          ElementType::Count},
    {Event::Kind::SlamWindup,       0.00f, 0.0f,    0.0f,    0,    0.0f,  0.0f,          ElementType::Count},
    {Event::Kind::Slam,             0.35f, 0.0f,    0.0f,    0,    0.0f,  0.0f,          ElementType::Count},
    // In points of damage. A burn takes 2 at a time, ten times a second, and is
    // under the floor.
    {Event::Kind::PlayerHurt,       0.20f, 5.0f,    40.0f,   0,    0.0f,  0.0f,          ElementType::Count},
    // The world stops on the step a run ends, so neither of these would be seen.
    {Event::Kind::PlayerDied,       0.00f, 0.0f,    0.0f,    0,    0.0f,  0.0f,          ElementType::Count},
    {Event::Kind::Dug,              0.00f, 0.0f,    0.0f,    0,    0.0f,  0.0f,          ElementType::Count},
    {Event::Kind::ObjectiveReached, 0.00f, 0.0f,    0.0f,    0,    0.0f,  0.0f,          ElementType::Count},
    // What struck reports its own landing, and what it did is PlayerHurt.
    {Event::Kind::Struck,           0.00f, 0.0f,    0.0f,    0,    0.0f,  0.0f,          ElementType::Count},
    {Event::Kind::Knocked,          0.25f, 0.0f,    0.0f,    0,    0.0f,  0.0f,          ElementType::Count},
    // In weight, and in weight times cells a step (physics/world_note.h). A wooden
    // crate set down hard is about 800, a 70x6 stone slab falling its own length
    // about 44000.
    {Event::Kind::PieceLoosed,      0.00f, 500.0f,  20000.0f, 5,   8.0f,  DUST_GRAVITY,  ElementType::Count},
    {Event::Kind::PieceLanded,      0.50f, 500.0f,  64000.0f, 10,  30.0f, DUST_GRAVITY,  ElementType::Count},
    // No specks: the water throws its own spray.
    {Event::Kind::Splash,           0.30f, 500.0f,  64000.0f, 0,   0.0f,  0.0f,          ElementType::Count},
    {Event::Kind::Ignite,           0.00f, 0.0f,    0.0f,    4,    15.0f, -1.0f / 200.0f, ElementType::Fire},
    // The steam is the world's own.
    {Event::Kind::Douse,            0.00f, 0.0f,    0.0f,    0,    0.0f,  0.0f,          ElementType::Count},
    // clang-format on
}};

constexpr bool every_kind_has_its_row() {
    // A row left out leaves a zeroed one at the end, which is no kind but the first.
    for (size_t i = 0; i < REACTIONS_TO.size(); ++i) {
        const Reaction& r = REACTIONS_TO[i];
        if (r.kind != static_cast<Event::Kind>(i)) return false;
        if (r.floor != 0.0f && r.full <= r.floor) return false;
    }
    return true;
}
static_assert(every_kind_has_its_row(),
              "REACTIONS_TO needs one row per Event::Kind, in the enum's order");

constexpr const Reaction& reaction_to(Event::Kind kind) {
    return REACTIONS_TO[static_cast<size_t>(kind)];
}

// 0 to 1: how much of `r` an event of size `amount` is worth.
float strength(const Reaction& r, int amount);

// 0 to 1: how much of an event `distance` cells from the player is felt.
inline constexpr float FELT_WHOLE = 40.0f;
inline constexpr float FELT_NOT_AT_ALL = 200.0f;
float falloff(float distance);

class Feedback {
public:
    // Specks in the air at once. A burst that finds no room loses its tail.
    static constexpr int CAPACITY = 256;
    // Trauma lost a step, and how far the view is carried at a trauma of 1. Linear
    // decay under a square: a slab is over in a third of a second, and only a
    // collapse reaches the full cell and a half.
    static constexpr float TRAUMA_DECAY = 1.0f / 40.0f;
    static constexpr float SHAKE_CELLS = 1.5f;
    // Steps between the points the shake runs through. Low, like something heavy;
    // at 1 or 2 it is a buzz.
    static constexpr int SHAKE_STEPS = 4;

    // For a world that has been rebuilt.
    void reset() { *this = Feedback{}; }

    // Once after every step, since a step's events are gone by the next. (x, y) is
    // the cell it is all felt from. Allocates nothing.
    void step(const Run& run, float x, float y);

    // How far to move the view, in cells, `alpha` of the way through the last
    // step. Exactly (0, 0) once a shake has run out.
    struct Offset {
        float x = 0.0f, y = 0.0f;
    };
    Offset shake(float alpha) const;

    // Adds the specks to the spray, to be drawn and lit as it is.
    void paint(float alpha, std::vector<frame::SprayDrop>& out) const;

    float trauma() const { return trauma_; }
    int specks() const { return used_; }

private:
    struct Speck {
        float x = 0.0f, y = 0.0f, prev_x = 0.0f, prev_y = 0.0f;
        float vx = 0.0f, vy = 0.0f, gravity = 0.0f;
        int age = 0, life = 0;
        uint32_t color = 0;  // no alpha: that is its age
        ElementType type = ElementType::Empty;
    };

    void fly(const Grid& grid);
    void burst(const Grid& grid, const Event& e, int event, const Reaction& r, float strength);

    std::array<Speck, CAPACITY> specks_{};
    int used_ = 0;
    float trauma_ = 0.0f;
    uint64_t began_ = 0;  // the step this shake started on
    Offset was_, now_;
};

}  // namespace present
