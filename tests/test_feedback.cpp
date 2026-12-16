// The shake and the dust (present/feedback.h): that small things are not felt,
// large ones are, and everything is over soon.
//
//     feedback_test trace     prints the shake of each scene, step by step, in
//                             pixels at scale 8

#include <cmath>
#include <cstring>
#include <string>
#include <vector>
#include "game/input_log.h"
#include "note_scenes.h"
#include "present/feedback.h"
#include "test_util.h"

namespace {

using present::Feedback;

constexpr float SCALE = 8.0f;
bool tracing = false;

struct Felt {
    float furthest = 0.0f;  // cells
    int steps = 0;          // with the view off its place by a quarter of a pixel or more
    int most_specks = 0;
    bool over = false;  // exactly still and exactly clear at the end
    std::vector<float> path;
};

// Felt from (x, y), by default the middle of where it happens.
Felt feel(const char* name, Run& run, int steps, float x = 160.0f, float y = 180.0f) {
    Feedback f;
    Felt out;
    for (int i = 1; i <= steps; ++i) {
        run.step(Input{});
        f.step(run, x, y);
        const Feedback::Offset o = f.shake(1.0f);
        const float far = std::hypot(o.x, o.y);
        out.furthest = std::max(out.furthest, far);
        if (far * SCALE >= 0.25f) ++out.steps;
        out.most_specks = std::max(out.most_specks, f.specks());
        out.path.push_back(o.x);
        out.path.push_back(o.y);
        if (tracing && far > 0.0f)
            std::printf("  %-9s step %3d  trauma %.2f  %+6.2f %+6.2f px  specks %d\n", name, i,
                        static_cast<double>(f.trauma()), static_cast<double>(o.x * SCALE),
                        static_cast<double>(o.y * SCALE), f.specks());
    }
    const Feedback::Offset end = f.shake(0.5f);
    std::vector<frame::SprayDrop> drops;
    f.paint(0.5f, drops);
    out.over = f.trauma() == 0.0f && end.x == 0.0f && end.y == 0.0f && drops.empty();
    std::printf("%-9s furthest %.2f px at scale 8, moving for %d steps, %d specks at most\n", name,
                static_cast<double>(out.furthest * SCALE), out.steps, out.most_specks);
    return out;
}

void the_table() {
    using Kind = Event::Kind;
    const present::Reaction& land = present::reaction_to(Kind::PieceLanded);
    check("a light landing is nothing", present::strength(land, 400) == 0.0f);
    check("...and the heaviest is capped", present::strength(land, 10000000) == 1.0f);
    check("...with more for more between",
          present::strength(land, 2000) < present::strength(land, 20000));
    const present::Reaction& hurt = present::reaction_to(Kind::PlayerHurt);
    check("a burn does not shake the view", present::strength(hurt, Player::BURN_DAMAGE) == 0.0f);
    check("what is near is felt whole", present::falloff(10.0f) == 1.0f);
    check("...and what is far, not at all", present::falloff(250.0f) == 0.0f);
    for (const Kind k : {Kind::ArrowLoosed, Kind::ArrowHit, Kind::Dug, Kind::Struck})
        check("what happens all the time has no reaction",
              present::reaction_to(k).shake == 0.0f && present::reaction_to(k).count == 0);
}

}  // namespace

int main(int argc, char** argv) {
    tracing = argc > 1 && std::strcmp(argv[1], "trace") == 0;
    the_table();

    const Felt crate = feel("crate", *note_scenes::crate(), 300);
    const Felt slab = feel("slab", *note_scenes::slab(), 300);
    const Felt collapse = feel("collapse", *note_scenes::collapse(), 600);
    check("a crate set down does not move the view", crate.steps == 0);
    check("a slab is felt, by less than half a cell",
          slab.furthest * SCALE >= 2.0f && slab.furthest < 0.5f);
    check("...and is over within a third of a second", slab.steps <= 20,
          std::to_string(slab.steps));
    check("a collapse is felt more", collapse.furthest > 2.0f * slab.furthest);
    check("...but never past its limit", collapse.furthest <= Feedback::SHAKE_CELLS * 1.12f);
    check("...and is over within a second and a half", collapse.steps <= 90,
          std::to_string(collapse.steps));
    check("every one of them ends exactly still, and clear",
          crate.over && slab.over && collapse.over);
    check("a slab raises dust", slab.most_specks > 0 && slab.most_specks <= 20,
          std::to_string(slab.most_specks));
    check("the pool holds a collapse", collapse.most_specks < Feedback::CAPACITY);

    {
        // Seen, and not only counted: some of it is in the air a while.
        const auto run = note_scenes::round_slab();
        Feedback f;
        int long_lived = 0;
        for (int i = 0; i < 80; ++i) {
            run->step(Input{});
            f.step(*run, 160.0f, 180.0f);
            if (f.trauma() > 0.0f && f.specks() >= 5) ++long_lived;
        }
        check("a slab with rounded ends raises dust that lasts", long_lived >= 12,
              std::to_string(long_lived) + " steps");
    }

    const Felt again = feel("slab", *note_scenes::slab(), 300);
    check("the same world shakes the same way", again.path == slab.path);
    const Felt away = feel("far slab", *note_scenes::slab(), 300, 900.0f, 180.0f);
    check("from far enough away it is nothing", away.furthest == 0.0f && away.most_specks == 0);

    {
        // Dust is the colour of what it came off, and starts outside it.
        const auto run = note_scenes::slab();
        Feedback f;
        std::vector<frame::SprayDrop> drops;
        bool own = true, clear = true;
        int seen = 0;
        for (int i = 0; i < 60; ++i) {
            run->step(Input{});
            f.step(*run, 160.0f, 180.0f);
            drops.clear();
            f.paint(1.0f, drops);
            for (const frame::SprayDrop& d : drops) {
                ++seen;
                own &= d.type == ElementType::Wall;
                clear &= run->grid.get_element(static_cast<int>(d.x), static_cast<int>(d.y)).type ==
                         ElementType::Empty;
            }
        }
        check("dust is of the piece's own material", own && seen > 0, std::to_string(seen));
        check("...and never drawn over a cell", clear);
    }
    {
        const auto watched = note_scenes::collapse(), alone = note_scenes::collapse();
        Feedback f;
        bool same = true;
        for (int i = 0; i < 200; ++i) {
            watched->step(Input{});
            f.step(*watched, 160.0f, 180.0f);
            alone->step(Input{});
            same &= input_log::fingerprint(*watched) == input_log::fingerprint(*alone);
        }
        check("a world being watched is the same world", same);
        f.reset();
        check("reset leaves nothing over",
              f.trauma() == 0.0f && f.specks() == 0 && f.shake(0.0f).y == 0.0f);
    }
    return report();
}
