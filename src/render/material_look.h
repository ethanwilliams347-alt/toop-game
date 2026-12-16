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

struct Row {
    Shade shade;
    // How much of its own colour a cell gives off under the multiply model. A
    // flame is the one cell whose colour is light; everything else that glows
    // does so through the propagated field.
    float emissive;
    // Its flat colour in the material view (F10), 0..1.
    float view[3];
};

// Indexed by ElementType. Keep rows in the same order as the enum.
// clang-format off
inline constexpr Row ROWS[] = {
    {Shade::Air,    0.0f, {0.0f,  0.0f,  0.0f}},   // Empty
    {Shade::Powder, 0.0f, {0.85f, 0.75f, 0.3f}},   // Sand
    {Shade::Clear,  0.0f, {0.15f, 0.4f,  0.9f}},   // Water
    {Shade::Solid,  0.0f, {0.45f, 0.45f, 0.5f}},   // Wall
    {Shade::Solid,  0.0f, {0.55f, 0.35f, 0.15f}},  // Wood
    {Shade::Film,   0.0f, {0.25f, 0.1f,  0.3f}},   // Oil
    {Shade::Vapour, 0.0f, {0.8f,  0.8f,  0.85f}},  // Steam
    {Shade::Flame,  1.0f, {1.0f,  0.45f, 0.05f}},  // Fire
    {Shade::Solid,  0.0f, {0.15f, 0.12f, 0.1f}},   // Charred
};
// clang-format on
static_assert(sizeof(ROWS) / sizeof(ROWS[0]) == static_cast<size_t>(ElementType::Count),
              "ROWS needs exactly one entry per ElementType");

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

// The fields of a mood's `material` line (mood.h), and which of them the drawing
// of a class reads. The parser refuses the rest, so that a number an author tunes
// is a number that does something.
enum class Field : uint8_t { Tint, Texture, Strength, Rim, Reflect, Spec, Depth };

inline constexpr bool takes(Shade s, Field f) {
    switch (s) {
        case Shade::Air:
            return false;
        case Shade::Powder:
            return f == Field::Tint || f == Field::Rim;
        case Shade::Solid:
            return f == Field::Tint || f == Field::Texture || f == Field::Strength ||
                   f == Field::Rim;
        case Shade::Clear:
            return f != Field::Rim;
        case Shade::Film:
            return f == Field::Tint || f == Field::Spec || f == Field::Depth;
        // A flame's cells ignore the tint, but the sparks it throws are spray and
        // take it (present::tint_spray).
        case Shade::Vapour:
        case Shade::Flame:
            return f == Field::Tint;
    }
    return false;
}

}  // namespace material_look
