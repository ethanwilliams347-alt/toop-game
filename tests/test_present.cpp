// The presenter (present/present.h): what the frame shows, from a Run.
//
// This was the inside of main()'s frame loop, where the only check on it was a
// person looking at the window. The one property worth most here is the one the
// enemy atlas exists for -- what is drawn in a cell is what an arrow finds
// there -- and it can be checked cell by cell now that the painting writes a
// plain buffer: every painted atlas pixel, placed in the world the way
// frame.cpp places it (the sprite's offset, mirrored when facing left), must be
// a cell where Enemy::pixel_at finds a surviving pixel, and every unpainted one
// a cell where it finds none.
//
// Links SDL only for frame.h's record types; nothing here opens a window or
// calls SDL.
//
// SDL_MAIN_HANDLED for the same reason as golden_frame_test: present.h reaches
// SDL.h through render/frame.h, and on Windows SDL.h otherwise #defines `main`
// to `SDL_main` and expects SDL2main, which no test links, to supply the real
// one. Without it the link fails on an unresolved `main` -- on Windows only,
// since SDL leaves `main` alone elsewhere. It has to come before every include
// that can reach SDL.h.
#define SDL_MAIN_HANDLED
#include "game/boot.h"
#include "present/present.h"
#include "test_util.h"

#include <cmath>
#include <memory>
#include <string>

namespace {

void build_floor(Grid& grid, int top) {
    for (int y = top; y < grid.get_height(); ++y)
        for (int x = 0; x < grid.get_width(); ++x) grid.set_element(x, y, ElementType::Wall);
}

// The world cell frame.cpp draws atlas pixel (sx, sy) of a sprite at. Integer
// cells, from the body's own cell rather than the interpolated position: the
// property is about the rectangle's anchoring and its flip, which interpolation
// moves as a whole.
void drawn_cell(const Enemy& en, const frame::EnemySprite& es, int sx, int sy, int& wx, int& wy) {
    const int col = es.facing_left ? es.src.w - 1 - sx : sx;
    wx = en.cell_x() - es.offset_x + col;
    wy = en.cell_y() - es.offset_y + sy;
}

void test_drawn_is_hit() {
    const auto run_owner = std::make_unique<Run>(240, 120, 3);
    Run& run = *run_owner;
    build_floor(run.grid, 100);
    run.player = Player(116, 100 - Player::HEIGHT);
    const Species* kinds[] = {&species::GHOUL, &species::TROLL, &species::GHOUL, &species::FISH};
    const int columns[] = {40, 170, 205, 72};
    for (int i = 0; i < 4; ++i) {
        const int y = boot::standing_y(run.grid, columns[i], *kinds[i]);
        check("present: the fixture's enemies stand",
              y >= 0 && run.spawn_enemy(columns[i], y, *kinds[i]));
    }
    // Long enough for each to see the player and turn to it, and to walk -- so
    // poses are not the rest frame and both facings are on screen.
    for (int s = 0; s < 40; ++s) run.step(Input{});

    std::vector<uint32_t> atlas;
    std::vector<frame::EnemySprite> sprites;
    present::paint_enemies(run, 1.0f, atlas, sprites);
    check("present: one sprite per living enemy",
          static_cast<int>(sprites.size()) == run.enemies_alive(),
          std::to_string(sprites.size()) + " sprites, " + std::to_string(run.enemies_alive()) +
              " alive");

    bool seen_left = false, seen_right = false, agree = true, painted_any = false;
    std::string where;
    size_t k = 0;
    for (int slot = 0; slot < Run::MAX_ENEMIES && k < sprites.size(); ++slot) {
        const Enemy& en = run.enemies[static_cast<size_t>(slot)];
        if (!en.is_alive()) continue;
        const frame::EnemySprite& es = sprites[k++];
        (es.facing_left ? seen_left : seen_right) = true;
        check("present: a sprite's rectangle is inside its own slot",
              es.src.x == (slot % present::ENEMY_SLOT_COLS) * present::ENEMY_SLOT_W &&
                  es.src.y == (slot / present::ENEMY_SLOT_COLS) * present::ENEMY_SLOT_H &&
                  es.src.w <= present::ENEMY_SLOT_W && es.src.h <= present::ENEMY_SLOT_H);
        for (int sy = 0; sy < es.src.h; ++sy) {
            for (int sx = 0; sx < es.src.w; ++sx) {
                const uint32_t px =
                    atlas[static_cast<size_t>(es.src.y + sy) * present::ENEMY_ATLAS_W +
                          static_cast<size_t>(es.src.x + sx)];
                int wx = 0, wy = 0;
                drawn_cell(en, es, sx, sy, wx, wy);
                const bool hit = en.pixel_at(wx, wy) >= 0;
                painted_any |= px != 0u;
                if ((px != 0u) != hit && agree) {
                    agree = false;
                    where = "slot " + std::to_string(slot) + " atlas (" + std::to_string(sx) +
                            ", " + std::to_string(sy) + ") -> world (" + std::to_string(wx) + ", " +
                            std::to_string(wy) +
                            "): " + (hit ? "hit but not drawn" : "drawn but not hit");
                }
            }
        }
    }
    check("present: the atlas has bodies in it", painted_any);
    check("present: every painted cell is a cell an arrow hits, and every other is not", agree,
          where);
    check("present: the fixture shows both facings", seen_left && seen_right);
}

void test_arrows_and_words() {
    const auto run_owner = std::make_unique<Run>(240, 120, 3);
    Run& run = *run_owner;
    build_floor(run.grid, 100);
    run.player = Player(116, 100 - Player::HEIGHT);
    const int y = boot::standing_y(run.grid, 200, species::GHOUL);
    run.spawn_enemy(200, y, species::GHOUL);
    run.set_objective(60, 90);

    Input in;
    in.shoot = true;
    in.cursor_x = 200;
    in.cursor_y = 60;
    for (int s = 0; s < 3; ++s) run.step(in);

    std::vector<frame::ArrowSprite> arrows;
    present::arrows(run, 0.5f, arrows);
    bool unit = !arrows.empty();
    for (const frame::ArrowSprite& a : arrows)
        unit = unit && std::fabs(a.dir_x * a.dir_x + a.dir_y * a.dir_y - 1.0f) < 1e-3f;
    check("present: an arrow in flight is drawn, pointing along its velocity", unit,
          std::to_string(arrows.size()) + " arrows");

    const std::string readout = present::run_readout(run);
    check("present: the readout leads with HP", readout.rfind("HP:", 0) == 0, readout);
    check("present: ...bears on the objective, west of the body",
          readout.find("GOAL:") != std::string::npos &&
              readout.find("W  FOES:1") != std::string::npos,
          readout);
    const std::string diag = present::diagnostics(run, 60, ElementType::Sand, 3);
    check("present: the diagnostics name the frame rate and the brush",
          diag.rfind("FPS:60 BRUSH:", 0) == 0 && diag.find("(3)") != std::string::npos, diag);
}

}  // namespace

// The angler's lure lights the world under the multiply light model: one light
// per angler, at its bulb, and none for a species without a lure.
void test_lure_lights() {
    const auto run_owner = std::make_unique<Run>(240, 120, 3);
    Run& run = *run_owner;
    build_floor(run.grid, 100);
    run.player = Player(30, 100 - Player::HEIGHT);
    const int ya = boot::standing_y(run.grid, 150, species::ANGLER);
    const int yg = boot::standing_y(run.grid, 60, species::GHOUL);
    check("lure: the fixture's enemies stand", ya >= 0 && yg >= 0 &&
                                                   run.spawn_enemy(150, ya, species::ANGLER) &&
                                                   run.spawn_enemy(60, yg, species::GHOUL));
    for (int s = 0; s < 10; ++s) run.step(Input{});
    std::vector<lit::PointLight> lights;
    present::lure_lights(run, 1.0f, lights);
    check("lure: one light, the angler's", lights.size() == 1, std::to_string(lights.size()));
    if (lights.size() == 1) {
        // Near the fish: the bulb hangs within its frame of the body.
        const Enemy* angler = nullptr;
        for (const Enemy& en : run.enemies)
            if (en.is_alive() && &en.species() == &species::ANGLER) angler = &en;
        const float dx = lights[0].x - static_cast<float>(angler ? angler->cell_x() : -999);
        const float dy = lights[0].y - static_cast<float>(angler ? angler->cell_y() : -999);
        check("lure: the light is at the fish", std::fabs(dx) < 120.0f && std::fabs(dy) < 120.0f,
              std::to_string(dx) + ", " + std::to_string(dy));
        check("lure: it gives light", lights[0].radius > 0.0f && lights[0].g > 0.0f);
    }
}

// The body pack: a slab cut loose in the air, followed until it is cells again.
void test_body_pack() {
    const auto run_owner = std::make_unique<Run>(160, 120, 3);
    Run& run = *run_owner;
    Grid& g = run.grid;
    build_floor(g, 100);
    run.player = Player(10, 100 - Player::HEIGHT);
    constexpr int X = 80, Y = 85, W = 24, H = 6;
    for (int y = Y; y < Y + H; ++y)
        for (int x = X; x < X + W; ++x) g.set_element(x, y, ElementType::Wood);
    g.set_element(X + 5, Y - 1, ElementType::Wood);
    g.set_element(X + 5, Y - 1, ElementType::Empty);

    std::vector<uint32_t> atlas, pack, plain;
    std::vector<frame::BodySprite> sprites, plain_sprites;
    std::vector<frame::HiddenCell> hidden;
    const auto texel = [&](const frame::BodySprite& b, int x, int y) {
        return pack[static_cast<size_t>(b.src.y + y) * present::BODY_ATLAS_W +
                    static_cast<size_t>(b.src.x + x)];
    };
    bool seen = false, types = true, monotone = true;
    float settle = 0.0f;
    uint32_t last_rest = 0;
    for (int s = 0; s < 300; ++s) {
        run.step(Input{});
        present::paint_bodies(run, 0.5f, atlas, sprites, hidden, &pack);
        if (sprites.empty()) {
            if (seen) break;
            continue;
        }
        const frame::BodySprite& b = sprites[0];
        if (!seen) {
            seen = true;
            check("body: one sprite the slab's size",
                  sprites.size() == 1 && b.src.w == W && b.src.h == H);
            check("body: its home is where it broke off", b.body.home_x == X && b.body.home_y == Y);
            check("body: not settling yet", b.body.settle == 0.0f);
            // Bits row by row from the top left: the row above, left, below left.
            check("body: a corner is open on its two sides",
                  ((texel(b, 0, 0) >> 8) & 0xFFu) == 0x2Fu,
                  std::to_string((texel(b, 0, 0) >> 8) & 0xFFu));
            check("body: the middle is closed", ((texel(b, 9, 3) >> 8) & 0xFFu) == 0u);
            present::paint_bodies(run, 0.5f, plain, plain_sprites, hidden);
            check("body: the pack changes nothing else", plain == atlas);
        }
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x)
                types &= (texel(b, x, y) & 0xFFu) == static_cast<uint32_t>(ElementType::Wood) &&
                         (texel(b, x, y) >> 24) == AMBIENT_TEMPERATURE;
        monotone &= b.body.settle >= settle;
        settle = b.body.settle;
        last_rest = texel(b, 9, H - 1);
    }
    check("body: the slab came loose", seen);
    check("body: every texel has its type and temperature", types);
    check("body: it settles once, all the way", monotone && settle == 1.0f, std::to_string(settle));
    check("body: lying on the floor closes its underside", ((last_rest >> 16) & 0xFFu) == 0u);
    check("body: and then it is cells", g.tipping_count() == 0);
}

// And the heat in it is the piece's own, cell by cell: what body.frag glows by.
// Charcoal, because it heats itself; the slab above is at ambient throughout.
void test_hot_body_pack() {
    const auto run_owner = std::make_unique<Run>(160, 120, 3);
    Run& run = *run_owner;
    Grid& g = run.grid;
    build_floor(g, 100);
    run.player = Player(10, 100 - Player::HEIGHT);
    constexpr int X = 80, Y = 60, W = 24, H = 6;
    for (int y = Y; y < Y + H; ++y)
        for (int x = X; x < X + W; ++x) g.set_element(x, y, ElementType::Charred);

    std::vector<uint32_t> atlas, pack;
    std::vector<frame::BodySprite> sprites;
    std::vector<frame::HiddenCell> hidden;
    size_t cells = 0;
    bool same = true;
    uint32_t coldest = 255, hottest = 0;
    for (int s = 0; s < 30; ++s) {
        run.step(Input{});
        present::paint_bodies(run, 0.5f, atlas, sprites, hidden, &pack);
        if (sprites.empty()) continue;
        const std::vector<Grid::BodyCell>& shape = g.body_shape(0);
        const std::vector<int>& at = g.body_cells(0);
        int x0 = shape[0].x, y0 = shape[0].y;
        for (const Grid::BodyCell& c : shape) {
            x0 = std::min<int>(x0, c.x);
            y0 = std::min<int>(y0, c.y);
        }
        for (size_t k = 0; k < shape.size(); ++k) {
            const Element& e = g.get_element(at[k] % g.get_width(), at[k] / g.get_width());
            const uint32_t heat = pack[static_cast<size_t>(sprites[0].src.y + shape[k].y - y0) *
                                           present::BODY_ATLAS_W +
                                       static_cast<size_t>(sprites[0].src.x + shape[k].x - x0)] >>
                                  24;
            same &= heat == e.temperature;
            coldest = std::min(coldest, heat);
            hottest = std::max(hottest, heat);
            ++cells;
        }
    }
    check("hot body: every texel has its cell's temperature", cells > 0 && same,
          std::to_string(cells) + " texels");
    check("hot body: and they are hot, and differ", hottest > 150u && coldest < hottest,
          std::to_string(coldest) + " to " + std::to_string(hottest));
}

void test_spray_tint() {
    std::vector<frame::SprayDrop> drops{{1.0f, 2.0f, 0x80C86432u, ElementType::Water},
                                        {1.0f, 2.0f, 0x80C86432u, ElementType::Oil}};
    lit::CellLook look;
    const size_t water = static_cast<size_t>(ElementType::Water);
    const size_t oil = static_cast<size_t>(ElementType::Oil);
    look.tint[water][0] = 0.5f;
    look.tint[water][1] = look.tint[water][2] = 1.0f;
    look.tint[oil][0] = look.tint[oil][1] = look.tint[oil][2] = 1.0f;
    present::tint_spray(look, drops);
    check("spray: a look that is off changes nothing", drops[0].color == 0x80C86432u);
    look.on = true;
    present::tint_spray(look, drops);
    check("spray: water takes water's tint", drops[0].color == 0x80646432u);
    check("spray: oil takes oil's", drops[1].color == 0x80C86432u);
}

int main() {
    test_body_pack();
    test_hot_body_pack();
    test_spray_tint();
    test_lure_lights();
    test_drawn_is_hit();
    test_arrows_and_words();
    return report();
}
