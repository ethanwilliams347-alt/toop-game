#pragma once
#include "game/run.h"
#include <cstdint>
#include <string>
#include <vector>

// A recorded session: the seed, the world it started in, and one Input per fixed
// step.
//
// This is what makes a benchmark row a played frame by construction rather than
// by assertion. Every other scenario in grid_bench is hand-built, and whether
// any of them counts as realistic is unwinnable from a taxonomy of synthetic
// scenarios. A run is already a seed plus a replayable list of inputs, and
// tests/test_run.cpp already proves a recorded sequence replays byte-identically
// -- this is that list, written to a file.
//
// One record per fixed step, never per rendered frame. That is why a log
// recorded on a 165 Hz machine replays identically on a 60 Hz one: there is no
// sampling left in it to diverge. A format storing "the input for a frame" plus
// a step count would put the frame rate back into the simulation through the
// instrument built to measure it.
//
// What invalidates a log -- a stale one replays into a world that no longer
// matches and silently measures nothing:
//
//  - the fixture scene changes, so the world the recording started in is not the
//    world the replay starts in;
//  - input handling changes -- a new field on Input, a re-bound key, a changed
//    brush size step -- so the same bytes mean something different;
//  - the simulation changes, which is the interesting case rather than a
//    failure: a change that alters physics will legitimately replay to a
//    different end state, and the row is still valid. That is why the end-state
//    check below reports rather than refuses.
//
// The first two are caught by the fingerprints and the version; the third cannot
// be distinguished from them automatically, and the replay says so in its output
// rather than pretending to know.
namespace input_log {

// Bumped whenever the record layout or the meaning of a field changes. A log
// written by an older version is refused, not best-guessed: reading a struct
// that has gained a field with the old layout produces inputs that are plausible
// and wrong.
//
// 2: the bow (`shoot`) and the enemy spawn key (`spawn_enemy`) joined Input, as
//    button bits 32 and 64. A version-1 log would read back correctly -- neither
//    bit was ever set -- but a version-2 log read by a version-1 build would drop
//    every shot and every spawn and replay as a different session, so the bump is
//    for the reader that cannot know what it is missing.
//
// 3: the troll spawn key (`spawn_troll`), as button bit 128 -- the last free bit
//    in the byte, so the next button grows the record. Bumped for the reason 2
//    was.
//
// 4: the header names the scene the session was played in. Without it a log
//    could not say which world it belonged to, and the replay bench guessed --
//    wrongly, once the fixture it guessed stopped being a scene.
//
// 5: one-shot actions moved out of the button byte into a command slot (a kind
//    byte and an argument byte; see Command in run.h). The spawn bits 64 and 128
//    are gone, and a new one-shot no longer needs a bit or a version.
//
// 6: the fingerprints hash every field of a cell, temperature and piece_tag
//    included. The record layout is unchanged, but a version-5 header's
//    fingerprints were taken over fewer fields and can never match one taken
//    now, so an old log would report a stale world it does not have.
//
// 7: liquids hold an amount and a velocity (Element::mass and flow), and the
//    fingerprints hash both. A version-6 log was recorded against water that moved
//    as whole cells, so it replays into a different simulation from its first
//    step that touches water.
//
// 8: wood that catches keeps the piece_tag and fall clock it had (try_react).
//    A version-7 log was recorded against fire that split every tipped, landed
//    or broken piece cell by cell as it burned, so it replays into a different
//    world from the first step a tagged cell ignites.
//
// 9: water runs faster -- Grid::LIQUID_FLOW_SCALE doubled and water's spread
//    went from 5 to 6. Element::flow means a different velocity, so a version-8
//    log replays into a different world from the first step water moves.
//
// 10: a piece whose centre of mass is below the corner it rests on tips instead
//    of hanging there, and a tipping piece is released only once it has turned
//    and has come clear (topple.cpp). A version-9 log replays into a different
//    world from the first step anything tips off an edge.
//
// 11: a fresh Run's enemies hold snapped key poses rather than turning
//    continuously (Run::snapped_poses). The record layout is unchanged, but a
//    version-10 log was recorded against the continuous turn, and the pose is
//    where an arrow hits, so it replays into a different world from the first
//    step an enemy is alive.
//
// 12: the player, the enemies and the arrows meet the loose bodies and water
//    (box_body.h, body_coupling.cpp): a body moving into a box shoves it, a box
//    stands on and rides a body, pushes one, weighs on it, and wades; arrows
//    and blows hand on momentum and throw. The record layout is unchanged, but a
//    version-11 log was recorded against entities that passed through bodies and
//    fell through water as air, so it replays into a different world from the
//    first step either is touched.
// 13: loose bodies (bodies.cpp). The spin a piece is given as it comes loose
//    is drawn from a mirror-invariant key and signed by side, so a mirrored
//    world tips the mirrored way; and a body that stops against a resting
//    piece wearing its own recycled tag takes a fresh one instead of welding to
//    it. Layout unchanged; a version-12 log loosens pieces with different spins.
// 14: piece tags (grid.cpp alloc_piece_tag). A tag a resting piece still wears
//    is no longer handed to a new body, so a resting piece never reads as part
//    of a body in flight; and a contact with the world is named by tag 0, not
//    0xFF, which body 255 wore too. Layout unchanged; a version-13 log hands
//    out different tags from its 255th body on, and solves differently there.
// 15: four changes that should each have moved this number and did not, taken
//    together: a floating body's waterline is read per side and eased
//    (bodies.cpp), a body shoves the player no faster than MAX_SHOVE_SPEED
//    (box_body.h), and new liquid takes the scene's own colour (load_scene),
//    which the fingerprints hash. Layout unchanged; a version-14 log replays
//    into a different world from the first step anything floats or strikes the
//    player, or liquid is painted on a map that has some.
// 16: a cell woken after sleeping a multiple of 256 steps runs on the next step
//    instead of being skipped for good (Grid::step_cell). Layout unchanged; a
//    version-15 log replays into a different world where that happened.
// 17: a loose body cut, dug or burnt through is a body for each part
//    (Grid::split_body) instead of one rigid one with a gap in it. Layout unchanged;
//    a version-16 log replays into a different world from the first step one parts.
// 18: rain puts out, cools and keeps from catching what it falls on
//    (Grid::step_rain), and the start and end fingerprints take in the weather when
//    there is any. Layout unchanged; a version-17 log of a dry scene would replay as
//    it did, and one of a rainy scene into a different world from the first fire.
constexpr uint32_t FORMAT_VERSION = 18;

// The longest scene name a log stores. Scene names are short identifiers
// (text_record::name_ok); the cap is what lets read() refuse a corrupt
// length rather than allocate whatever it says.
constexpr uint32_t MAX_SCENE_NAME = 64;

struct Header {
    uint32_t version = FORMAT_VERSION;
    int32_t grid_w = 0;
    int32_t grid_h = 0;
    uint64_t seed = 0;
    // The scene_list name of the scene the session was played in. The replay
    // rebuilds the world from it with level::start, exactly as the game did.
    std::string scene;

    // The world the recording started in, captured after the scene was stamped and
    // before the first step. `scene_cells` is load_scene's own return value, and
    // `start_fingerprint` is every cell of the grid. Both are checked on replay,
    // because they fail differently: a changed legend moves the fingerprint while
    // leaving the count alone, and a changed scene file moves both.
    int32_t scene_cells = 0;
    uint64_t start_fingerprint = 0;

    // Where the recorded session actually ended up. Checked on replay and reported
    // rather than enforced -- see the note above about the third way a log goes
    // stale.
    uint64_t end_fingerprint = 0;
    int32_t end_player_x = 0;
    int32_t end_player_y = 0;
};

struct Log {
    Header header;
    std::vector<Input> steps;
};

// Every cell of the grid, hashed: every field of Element, the same ones
// tests/world_match.h compares, so "the fingerprints agree" and "the suites'
// notion of an identical world" mean the same thing. Temperature and piece_tag
// matter as much as type: a replay that has diverged in heat or in where a slab
// cracked is a different world before any cell has changed what it is.
uint64_t fingerprint(const Grid& grid);

// The grid's fingerprint plus everything else in a Run that a level puts there:
// the player's position and health, every live enemy's species, position and
// pixel count, the objective, and the weather if there is any. This is what the
// header's start and end fingerprints hold.
//
// The grid alone was not enough. A replay that rebuilt the right terrain with the
// wrong enemies -- a stale level file, a planter that changed -- matched the
// grid fingerprint exactly and then replayed a different fight without a word.
uint64_t fingerprint(const Run& run);

// Everything in a Run that moves and is not a cell, folded onto `so_far`: the
// player and its sub-cell remainder and velocity, the dig swing, every arrow and
// enemy, every loose body's pose and velocity, every drop of spray, the kill
// count and the outcome.
//
// fingerprint() sees none of the sub-cell state, so two runs can agree on it
// while an arrow is already flying somewhere else. And it walks the whole grid,
// so it is taken only now and then; this is cheap enough to fold in on every
// step, which is how replay_test catches a difference that arose and healed
// between two of its grid samples.
//
// Separate from the header's fingerprints rather than added to them, because
// those are stored in every log: widening them would cost a FORMAT_VERSION and
// every recording anyone has kept, to notice something the replay can notice
// beside them. An enemy's velocity is not readable from outside it, and is seen
// one step later as its remainder.
inline constexpr uint64_t MOTION_START = 1469598103934665603ull;
uint64_t motion_fingerprint(const Run& run, uint64_t so_far = MOTION_START);

bool write(const char* path, const Log& log, std::string* error);
bool read(const char* path, Log& log, std::string* error);

} // namespace input_log
