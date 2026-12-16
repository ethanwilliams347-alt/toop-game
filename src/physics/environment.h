#pragma once
#include <cstdint>

// The weather over a world, as facts the simulation owns.
//
// Stated once, on the scene's row in assets/scenes.txt (`rain=`, `wind=`,
// scene/scene_list.h), and held by the Grid. The mood says only how weather
// looks; whether it is raining is read from here by anything that asks,
// the renderer included, so a picture cannot show rain the world does not have.
//
// Integers, like everything a step may read: a float would have to agree to the
// bit between the machine that recorded a session and the one replaying it.
namespace env {

// What a scene row states. The default is calm and dry, which is what a row that
// says nothing gets.
struct Def {
    uint8_t rain_percent = 0;  // 0 is dry, 100 the heaviest rain there is
    // How far falling rain leans from straight down, -90..90, positive toward +x.
    // An angle because that is what the rain is drawn from, and it has to arrive
    // there as the whole number the row states.
    int8_t wind_degrees = 0;
    bool operator==(const Def&) const = default;
};

// The weather at one step.
struct Now {
    int rain_percent = 0;
    int wind_degrees = 0;
    bool operator==(const Now&) const = default;
};

// A pure function of the definition and the step, with no state of its own, so
// there is nothing to save, reset or replay beyond the two things it is given.
// Today's weather never changes, so the step goes unused; it is asked for anyway
// because a caller that had cached the answer would be wrong the day it does.
constexpr Now at(const Def& def, uint64_t /*step*/) {
    return Now{def.rain_percent, def.wind_degrees};
}

}  // namespace env
