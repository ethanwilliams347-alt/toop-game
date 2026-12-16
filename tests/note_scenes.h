#pragma once
#include <cstdint>
#include <memory>
#include "game/run.h"

// Small worlds in which one thing happens, shared by world_note_test (which counts
// what each reports) and feedback_test (which measures how hard each shakes).
//
// The player stands at the left edge, behind a wall, out of the way of all of it.
namespace note_scenes {

constexpr int W = 320;
constexpr int H = 200;
constexpr int FLOOR = H - 12;

inline void fill(Grid& g, int x0, int y0, int x1, int y1, ElementType t) {
    for (int y = y0; y <= y1; ++y)
        for (int x = x0; x <= x1; ++x) g.set_element(x, y, t);
}

// A piece drawn in the air hangs there until something beside it changes.
inline void let_go(Grid& g, int x, int y) {
    g.set_element(x, y, ElementType::Wall);
    g.set_element(x, y, ElementType::Empty);
}

inline std::unique_ptr<Run> ground() {
    auto run = std::make_unique<Run>(W, H, 0x9017E5ull);
    fill(run->grid, 0, FLOOR, W - 1, H - 1, ElementType::Wall);
    fill(run->grid, 14, FLOOR - 60, 16, FLOOR - 1, ElementType::Wall);
    run->player = Player(3, FLOOR - Player::HEIGHT);
    run->player.settle(run->grid);
    return run;
}

// An 8x8 wooden crate let go ten cells up.
inline std::unique_ptr<Run> crate() {
    auto run = ground();
    fill(run->grid, 100, FLOOR - 18, 107, FLOOR - 11, ElementType::Wood);
    let_go(run->grid, 103, FLOOR - 10);
    return run;
}

// A 70x6 stone slab let go forty cells up.
inline std::unique_ptr<Run> slab() {
    auto run = ground();
    fill(run->grid, 100, FLOOR - 46, 169, FLOOR - 41, ElementType::Wall);
    let_go(run->grid, 130, FLOOR - 40);
    return run;
}

// The same with its ends rounded off, as the brush draws one: what comes out from
// under it starts beneath an overhang.
inline std::unique_ptr<Run> round_slab() {
    auto run = ground();
    for (int i = 0; i < 4; ++i)
        fill(run->grid, 100 + i, FLOOR - 44 - i, 169 - i, FLOOR - 43 + i, ElementType::Wall);
    let_go(run->grid, 130, FLOOR - 39);
    return run;
}

// A tall post on a narrow foot that is off its middle, so it goes over.
inline std::unique_ptr<Run> post() {
    auto run = ground();
    fill(run->grid, 100, FLOOR - 50, 105, FLOOR - 4, ElementType::Wood);
    fill(run->grid, 100, FLOOR - 3, 101, FLOOR - 1, ElementType::Wall);
    let_go(run->grid, 103, FLOOR - 3);
    return run;
}

// A dozen stone blocks hung at three heights and all let go at once.
inline std::unique_ptr<Run> collapse() {
    auto run = ground();
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 4; ++col) {
            const int x = 90 + col * 40 + row * 6, y = FLOOR - 60 - row * 30;
            fill(run->grid, x, y, x + 29, y + 9, ElementType::Wall);
            let_go(run->grid, x + 14, y + 10);
        }
    return run;
}

// A wooden raft dropped into a pond.
inline std::unique_ptr<Run> raft() {
    auto run = ground();
    fill(run->grid, 60, FLOOR - 40, 62, FLOOR - 1, ElementType::Wall);
    fill(run->grid, 260, FLOOR - 40, 262, FLOOR - 1, ElementType::Wall);
    fill(run->grid, 63, FLOOR - 30, 259, FLOOR - 1, ElementType::Water);
    fill(run->grid, 140, FLOOR - 64, 169, FLOOR - 61, ElementType::Wood);
    let_go(run->grid, 150, FLOOR - 60);
    return run;
}

// A wooden beam between two stone piers, lit in the middle.
inline std::unique_ptr<Run> beam() {
    auto run = ground();
    fill(run->grid, 100, FLOOR - 40, 105, FLOOR - 1, ElementType::Wall);
    fill(run->grid, 200, FLOOR - 40, 205, FLOOR - 1, ElementType::Wall);
    fill(run->grid, 100, FLOOR - 44, 205, FLOOR - 41, ElementType::Wood);
    fill(run->grid, 148, FLOOR - 40, 154, FLOOR - 38, ElementType::Fire);
    return run;
}

// Everything at once: a grove of posts with planks across them, all alight, and a
// tank of water over it with no bottom.
inline std::unique_ptr<Run> fire_and_flood() {
    auto run = ground();
    for (int x = 40; x < 300; x += 20) {
        fill(run->grid, x, FLOOR - 40, x + 3, FLOOR - 1, ElementType::Wood);
        fill(run->grid, x - 6, FLOOR - 44, x + 9, FLOOR - 41, ElementType::Wood);
        fill(run->grid, x + 4, FLOOR - 40, x + 9, FLOOR - 38, ElementType::Fire);
    }
    return run;
}
inline void flood(Grid& g) {
    for (int x = 40; x < 300; ++x)
        for (int y = 10; y < 40; ++y)
            if (g.get_element(x, y).type == ElementType::Empty)
                g.set_element(x, y, ElementType::Water);
}

// Water let in at the top every step, falling into a pool.
inline std::unique_ptr<Run> waterfall() {
    auto run = ground();
    fill(run->grid, 80, FLOOR - 20, 82, FLOOR - 1, ElementType::Wall);
    fill(run->grid, 240, FLOOR - 20, 242, FLOOR - 1, ElementType::Wall);
    fill(run->grid, 83, FLOOR - 10, 239, FLOOR - 1, ElementType::Water);
    return run;
}
inline void pour(Grid& g) { fill(g, 158, 20, 161, 22, ElementType::Water); }

}  // namespace note_scenes
