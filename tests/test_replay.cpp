// Committed recordings, replayed step for step through Session and compared with
// the fingerprints taken when they were blessed.
//
// Every other suite asks whether one mechanic behaves in a world built for it.
// This asks whether the game still does exactly what it did -- shipped scenes,
// every system at once, the same inputs -- which is what a refactor promises and
// nothing else checks. A failure is not necessarily a bug: a change to the
// simulation that was meant also lands here, and then the answer is to re-bless
// on purpose and say so in the commit:
//
//     build/Release/replay_bless all        (from the repo root)
//
// What it does not see is anything drawn; golden_frame_test is that half.
#include "replay_fixtures.h"
#include "test_util.h"

int main() {
    using namespace replay_fixtures;
    for (const Fixture& f : FIXTURES) {
        const std::string name = f.name;
        const Result r = run(f);
        check((name + ": the recording replays").c_str(), r.ok,
              r.ok ? "" : r.why + " -- re-bless with: replay_bless " + name);
        if (!r.ok) continue;

        std::vector<Row> blessed;
        const bool have = read_rows(path_of(f, ".fp"), blessed) && !blessed.empty();
        check((name + ": its fingerprints are readable").c_str(), have, path_of(f, ".fp"));
        std::string diff = first_difference(blessed, r.rows);
        const bool same = diff.empty();
        if (!same) diff.append(" -- if that was meant: replay_bless ").append(name);
        check((name + ": every fingerprint matches").c_str(), same,
              same ? std::to_string(r.rows.size()) + " rows" : diff);
        check((name + ": it ends where the log says").c_str(), r.end_matches);
        check((name + ": the run is still being played at the end").c_str(), r.still_playing);

        const auto least = values(f.least), seen = values(r.seen);
        for (size_t i = 0; i < least.size(); ++i) {
            if (least[i] == 0) continue;
            check((name + ": " + COVERAGE_NAMES[i]).c_str(), seen[i] >= least[i],
                  std::to_string(seen[i]) + " (at least " + std::to_string(least[i]) + ")");
        }
    }
    return report();
}
