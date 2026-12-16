#pragma once
#include <algorithm>
#include <array>
#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>
#include "game/input_log.h"
#include "game/replay.h"
#include "game/session.h"

// What replay_test replays and replay_bless writes: the scripts, the fingerprint
// file, and the replay itself. Shared, so the tool cannot bless a replay that the
// test then performs differently.
//
// Each fixture is two files in tests/fixtures/: replay_<name>.rec, an ordinary
// session log, and replay_<name>.fp, text -- one line every `every` steps holding
// the step, the grid's fingerprint and the motion fingerprint rolled over every
// step so far. The log is committed as well as the script so that what is replayed
// is bytes read back through input_log::read, as a player's F9 would be.
//
// The recordings come from scripts because a log dies with its FORMAT_VERSION,
// and one played by hand would have to be played again. A script is a function of
// the step number and nothing else: one that looked at the world to decide would
// record different inputs after a physics change, and there would be nothing left
// to compare.
namespace replay_fixtures {

// What happened in a replay, so that a fixture whose arrows have started missing
// or whose slab no longer falls is a failure, and not a quiet comparison of two
// empty fields.
struct Coverage {
    int digs = 0;
    int loosed = 0;
    int hits = 0;
    int flaps = 0;
    int enemies = 0;     // most alive at once
    int bodies = 0;      // most loose at once
    int wet_steps = 0;   // steps with a loose body's cell against water
    int wade_steps = 0;  // steps with the player in liquid
    int fire_cells = 0;  // most burning at once, among the sampled steps
    int douses = 0;      // fires water put out, as told (WorldNote)
    int wood_left = 0;   // cells of wood standing at the end
};

inline constexpr int COVERAGE_FIELDS = 11;
inline constexpr const char* COVERAGE_NAMES[COVERAGE_FIELDS] = {
    "digs",          "arrows loosed", "arrow hits",       "wing beats",
    "enemies alive", "bodies",        "body-water steps", "player-liquid steps",
    "fire cells",    "douses",        "wood left"};
inline std::array<int, COVERAGE_FIELDS> values(const Coverage& c) {
    return {c.digs,      c.loosed,     c.hits,       c.flaps,  c.enemies,  c.bodies,
            c.wet_steps, c.wade_steps, c.fire_cells, c.douses, c.wood_left};
}

struct Fixture {
    const char* name;
    const char* scene;
    uint64_t seed;
    int steps;
    int every;  // steps between rows; the grid hash walks every cell
    Input (*script)(int step);
    Coverage least;  // the replay has to reach every one of these
};

// --- the scripts -------------------------------------------------------------

inline bool during(int i, int from, int to) { return i >= from && i < to; }

inline void paint(Input& in, ElementType type, int size, int x, int y) {
    in.brush_active = true;
    in.brush_type = type;
    in.brush_size = size;
    in.cursor_x = x;
    in.cursor_y = y;
}

// bg_tarn: 688x288, ground at row 264, the pool at columns 99-149 and rows
// 264-270, the player starting at column 80 on its west bank.
inline Input tarn(int i) {
    Input in;
    in.cursor_x = 220;
    in.cursor_y = 250;
    // A ghoul and a troll on the far bank, coming for the player under fire.
    if (i == 2) {
        in.cursor_y = 263;
        in.command = Command::spawn(species::GHOUL);
    }
    if (i == 4) {
        in.cursor_x = 260;
        in.cursor_y = 263;
        in.command = Command::spawn(species::TROLL);
    }
    // Two logs dropped in the pool, small enough to float in seven rows of it.
    // What the brush draws hangs where it is drawn until something is taken out
    // from beside it, so each is drawn and then nicked with the eraser.
    if (i == 8) paint(in, ElementType::Wood, 3, 115, 240);
    if (i == 9) paint(in, ElementType::Empty, 1, 115, 243);
    if (i == 20) paint(in, ElementType::Wood, 4, 138, 230);
    if (i == 21) paint(in, ElementType::Empty, 1, 138, 234);
    in.shoot = during(i, 30, 260);
    // Into the water after them, then out again on the wing and back west.
    in.right = during(i, 120, 165);
    in.jump = during(i, 180, 270);
    in.left = during(i, 200, 250);
    // Digging the bank underfoot, once down.
    if (during(i, 340, 420)) {
        in.dig = true;
        in.cursor_x = 70;
        in.cursor_y = 286;
    }
    if (during(i, 430, 520)) {
        in.shoot = true;
        in.cursor_x = 150;
        in.cursor_y = 240;
    }
    return in;
}

// bg_valley: 344x144, ground at row 132.
inline Input valley(int i) {
    Input in;
    in.cursor_x = 200;
    in.cursor_y = 100;
    // A sand heap, and a wooden hut-end: a post with a beam across it.
    if (during(i, 5, 45)) paint(in, ElementType::Sand, 4, 90, 60);
    if (during(i, 50, 75)) paint(in, ElementType::Wood, 2, 250, 131 - (i - 50));
    if (during(i, 75, 115)) paint(in, ElementType::Wood, 2, 230 + (i - 75), 106);
    // Lit at the foot, and rained on once it has caught.
    if (during(i, 120, 126)) paint(in, ElementType::Fire, 3, 246, 128);
    if (during(i, 300, 340)) paint(in, ElementType::Water, 4, 245, 70);
    // Into the heap and through it.
    in.left = during(i, 130, 180);
    in.jump = during(i, 180, 225);
    if (during(i, 230, 300)) {
        in.dig = true;
        in.cursor_x = 90;
        in.cursor_y = 143;
    }
    if (during(i, 340, 420)) {
        in.right = true;
        in.shoot = true;
        in.cursor_x = 300;
        in.cursor_y = 90;
    }
    return in;
}

// empty: 1920x1080 and nothing in it, the player standing on the bottom edge at
// column 960.
inline Input empty(int i) {
    Input in;
    in.cursor_x = 1100;
    in.cursor_y = 1040;
    // A stone slab on a post, and the post then dug away under it.
    if (during(i, 0, 25)) paint(in, ElementType::Wall, 2, 1000, 1079 - 2 * i);
    if (during(i, 25, 55)) paint(in, ElementType::Wall, 2, 1000 + (i - 25), 1030);
    if (during(i, 55, 85)) paint(in, ElementType::Wall, 2, 1000 - (i - 55), 1030);
    if (i == 60) {
        in.cursor_x = 900;
        in.cursor_y = 1079;
        in.command = Command::spawn(species::FISH);
    }
    if (i == 62) {
        in.cursor_x = 860;
        in.cursor_y = 1079;
        in.command = Command::spawn(species::ANGLER);
    }
    if (during(i, 90, 150)) {
        in.dig = true;
        in.cursor_x = 1010;
        in.cursor_y = 1065;
    }
    if (i == 150) in.command = Command{Command::Kind::TogglePoseSnap, 0};
    in.left = during(i, 120, 140);
    if (during(i, 150, 300)) {
        in.shoot = true;
        in.cursor_x = 880;
        in.cursor_y = 1065;
    }
    in.jump = during(i, 220, 280);
    return in;
}

// bg_tarn_noir, where it rains: bg_tarn's ground at row 264. Two wooden beams on
// stone posts on the far bank, one with a stone slab over it, and the same stretch of
// each set alight. The open one hisses out and stands; the other burns through and
// comes down. Lit as Charred because flame alone does not light wood in the rain.
inline constexpr int RAIN_LIT = 230;  // the step by which both are alight

inline Input rain(int i) {
    Input in;
    in.cursor_x = 120;
    in.cursor_y = 200;
    // Posts, two cells up a step: four to carry the beams, two taller ones outside
    // the second beam to carry the slab.
    constexpr int POSTS[] = {160, 186, 204, 230};
    if (during(i, 0, 44)) paint(in, ElementType::Wall, 2, POSTS[i / 11], 262 - 2 * (i % 11));
    if (during(i, 44, 64)) paint(in, ElementType::Wall, 2, 196, 262 - 2 * (i - 44));
    if (during(i, 64, 84)) paint(in, ElementType::Wall, 2, 238, 262 - 2 * (i - 64));
    if (during(i, 84, 131)) paint(in, ElementType::Wall, 2, 194 + (i - 84), 221);
    if (during(i, 131, 162)) paint(in, ElementType::Wood, 2, 158 + (i - 131), 238);
    if (during(i, 162, 193)) paint(in, ElementType::Wood, 2, 202 + (i - 162), 238);
    // The middle of each, turn about, over the wood already there.
    if (during(i, 196, RAIN_LIT))
        paint(in, ElementType::Charred, 2, (i % 2 == 0 ? 165 : 209) + (i - 196) / 2, 238);
    return in;
}

// digs, loosed, hits, flaps, enemies, bodies, wet, wade, fire, douses, wood
inline constexpr Fixture FIXTURES[] = {
    {"tarn", "bg_tarn", 0x7A12A001ull, 540, 20, tarn, {2, 10, 3, 3, 2, 2, 100, 30, 0, 0, 0}},
    {"valley", "bg_valley", 0x7A12A002ull, 480, 20, valley, {2, 3, 0, 3, 0, 3, 0, 0, 50, 0, 0}},
    {"empty", "empty", 0x7A12A003ull, 300, 30, empty, {2, 5, 3, 3, 2, 2, 0, 0, 0, 0, 0}},
    {"rain",
     "bg_tarn_noir",
     0x7A12A004ull,
     RAIN_LIT + 600,
     20,
     rain,
     {0, 0, 0, 0, 0, 1, 0, 0, 20, 1, 120}},
};

// --- the fingerprint file ----------------------------------------------------

struct Row {
    int step = 0;
    uint64_t grid = 0;
    uint64_t motion = 0;
};

inline std::string path_of(const Fixture& f, const char* ext) {
    return std::string("tests/fixtures/replay_") + f.name + ext;
}

// False if the file is missing or any line is not a row: a reference that is half
// read is a test that passes on the half it has.
inline bool read_rows(const std::string& path, std::vector<Row>& rows) {
    std::ifstream in(path);
    if (!in) return false;
    std::string line;
    while (std::getline(in, line)) {
        // A checkout under core.autocrlf ends its lines in CRLF.
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        Row r;
        std::istringstream fields(line);
        std::string rest;
        if (!(fields >> std::dec >> r.step >> std::hex >> r.grid >> r.motion) || fields >> rest)
            return false;
        rows.push_back(r);
    }
    return true;
}

inline bool write_rows(const std::string& path, const Fixture& f, const std::vector<Row>& rows) {
    std::ofstream out(path, std::ios::binary);
    out << "# " << f.name << ": " << f.steps << " steps of " << f.scene
        << ". Written by replay_bless; do not edit.\n# step  grid  motion\n";
    for (const Row& r : rows) {
        char line[64];
        std::snprintf(line, sizeof(line), "%5d  %016" PRIx64 "  %016" PRIx64 "\n", r.step, r.grid,
                      r.motion);
        out << line;
    }
    out.close();
    return static_cast<bool>(out);
}

// --- the replay --------------------------------------------------------------

inline bool body_touches_water(const Grid& g) {
    for (int b = 0; b < g.tipping_count(); ++b)
        for (int cell : g.body_cells(b)) {
            if (cell < 0) continue;
            const int x = cell % g.get_width(), y = cell / g.get_width();
            if (g.get_element(x, y + 1).type == ElementType::Water ||
                g.get_element(x - 1, y).type == ElementType::Water ||
                g.get_element(x + 1, y).type == ElementType::Water)
                return true;
        }
    return false;
}

struct Result {
    bool ok = false;  // false: nothing was replayed, and `why` says why
    std::string why;
    std::vector<Row> rows;
    Coverage seen;
    bool end_matches = false;  // the header's own end state, reached again
    // Nobody died or won on the way. The game stops stepping a run that is over,
    // so a script that carries on past one records something no player could.
    bool still_playing = false;
};

inline Result run(const Fixture& f) {
    Result r;
    input_log::Log log;
    if (!input_log::read(path_of(f, ".rec").c_str(), log, &r.why)) return r;
    replay::World world;
    if (!replay::load(log.header.scene, "assets/", world, r.why)) return r;
    // On the heap: a Session holds two entity pools by value.
    const auto session = std::make_unique<Session>(log.header.seed);
    if (!replay::start(*session, world, log.header)) {
        r.why = "scene '" + log.header.scene + "' no longer starts as it did when recorded";
        return r;
    }

    const Run& now = session->run();
    uint64_t motion = input_log::MOTION_START;
    const int steps = static_cast<int>(log.steps.size());
    for (int i = 0; i < steps; ++i) {
        session->replay(log.steps[static_cast<size_t>(i)]);
        motion = input_log::motion_fingerprint(now, motion);

        Coverage& c = r.seen;
        c.digs += now.events().count(Event::Kind::Dug);
        c.loosed += now.events().count(Event::Kind::ArrowLoosed);
        c.hits += now.events().count(Event::Kind::ArrowHit);
        c.flaps += now.player.flapped() ? 1 : 0;
        c.douses += now.events().count(Event::Kind::Douse);
        c.enemies = std::max(c.enemies, now.enemies_alive());
        c.bodies = std::max(c.bodies, now.grid.tipping_count());
        c.wet_steps += body_touches_water(now.grid) ? 1 : 0;
        c.wade_steps += now.player.submerged() > 0 ? 1 : 0;

        const int done = i + 1;
        if (done % f.every != 0 && done != steps) continue;
        r.rows.push_back(Row{done, input_log::fingerprint(now.grid), motion});
        int burning = 0, wood = 0;
        for (int y = 0; y < now.grid.get_height(); ++y)
            for (int x = 0; x < now.grid.get_width(); ++x) {
                const ElementType t = now.grid.get_element(x, y).type;
                burning += t == ElementType::Fire ? 1 : 0;
                wood += t == ElementType::Wood ? 1 : 0;
            }
        c.fire_cells = std::max(c.fire_cells, burning);
        c.wood_left = wood;
    }
    r.end_matches = input_log::fingerprint(now) == log.header.end_fingerprint &&
                    now.player.cell_x() == log.header.end_player_x &&
                    now.player.cell_y() == log.header.end_player_y;
    r.still_playing = now.outcome() == Run::Outcome::Playing;
    r.ok = true;
    return r;
}

// Where `now` first leaves `was`, in words, or empty if it never does. The column
// is the useful half: motion alone means something that is not a cell moved
// differently, and both at once means the world did.
inline std::string first_difference(const std::vector<Row>& was, const std::vector<Row>& now) {
    const size_t n = std::min(was.size(), now.size());
    for (size_t i = 0; i < n; ++i) {
        if (was[i].step != now[i].step)
            return "row " + std::to_string(i + 1) + " is step " + std::to_string(now[i].step) +
                   ", not " + std::to_string(was[i].step);
        const bool grid = was[i].grid != now[i].grid, motion = was[i].motion != now[i].motion;
        if (!grid && !motion) continue;
        return std::string(grid && motion ? "grid and motion" : (grid ? "grid" : "motion")) +
               " first differ at step " + std::to_string(now[i].step) + " (last agreed at " +
               std::to_string(i == 0 ? 0 : now[i - 1].step) + ")";
    }
    if (was.size() != now.size())
        return std::to_string(now.size()) + " rows, not " + std::to_string(was.size());
    return "";
}

}  // namespace replay_fixtures
