#pragma once
#include <cstdint>
#include "element.h"

// Something the world did during one Grid::update that is worth telling whoever
// is watching: a piece came loose, a slab landed, a fire started.
//
// Output only, like Event (game/events.h), which is where Run copies these:
// nothing in the simulation reads one back, so a note cannot change what a step
// does and cannot fork a replay.
//
// A note is an occurrence, not a measurement. Each kind has a rule for what counts
// as the same occurrence going on (Grid, "telling what happened"), so a body
// grinding to rest is one landing and a burning beam is one ignition.
struct WorldNote {
    enum class Kind : uint8_t {
        PieceLoosed,  // a loose body has come down its first cell; x, y: its centre
        PieceLanded,  // a loose body struck something; x, y: where they met
        Splash,       // a loose body went into liquid from the air; x, y: its centre
        Ignite,       // something caught, where nothing near had for a while
        Douse,        // water put a flame out, likewise
    };
    Kind kind = Kind::PieceLoosed;
    ElementType material = ElementType::Empty;  // the body's, the liquid's, or what burned
    int x = 0;
    int y = 0;
    // How much of it. PieceLoosed: the body's mass, the sum of Material::weight
    // over its cells. PieceLanded and Splash: that times its speed in cells a step.
    // Ignite and Douse: cells, this step.
    int amount = 0;
};
