#pragma once
#include <cstddef>
#include <cstdint>
#include "physics/material.h"

// How each material is drawn: one row per ElementType, beside MATERIALS (what it
// is) and REACTIONS (what it does). The one place a material's drawing class is
// stated. Everything else asks: the cell pack's OCCLUDER bit, the body pack's
// open neighbours, the mood parser, and the shaders, which are sent the table as
// uniforms by ElementType (LightField::gpu_constants, lit::LightConstants) and
// name classes only. So a new material is a row here and no shader edit, unless
// it needs a look no class has.
namespace material_look {

// What kind of thing a cell is to draw. assets/shaders/cells.frag writes the same
// numbers as its SHADE_ constants, so change both or neither.
enum class Shade : uint8_t {
    Air = 0,     // nothing: whatever is behind shows
    Powder = 1,  // grains: tint and rim. No tile, since one anchored to the world
                 // would shimmer under falling grains
    Solid = 2,   // holds its shape: tint, tile and rim
    Clear = 3,   // a liquid seen through: backdrop, reflection, caustics, depth
    Film = 4,    // an opaque liquid with a thin-film sheen
    Vapour = 5,  // soft puffs, thinner at the edge and near the end of their life
    Flame = 6,   // its own colour, which no mood's look touches
};

// The light a material gives off for being hot, added to its lit colour by
// assets/shaders/material.glsl, so a cell and a cell of a loose piece glow alike.
// Drawing only: what the heat does to the world is MATERIALS and REACTIONS, and
// what it lights is LightField, which asks for temperature and not for this.
struct Heat {
    // Linear colour at full heat. Dim enough that on its own it is under what the
    // shipped moods bloom, so an ember keeps to its cell and a crack stays a line.
    float glow[3] = {0.0f, 0.0f, 0.0f};
    // Dark up to `from` degrees, full at `full`, eased between.
    float from = 0.0f;
    float full = 1.0f;
    // The share of the glow that shows on the face of the material, off the cracks
    // of its tile. 1 glows evenly.
    float skin = 0.0f;
};

struct Row {
    Shade shade;
    // How much of its own colour a cell gives off under the multiply model. A
    // flame is the one cell whose colour is light; what else glows does so by its
    // temperature (heat, below).
    float emissive;
    // Its flat colour in the material view (F10), 0..1.
    float view[3];
    Heat heat = {};
};

// Indexed by ElementType. Keep rows in the same order as the enum.
//
// Wood's range is set by how it burns, measured on planks and blocks: a cell
// climbs from 50 degrees to catching (110 to 150) in about 10 steps, so a curve
// that starts near the ignition point is a flicker one cell deep. From 60 the red
// is a band several cells deep that runs ahead of the flame. It starts no lower
// because a puff of flame that fails to light a beam leaves it in the 60s, and
// steam leaves it far colder, and neither should show.
//
// Charcoal holds itself at 200 and sits near 240 inside a fire. The range spans
// both, so embers with air beside them are duller than the heart.
// clang-format off
inline constexpr Row ROWS[] = {
    {Shade::Air,    0.0f, {0.0f,  0.0f,  0.0f}},   // Empty
    {Shade::Powder, 0.0f, {0.85f, 0.75f, 0.3f}},   // Sand
    {Shade::Clear,  0.0f, {0.15f, 0.4f,  0.9f}},   // Water
    {Shade::Solid,  0.0f, {0.45f, 0.45f, 0.5f}},   // Wall
    {Shade::Solid,  0.0f, {0.55f, 0.35f, 0.15f},
     {{0.24f, 0.014f, 0.002f}, 60.0f, 130.0f, 1.0f}},  // Wood
    {Shade::Film,   0.0f, {0.25f, 0.1f,  0.3f}},   // Oil
    {Shade::Vapour, 0.0f, {0.8f,  0.8f,  0.85f}},  // Steam
    {Shade::Flame,  1.0f, {1.0f,  0.45f, 0.05f}},  // Fire
    {Shade::Solid,  0.0f, {0.15f, 0.12f, 0.1f},
     {{0.60f, 0.075f, 0.007f}, 150.0f, 245.0f, 0.02f}},  // Charred
};
// clang-format on
static_assert(sizeof(ROWS) / sizeof(ROWS[0]) == static_cast<size_t>(ElementType::Count),
              "ROWS needs exactly one entry per ElementType");

static_assert(
    [] {
        for (const Row& r : ROWS)
            if (!(r.heat.from < r.heat.full)) return false;
        return true;
    }(),
    "a glow must start below the temperature it is full at: the shaders divide by the gap");

inline constexpr const Row& row(ElementType t) { return ROWS[static_cast<size_t>(t)]; }

// Stops light and takes a rim: what holds its shape. Today this is exactly
// is_solid, but the two may part: a translucent solid like ice would be solid and
// not an occluder.
inline constexpr bool occludes(ElementType t) {
    const Shade s = row(t).shade;
    return s == Shade::Powder || s == Shade::Solid;
}

// Open to the air, for a rim: nothing there, or only gas or flame. Water is not:
// an edge under a pond does not catch the sky.
inline constexpr bool open_air(ElementType t) {
    const Shade s = row(t).shade;
    return s == Shade::Air || s == Shade::Vapour || s == Shade::Flame;
}

// Weather falls no further: the ground, or a liquid's surface.
inline constexpr bool stops_rain(ElementType t) {
    const Shade s = row(t).shade;
    return occludes(t) || s == Shade::Clear || s == Shade::Film;
}
// The simulation has its own rule, since it cannot read this table, and puts
// fires out by it (Grid::rain_reaches). A material the two disagreed about would
// keep a fire dry under rain that is drawn falling on it, or the reverse.
static_assert(
    [] {
        for (int i = 0; i < static_cast<int>(ElementType::Count); ++i) {
            const ElementType t = static_cast<ElementType>(i);
            if (material_look::stops_rain(t) != ::stops_rain(t)) return false;
        }
        return true;
    }(),
    "drawn rain and the simulation's rain must stop at the same materials");

// The fields of a mood's `material` line (mood.h), and which of them the drawing
// of a class reads. The parser refuses the rest, so that a number an author tunes
// is a number that does something.
enum class Field : uint8_t { Tint, Texture, Strength, Rim, Reflect, Spec, Depth };

inline constexpr bool takes(Shade s, Field f) {
    switch (s) {
        case Shade::Air:    return false;
        case Shade::Powder: return f == Field::Tint || f == Field::Rim;
        case Shade::Solid:
            return f == Field::Tint || f == Field::Texture || f == Field::Strength ||
                   f == Field::Rim;
        case Shade::Clear: return f != Field::Rim;
        case Shade::Film:  return f == Field::Tint || f == Field::Spec || f == Field::Depth;
        // A flame's cells ignore the tint, but the sparks it throws are spray and
        // take it (present::tint_spray).
        case Shade::Vapour:
        case Shade::Flame:  return f == Field::Tint;
    }
    return false;
}

}  // namespace material_look
