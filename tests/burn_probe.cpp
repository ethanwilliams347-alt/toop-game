// What a fire's timing and shape actually are, as numbers.
//
// Slower spread, longer consumption, a longer-lived Charred state and a less
// linear burn front are four requests and three of them are the same complaint
// said at different volumes. Tuning four constants against "still a little too
// fast" is how this goes wrong, so this exists to say which of them moved and by
// how much.
//
// Not a registered test. These are measurements, not assertions: the right burn
// duration is a matter of taste, and a test that pinned it would be a
// transcription of the constants rather than a check on them. What the suite
// does assert about fire lives in test_grid.cpp and is about behaviour that must
// never change -- that fire spreads at all, that water puts it out.
//
// Four probes; the first three are one per complaint:
//
//   spread      - how long a long plank takes to burn end to end.
//   consumption - how long a lit body of wood takes to stop existing, and how
//                 much of that time it spends as Charred rather than gone.
//   front       - how ragged the leading edge is, in cells of scatter across the
//                 plank's thickness. The only one that is about shape rather
//                 than duration.
//   rain        - how long a burning beam lasts in the rain, open and roofed.
#include "physics/grid.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <vector>

namespace {

uint64_t WORLD_SEED = 4242;

constexpr int FPS = 60;  // the fixed step rate; steps are reported as seconds too

bool burnt(ElementType t) { return t != ElementType::Wood; }

// Where the burn front is in one row: the first cell along it that is still
// Wood. Deliberately the contiguous front rather than the furthest burnt cell.
// Flames are gas, they drift along an open surface, and one that lands well
// ahead and lights a spot there is a real thing a fire does -- but it is not the
// front, and letting a single spark define the front means the probe reports the
// fastest thing in the scene rather than the thing being tuned.
int front_of(const Grid& g, int x0, int y, int len) {
    for (int i = 0; i < len; ++i)
        if (!burnt(g.get_element(x0 + i, y).type)) return i;
    return len;
}

// Whether anything is still burning anywhere in the world.
//
// A fire can go out, and every probe below waits on a condition that only a
// fire still burning can bring about. Without this, a world whose fire has died
// is stepped to the cap, and the cap is then printed as if it were a speed. On
// seed 12 that is what spread used to report as 0.45 cells/s. The seeded
// column sits on the left post, two of its three cells lose their burn-out roll
// within 22 steps, and the Wood beside the last two peaks at 119 against an
// ignition point of 120, with the post cooling it from below. That is the
// ignition cliff described in material.h and reaction.h, reached from a small
// seed on a cold support. It is a fire that never caught, not one that crawled.
bool burning(const Grid& g) {
    for (int y = 0; y < g.get_height(); ++y)
        for (int x = 0; x < g.get_width(); ++x) {
            const ElementType t = g.get_element(x, y).type;
            if (t == ElementType::Charred || t == ElementType::Fire) return true;
        }
    return false;
}

// A horizontal plank, lit at its left end by seeding the first column as Charred
// -- which is what ignition produces, so the probe starts where a real ignition
// leaves off rather than by dropping a flame and hoping it catches.
//
// It is a beam on two posts, and both alternatives are wrong. Floated, the
// collapse system drops it out from under the probe within a couple of steps and
// the reading is gravity called fire. Rested on a Wall floor, a wall is a heat
// sink big enough to quench any fire touching it, so a plank lying along one is
// a fire fighting the largest cold body in the scene for its whole length -- it
// cannot propagate at all once ignition points vary, and the reading looks like
// a defect in the jitter.
//
// Two posts hold it up and touch a few cells of it. The beam itself burns in
// air, which is both the honest test and the thing a tester is looking at.
Grid plank(int len, int thick, int& out_x, int& out_y) {
    const int GW = len + 20, GH = thick + 40;
    Grid g(GW, GH, WORLD_SEED);
    out_x = 10;
    out_y = 10;
    for (int i = 0; i < 3; ++i)
        for (int t = out_y + thick; t < GH; ++t) {
            g.set_element(out_x + i, t, ElementType::Wall);
            g.set_element(out_x + len - 1 - i, t, ElementType::Wall);
        }
    for (int i = 0; i < len; ++i)
        for (int t = 0; t < thick; ++t) g.set_element(out_x + i, out_y + t, ElementType::Wood);
    for (int t = 0; t < thick; ++t) g.set_element(out_x, out_y + t, ElementType::Charred);
    return g;
}

void probe_spread() {
    constexpr int LEN = 150, THICK = 3;
    int x0, y0;
    Grid g = plank(LEN, THICK, x0, y0);

    // The far end is what burn-through means. Waiting for the whole plank to be gone
    // would measure consumption as well as travel, and those are two different
    // constants.
    int steps = 0, furthest = 0;
    const int LIMIT = 20000;
    while (steps < LIMIT) {
        furthest = 0;
        for (int t = 0; t < THICK; ++t) {
            const int f = front_of(g, x0, y0 + t, LEN);
            if (f > furthest) furthest = f;
        }
        if (furthest >= LEN || !burning(g)) break;
        g.update();
        ++steps;
    }
    if (furthest < LEN && !burning(g)) {
        std::printf("spread:      went out at cell %d of %d after %d steps (%.2f s)\n", furthest,
                    LEN, steps, static_cast<double>(steps) / FPS);
        return;
    }
    std::printf("spread:      %d cells in %d steps (%.2f s) = %.2f cells/s\n",
                LEN, steps, static_cast<double>(steps) / FPS,
                steps ? static_cast<double>(LEN) * FPS / steps : 0.0);
}

void probe_consumption() {
    // Short and thick, so travel time is a small part of the answer and what is left
    // is how long the material resists being consumed.
    constexpr int LEN = 24, THICK = 24;
    int x0, y0;
    Grid g = plank(LEN, THICK, x0, y0);

    int steps = 0, peak_charred = 0, charred_area = 0;
    const int LIMIT = 20000;
    while (steps < LIMIT) {
        int wood = 0, charred = 0;
        for (int i = 0; i < LEN; ++i)
            for (int t = 0; t < THICK; ++t) {
                const ElementType e = g.get_element(x0 + i, y0 + t).type;
                if (e == ElementType::Wood) ++wood;
                else if (e == ElementType::Charred) ++charred;
            }
        if (charred > peak_charred) peak_charred = charred;
        charred_area += charred;
        if (wood == 0 && charred == 0) break;
        if (!burning(g)) {
            std::printf(
                "consumption: went out with %d of %d cells unburnt after %d steps (%.2f s)\n", wood,
                LEN * THICK, steps, static_cast<double>(steps) / FPS);
            return;
        }
        g.update();
        ++steps;
    }

    // Mean Charred lifetime, recovered from the area under the count rather than by
    // tracking individual cells: every cell that ever charred contributes its own
    // lifetime to that area exactly once, and the body starts as LEN*THICK cells all
    // of which pass through Charred on their way out.
    const double cells = static_cast<double>(LEN) * THICK;
    std::printf("consumption: %dx%d body gone in %d steps (%.2f s); "
                "peak charred %d cells, mean charred life %.0f steps (%.2f s)\n",
                LEN, THICK, steps, static_cast<double>(steps) / FPS, peak_charred,
                charred_area / cells, charred_area / cells / FPS);
}

void probe_front() {
    // Not the scatter of the per-row fronts. A body of wood burns its exposed
    // surface far faster than its core -- flame is a gas, it drifts along an open
    // face and lights what it touches, while the interior waits on conduction -- so
    // on a thick plank the top rows are through the whole length before the bottom
    // rows have moved. Nearly all the scatter such a probe reports is that
    // stratification. It is real, it is not a defect, and it is not what "the front
    // could be less linear" is about.
    //
    // What the complaint is about is whether cells in comparable positions ignite at
    // noticeably different times. So: record the step each cell stops being Wood,
    // fit a straight line to each row, and report how far the cells sit off their
    // own row's line. A front that sweeps along at a fixed speed fits perfectly and
    // scores zero however fast it is going; a front that gnaws unevenly does not.
    // Reported in cells as well as steps, because a scatter of ten steps means
    // nothing without knowing how far the front moves in ten steps.
    constexpr int LEN = 150, THICK = 6;
    int x0, y0;
    Grid g = plank(LEN, THICK, x0, y0);

    constexpr int NEVER = -1;
    std::vector<int> lit(static_cast<size_t>(LEN) * THICK, NEVER);

    int steps = 0;
    const int LIMIT = 20000;
    while (steps < LIMIT) {
        int remaining = 0;
        for (int t = 0; t < THICK; ++t)
            for (int i = 0; i < LEN; ++i) {
                const size_t k = static_cast<size_t>(t) * LEN + i;
                if (lit[k] != NEVER) continue;
                if (burnt(g.get_element(x0 + i, y0 + t).type)) lit[k] = steps;
                else ++remaining;
            }
        if (remaining == 0) break;
        if (!burning(g)) {
            std::printf("front:       went out with %d of %d cells unlit after %d steps (%.2f s)\n",
                        remaining, LEN * THICK, steps, static_cast<double>(steps) / FPS);
            return;
        }
        g.update();
        ++steps;
    }

    // Least squares per row, over the first cell onward -- the seeded column is not
    // an ignition and would drag every fit.
    double pooled = 0, pooled_slope = 0;
    int rows = 0, n_total = 0;
    for (int t = 0; t < THICK; ++t) {
        double n = 0, sx = 0, sy = 0, sxx = 0, sxy = 0;
        for (int i = 1; i < LEN; ++i) {
            const int s = lit[static_cast<size_t>(t) * LEN + i];
            if (s == NEVER) continue;
            n += 1; sx += i; sy += s; sxx += double(i) * i; sxy += double(i) * s;
        }
        if (n < 3) continue;
        const double denom = n * sxx - sx * sx;
        if (denom == 0) continue;
        const double b = (n * sxy - sx * sy) / denom;  // steps per cell
        const double a = (sy - b * sx) / n;

        double resid = 0;
        for (int i = 1; i < LEN; ++i) {
            const int s = lit[static_cast<size_t>(t) * LEN + i];
            if (s == NEVER) continue;
            const double d = s - (a + b * i);
            resid += d * d;
        }
        pooled += resid;
        pooled_slope += b * n;
        n_total += static_cast<int>(n);
        ++rows;
    }

    const double rms = n_total ? std::sqrt(pooled / n_total) : 0.0;
    const double slope = n_total ? pooled_slope / n_total : 0.0;  // steps per cell
    std::printf("front:       whole plank burnt by step %d; front takes %.2f steps/cell, "
                "cells ignite %.1f steps off their row's line (%.2f cells of raggedness, %d rows)\n",
                steps, slope, rms, slope > 0 ? rms / slope : 0.0, rows);
}

// A beam LEN x `thick` on two posts, every cell of it burning, at `percent` rain:
// how long until nine tenths of it is out, until the last ember is, and how much is
// still wood. `roofed` hangs a stone slab over it with a gap between, which must read
// as the dry row does.
//
// Twenty seeds and the median, because the last ember is one of a hundred-odd dice,
// and because a beam alight from end to end sometimes breaks up before the rain has
// it: what is left then lies in a heap, and an ember at the bottom of a heap is out
// of the rain and lasts as long as it would in the dry. The longest says how long.
void probe_rain(const char* what, int percent, int thick, bool roofed) {
    constexpr int LEN = 40, SEEDS = 20, LIMIT = 6000;
    std::vector<int> most, last;
    int wood_sum = 0, steam_most = 0, notes = 0;
    for (int s = 0; s < SEEDS; ++s) {
        Grid g(LEN + 20, 120, WORLD_SEED + static_cast<uint64_t>(s));
        g.set_environment(env::Def{static_cast<uint8_t>(percent), 0});
        const int x0 = 10, y0 = 60;
        for (int i = 0; i < 3; ++i)
            for (int y = y0 + thick; y < 120; ++y) {
                g.set_element(x0 + i, y, ElementType::Wall);
                g.set_element(x0 + LEN - 1 - i, y, ElementType::Wall);
            }
        for (int i = 0; i < LEN; ++i)
            for (int t = 0; t < thick; ++t) g.set_element(x0 + i, y0 + t, ElementType::Charred);
        if (roofed)
            for (int x = x0 - 6; x < x0 + LEN + 6; ++x)
                for (int y = 40; y < 43; ++y) g.set_element(x, y, ElementType::Wall);

        const int cells = LEN * thick;
        int steps = 0, nine_tenths = 0, wood = 0;
        for (; steps < LIMIT; ++steps) {
            int alight = 0, steam = 0;
            wood = 0;
            for (int y = 0; y < 120; ++y)
                for (int x = 0; x < LEN + 20; ++x) {
                    const ElementType t = g.get_element(x, y).type;
                    alight += t == ElementType::Charred ? 1 : 0;
                    steam += t == ElementType::Steam ? 1 : 0;
                    wood += t == ElementType::Wood ? 1 : 0;
                }
            steam_most = std::max(steam_most, steam);
            if (nine_tenths == 0 && alight * 10 <= cells) nine_tenths = steps;
            if (alight == 0) break;
            g.update();
            for (int i = 0; i < g.note_count(); ++i)
                if (g.world_note(i).kind == WorldNote::Kind::Douse) ++notes;
        }
        most.push_back(nine_tenths);
        last.push_back(steps);
        wood_sum += wood * 100 / cells;
    }
    std::sort(most.begin(), most.end());
    std::sort(last.begin(), last.end());
    const auto seconds = [](int steps) { return static_cast<double>(steps) / FPS; };
    std::printf("rain: %3d%% on 40x%d %-11s  90%% out by %4.1f s, the last by %4.1f s (%.1f-%.1f); "
                "%2d%% left as wood; %d steam at most; %.1f douse notes\n",
                percent, thick, what, seconds(most[SEEDS / 2]), seconds(last[SEEDS / 2]),
                seconds(last.front()), seconds(last.back()), wood_sum / SEEDS, steam_most,
                static_cast<double>(notes) / SEEDS);
}

} // namespace

int main(int argc, char** argv) {
    // Seeded from the command line because every constant tuned against this probe
    // sits near a cliff: below a certain conductivity, or above a certain ignition
    // point, a fire does not merely slow down, it goes out. Close to one of those
    // edges a single world is not evidence -- two neighbouring settings on one seed
    // can disagree about which is faster -- so the finalists get run across several.
    if (argc > 1) WORLD_SEED = std::strtoull(argv[1], nullptr, 10);
    std::printf("seed %llu\n", static_cast<unsigned long long>(WORLD_SEED));
    probe_spread();
    probe_consumption();
    probe_front();
    for (const int percent : {0, 30, 60, 100}) probe_rain("open", percent, 3, false);
    for (const int thick : {1, 5, 8}) probe_rain("open", 60, thick, false);
    for (const int percent : {0, 60}) probe_rain("under stone", percent, 3, true);
    return 0;
}
