// What the world says it did (physics/world_note.h), counted.
//
// The failure these guard against is chatter: a note is only worth having if one
// thing happening is one note, and every rule that makes it so is a threshold or a
// clock that could be wrong. So each scene states the most it may report as well as
// the least.
//
//     world_note_test trace     prints each scene's events, step by step

#include <array>
#include <cstring>
#include <functional>
#include <string>
#include "note_scenes.h"
#include "test_util.h"

namespace {

using Kind = Event::Kind;

bool tracing = false;

constexpr Kind WORLD[] = {Kind::PieceLoosed, Kind::PieceLanded, Kind::Splash, Kind::Ignite,
                          Kind::Douse};
constexpr const char* NAMES[] = {"loosed", "landed", "splash", "ignite", "douse"};

struct Seen {
    std::array<int, 5> n{};
    int dropped = 0;
    int most_in_a_step = 0;
    std::string order;  // a letter an event: L G(round) S I D

    int loosed() const { return n[0]; }
    int landed() const { return n[1]; }
    int splash() const { return n[2]; }
    int ignite() const { return n[3]; }
    int douse() const { return n[4]; }
    int all() const { return n[0] + n[1] + n[2] + n[3] + n[4]; }
    std::string text() const {
        std::string s;
        for (size_t k = 0; k < n.size(); ++k)
            s += std::string(NAMES[k]) + " " + std::to_string(n[k]) + "  ";
        return s + "most in a step " + std::to_string(most_in_a_step);
    }
};

Seen watch(
    const char* name, Run& run, int steps, const std::function<void(int)>& before = [](int) {}) {
    Seen s;
    for (int i = 1; i <= steps; ++i) {
        before(i);
        run.step(Input{});
        int now = 0;
        for (const Event& e : run.events())
            for (size_t k = 0; k < s.n.size(); ++k) {
                if (e.kind != WORLD[k]) continue;
                ++s.n[k];
                ++now;
                s.order += "LGSID"[k];
                if (tracing)
                    std::printf("  %-14s step %4d  %s at %d,%d  amount %d  %s\n", name, i, NAMES[k],
                                e.x, e.y, e.a, material_of(static_cast<ElementType>(e.b)).name);
            }
        s.most_in_a_step = std::max(s.most_in_a_step, now);
        s.dropped += run.events().dropped() + run.grid.notes_dropped();
    }
    std::printf("%-16s %5d steps  %s\n", name, steps, s.text().c_str());
    return s;
}

}  // namespace

int main(int argc, char** argv) {
    tracing = argc > 1 && std::strcmp(argv[1], "trace") == 0;
    int dropped = 0;

    {
        const auto run = note_scenes::ground();
        const Seen s = watch("at rest", *run, 600);
        check("a settled world reports nothing", s.all() == 0, s.text());
    }
    {
        const auto run = note_scenes::crate();
        const Seen s = watch("crate", *run, 300);
        check("a crate comes loose once and lands once", s.order == "LG", s.order);
    }
    {
        const auto run = note_scenes::slab();
        const Seen s = watch("slab", *run, 600);
        check("a slab comes loose, then lands", s.loosed() >= 1 && s.order.rfind("LG", 0) == 0,
              s.order);
        check("...and settling is not more landings",
              s.landed() <= 3 && s.all() == s.loosed() + s.landed(), s.text());
        const Seen after = watch("slab, after", *run, 600);
        check("...and lying there it says nothing", after.all() == 0, after.text());
    }
    {
        const auto run = note_scenes::post();
        const Seen s = watch("post", *run, 600);
        check("a post goes over and hits the ground",
              s.loosed() == 1 && s.landed() >= 1 && s.landed() <= 3, s.text());
    }
    {
        const auto run = note_scenes::collapse();
        const Seen s = watch("collapse", *run, 900);
        check("a dozen blocks coming down is a few dozen notes at most",
              s.loosed() >= 4 && s.landed() >= 6 && s.all() <= 48, s.text());
        dropped += s.dropped;
    }
    {
        const auto run = note_scenes::raft();
        const Seen s = watch("raft", *run, 600);
        check("a raft dropped in a pond is one splash", s.splash() == 1 && s.loosed() == 1,
              s.text());
        const Seen after = watch("raft, afloat", *run, 600);
        check("...and afloat it says nothing", after.all() == 0, after.text());
    }
    {
        const auto run = note_scenes::beam();
        const Seen s = watch("beam", *run, 1500);
        check("a beam burning from end to end is one ignition", s.ignite() == 1, s.text());
        check("...and its crumbs are not told one by one", s.loosed() + s.landed() <= 40, s.text());
    }
    {
        const auto run = note_scenes::beam();
        Grid& g = run->grid;
        g.set_environment(env::Def{60, 12});
        for (int x = 100; x <= 205; ++x)
            for (int y = note_scenes::FLOOR - 44; y <= note_scenes::FLOOR - 41; ++y)
                g.set_element(x, y, ElementType::Charred);
        bool by_water = true;
        const Seen s = watch("beam, in the rain", *run, 1500, [&](int) {
            for (const Event& e : run->events())
                if (e.kind == Kind::Douse && static_cast<ElementType>(e.b) != ElementType::Water)
                    by_water = false;
        });
        check("a long beam put out by the rain is told a place at a time, not a cell",
              s.douse() >= 1 && s.douse() <= 8, s.text());
        check("...as put out by water", by_water);
    }
    {
        const auto run = note_scenes::fire_and_flood();
        const Seen s = watch("fire and flood", *run, 1500, [&](int i) {
            if (i == 200) note_scenes::flood(run->grid);
        });
        check("a grove on fire and then flooded reports both", s.ignite() >= 1 && s.douse() >= 1,
              s.text());
        check("...a place at a time", s.ignite() + s.douse() <= 30, s.text());
        dropped += s.dropped;
    }
    {
        const auto run = note_scenes::waterfall();
        const Seen s = watch("waterfall", *run, 600, [&](int) { note_scenes::pour(run->grid); });
        check("falling water is not a splash", s.all() == 0, s.text());
        dropped += s.dropped;
    }
    check("nothing is dropped", dropped == 0, std::to_string(dropped));
    {
        // A second run of the same collapse says the same things, and reset() puts
        // the clocks back as well as the cells.
        const auto a = note_scenes::beam();
        const Seen first = watch("beam again", *a, 200);
        const auto b = note_scenes::beam();
        const Seen second = watch("beam again", *b, 200);
        check("the same world reports the same notes", first.order == second.order);
        a->reset(1);
        check("a reset world has nothing to say", a->grid.note_count() == 0);
    }
    return report();
}
