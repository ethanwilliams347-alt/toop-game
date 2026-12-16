// Rewrites replay_test's recordings and fingerprints from their scripts
// (tests/replay_fixtures.h), and says what changed.
//
//     build/Release/replay_bless all         from the repo root
//     build/Release/replay_bless tarn        one fixture
//
// Run it when a change to the simulation was meant to change what happens, or
// when FORMAT_VERSION moved and the old logs no longer read. It overwrites the
// expectations replay_test holds the game to, so nothing runs it automatically:
// what it prints belongs in the commit that needed it.
#include "replay_fixtures.h"

namespace {
using namespace replay_fixtures;

// Plays the script the way the game plays a player: one Session::step per step,
// commands through the queue. The replay that follows goes through
// Session::replay instead, so a difference between the two is caught here.
bool record(const Fixture& f, std::string& why) {
    replay::World world;
    if (!replay::load(f.scene, "assets/", world, why)) return false;
    const auto session = std::make_unique<Session>(f.seed);
    session->start(world.size, world.def, world.loaded.scene, world.loaded.level);
    for (int i = 0; i < f.steps; ++i) {
        const Input in = f.script(i);
        if (in.command.kind != Command::Kind::None) session->queue_command(in.command);
        session->step(in);
    }
    return session->save_recording(path_of(f, ".rec").c_str(), &why);
}

bool bless(const Fixture& f) {
    std::vector<Row> was;
    const bool had = read_rows(path_of(f, ".fp"), was);

    Result r;
    if (record(f, r.why)) r = run(f);
    if (!r.ok) {
        std::fprintf(stderr, "%s: %s\n", f.name, r.why.c_str());
        return false;
    }
    if (!r.end_matches) {
        std::fprintf(stderr, "%s: replaying the log did not reach the state it was saved in\n",
                     f.name);
        return false;
    }

    std::printf("%s:\n", f.name);
    bool covered = r.still_playing;
    if (!covered) std::printf("  the run ended part-way: shorten the script or keep the player alive\n");
    const auto least = values(f.least), seen = values(r.seen);
    for (size_t i = 0; i < least.size(); ++i) {
        const bool enough = seen[i] >= least[i];
        covered = covered && enough;
        std::printf("  %-20s %5d%s\n", COVERAGE_NAMES[i], seen[i],
                    enough ? "" : "   TOO FEW: the script no longer does what it is for");
    }
    if (!write_rows(path_of(f, ".fp"), f, r.rows)) {
        std::fprintf(stderr, "%s: cannot write %s\n", f.name, path_of(f, ".fp").c_str());
        return false;
    }
    const std::string diff = first_difference(was, r.rows);
    std::printf("  %s\n", !had            ? "new fingerprints"
                          : diff.empty() ? "unchanged"
                                         : diff.c_str());
    return covered;
}
}  // namespace

int main(int argc, char** argv) {
    const std::string want = argc == 2 ? argv[1] : "";
    bool ok = true, found = false;
    for (const Fixture& f : FIXTURES) {
        if (want != "all" && want != f.name) continue;
        found = true;
        ok = bless(f) && ok;
    }
    if (!found) {
        std::fprintf(stderr, "usage: replay_bless all|<name>, from the repo root. Names:");
        for (const Fixture& f : FIXTURES) std::fprintf(stderr, " %s", f.name);
        std::fprintf(stderr, "\n");
        return 2;
    }
    return ok ? 0 : 1;
}
