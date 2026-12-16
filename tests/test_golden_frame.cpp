// The golden frame.
//
// The frame is composed by a run of draw calls whose order is the whole feature,
// and every other suite in this project passes on a frame nobody can see
// through. This is the assertion: one fixed scene, composed by the real code,
// hashed.
//
// It drives frame::compose, not a copy of it. A parallel software compositor
// that reimplements the layer order passes happily while the shipped renderer is
// broken, because the two are different programs. So the only thing this file
// builds is the inputs: a grid, a camera, a handful of textures. The ordering under test
// is read out of src/render/frame.cpp.
//
// SDL_CreateSoftwareRenderer, because a GPU frame is not reproducible. Drivers
// differ in filtering, in rounding and in how they clip a float rect, so an
// accelerated checksum would fail on a second machine and mean nothing. The cost
// is stated plainly: this checks the software rasterisation of the real draw
// calls, and cannot see a defect that exists only on the GPU path. What it does
// see is every change to which layer is drawn, in what order, at what position,
// at what size.
//
// The textures are generated, not loaded from assets/. A checksum over the
// shipped backdrop art would fail the moment anyone redraws a mountain, and
// would make this suite depend on the build having staged assets. The patterns
// below are chosen only to be busy enough that a misplaced layer moves the hash.
//
// The include below must come before SDL.h, and it is load-bearing on Windows:
// SDL otherwise #defines `main` to `SDL_main` and expects SDL2main to supply the
// real one. This is a console program with a plain main() and does not link
// SDL2main, so without it the link fails on an unresolved `main`.
#define SDL_MAIN_HANDLED
#include <SDL.h>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>
#include "game/camera.h"
#include "physics/grid.h"
#include "render/depth_rig.h"
#include "render/frame.h"
#include "game/display.h"
#include "render/light.h"
#include "render/overlay.h"
#include "render/sdl_canvas.h"
#include "test_util.h"

namespace {

// The viewport, in cells. Small on purpose -- large enough to hold terrain, a
// fire, a prop and the body at once, small enough that the whole frame is a
// modest surface. padded_h is deliberately not a multiple of LightField::BLOCK,
// so the light texture's block extent genuinely overhangs the viewport, which is
// the alignment case the light pass's destination rect exists for.
constexpr int PADDED_W = 120;
constexpr int PADDED_H = 68;

constexpr int WORLD_W = 400;
constexpr int WORLD_H = 200;

// A fractional camera centre, so frac_x()/frac_y() are both non-zero and every
// sub-cell offset in the composition is actually exercised. A whole-cell camera
// would hash identically with all of them dropped.
constexpr float CAM_X = 183.37f;
constexpr float CAM_Y = 96.62f;

// FNV-1a over the whole surface. Not cryptographic and does not need to be --
// what it has to do is change when any pixel does.
uint64_t hash_surface(SDL_Surface* surf) {
    uint64_t h = 1469598103934665603ull;
    for (int y = 0; y < surf->h; ++y) {
        const uint8_t* row = static_cast<const uint8_t*>(surf->pixels) + y * surf->pitch;
        for (int i = 0; i < surf->w * 4; ++i) {
            h ^= row[i];
            h *= 1099511628211ull;
        }
    }
    return h;
}

// --- measuring a frame, as opposed to fingerprinting it --------------------
//
// A hash says "this frame is not the frame I expected" and nothing more; it is
// deliberately blind to how a frame differs, which is what makes it a good
// regression guard and a useless one for a claim like "the multiply darkens".
// These two say how much light is on screen.
//
// Rec. 709 weights. Doubles rather than integers because the whole point is a
// ratio between two frames, and the surface is BGRA in memory.
double luminance_at(const uint8_t* px) {
    return 0.2126 * px[2] + 0.7152 * px[1] + 0.0722 * px[0];
}

double mean_luminance(SDL_Surface* surf) {
    double total = 0.0;
    for (int y = 0; y < surf->h; ++y) {
        const uint8_t* row = static_cast<const uint8_t*>(surf->pixels) + y * surf->pitch;
        for (int x = 0; x < surf->w; ++x) total += luminance_at(row + x * 4);
    }
    return total / (static_cast<double>(surf->w) * surf->h);
}

double max_luminance(SDL_Surface* surf) {
    double peak = 0.0;
    for (int y = 0; y < surf->h; ++y) {
        const uint8_t* row = static_cast<const uint8_t*>(surf->pixels) + y * surf->pitch;
        for (int x = 0; x < surf->w; ++x) {
            const double l = luminance_at(row + x * 4);
            if (l > peak) peak = l;
        }
    }
    return peak;
}

// A static texture filled from a generated pattern. `f` returns ARGB8888 for a
// pixel. Blend mode matches load_art_texture's, which is what the game gives
// every one of these.
gfx::Texture pattern_texture(gfx::Canvas& canvas, int w, int h, uint32_t (*f)(int x, int y)) {
    const gfx::Texture tex = canvas.create_texture(w, h, gfx::Access::Static, gfx::Blend::Alpha);
    if (!tex) return tex;
    std::vector<uint32_t> buf(static_cast<size_t>(w) * h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) buf[static_cast<size_t>(y) * w + x] = f(x, y);
    canvas.update_texture(tex, nullptr, buf.data(), w * static_cast<int>(sizeof(uint32_t)));
    return tex;
}

uint32_t sky_pattern(int x, int y) {
    return 0xFF000000u | (static_cast<uint32_t>(0x14 + (y / 7)) << 16) |
           (static_cast<uint32_t>(0x10 + (x / 23)) << 8) | 0x22u;
}

// Transparent above a jagged ridge, opaque below it -- the silhouette a
// parallaxed mountain layer actually has, so a wrong y offset shows up in the
// hash rather than being hidden by a full-rect fill.
uint32_t mountain_pattern(int x, int y) {
    const int ridge = 60 + ((x * 7) % 23);
    return y < ridge ? 0x00000000u : 0xFF2B2438u;
}

// The backdrop's art rows. The fixture's backdrop is world-sized, 400x200, the
// way a shipped set is, and its rig puts the horizon and the contact row where
// the fixture's terrain is.
constexpr int HORIZON = 110;
constexpr int CONTACT = 150;

// The ground plane: transparent above the horizon and solid from it down, as
// backdrop_set_test requires of a shipped plane. A vertical ramp with sparse
// marks, because both are what the per-row loop transforms -- a flat fill would
// hash identically with every row's source wrong.
uint32_t plane_pattern(int x, int y) {
    if (y < HORIZON) return 0x00000000u;
    const uint32_t ramp = static_cast<uint32_t>(0x18 + (y - HORIZON) / 3);
    if ((x * 5 + y * 13) % 97 < 6) return 0xFF3C3452u;  // a mark
    return 0xFF000000u | (ramp << 16) | ((ramp - 4) << 8) | (ramp + 26);
}

// Sparse reeds, for the foreground pass. Painted higher than reeds would stand
// because the fixture's camera is well above the standing anchor, and at 1.3 the
// foreground rises out of the window fastest of all.
uint32_t reeds_pattern(int x, int y) {
    return (x * 7) % 31 < 3 && y > 70 + (x % 11) && y < 110 ? 0xFF1E2A18u : 0x00000000u;
}

// A painted surface for the banded fixture: transparent sky, then three runs
// of rows with marks, so a band at the wrong factor or the wrong rows moves the
// hash.
uint32_t banded_pattern(int x, int y) {
    if (y < 90) return 0x00000000u;
    if ((x * 3 + y * 7) % 41 < 4) return 0xFF52443Cu;
    return 0xFF000000u | (static_cast<uint32_t>(0x30 + y / 4) << 8) | 0x2Au;
}

uint32_t prop_pattern(int x, int y) {
    return (x + y) % 5 == 0 ? 0x00000000u : 0xFF1C3320u;
}

uint32_t player_pattern(int x, int y) {
    return (x * 3 + y) % 7 == 0 ? 0x00000000u : 0xFF6E7C99u;
}

// The scene. Deterministic by construction -- a fixed seed and hand-placed
// cells, no update() at all, because what is under test is the composition and a
// stepped world would make this suite fail whenever the simulation legitimately
// changed.
void stamp_world(Grid& grid) {
    for (int x = 0; x < WORLD_W; ++x) {
        const int surface = 120 + (x % 17) - (x / 40);
        for (int y = surface; y < WORLD_H; ++y)
            grid.set_element(x, y, y < surface + 6 ? ElementType::Sand : ElementType::Wall);
    }
    // Water in a dip, and a fire so the light pass has something to do -- an
    // unlit frame skips the light draw entirely, so a checksum taken without one
    // would not cover it.
    for (int x = 150; x < 190; ++x)
        for (int y = 112; y < 120; ++y) grid.set_element(x, y, ElementType::Water);
    for (int x = 205; x < 209; ++x)
        for (int y = 104; y < 108; ++y) grid.set_element(x, y, ElementType::Fire);
}

// --- a whole game window ---------------------------------------------------
//
// The fixture world composed into a window at a size the game ships, for the
// overlay cases that need one. The main fixture is 480x272, which keeps its
// checksum cheap and is no window anybody plays in; the UI's placement is
// arithmetic on the window's size -- the hotbar hangs from the right edge, the
// menu is centred, the wash covers the whole window -- so a 21:9 window is a
// different layout and needs a number of its own.
//
// Its own surface, renderer and textures, because a texture belongs to the
// renderer that made it. The world is the same grid at a scene's scale, with
// the two simplest backdrop layers behind it: the overlay is under test here,
// and the world only has to be busy enough that a wash or a backing rect
// landing in the wrong place moves the hash.
struct WindowFrame {
    SDL_Surface* surface = nullptr;
    SDL_Renderer* renderer = nullptr;
    std::unique_ptr<gfx::SdlCanvas> canvas;
    Camera camera;
    LightField light{1, 1};
    frame::Backdrop backdrop;
    std::vector<gfx::Texture> owned;
    frame::Params p;

    gfx::Texture keep(gfx::Texture t) {
        owned.push_back(t);
        return t;
    }

    bool build(const Grid& grid, int window_w, int window_h, int scale) {
        surface =
            SDL_CreateRGBSurfaceWithFormat(0, window_w, window_h, 32, SDL_PIXELFORMAT_ARGB8888);
        if (!surface) return false;
        renderer = SDL_CreateSoftwareRenderer(surface);
        if (!renderer) return false;
        canvas = std::make_unique<gfx::SdlCanvas>(renderer);

        const DisplayMode m{window_w, window_h};
        const int pw = m.padded_w(scale), ph = m.padded_h(scale);
        camera.set_scale(scale);
        camera.follow(CAM_X, CAM_Y, pw, ph, WORLD_W, WORLD_H);

        const gfx::Texture cells =
            keep(canvas->create_texture(pw, ph, gfx::Access::Streaming, gfx::Blend::Alpha));
        if (!cells) return false;
        const gfx::Rect visible{0, 0, pw, ph};
        canvas->update_texture(
            cells, &visible, grid.get_pixels().data() + camera.view_y() * WORLD_W + camera.view_x(),
            WORLD_W * static_cast<int>(sizeof(uint32_t)));

        light = LightField(pw, ph);
        light.update(grid, camera.view_x(), camera.view_y());
        const gfx::Texture light_tex =
            keep(canvas->create_texture(light.cols(), light.rows(), gfx::Access::Streaming,
                                        gfx::Blend::Add, gfx::Filter::Linear));
        if (!light_tex) return false;
        canvas->update_texture(light_tex, nullptr, light.pixels().data(),
                               light.cols() * static_cast<int>(sizeof(uint32_t)));

        // Corner-anchored and vertically locked, the bg_valley model, which is
        // what the scale-10 scenes use.
        auto layer = [&](uint32_t (*f)(int, int), float fx) {
            frame::ParallaxLayer l;
            l.texture = keep(pattern_texture(*canvas, WORLD_W, WORLD_H, f));
            l.w = WORLD_W * scale;
            l.h = WORLD_H * scale;
            l.tex_h = WORLD_H;
            l.parallax_x = fx;
            l.parallax_y = 1.0f;
            return l;
        };
        backdrop.layers.push_back(layer(sky_pattern, 0.04f));
        backdrop.layers.push_back(layer(mountain_pattern, 0.30f));

        p.camera = &camera;
        p.padded_w = pw;
        p.padded_h = ph;
        p.backdrop = &backdrop;
        p.cells = cells;
        p.has_objective = true;
        p.objective_x = 230;
        p.objective_y = 108;
        p.player_tex = keep(pattern_texture(*canvas, 56, 52, player_pattern));
        p.player_x = 181.4f;
        p.player_y = 100.8f;
        p.sheet_col = 2;
        p.sheet_row = 1;
        p.player_box_w = 8;
        p.player_box_h = 20;
        p.light = &light;
        p.light_texture = light_tex;
        for (const gfx::Texture& t : owned)
            if (!t) return false;
        return true;
    }

    // The world, then the overlay over it, hashed. `dump`, when not null, is a BMP
    // path the frame is also written to, for looking at.
    uint64_t draw(const overlay::Params& op, const char* dump = nullptr) {
        frame::compose(*canvas, p);
        overlay::draw(*canvas, op);
        if (dump && SDL_SaveBMP(surface, dump) != 0)
            std::fprintf(stderr, "could not write %s: %s\n", dump, SDL_GetError());
        return hash_surface(surface);
    }

    ~WindowFrame() {
        if (canvas) {
            for (gfx::Texture& t : owned) canvas->destroy_texture(t);
            canvas.reset();
        }
        if (renderer) SDL_DestroyRenderer(renderer);
        if (surface) SDL_FreeSurface(surface);
    }
};

// Where a frame is dumped, when the suite is run with a directory argument
// (`golden_frame_test shots`), or null. ctest passes none, so a test run writes
// nothing.
std::string dump_path(const char* dir, const char* name) {
    return dir ? std::string(dir) + "/" + name : std::string();
}

} // namespace

int main(int argc, char* argv[]) {
    const char* dump_dir = argc > 1 ? argv[1] : nullptr;
    // No SDL_Init(SDL_INIT_VIDEO): a software renderer over a surface needs no
    // display, which is what lets this run headless on a build machine.
    SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormat(
        0, PADDED_W * Camera::DEFAULT_SCALE, PADDED_H * Camera::DEFAULT_SCALE, 32,
        SDL_PIXELFORMAT_ARGB8888);
    check("surface created", surface != nullptr, SDL_GetError());
    if (!surface) return report();

    SDL_Renderer* renderer = SDL_CreateSoftwareRenderer(surface);
    check("software renderer created", renderer != nullptr, SDL_GetError());
    if (!renderer) return report();
    // The game's own backend over the software renderer: what is checksummed is
    // the SdlCanvas path main.cpp draws through, not a second one.
    gfx::SdlCanvas canvas(renderer);

    Grid grid(WORLD_W, WORLD_H, 1234567u);
    stamp_world(grid);

    Camera camera;
    // The shipped framing, not the default. A checksum over a configuration the
    // game never runs covers nothing that ships -- the same lesson the null-texture
    // note above records. Every parallax origin is a function of the view, so the
    // framing moves all of them.
    camera.follow(CAM_X, CAM_Y, PADDED_W, PADDED_H, WORLD_W, WORLD_H);

    // The cell texture, uploaded exactly the way main.cpp uploads it -- the visible
    // rect out of the grid's own pixel buffer, at the grid's pitch.
    gfx::Texture cells =
        canvas.create_texture(PADDED_W, PADDED_H, gfx::Access::Streaming, gfx::Blend::Alpha);
    check("cell texture created", static_cast<bool>(cells), canvas.error());
    {
        const std::vector<uint32_t>& pixels = grid.get_pixels();
        const gfx::Rect visible{0, 0, PADDED_W, PADDED_H};
        const uint32_t* src = pixels.data() + camera.view_y() * WORLD_W + camera.view_x();
        canvas.update_texture(cells, &visible, src, WORLD_W * static_cast<int>(sizeof(uint32_t)));
    }

    LightField light(PADDED_W, PADDED_H);
    light.update(grid, camera.view_x(), camera.view_y());
    check("the fixture scene is lit", light.any_light(),
          "no light means the light pass is not in the checksum at all");
    gfx::Texture light_tex = canvas.create_texture(
        light.cols(), light.rows(), gfx::Access::Streaming, gfx::Blend::Add, gfx::Filter::Linear);
    canvas.update_texture(light_tex, nullptr, light.pixels().data(),
                          light.cols() * static_cast<int>(sizeof(uint32_t)));

    frame::Params p;
    p.camera = &camera;
    p.padded_w = PADDED_W;
    p.padded_h = PADDED_H;
    // The backdrop: one of each kind of layer the frame draws, as a rig set
    // anchored at the standing camera -- an opaque sky at a typed factor, a
    // silhouette standing on the plane, the line-scrolled plane with rippled rows,
    // and a foreground above 1.0. time_s is 0, so the ripple is the still frame's.
    // The banded, corner-anchored model gets its own checksum further down.
    const depth_rig::Rig rig{HORIZON, CONTACT, 0.75f};
    const int bd_w = WORLD_W * camera.scale(), bd_h = WORLD_H * camera.scale();
    auto layer = [&](uint32_t (*f)(int, int), float fx) {
        frame::ParallaxLayer l;
        l.texture = pattern_texture(canvas, WORLD_W, WORLD_H, f);
        l.w = bd_w;
        l.h = bd_h;
        l.tex_h = WORLD_H;
        l.parallax_x = fx;
        l.parallax_y = depth_rig::vertical_factor(rig, fx);
        return l;
    };
    frame::Backdrop backdrop;
    p.backdrop = &backdrop;
    backdrop.rig = rig;
    backdrop.ripple_amplitude = 0.6f;
    backdrop.anchor_x = 0.5f * static_cast<float>(WORLD_W - PADDED_W);
    backdrop.anchor_y =
        depth_rig::standing_anchor_y(rig, 20, PADDED_H, Camera::VERTICAL_ANCHOR, WORLD_H);
    backdrop.layers.push_back(layer(sky_pattern, 0.04f));
    backdrop.layers.push_back(layer(mountain_pattern, depth_rig::factor_at(rig, 116.0f)));
    {
        frame::ParallaxLayer plane = layer(plane_pattern, 0.0f);
        plane.line_scroll = true;
        plane.ripple_row0 = HORIZON + 4;
        plane.ripple_row1 = HORIZON + 20;
        backdrop.layers.push_back(plane);
    }
    {
        frame::ParallaxLayer reeds = layer(reeds_pattern, 1.3f);
        reeds.is_foreground = true;
        backdrop.layers.push_back(reeds);
    }
    p.cells = cells;

    gfx::Texture prop_tex = pattern_texture(canvas, 24, 40, prop_pattern);
    const std::vector<frame::Prop> props = {
        frame::Prop{prop_tex, 24, 40, 160.0f, 121.0f},
        frame::Prop{prop_tex, 24, 40, 215.0f, 118.0f},
        // A null texture, because main.cpp's list can hold one and the skip is a
        // branch in the code under test.
        frame::Prop{gfx::Texture{}, 24, 40, 240.0f, 118.0f},
    };
    p.props = &props;

    p.has_objective = true;
    p.objective_x = 230;
    p.objective_y = 108;

    p.player_tex = pattern_texture(canvas, 56, 52, player_pattern);  // 4 cols x 2 rows
    p.player_x = 181.4f;
    p.player_y = 100.8f;
    p.facing_left = true;
    p.sheet_col = 2;
    p.sheet_row = 1;
    p.player_box_w = 8;
    p.player_box_h = 20;

    p.light = &light;
    p.light_texture = light_tex;

    check("every fixture texture created",
          backdrop.layers[0].texture && backdrop.layers[1].texture && backdrop.layers[2].texture &&
              backdrop.layers[3].texture && prop_tex && p.player_tex && light_tex,
          canvas.error());

    // The layer table's shape, asserted here rather than only in the compiler.
    // frame.cpp holds the Lit/Light invariant with static_asserts, which is
    // the stronger guard. What that cannot catch is the table silently becoming
    // empty or losing the light pass through some future edit that still compiles --
    // so the count and the one boundary entry are checked from the outside too.
    int lit = 0, boundary = 0;
    for (int i = 0; i < frame::LAYER_COUNT; ++i) {
        switch (frame::LAYERS[i].lighting) {
            case frame::Lighting::Lit: ++lit; break;
            case frame::Lighting::Light: ++boundary; break;
        }
    }
    check("the layer table has exactly one light pass", boundary == 1,
          "Lit is defined against it; without it it means nothing");
    check("every world layer is lit", lit == frame::LAYER_COUNT - 1,
          "UI belongs in render/overlay.cpp, after the light pass - a layer arriving "
          "here unlit means the world/UI boundary has moved");

    frame::compose(canvas, p);
    const uint64_t first = hash_surface(surface);

    // The composed frame's checksum.
    //
    // Updating this number is a legitimate thing to do and is exactly what the suite
    // is for. It must be updated in the same commit as the change that moved it, so
    // that `git log -S` on this line lists every frame the renderer has ever
    // produced; updating it in a separate tidy-up commit destroys that, which is the
    // only way to misuse this test.
    //
    // Where a change has a no-op half -- a restructure that moves lines, or a new
    // mechanism that can ship at identity first -- run that half against the old
    // checksum before the half that moves pixels, so the diff cannot hide a second
    // cause inside it. Some changes have no such half: a new band that draws pixels
    // cannot compose to the old number, and leaving its texture null to arrange that
    // covers the layer's absence rather than its position. Where the separation is
    // not available, say so and let the headless suites -- backdrop_test's rounding
    // properties, camera_test's framing in screen terms -- carry it instead.
    constexpr uint64_t GOLDEN = 0xf23f87b761b69d53ull;
    char detail[128];
    std::snprintf(detail, sizeof(detail), "got 0x%016llx, expected 0x%016llx",
                  static_cast<unsigned long long>(first),
                  static_cast<unsigned long long>(GOLDEN));
    check("the composed frame matches the golden checksum", first == GOLDEN, detail);

    // Every backdrop layer has to be in the frame for the number above to say
    // anything about it. A checksum over a layer with a null texture covers the
    // layer's absence, and the same hazard is reachable by geometry: a plane whose
    // rows land below the window, or a foreground drawn off-screen, composes
    // cleanly with every check passing.
    //
    // So each layer's presence is asserted rather than assumed, by the only
    // instrument that can: compose again without it and require a different frame.
    {
        const char* names[] = {"the sky", "the standing silhouette", "the plane", "the foreground"};
        for (size_t i = 0; i < backdrop.layers.size(); ++i) {
            gfx::Texture real = backdrop.layers[i].texture;
            backdrop.layers[i].texture = gfx::Texture{};
            frame::compose(canvas, p);
            const uint64_t without = hash_surface(surface);
            backdrop.layers[i].texture = real;
            check((std::string(names[i]) + " actually reaches the fixture's window").c_str(),
                  without != first,
                  "removing the layer's texture changed no pixel, so the golden "
                  "checksum is not covering it");
        }
        frame::compose(canvas, p);
        check("restoring the backdrop restores the golden frame", hash_surface(surface) == first);
    }

    // The other model: a corner-anchored, vertically locked set with a banded
    // surface -- the bg_valley family. Its own checksum, so a change to one model's
    // placement cannot hide inside the other's number.
    {
        frame::Backdrop corner;
        corner.layers.push_back(backdrop.layers[0]);  // the sky, at 0.04
        corner.layers[0].parallax_y = 1.0f;
        frame::ParallaxLayer ground = layer(banded_pattern, 0.0f);
        ground.parallax_y = 1.0f;
        ground.bands = {{0, 130, 0.30f}, {130, 160, 0.70f}, {160, WORLD_H, 1.00f}};
        corner.layers.push_back(ground);
        p.backdrop = &corner;
        frame::compose(canvas, p);
        const uint64_t banded = hash_surface(surface);

        constexpr uint64_t CORNER_GOLDEN = 0x4de151aa6a5cb6c8ull;
        char cd[128];
        std::snprintf(cd, sizeof(cd), "got 0x%016llx, expected 0x%016llx",
                      static_cast<unsigned long long>(banded),
                      static_cast<unsigned long long>(CORNER_GOLDEN));
        check("the corner-anchored banded frame matches its golden checksum",
              banded == CORNER_GOLDEN, cd);

        gfx::Texture real = corner.layers[1].texture;
        corner.layers[1].texture = gfx::Texture{};
        frame::compose(canvas, p);
        check("the banded surface actually reaches the fixture's window",
              hash_surface(surface) != banded);
        canvas.destroy_texture(real);
        p.backdrop = &backdrop;
        frame::compose(canvas, p);
        check("restoring the rig backdrop restores the golden frame",
              hash_surface(surface) == first);
    }

    // Composing the same inputs twice must give the same frame. Not redundant with
    // the check above: it separates "the renderer changed" from "this suite is
    // reading uninitialised memory", and only one of those is worth anybody's
    // afternoon.
    frame::compose(canvas, p);
    check("composition is repeatable", hash_surface(surface) == first,
          "the same inputs produced two different frames");

    // And the checksum has to be sensitive, or a passing golden test is worth
    // nothing. One cell of camera movement is the smallest change the composition
    // can be asked to notice, and it moves every layer at once -- each by a
    // different amount, which is what the parallax factors are.
    camera.follow(CAM_X + 1.0f, CAM_Y, PADDED_W, PADDED_H, WORLD_W, WORLD_H);
    frame::compose(canvas, p);
    check("the checksum moves when the frame does", hash_surface(surface) != first,
          "a one-cell camera move left the frame identical - the checksum is not "
          "watching what it claims to");

    // --- the light pass has to actually add light ----------------
    //
    // Not covered by the checksum alone: a draw_light that returned before drawing
    // would change the golden number once, be re-baselined, and pass from then on.
    // Measured as mean luminance rather than as a hash, because the claim is that
    // the frame got brighter, which a hash cannot tell from any other change.
    camera.follow(CAM_X, CAM_Y, PADDED_W, PADDED_H, WORLD_W, WORLD_H);
    frame::compose(canvas, p);
    const double lit_mean = mean_luminance(surface);
    const LightField* saved_light = p.light;
    p.light = nullptr;  // draw_light returns before drawing
    frame::compose(canvas, p);
    const double unlit_mean = mean_luminance(surface);
    p.light = saved_light;
    char light_detail[128];
    std::snprintf(light_detail, sizeof(light_detail), "mean luminance %.3f lit, %.3f without",
                  lit_mean, unlit_mean);
    check("the light pass brightens the frame", lit_mean - unlit_mean > 0.05, light_detail);

    // --- the screen-space layer -----------------------------------
    //
    // A second checksum, not a change to the one above. The composition and the
    // overlay are two calls with a hard boundary between them -- everything in the
    // world gets lit and everything after it must not -- and one number over both
    // would make a change to the HUD indistinguishable from a change to the sky.
    // GOLDEN stays a hash of frame::compose alone and is taken before this section
    // runs; OVERLAY_GOLDEN is the hash after overlay::draw has run on top of that
    // same frame, so the step between them is the UI and nothing else.
    //
    // The state must be back at the golden configuration first, or the second number
    // is a hash of the sensitivity checks above rather than of the shipped frame;
    // the check immediately below is what says it is.
    camera.follow(CAM_X, CAM_Y, PADDED_W, PADDED_H, WORLD_W, WORLD_H);
    frame::compose(canvas, p);
    check("the world is back at the golden frame before the overlay is drawn",
          hash_surface(surface) == first,
          "the checks above left state behind, so the overlay checksum would be "
          "taken over a frame the game never composes");

    // Every field set to something the game actually produces, and every optional
    // block switched on, so one checksum covers all four of them. The per-block
    // sensitivity checks after it are what say that is true rather than assumed.
    overlay::Params op;
    op.window_w = PADDED_W * Camera::DEFAULT_SCALE;
    op.window_h = PADDED_H * Camera::DEFAULT_SCALE;
    // Not this surface's own derived UI scale, which would be 1. No shipped mode
    // produces a UI scale of 1, and a checksum over a scale that never ships covers
    // nothing that ships. Every glyph, backing rect and gap in the overlay is a
    // multiple of this, so it is the single number that decides whether the layout
    // arithmetic is exercised at all.
    op.ui_scale = 2;

    op.show_reticle = true;
    op.mouse_x = op.window_w / 2 + 37;  // off both centre lines, so the four
    op.mouse_y = op.window_h / 2 - 21;  // arms land on four distinct rects
    op.in_range = true;

    op.hud_text = "HP:100  GOAL:740E  FPS:60 BRUSH:SAND(3) CHUNKS:12+FALLING";
    op.hud_lines.push_back({"SAVED session.rec  1200 FRAMES", 0xFFFFC080});
    op.hud_lines.push_back({"PAUSED  STEP", 0xFF80D0FF});
    op.hud_lines.push_back({"(183, 96) SAND  T:0", 0xFFE0E0E0});
    op.hotbar_selected = 1;

    op.run_over = true;
    op.won = false;

    // The menu mid-edit, built by the state machine rather than by hand, so the
    // rows are the text the game would draw. The window is 1920x1080 windowed;
    // the rows hold fullscreen at 2560x1440 and the GL renderer, not yet applied,
    // with the cursor on the resolution -- so the changed-value colour, the value
    // arrows, a cell count and the restart note are all inside the number. The
    // 21:9 case below draws the other branches: the dimmed borderless size and
    // the confirmation countdown.
    ScreenOptions offered;
    offered.desktop = DisplayMode{2560, 1440};
    for (int i = 0; i < COMMON_SIZE_COUNT; ++i)
        offered.windowed_fits[static_cast<size_t>(i)] = COMMON_SIZES[i].window_h < 1440;
    offered.fullscreen = {{{1920, 1080}, 144}, {{2560, 1440}, 144}};
    menu::State ms;
    menu::open(ms, DisplaySettings{WindowMode::Windowed, {1920, 1080}, true, RendererChoice::Sdl});
    menu::key(ms, menu::Key::Right, false, offered);  // windowed -> borderless
    menu::key(ms, menu::Key::Right, false, offered);  // borderless -> fullscreen at 2560x1440
    menu::key(ms, menu::Key::Prev, false, offered);   // up, wrapping onto Quit
    menu::key(ms, menu::Key::Prev, false, offered);   // Apply
    menu::key(ms, menu::Key::Prev, false, offered);   // the renderer
    menu::key(ms, menu::Key::Right, false, offered);  // SDL -> OpenGL
    menu::key(ms, menu::Key::Prev, false, offered);   // the shake
    menu::key(ms, menu::Key::Prev, false, offered);   // VSync
    menu::key(ms, menu::Key::Prev, false, offered);   // the resolution
    check("the menu fixture is mid-edit on the resolution row",
          ms.pending.window == WindowMode::Fullscreen &&
              ms.pending.size == DisplayMode{2560, 1440} &&
              ms.pending.renderer == RendererChoice::Gl &&
              ms.cursor == static_cast<int>(menu::Row::Resolution));

    op.settings_open = true;
    op.settings = menu::view(ms, offered, RendererChoice::Sdl, op.view_scale);
    op.notice = menu::saved(false).notice;

    overlay::draw(canvas, op);
    const uint64_t with_overlay = hash_surface(surface);

    // The overlay checksum. Same rule as GOLDEN above: update it in the same commit
    // as the change that moved it, so `git log -S` on this line lists every UI the
    // game has ever drawn.
    //
    // It is taken over the composed frame with the UI drawn on top, so every world
    // pixel a camera change moves is inside it. That is the expected coupling and
    // not a defect, but it is why the two numbers must always be reasoned about in
    // order: a moved OVERLAY_GOLDEN beside an unmoved GOLDEN is the only combination
    // that says the UI changed.
    constexpr uint64_t OVERLAY_GOLDEN = 0x25567c05a172ba48ull;
    char odetail[128];
    std::snprintf(odetail, sizeof(odetail), "got 0x%016llx, expected 0x%016llx",
                  static_cast<unsigned long long>(with_overlay),
                  static_cast<unsigned long long>(OVERLAY_GOLDEN));
    check("the overlay matches its golden checksum", with_overlay == OVERLAY_GOLDEN,
          odetail);

    check("the overlay actually draws over the composed frame",
          with_overlay != first,
          "drawing the UI changed no pixel, so the number above is a hash of the "
          "world and covers none of it");

    // Each block, switched off on its own. The single checksum above says the four
    // blocks together produce a frame; it does not say all four are in it. A hotbar
    // drawn off-screen, a wash of zero alpha or a settings loop that never enters
    // its body would all pass it. Same instrument as the backdrop layers' presence
    // check, applied four times.
    auto without = [&](const char* name, auto&& mutate) {
        overlay::Params q = op;
        mutate(q);
        frame::compose(canvas, p);
        overlay::draw(canvas, q);
        const uint64_t h = hash_surface(surface);
        check(name, h != with_overlay,
              "switching this block off changed no pixel, so the overlay checksum "
              "is not covering it");
    };
    without("the reticle reaches the frame", [](overlay::Params& q) { q.show_reticle = false; });
    without("the HUD stack reaches the frame", [](overlay::Params& q) { q.hud_lines.clear(); });
    without("the hotbar reaches the frame", [](overlay::Params& q) { q.hotbar_selected = -1; });
    without("the run-over wash reaches the frame", [](overlay::Params& q) { q.run_over = false; });
    without("the settings screen reaches the frame",
            [](overlay::Params& q) { q.settings_open = false; });
    // The notice is the one part of the settings screen with a live timer behind it,
    // and an empty string is how an expired one arrives -- so "draws nothing when
    // empty" is a claim with a caller, not a defensive branch.
    without("the settings notice reaches the frame",
            [](overlay::Params& q) { q.notice.clear(); });
    // A changed value's colour is a branch, not a layer, and it is the one the
    // fixture's edits exist to reach: a menu showing only what is in effect would
    // never enter it.
    without("the changed-value colour reaches the frame", [&](overlay::Params& q) {
        menu::State unchanged = ms;
        unchanged.pending = unchanged.applied;
        q.settings = menu::view(unchanged, offered, RendererChoice::Sdl, q.view_scale);
    });

    // Drawing the same overlay twice over the same frame must give the same pixels,
    // for the reason the composition's repeatability check exists: it separates "the
    // UI changed" from "this suite is reading uninitialised memory".
    frame::compose(canvas, p);
    overlay::draw(canvas, op);
    check("the overlay is repeatable", hash_surface(surface) == with_overlay,
          "the same inputs produced two different overlays");
    if (dump_dir) SDL_SaveBMP(surface, dump_path(dump_dir, "overlay_480x272.bmp").c_str());

    // --- the overlay in a 21:9 window -----------------------------------
    //
    // The widest window the game is held to (WIDEST_VIEW in game/display.h), at
    // the scale-10 scenes' scale, so the cell counts the menu quotes are the ones
    // a player on an ultrawide reads. Its own checksum: the fixture above is
    // 16:9-ish and small, and everything in the overlay that is placed against
    // the right edge or the centre is placed somewhere else here.
    //
    // The run is not over, so the menu stands over the world rather than over the
    // death wash, which the fixture above already covers. The menu is waiting for
    // a switch to borderless on a 3440x1440 desktop to be kept, two and a half
    // seconds into its countdown -- reached through the state machine, from a
    // 2560x1080 window, the largest that fits that desktop's usable area.
    ScreenOptions wide_offered;
    wide_offered.desktop = WIDEST_VIEW;
    for (int i = 0; i < COMMON_SIZE_COUNT; ++i)
        wide_offered.windowed_fits[static_cast<size_t>(i)] = COMMON_SIZES[i].window_h <= 1080;
    menu::State ws;
    menu::open(ws, DisplaySettings{WindowMode::Windowed, {2560, 1080}, true, RendererChoice::Sdl});
    menu::key(ws, menu::Key::Right, false, wide_offered);  // windowed -> borderless
    menu::applied(ws,
                  menu::key(ws, menu::Key::Confirm, false, wide_offered).act == menu::Act::Apply);
    menu::tick(ws, 2.5);
    check("the 21:9 menu fixture is waiting to keep borderless",
          ws.confirming && ws.applied.window == WindowMode::Borderless &&
              ws.applied.size == WIDEST_VIEW);
    {
        WindowFrame wide;
        const bool built = wide.build(grid, 3440, 1440, 10);
        check("the 21:9 window fixture builds", built, SDL_GetError());
        if (built) {
            overlay::Params wp = op;
            wp.window_w = 3440;
            wp.window_h = 1440;
            wp.ui_scale = DisplayMode{3440, 1440}.ui_scale();
            wp.view_scale = 10;
            wp.mouse_x = 3440 / 2 + 37;
            wp.mouse_y = 1440 / 2 - 21;
            wp.run_over = false;
            wp.settings = menu::view(ws, wide_offered, RendererChoice::Sdl, 10);
            wp.notice.clear();
            const std::string shot = dump_path(dump_dir, "settings_3440x1440.bmp");
            const uint64_t wide_hash = wide.draw(wp, dump_dir ? shot.c_str() : nullptr);

            constexpr uint64_t WIDE_OVERLAY_GOLDEN = 0x9122b3efc9c7a392ull;
            char wd[128];
            std::snprintf(wd, sizeof(wd), "got 0x%016llx, expected 0x%016llx",
                          static_cast<unsigned long long>(wide_hash),
                          static_cast<unsigned long long>(WIDE_OVERLAY_GOLDEN));
            check("the 21:9 overlay matches its golden checksum", wide_hash == WIDE_OVERLAY_GOLDEN,
                  wd);

            overlay::Params closed = wp;
            closed.settings_open = false;
            check("the settings screen reaches the 21:9 frame", wide.draw(closed) != wide_hash,
                  "closing the menu changed no pixel of the 21:9 frame");
            // The countdown is the line that acts on its own, so its presence is
            // asserted rather than assumed: the same menu, not waiting, differs.
            overlay::Params browsing = wp;
            menu::State settled = ws;
            settled.confirming = false;
            browsing.settings = menu::view(settled, wide_offered, RendererChoice::Sdl, 10);
            check("the confirmation countdown reaches the 21:9 frame",
                  wide.draw(browsing) != wide_hash);
            check("the 21:9 overlay is repeatable", wide.draw(wp) == wide_hash);
        }
    }

    // A 1920x1080 window, written only when frames are being dumped. Not a third
    // checksum: 16:9 is the main fixture's layout already, and these exist so a
    // person can look at the settings screen at the size most players see it --
    // as it opens over a borderless desktop, and part-way through an edit that
    // reaches the windowed list's end.
    if (dump_dir) {
        WindowFrame hd;
        if (hd.build(grid, 1920, 1080, 10)) {
            overlay::Params hp = op;
            hp.window_w = 1920;
            hp.window_h = 1080;
            hp.ui_scale = DisplayMode{1920, 1080}.ui_scale();
            hp.view_scale = 10;
            hp.mouse_x = 1920 / 2 + 37;
            hp.mouse_y = 1080 / 2 - 21;
            hp.run_over = false;
            hp.notice.clear();
            ScreenOptions hd_offered;
            hd_offered.desktop = DisplayMode{1920, 1080};
            for (int i = 0; i < COMMON_SIZE_COUNT; ++i)
                hd_offered.windowed_fits[static_cast<size_t>(i)] = COMMON_SIZES[i].window_h <= 900;
            hd_offered.fullscreen = {{{1280, 720}, 60}, {{1920, 1080}, 144}};
            menu::State hs;
            menu::open(hs, DisplaySettings{
                               WindowMode::Borderless, {1920, 1080}, true, RendererChoice::Sdl});
            hp.settings = menu::view(hs, hd_offered, RendererChoice::Sdl, 10);
            hd.draw(hp, dump_path(dump_dir, "settings_1920x1080.bmp").c_str());

            menu::key(hs, menu::Key::Left, false, hd_offered);  // borderless -> windowed 1600x900
            menu::key(hs, menu::Key::Next, false, hd_offered);
            menu::key(hs, menu::Key::Next, false, hd_offered);
            menu::key(hs, menu::Key::Right, false, hd_offered);  // vsync off
            menu::key(hs, menu::Key::Next, false, hd_offered);
            menu::key(hs, menu::Key::Right, false, hd_offered);  // OpenGL, on restart
            menu::key(hs, menu::Key::Prev, false, hd_offered);
            menu::key(hs, menu::Key::Prev, false, hd_offered);  // back on the resolution
            hp.settings = menu::view(hs, hd_offered, RendererChoice::Sdl, 10);
            hd.draw(hp, dump_path(dump_dir, "settings_1920x1080_edit.bmp").c_str());
        }
    }

    canvas.destroy_texture(p.player_tex);
    canvas.destroy_texture(prop_tex);
    for (frame::ParallaxLayer& l : backdrop.layers) canvas.destroy_texture(l.texture);
    canvas.destroy_texture(light_tex);
    canvas.destroy_texture(cells);
    SDL_DestroyRenderer(renderer);
    SDL_FreeSurface(surface);
    return report();
}
