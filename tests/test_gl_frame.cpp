// The GL backend's parity with the SDL one.
//
// One fixture frame -- terrain, water, a fire and its light, every kind of
// backdrop layer, props, the player flipped, a turned body sprite, spray, and the
// whole overlay -- composed by the real frame::compose and overlay::draw twice:
// once through gfx::SdlCanvas over a software renderer, the backend
// golden_frame_test checksums, and once through gpu::GlCanvas into its offscreen
// target. The two are then compared pixel by pixel.
//
// The claim is "the same frame", not "the same bytes". A GPU blends in its own
// arithmetic (SDL's software blitter divides by 255 with shifts, a GPU in float)
// and filters the light texture by its own convention at the edges, so a few
// levels of difference on some pixels is expected and is not a defect. What a
// defect looks like is a layer missing, moved a pixel, drawn in the wrong order
// or with the wrong blend -- each of which puts hundreds of pixels far out of
// tolerance. So: every channel within +-3 levels on at least 99.5% of pixels.
//
// The cells are drawn on the GL side through cells.frag (GlCanvas::blit_cells),
// with the material pack (render/cell_pack.h) uploaded beside the colour, so the
// parity checks above also hold the shader's legacy mode to a plain blit. Then
// the pack itself is checked: drawn in the raw view, one pixel per cell, every
// byte read back must be the byte CellPack wrote -- the upload, the texel order
// and the shader's reading of the layout, all at once.
//
// Then the multiply light model (R3: gpu/pass_graph.h, gpu/pipeline.h), on the
// same fixture:
//   - a neutral lit frame (ambient 1, no sun, no lights, no fire light, nothing
//     emissive) equals the unlit SDL frame within the same tolerance, so the
//     albedo -> linear -> HDR -> display round trip moves no colour;
//   - the GPU light field equals the CPU LightField it ports, block for block,
//     within a few levels after the same tone map;
//   - light raises luminance (a fire, a point light), a dim ambient lowers it,
//     and the sun's march puts what is under a slab in shadow;
//   - a slab of wall drawn as cells and as a loose body (GlCanvas::blit_body) is
//     the same picture, level and at rest; turned, its tile turns with it and its
//     rim stays on the side of the sun; outside the look it is a plain blit;
//   - a legacy frame drawn after a lit one still matches SDL, so resolve_lit
//     leaves the canvas as it found it.
//
// It needs a GL 3.3 core context, so a video driver: the window is created
// hidden and never shown. Without one it returns 77, which CMakeLists.txt tells
// ctest is a skip -- an unchecked backend, reported as unchecked.
#define SDL_MAIN_HANDLED
#include <SDL.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>
#include "game/camera.h"
#include "game/display.h"
#include "gpu/gl_canvas.h"
#include "physics/grid.h"
#include "render/cell_pack.h"
#include "render/depth_rig.h"
#include "render/frame.h"
#include "render/light.h"
#include "render/lit_frame.h"
#include "render/material_look.h"
#include "render/overlay.h"
#include "render/sdl_canvas.h"
#include "test_util.h"

namespace {

constexpr int SKIP = 77;

// The golden fixture's sizes: a viewport whose height is not a multiple of the
// light block, so the light texture overhangs, and a fractional camera.
constexpr int PADDED_W = 120;
constexpr int PADDED_H = 68;
constexpr int WORLD_W = 400;
constexpr int WORLD_H = 200;
constexpr float CAM_X = 183.37f;
constexpr float CAM_Y = 96.62f;
constexpr int HORIZON = 110;
constexpr int CONTACT = 150;

constexpr int TOLERANCE = 3;
constexpr double REQUIRED_SHARE = 0.995;

uint32_t sky_pattern(int x, int y) {
    return 0xFF000000u | (static_cast<uint32_t>(0x14 + (y / 7)) << 16) |
           (static_cast<uint32_t>(0x10 + (x / 23)) << 8) | 0x22u;
}
uint32_t mountain_pattern(int x, int y) {
    const int ridge = 60 + ((x * 7) % 23);
    return y < ridge ? 0x00000000u : 0xFF2B2438u;
}
uint32_t plane_pattern(int x, int y) {
    if (y < HORIZON) return 0x00000000u;
    const uint32_t ramp = static_cast<uint32_t>(0x18 + (y - HORIZON) / 3);
    if ((x * 5 + y * 13) % 97 < 6) return 0xFF3C3452u;
    return 0xFF000000u | (ramp << 16) | ((ramp - 4) << 8) | (ramp + 26);
}
uint32_t reeds_pattern(int x, int y) {
    return (x * 7) % 31 < 3 && y > 70 + (x % 11) && y < 110 ? 0xFF1E2A18u : 0x00000000u;
}
uint32_t prop_pattern(int x, int y) { return (x + y) % 5 == 0 ? 0x00000000u : 0xFF1C3320u; }
uint32_t player_pattern(int x, int y) { return (x * 3 + y) % 7 == 0 ? 0x00000000u : 0xFF6E7C99u; }
// A half-transparent edge, so the turned body's alpha blend is in the frame.
uint32_t body_pattern(int x, int y) {
    return (x == 0 || y == 0) ? 0x80C08040u
                              : 0xFF000000u | static_cast<uint32_t>(x * 9 << 8) | 0x60u;
}

void stamp_world(Grid& grid) {
    for (int x = 0; x < WORLD_W; ++x) {
        const int surface = 120 + (x % 17) - (x / 40);
        for (int y = surface; y < WORLD_H; ++y)
            grid.set_element(x, y, y < surface + 6 ? ElementType::Sand : ElementType::Wall);
    }
    for (int x = 150; x < 190; ++x)
        for (int y = 112; y < 120; ++y) grid.set_element(x, y, ElementType::Water);
    for (int x = 205; x < 209; ++x)
        for (int y = 104; y < 108; ++y) grid.set_element(x, y, ElementType::Fire);
}

gfx::Texture pattern_texture(gfx::Canvas& canvas, int w, int h, uint32_t (*f)(int x, int y)) {
    const gfx::Texture tex = canvas.create_texture(w, h, gfx::Access::Static, gfx::Blend::Alpha);
    if (!tex) return tex;
    std::vector<uint32_t> buf(static_cast<size_t>(w) * h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) buf[static_cast<size_t>(y) * w + x] = f(x, y);
    canvas.update_texture(tex, nullptr, buf.data(), w * static_cast<int>(sizeof(uint32_t)));
    return tex;
}

// Everything one canvas needs to draw the fixture: its own textures, and the
// records pointing at them. Built once per backend from the same world, so the
// only difference between the two frames is the canvas.
struct Scene {
    std::vector<gfx::Texture> owned;
    frame::Backdrop backdrop;
    std::vector<frame::Prop> props;
    std::vector<frame::BodySprite> bodies;
    std::vector<frame::SprayDrop> spray;
    frame::Params p;
    overlay::Params op;

    gfx::Texture keep(gfx::Texture t) {
        owned.push_back(t);
        return t;
    }

    bool build(gfx::Canvas& canvas, const Grid& grid, const Camera& camera,
               const LightField& light) {
        gfx::Texture cells = keep(
            canvas.create_texture(PADDED_W, PADDED_H, gfx::Access::Streaming, gfx::Blend::Alpha));
        const std::vector<uint32_t>& pixels = grid.get_pixels();
        const gfx::Rect visible{0, 0, PADDED_W, PADDED_H};
        canvas.update_texture(cells, &visible,
                              pixels.data() + camera.view_y() * WORLD_W + camera.view_x(),
                              WORLD_W * static_cast<int>(sizeof(uint32_t)));
        gfx::Texture light_tex =
            keep(canvas.create_texture(light.cols(), light.rows(), gfx::Access::Streaming,
                                       gfx::Blend::Add, gfx::Filter::Linear));
        canvas.update_texture(light_tex, nullptr, light.pixels().data(),
                              light.cols() * static_cast<int>(sizeof(uint32_t)));

        p.camera = &camera;
        p.padded_w = PADDED_W;
        p.padded_h = PADDED_H;
        p.cells = cells;
        p.light = &light;
        p.light_texture = light_tex;

        const depth_rig::Rig rig{HORIZON, CONTACT, 0.75f};
        auto layer = [&](uint32_t (*f)(int, int), float fx) {
            frame::ParallaxLayer l;
            l.texture = keep(pattern_texture(canvas, WORLD_W, WORLD_H, f));
            l.w = WORLD_W * camera.scale();
            l.h = WORLD_H * camera.scale();
            l.tex_h = WORLD_H;
            l.parallax_x = fx;
            l.parallax_y = depth_rig::vertical_factor(rig, fx);
            return l;
        };
        backdrop.rig = rig;
        backdrop.ripple_amplitude = 0.6f;
        backdrop.anchor_x = 0.5f * static_cast<float>(WORLD_W - PADDED_W);
        backdrop.anchor_y =
            depth_rig::standing_anchor_y(rig, 20, PADDED_H, Camera::VERTICAL_ANCHOR, WORLD_H);
        backdrop.layers.push_back(layer(sky_pattern, 0.04f));
        backdrop.layers.push_back(layer(mountain_pattern, depth_rig::factor_at(rig, 116.0f)));
        frame::ParallaxLayer plane = layer(plane_pattern, 0.0f);
        plane.line_scroll = true;
        plane.ripple_row0 = HORIZON + 4;
        plane.ripple_row1 = HORIZON + 20;
        backdrop.layers.push_back(plane);
        frame::ParallaxLayer reeds = layer(reeds_pattern, 1.3f);
        reeds.is_foreground = true;
        backdrop.layers.push_back(reeds);
        p.backdrop = &backdrop;

        gfx::Texture prop_tex = keep(pattern_texture(canvas, 24, 40, prop_pattern));
        props = {frame::Prop{prop_tex, 24, 40, 160.0f, 121.0f},
                 frame::Prop{prop_tex, 24, 40, 215.0f, 118.0f}};
        p.props = &props;

        p.body_atlas = keep(pattern_texture(canvas, 16, 16, body_pattern));
        bodies = {frame::BodySprite{gfx::Rect{0, 0, 10, 6}, 195.3f, 110.6f, 5.0f, 3.0f, 27.0f}};
        p.bodies = &bodies;
        spray = {frame::SprayDrop{170.4f, 108.2f, 0xA0E0F0FFu},
                 frame::SprayDrop{172.9f, 106.7f, 0x60E0F0FFu}};
        p.spray = &spray;

        p.has_objective = true;
        p.objective_x = 230;
        p.objective_y = 108;

        p.player_tex = keep(pattern_texture(canvas, 56, 52, player_pattern));
        p.player_x = 181.4f;
        p.player_y = 100.8f;
        p.facing_left = true;
        p.sheet_col = 2;
        p.sheet_row = 1;
        p.player_box_w = 8;
        p.player_box_h = 20;

        op.window_w = PADDED_W * Camera::DEFAULT_SCALE;
        op.window_h = PADDED_H * Camera::DEFAULT_SCALE;
        op.ui_scale = 2;
        op.show_reticle = true;
        op.mouse_x = op.window_w / 2 + 37;
        op.mouse_y = op.window_h / 2 - 21;
        op.in_range = true;
        op.hud_text = "HP:100  GOAL:740E  FPS:60 BRUSH:SAND(3)";
        op.hud_lines.push_back({"PAUSED  STEP", 0xFF80D0FF});
        op.hotbar_selected = 1;
        op.run_over = true;
        op.settings_open = true;
        {
            // A pending change on the selected row, so the value arrows and the
            // changed-value colour are both drawn.
            menu::State ms;
            ms.applied.size = DisplayMode{1920, 1080};
            ms.pending = ms.applied;
            ms.pending.window = WindowMode::Fullscreen;
            ScreenOptions so;
            so.desktop = DisplayMode{1920, 1080};
            op.settings = menu::view(ms, so, RendererChoice::Sdl, Camera::DEFAULT_SCALE);
        }
        op.notice = "MODE CHANGED";

        for (const gfx::Texture& t : owned)
            if (!t) return false;
        return true;
    }

    void draw(gfx::Canvas& canvas, bool with_overlay) {
        frame::compose(canvas, p);
        if (with_overlay) overlay::draw(canvas, op);
    }

    void release(gfx::Canvas& canvas) {
        for (gfx::Texture& t : owned) canvas.destroy_texture(t);
        owned.clear();
    }
};

struct Diff {
    double share_within = 0.0;  // fraction of pixels with every channel within TOLERANCE
    int worst = 0;              // largest channel difference anywhere
    int first_x = -1, first_y = -1;
};

Diff compare(const SDL_Surface* sdl, const std::vector<uint32_t>& gl) {
    Diff d;
    long within = 0;
    for (int y = 0; y < sdl->h; ++y) {
        const auto* row =
            reinterpret_cast<const uint32_t*>(static_cast<const uint8_t*>(sdl->pixels) +
                                              y * sdl->pitch);  // NOLINT(*-reinterpret-cast)
        for (int x = 0; x < sdl->w; ++x) {
            const uint32_t a = row[x], b = gl[static_cast<size_t>(y) * sdl->w + x];
            int worst_here = 0;
            for (int shift = 0; shift < 32; shift += 8) {
                const int ca = static_cast<int>((a >> shift) & 0xFF);
                const int cb = static_cast<int>((b >> shift) & 0xFF);
                worst_here = std::max(worst_here, std::abs(ca - cb));
            }
            if (worst_here <= TOLERANCE) {
                ++within;
            } else if (d.first_x < 0) {
                d.first_x = x;
                d.first_y = y;
            }
            d.worst = std::max(d.worst, worst_here);
        }
    }
    d.share_within = static_cast<double>(within) / (static_cast<double>(sdl->w) * sdl->h);
    return d;
}

// Mean luma of a rect of an ARGB frame, 0..255.
double luma(const std::vector<uint32_t>& px, int stride, int x0, int y0, int w, int h) {
    double sum = 0.0;
    for (int y = y0; y < y0 + h; ++y)
        for (int x = x0; x < x0 + w; ++x) {
            const uint32_t c = px[static_cast<size_t>(y) * stride + x];
            sum += 0.299 * ((c >> 16) & 0xFF) + 0.587 * ((c >> 8) & 0xFF) + 0.114 * (c & 0xFF);
        }
    return sum / (static_cast<double>(w) * h);
}

// A lit frame for the fixture's camera, as main.cpp builds one: neutral unless
// the caller changes it.
lit::LitFrame neutral_frame(const Camera& camera) {
    lit::LitFrame f;
    f.fire_gain = 0.0f;
    f.origin_x = camera.view_x();
    f.origin_y = camera.view_y();
    f.screen_x = -camera.frac_x() * static_cast<float>(camera.scale());
    f.screen_y = -camera.frac_y() * static_cast<float>(camera.scale());
    f.scale = camera.scale();
    return f;
}

void check_parity(const char* name, const SDL_Surface* sdl, const std::vector<uint32_t>& gl) {
    const Diff d = compare(sdl, gl);
    char detail[160];
    std::snprintf(detail, sizeof(detail),
                  "%.3f%% of pixels within +-%d (need %.1f%%), worst %d, first miss at (%d, %d)",
                  100.0 * d.share_within, TOLERANCE, 100.0 * REQUIRED_SHARE, d.worst, d.first_x,
                  d.first_y);
    std::printf("  %s: %s\n", name, detail);
    check(name, d.share_within >= REQUIRED_SHARE, detail);
}

} // namespace

int main() {
    const int W = PADDED_W * Camera::DEFAULT_SCALE, H = PADDED_H * Camera::DEFAULT_SCALE;

    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        std::printf("SKIP: no video subsystem (%s)\n", SDL_GetError());
        return SKIP;
    }
    gpu::GlCanvas::set_window_attributes();
    SDL_Window* window =
        SDL_CreateWindow("gl_frame_test", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, W, H,
                         SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    if (!window) {
        std::printf("SKIP: no GL window (%s)\n", SDL_GetError());
        SDL_Quit();
        return SKIP;
    }
    std::string why;
    std::unique_ptr<gpu::GlCanvas> gl = gpu::GlCanvas::create(window, "assets/shaders", false, why);
    if (!gl) {
        // A context that exists but whose shaders do not compile is a failure,
        // not a skip -- that is this code's fault, not the machine's.
        const bool shader_fault = why.find("shaders/") != std::string::npos;
        std::printf("%s: %s\n", shader_fault ? "FAIL" : "SKIP", why.c_str());
        SDL_DestroyWindow(window);
        SDL_Quit();
        return shader_fault ? 1 : SKIP;
    }
    std::printf("GL: %s\n", gl->describe().c_str());
    check("the GL target is the window's size", gl->target_w() == W && gl->target_h() == H);

    SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormat(0, W, H, 32, SDL_PIXELFORMAT_ARGB8888);
    SDL_Renderer* renderer = surface ? SDL_CreateSoftwareRenderer(surface) : nullptr;
    check("software renderer created", renderer != nullptr, SDL_GetError());
    if (!renderer) return report();
    {
        gfx::SdlCanvas sdl(renderer);

        Grid grid(WORLD_W, WORLD_H, 1234567u);
        stamp_world(grid);
        Camera camera;
        camera.follow(CAM_X, CAM_Y, PADDED_W, PADDED_H, WORLD_W, WORLD_H);
        LightField light(PADDED_W, PADDED_H);
        light.update(grid, camera.view_x(), camera.view_y());
        check("the fixture scene is lit", light.any_light());

        Scene on_sdl, on_gl;
        check("every SDL fixture texture created", on_sdl.build(sdl, grid, camera, light),
              sdl.error());
        check("every GL fixture texture created", on_gl.build(*gl, grid, camera, light),
              gl->error());

        // The material pack for the same window, with two loose-body cells hidden
        // in it -- one in water, one in sand -- so the raw check below sees the
        // HIDDEN and OCCLUDER flags and a liquid's G as well as the fire's ticks.
        // (The fixture's terrain sits below this window; only the fire is in it.)
        cell_pack::CellPack pack;
        const int hidden_index = (camera.view_y() + 40) * WORLD_W + camera.view_x() + 30;
        const frame::HiddenCell hidden[] = {{hidden_index, 0u, ElementType::Water},
                                            {hidden_index + 1, 0u, ElementType::Sand}};
        pack.pack(grid, camera.view_x(), camera.view_y(), PADDED_W, PADDED_H, hidden);
        gl->upload_cell_pack(pack.texels().data(), pack.width(), pack.height());

        std::vector<uint32_t> gl_px;

        on_sdl.draw(sdl, false);
        on_gl.draw(*gl, false);
        gl->read_pixels(gl_px);
        check_parity("the composed world matches the SDL frame", surface, gl_px);

        on_sdl.draw(sdl, true);
        on_gl.draw(*gl, true);
        gl->read_pixels(gl_px);
        check_parity("the world and overlay match the SDL frame", surface, gl_px);

        // The comparison has to be able to fail, or the two numbers above say
        // nothing. One cell of camera movement on one side only must break it.
        camera.follow(CAM_X + 1.0f, CAM_Y, PADDED_W, PADDED_H, WORLD_W, WORLD_H);
        on_gl.draw(*gl, true);
        gl->read_pixels(gl_px);
        check("the comparison notices a one-cell camera move",
              compare(surface, gl_px).share_within < REQUIRED_SHARE);
        camera.follow(CAM_X, CAM_Y, PADDED_W, PADDED_H, WORLD_W, WORLD_H);

        // A frame presented and the next drawn must start clean: present() ends
        // the frame, and the next clear() opens another on the same target.
        gl->present();
        on_gl.draw(*gl, true);
        gl->read_pixels(gl_px);
        check_parity("a frame after present still matches", surface, gl_px);

        // Hot reload: the shipped shaders recompile and still draw the same frame.
        check("the shaders reload", gl->reload_shaders(), gl->error());
        on_gl.draw(*gl, true);
        gl->read_pixels(gl_px);
        check_parity("the frame after a reload matches", surface, gl_px);

        // The raw view: the pack's bytes as colour, one pixel per cell.
        gl->set_cell_view(gpu::GlCanvas::CellView::Raw);
        gl->set_draw_color(0, 0, 0, 255);
        gl->clear();
        gl->blit_cells(on_gl.p.cells, gfx::FRect{0.0f, 0.0f, static_cast<float>(PADDED_W),
                                                 static_cast<float>(PADDED_H)});
        gl->read_pixels(gl_px);
        gl->set_cell_view(gpu::GlCanvas::CellView::Legacy);
        int wrong = 0, first_wrong = -1;
        bool saw_hidden = false, saw_occluder = false, saw_fire = false;
        for (int y = 0; y < PADDED_H; ++y) {
            for (int x = 0; x < PADDED_W; ++x) {
                const uint32_t want = pack.texels()[static_cast<size_t>(y) * PADDED_W + x];
                const uint32_t argb = gl_px[static_cast<size_t>(y) * W + x];
                // ARGB8888 back to the pack's r | g << 8 | b << 16 | a << 24.
                const uint32_t got = ((argb >> 16) & 0xFFu) | (argb & 0xFF00u) |
                                     ((argb & 0xFFu) << 16) | (argb & 0xFF000000u);
                if (got != want && wrong++ == 0) first_wrong = y * PADDED_W + x;
                saw_hidden |= ((want >> 24) & cell_pack::FLAG_HIDDEN) != 0;
                saw_occluder |= ((want >> 24) & cell_pack::FLAG_OCCLUDER) != 0;
                saw_fire |= (want & 0xFFu) == static_cast<uint32_t>(ElementType::Fire);
            }
        }
        char detail[96];
        std::snprintf(detail, sizeof(detail), "%d of %d texels differ, first at cell %d", wrong,
                      PADDED_W * PADDED_H, first_wrong);
        std::printf("  raw cell pack: %s\n", detail);
        check("the shader reads back every pack texel exactly", wrong == 0, detail);
        check("the pack window holds a hidden cell, an occluder and fire",
              saw_hidden && saw_occluder && saw_fire);

        // And the material view draws something the legacy one does not, so the
        // switch reaches the shader: at least the fire's 16 cells change colour.
        // The constants first: they carry the view's colours and each type's class.
        gl->set_light_constants(LightField::gpu_constants());
        std::vector<uint32_t> legacy_px;
        on_gl.draw(*gl, false);
        gl->read_pixels(legacy_px);
        gl->set_cell_view(gpu::GlCanvas::CellView::Material);
        on_gl.draw(*gl, false);
        gl->read_pixels(gl_px);
        gl->set_cell_view(gpu::GlCanvas::CellView::Legacy);
        long changed = 0;
        for (size_t i = 0; i < gl_px.size(); ++i) changed += gl_px[i] != legacy_px[i];
        const long fire_px = 16L * Camera::DEFAULT_SCALE * Camera::DEFAULT_SCALE;
        check("the material view repaints the cells", changed >= fire_px);

        // And each type is its own row's colour, opaque, occluders 1.15 brighter
        // (Empty is clear). One pixel per cell over magenta, as the raw view above.
        {
            constexpr int TYPES = static_cast<int>(ElementType::Count);
            std::vector<uint32_t> row_of_types(static_cast<size_t>(TYPES));
            for (int t = 0; t < TYPES; ++t) {
                Element e;
                e.type = static_cast<ElementType>(t);
                row_of_types[static_cast<size_t>(t)] = cell_pack::texel_of(e);
            }
            gl->upload_cell_pack(row_of_types.data(), TYPES, 1);
            gl->set_cell_view(gpu::GlCanvas::CellView::Material);
            gl->set_draw_color(255, 0, 255, 255);
            gl->clear();
            gl->blit_cells(on_gl.p.cells, gfx::FRect{0.0f, 0.0f, static_cast<float>(PADDED_W),
                                                     static_cast<float>(PADDED_H)});
            gl->read_pixels(gl_px);
            gl->set_cell_view(gpu::GlCanvas::CellView::Legacy);
            std::string off;
            for (int t = 0; t < TYPES; ++t) {
                const ElementType type = static_cast<ElementType>(t);
                const material_look::Row& look = material_look::row(type);
                const uint32_t got = gl_px[static_cast<size_t>(t)];
                for (int k = 0; k < 3; ++k) {
                    float want = look.view[k] * (material_look::occludes(type) ? 1.15f : 1.0f);
                    if (type == ElementType::Empty) want = k == 1 ? 0.0f : 1.0f;
                    const int have = static_cast<int>((got >> (16 - 8 * k)) & 0xFFu);
                    if (std::abs(static_cast<float>(have) - want * 255.0f) > 1.0f)
                        off += std::string(material_of(type).name) + " ";
                }
            }
            check("the material view draws each type in its row's colour", off.empty(), off);
        }

        // --- the multiply light model ---
        //
        // The pack without the hidden cells for these, so the GPU field sees the
        // same grid the CPU one reads.
        pack.pack(grid, camera.view_x(), camera.view_y(), PADDED_W, PADDED_H, {});
        gl->upload_cell_pack(pack.texels().data(), pack.width(), pack.height());
        const lit::LightConstants real = LightField::gpu_constants();
        lit::LightConstants dark_cells = real;
        for (float& e : dark_cells.emissive) e = 0.0f;

        const auto lit_draw = [&](const lit::LitFrame& f, std::vector<uint32_t>& out) {
            const frame::Params keep = on_gl.p;
            on_gl.p.light = nullptr;  // as main.cpp: the CPU light is not drawn in a lit frame
            gl->begin_lit_frame();
            frame::compose(*gl, on_gl.p);
            const bool ok = gl->resolve_lit(f);
            on_gl.p = keep;
            gl->read_pixels(out);
            return ok;
        };

        // Neutral: the unlit SDL frame, within tolerance.
        {
            const frame::Params keep = on_sdl.p;
            on_sdl.p.light = nullptr;
            on_sdl.draw(sdl, false);
            on_sdl.p = keep;
        }
        gl->set_light_constants(dark_cells);
        check("a neutral lit frame resolves", lit_draw(neutral_frame(camera), gl_px), gl->error());
        check_parity("a neutral lit frame matches the unlit SDL frame", surface, gl_px);
        std::vector<uint32_t> neutral_px = gl_px;

        // The GPU light field against the CPU LightField it ports.
        gl->set_light_constants(real);
        lit::LitFrame fire = neutral_frame(camera);
        fire.fire_gain = 1.0f;
        check("a lit frame with fire resolves", lit_draw(fire, gl_px), gl->error());
        {
            std::vector<float> rgb;
            int cols = 0, rows = 0;
            gl->read_light_blocks(rgb, cols, rows);
            check("the GPU light field is LightField's size",
                  cols == light.cols() && rows == light.rows());
            int within = 0, lit_blocks = 0, worst = 0;
            const int n = std::min(cols * rows, light.cols() * light.rows());
            for (int i = 0; i < n; ++i) {
                const uint32_t want = light.pixels()[static_cast<size_t>(i)];
                int worst_here = 0;
                for (int k = 0; k < 3; ++k) {
                    const float v = rgb[3 * static_cast<size_t>(i) + k];
                    const float t = v <= 0.0f ? 0.0f : v / (1.0f + v);
                    // light.cpp's own packing, rounding and all, so the two compare like for like.
                    // NOLINTNEXTLINE(bugprone-incorrect-roundings)
                    const int got = static_cast<int>(std::clamp(t, 0.0f, 1.0f) * 255.0f + 0.5f);
                    const int exp = static_cast<int>((want >> (16 - 8 * k)) & 0xFFu);
                    worst_here = std::max(worst_here, std::abs(got - exp));
                }
                within += worst_here <= TOLERANCE ? 1 : 0;
                lit_blocks += (want & 0xFFFFFFu) != 0 ? 1 : 0;
                worst = std::max(worst, worst_here);
            }
            char field[128];
            std::snprintf(field, sizeof(field), "%d of %d blocks within +-%d, worst %d, %d lit",
                          within, n, TOLERANCE, worst, lit_blocks);
            std::printf("  GPU light field vs LightField: %s\n", field);
            check("the GPU light field matches LightField", within >= n * 99 / 100, field);
            check("the fixture's light field lights more than its fire's block", lit_blocks > 4,
                  field);
        }

        // Light raises luminance: around the fire, with its light against without,
        // under a dim ambient -- under a full one the paint is already as bright as
        // it gets, and the fire adds little to a dark albedo by multiplying it.
        {
            lit::LitFrame dim = neutral_frame(camera);
            dim.ambient[0] = dim.ambient[1] = dim.ambient[2] = 0.2f;
            lit_draw(dim, neutral_px);
            dim.fire_gain = 1.0f;
            lit_draw(dim, gl_px);
            const int fx = (205 - camera.view_x()) * Camera::DEFAULT_SCALE;
            const int fy = (104 - camera.view_y()) * Camera::DEFAULT_SCALE;
            const int x0 = std::clamp(fx - 40, 0, W - 96), y0 = std::clamp(fy - 40, 0, H - 96);
            const double with = luma(gl_px, W, x0, y0, 96, 96);
            const double without = luma(neutral_px, W, x0, y0, 96, 96);
            std::printf("  around the fire: luma %.1f lit, %.1f unlit\n", with, without);
            check("fire light raises luminance around the fire", with > without * 1.2);
            gl->set_light_constants(dark_cells);
            lit_draw(neutral_frame(camera), neutral_px);
        }

        // A dim ambient darkens the frame; a point light brightens around itself.
        {
            lit::LitFrame dim = neutral_frame(camera);
            dim.ambient[0] = dim.ambient[1] = dim.ambient[2] = 0.2f;
            gl->set_light_constants(dark_cells);
            lit_draw(dim, gl_px);
            const double dim_all = luma(gl_px, W, 0, 0, W, H);
            const double neutral_all = luma(neutral_px, W, 0, 0, W, H);
            check("a dim ambient darkens the frame", dim_all < neutral_all * 0.8);

            const int lx = 40, ly = 20;  // cells into the view, in the sky
            dim.light_count = 1;
            dim.lights[0] = lit::PointLight{static_cast<float>(camera.view_x() + lx),
                                            static_cast<float>(camera.view_y() + ly),
                                            2.0f,
                                            1.6f,
                                            1.2f,
                                            12.0f,
                                            0.0f};
            std::vector<uint32_t> lamp_px;
            lit_draw(dim, lamp_px);
            const int px = lx * Camera::DEFAULT_SCALE, py = ly * Camera::DEFAULT_SCALE;
            const double at_lamp = luma(lamp_px, W, px - 8, py - 8, 16, 16);
            const double dark_there = luma(gl_px, W, px - 8, py - 8, 16, 16);
            const double far = luma(lamp_px, W, W - 24, 8, 16, 16);
            const double far_dark = luma(gl_px, W, W - 24, 8, 16, 16);
            std::printf("  point light: luma %.1f at it (%.1f without), %.1f far (%.1f)\n", at_lamp,
                        dark_there, far, far_dark);
            check("a point light brightens around itself", at_lamp > dark_there + 10.0);
            check("a point light does not reach past its radius", std::abs(far - far_dark) < 1.0);
        }

        // The sun's march: a slab of wall in the open, the sun straight overhead.
        {
            Grid slab(WORLD_W, WORLD_H, 7u);
            const int sx = camera.view_x() + 40, sy = camera.view_y() + 20;
            for (int x = sx; x < sx + 30; ++x)
                for (int y = sy; y < sy + 4; ++y) slab.set_element(x, y, ElementType::Wall);
            cell_pack::CellPack slab_pack;
            slab_pack.pack(slab, camera.view_x(), camera.view_y(), PADDED_W, PADDED_H, {});
            gl->upload_cell_pack(slab_pack.texels().data(), slab_pack.width(), slab_pack.height());
            lit::LitFrame sun = neutral_frame(camera);
            sun.sun_on = true;
            sun.sun[0] = sun.sun[1] = sun.sun[2] = 1.0f;
            sun.sun_dir[0] = 0.0f;
            sun.sun_dir[1] = 1.0f;
            lit_draw(sun, gl_px);
            std::vector<float> vis;
            int vw = 0, vh = 0;
            gl->read_sun(vis, vw, vh);
            const auto at = [&](int x, int y) { return vis[static_cast<size_t>(y) * vw + x]; };
            check("the sun texture is one texel per pack cell", vw == PADDED_W && vh == PADDED_H);
            if (vw == PADDED_W && vh == PADDED_H) {
                std::printf("  sun: %.3f above the slab, %.3f on it, %.3f under it, %.3f beside\n",
                            at(55, 10), at(55, 20), at(55, 40), at(20, 40));
                check("the sun lights the open air", at(55, 10) > 0.99f && at(20, 40) > 0.99f);
                check("the sun lights the slab's top cell", at(55, 20) > 0.99f);
                check("the slab shades what is under it", at(55, 40) < 0.05f);
            }
            gl->upload_cell_pack(pack.texels().data(), pack.width(), pack.height());
        }

        // --- the atmosphere (R5 post, R6 weather) ---
        //
        // Each against a frame with the same post path on, so what differs is
        // the one effect under test. A vignette of 1e-6 turns the final pass's
        // post branch on (tonemap included) while changing nothing visible.
        gl->set_light_constants(dark_cells);
        lit::LitFrame post_on = neutral_frame(camera);
        post_on.vignette = 1e-6f;
        std::vector<uint32_t> post_px;
        check("a frame with post on resolves", lit_draw(post_on, post_px), gl->error());
        const auto channel = [](uint32_t c, int k) {
            return static_cast<int>((c >> (8 * k)) & 0xFF);
        };

        // An identity LUT strip (tools/make_lut.py's layout) grades to identity.
        {
            std::vector<unsigned char> strip(1024 * 32 * 4);
            for (int y = 0; y < 32; ++y)
                for (int x = 0; x < 1024; ++x) {
                    unsigned char* t = &strip[(static_cast<size_t>(y) * 1024 + x) * 4];
                    t[0] = static_cast<unsigned char>(((x % 32) * 255 + 15) / 31);
                    t[1] = static_cast<unsigned char>((y * 255 + 15) / 31);
                    t[2] = static_cast<unsigned char>(((x / 32) * 255 + 15) / 31);
                    t[3] = 255;
                }
            gl->set_lut_pixels(strip.data(), 1024, 32);
            lit::LitFrame graded = post_on;
            graded.grade = "identity";
            std::vector<uint32_t> graded_px;
            lit_draw(graded, graded_px);
            gl->set_lut_pixels(nullptr, 0, 0);
            int worst = 0;
            for (size_t i = 0; i < graded_px.size(); ++i)
                for (int k = 0; k < 3; ++k)
                    worst = std::max(worst,
                                     std::abs(channel(graded_px[i], k) - channel(post_px[i], k)));
            std::printf("  identity grade: worst channel difference %d\n", worst);
            check("an identity LUT grades to identity", worst <= 2, std::to_string(worst));
        }

        // Fog grows with depth: three swatches of one paint at depths 0, 0.3 and
        // 0.9 under a magenta fog. The world plane's is the paint; the deeper,
        // the nearer the fog.
        {
            lit::LitFrame fogged = neutral_frame(camera);
            fogged.fog_on = true;
            fogged.fog[0] = 1.0f;
            fogged.fog[1] = 0.0f;
            fogged.fog[2] = 1.0f;
            fogged.fog_near = 0.0f;
            fogged.fog_far = 1.0f;
            fogged.fog_amount = 0.8f;
            gl->begin_lit_frame();
            gl->set_fog(fogged);
            gl->set_blend(gfx::Blend::None);
            gl->set_draw_color(40, 160, 60, 255);
            const float depths[3] = {0.0f, 0.3f, 0.9f};
            for (int i = 0; i < 3; ++i) {
                gl->set_depth(depths[i]);
                gl->fill_rect(gfx::Rect{20 + 100 * i, 20, 64, 64});
            }
            gl->set_depth(0.0f);
            const bool ok = gl->resolve_lit(fogged);
            std::vector<uint32_t> fog_px;
            gl->read_pixels(fog_px);
            int red[3], green[3];
            for (int i = 0; i < 3; ++i) {
                const uint32_t c = fog_px[static_cast<size_t>(50) * W + 52 + 100 * i];
                red[i] = channel(c, 2);
                green[i] = channel(c, 1);
            }
            std::printf("  fog: red %d %d %d, green %d %d %d at depths 0, 0.3, 0.9\n", red[0],
                        red[1], red[2], green[0], green[1], green[2]);
            check("a fogged frame resolves", ok, gl->error());
            check("fog leaves the world plane as painted",
                  std::abs(red[0] - 40) <= 2 && std::abs(green[0] - 160) <= 2);
            check("fog grows with depth",
                  red[2] > red[1] && red[1] > red[0] && green[2] < green[1] && green[1] < green[0]);
        }

        // A lamp lights the world, not the backdrop behind it: one paint at
        // depth 0 (the world plane) and at depth 0.3 (a near backdrop layer),
        // the same lamp over the middle of each. The layer gains less light.
        {
            lit::LitFrame lamp = neutral_frame(camera);
            lamp.ambient[0] = lamp.ambient[1] = lamp.ambient[2] = 0.2f;
            const int cx[2] = {52, 252}, cy = 52;  // swatch centres, screen pixels
            const auto draw = [&](bool lamps, std::vector<uint32_t>& out) {
                lamp.light_count = 0;
                if (lamps)
                    for (int i = 0; i < 2; ++i) {
                        const float s = static_cast<float>(Camera::DEFAULT_SCALE);
                        lamp.lights[lamp.light_count++] = lit::PointLight{
                            static_cast<float>(lamp.origin_x) + (cx[i] - lamp.screen_x) / s,
                            static_cast<float>(lamp.origin_y) + (cy - lamp.screen_y) / s,
                            1.5f,
                            1.5f,
                            1.5f,
                            12.0f,
                            0.0f};
                    }
                gl->begin_lit_frame();
                gl->set_fog(lamp);
                gl->set_blend(gfx::Blend::None);
                gl->set_draw_color(120, 120, 120, 255);
                const float depths[2] = {0.0f, 0.3f};
                for (int i = 0; i < 2; ++i) {
                    gl->set_depth(depths[i]);
                    gl->fill_rect(gfx::Rect{cx[i] - 32, cy - 32, 64, 64});
                }
                gl->set_depth(0.0f);
                const bool ok = gl->resolve_lit(lamp);
                gl->read_pixels(out);
                return ok;
            };
            std::vector<uint32_t> off_px, on_px;
            const bool ok = draw(false, off_px) && draw(true, on_px);
            double gain[2];
            // Beside the lamp, off its hot core, which is the lamp itself and not light it casts.
            for (int i = 0; i < 2; ++i)
                gain[i] = luma(on_px, W, cx[i] + 14, cy + 14, 12, 12) -
                          luma(off_px, W, cx[i] + 14, cy + 14, 12, 12);
            std::printf("  lamp: world gains %.1f luma, backdrop at depth 0.3 %.1f\n", gain[0],
                        gain[1]);
            check("a lamp-lit frame resolves", ok, gl->error());
            check("a lamp lights the world plane", gain[0] > 10.0);
            check("a lamp lights a backdrop layer less than the world",
                  gain[1] < gain[0] * 0.5 && gain[1] >= 0.0);
        }

        // Bloom only adds light: no pixel darker than without it, and the frame
        // brighter overall (a low threshold, so the fixture's sky blooms).
        {
            lit::LitFrame bloom = post_on;
            bloom.bloom_on = true;
            bloom.bloom_threshold = 0.2f;
            bloom.bloom_strength = 0.5f;
            std::vector<uint32_t> bloom_px;
            lit_draw(bloom, bloom_px);
            int darker = 0;
            for (size_t i = 0; i < bloom_px.size(); ++i)
                for (int k = 0; k < 3; ++k)
                    darker += channel(bloom_px[i], k) < channel(post_px[i], k) - 1 ? 1 : 0;
            const double with = luma(bloom_px, W, 0, 0, W, H);
            const double without = luma(post_px, W, 0, 0, W, H);
            std::printf("  bloom: luma %.2f (%.2f without), %d channels darker\n", with, without,
                        darker);
            check("bloom only adds light", darker == 0, std::to_string(darker));
            check("bloom adds some light", with > without + 0.5);
        }

        // Weather stops at solids: every pixel rain changes is above the first
        // cell in its column that rain cannot fall through (a solid, a powder
        // or a liquid's surface: material_look::stops_rain, written out below).
        {
            lit::LitFrame rain = neutral_frame(camera);
            rain.weather = 1;
            rain.weather_density = 1.0f;
            rain.weather_speed = 200.0f;
            rain.weather_angle_deg = 10.0f;
            rain.step = 1234;
            lit::LitFrame dry = neutral_frame(camera);
            std::vector<uint32_t> rain_px, dry_px;
            lit_draw(dry, dry_px);
            check("a rainy frame resolves", lit_draw(rain, rain_px), gl->error());
            std::vector<int> top(PADDED_W, PADDED_H);
            for (int x = 0; x < PADDED_W; ++x)
                for (int y = 0; y < PADDED_H; ++y) {
                    const Element e = grid.get_element(camera.view_x() + x, camera.view_y() + y);
                    if (e.type == ElementType::Sand || e.type == ElementType::Wall ||
                        e.type == ElementType::Water || e.type == ElementType::Oil) {
                        top[static_cast<size_t>(x)] = y;
                        break;
                    }
                }
            const float s = static_cast<float>(camera.scale());
            const float ox = -camera.frac_x() * s, oy = -camera.frac_y() * s;
            int wet = 0, below = 0;
            std::string where;
            for (int y = 0; y < H; ++y)
                for (int x = 0; x < W; ++x) {
                    const size_t i = static_cast<size_t>(y) * W + x;
                    if (rain_px[i] == dry_px[i]) continue;
                    ++wet;
                    const int cx =
                        static_cast<int>(std::floor((static_cast<float>(x) + 0.5f - ox) / s));
                    const float cy = (static_cast<float>(y) + 0.5f - oy) / s;
                    // A column with nothing solid in the pack's window is open as
                    // far as the frame knows (only the window is packed), so the
                    // rain may run on past the window's last row there.
                    if (cx >= 0 && cx < PADDED_W && top[static_cast<size_t>(cx)] < PADDED_H &&
                        cy >= static_cast<float>(top[static_cast<size_t>(cx)])) {
                        if (below++ == 0)
                            where = "first at pixel (" + std::to_string(x) + ", " +
                                    std::to_string(y) + "), cell column " + std::to_string(cx) +
                                    " row " + std::to_string(cy) + ", top " +
                                    std::to_string(top[static_cast<size_t>(cx)]) + ", dry " +
                                    std::to_string(dry_px[i] & 0xFFFFFFu) + " wet " +
                                    std::to_string(rain_px[i] & 0xFFFFFFu);
                    }
                }
            std::printf("  rain: %d pixels changed, %d of them below the ground\n", wet, below);
            check("rain is drawn", wet > 500, std::to_string(wet));
            check("weather stops at solids", below == 0, std::to_string(below) + "; " + where);

            // A roof above the window: none of the rain in those columns, and all of it
            // in the rest.
            std::vector<uint8_t> roofed(static_cast<size_t>(PADDED_W), uint8_t{0});
            for (int x = 0; x < PADDED_W; ++x)
                roofed[static_cast<size_t>(x)] = x >= 10 && x < PADDED_W / 2 ? 1 : 0;
            rain.roofed = roofed.data();
            rain.roofed_count = PADDED_W;
            std::vector<uint32_t> roof_px;
            check("a frame with a roof above it resolves", lit_draw(rain, roof_px), gl->error());
            int leaks = 0, lost = 0, kept_off = 0;
            for (int y = 0; y < H; ++y)
                for (int x = 0; x < W; ++x) {
                    const size_t i = static_cast<size_t>(y) * W + x;
                    const int cx =
                        static_cast<int>(std::floor((static_cast<float>(x) + 0.5f - ox) / s));
                    if (cx >= 10 && cx < PADDED_W / 2) {
                        leaks += roof_px[i] != dry_px[i] ? 1 : 0;
                        kept_off += rain_px[i] != dry_px[i] ? 1 : 0;
                    } else {
                        lost += roof_px[i] != rain_px[i] ? 1 : 0;
                    }
                }
            check("no rain is drawn under a roof above the view", leaks == 0 && kept_off > 100,
                  std::to_string(leaks) + " pixels, where " + std::to_string(kept_off) +
                      " were wet without it");
            check("...and beside it the rain is the same", lost == 0, std::to_string(lost));
        }

        // --- the cells' look (R4a/R4b: lit::CellLook, cells.frag u_look) ---
        //
        // A world of its own: a wall slab in the open and a pond with air above
        // it, drawn over a flat red "backdrop" -- red because neither wall nor
        // water has much of it, so red showing in the water is the backdrop
        // showing through. Each claim compares the same cells with the look off
        // and on, under a neutral light, so the per-cell colour jitter cancels.
        {
            Grid g(WORLD_W, WORLD_H, 7u);
            const int vx = camera.view_x(), vy = camera.view_y();
            // slab: 66 x 24 cells, so its interior is a whole tile (64) wide
            const int wx = vx + 1, wy = vy + 30;
            for (int x = wx; x < wx + 66; ++x)
                for (int y = wy; y < wy + 24; ++y) g.set_element(x, y, ElementType::Wall);
            const int px0 = vx + 75, py0 = vy + 30;  // pond: 30 x 10 cells, air above
            for (int x = px0; x < px0 + 30; ++x)
                for (int y = py0; y < py0 + 10; ++y) g.set_element(x, y, ElementType::Water);
            // A puff of steam and a pool of oil, apart from the rest.
            for (int x = vx + 80; x < vx + 90; ++x)
                for (int y = vy + 5; y < vy + 11; ++y) g.set_element(x, y, ElementType::Steam);
            for (int x = vx + 100; x < vx + 115; ++x)
                for (int y = vy + 50; y < vy + 56; ++y) g.set_element(x, y, ElementType::Oil);
            cell_pack::CellPack look_pack;
            look_pack.pack(g, vx, vy, PADDED_W, PADDED_H, {});
            gl->upload_cell_pack(look_pack.texels().data(), look_pack.width(), look_pack.height());
            gfx::Texture colour =
                gl->create_texture(PADDED_W, PADDED_H, gfx::Access::Streaming, gfx::Blend::Alpha);
            const gfx::Rect visible{0, 0, PADDED_W, PADDED_H};
            gl->update_texture(colour, &visible, g.get_pixels().data() + vy * WORLD_W + vx,
                               WORLD_W * static_cast<int>(sizeof(uint32_t)));
            gl->set_light_constants(dark_cells);

            const auto draw_look = [&](const lit::CellLook& look, std::vector<uint32_t>& out) {
                gl->set_cell_look(look);
                gl->begin_lit_frame();
                gl->set_blend(gfx::Blend::None);
                gl->set_draw_color(220, 40, 40, 255);
                gl->fill_rect(gfx::Rect{0, 0, W, H});
                const float s = static_cast<float>(Camera::DEFAULT_SCALE);
                gl->blit_cells(colour, gfx::FRect{0.0f, 0.0f, PADDED_W * s, PADDED_H * s});
                const bool ok = gl->resolve_lit(neutral_frame(camera));
                gl->read_pixels(out);
                return ok;
            };
            const auto red = [&](const std::vector<uint32_t>& px, int cx, int cy, int cw, int ch) {
                double sum = 0.0;
                const int s = Camera::DEFAULT_SCALE;
                for (int y = cy * s; y < (cy + ch) * s; ++y)
                    for (int x = cx * s; x < (cx + cw) * s; ++x)
                        sum += (px[static_cast<size_t>(y) * W + x] >> 16) & 0xFFu;
                return sum / (static_cast<double>(cw) * ch * s * s);
            };
            const auto cell_luma = [&](const std::vector<uint32_t>& px, int cx, int cy, int cw,
                                       int ch) {
                const int s = Camera::DEFAULT_SCALE;
                return luma(px, W, cx * s, cy * s, cw * s, ch * s);
            };

            lit::CellLook off;  // on = false: the plain blit
            lit::CellLook on;
            on.on = true;
            for (auto& t : on.tint) t[0] = t[1] = t[2] = 1.0f;
            on.origin_x = vx;
            on.origin_y = vy;
            const size_t WATER = static_cast<size_t>(ElementType::Water);
            const size_t WALL = static_cast<size_t>(ElementType::Wall);
            on.reflect[WATER] = 0.0f;  // the plain see-through, no mirror
            on.depth[WATER] = 0.7f;
            on.rim[WALL] = 0.5f;

            std::vector<uint32_t> off_px, on_px;
            check("a lit frame with the look off resolves", draw_look(off, off_px), gl->error());
            check("a lit frame with the look on resolves", draw_look(on, on_px), gl->error());

            // Water, two to four cells under its surface, away from the banks.
            const double water_off = red(off_px, 80, 32, 20, 3);
            const double water_on = red(on_px, 80, 32, 20, 3);
            std::printf("  water: red %.1f opaque, %.1f translucent (backdrop 220)\n", water_off,
                        water_on);
            check("water lets the backdrop through", water_on > water_off + 40.0);
            check("water still reads as water, not as the backdrop", water_on < 180.0);

            // Steam thins into soft puffs; oil stays an opaque dark film.
            const double steam_off = red(off_px, 82, 7, 6, 2), steam_on = red(on_px, 82, 7, 6, 2);
            const double oil_off = red(off_px, 102, 52, 10, 3), oil_on = red(on_px, 102, 52, 10, 3);
            std::printf("  steam: red %.1f off, %.1f on; oil: red %.1f off, %.1f on\n", steam_off,
                        steam_on, oil_off, oil_on);
            check("steam is translucent under the look",
                  std::abs(steam_on - 220.0) < std::abs(steam_off - 220.0) * 0.7);
            check("oil stays opaque under the look", oil_on < oil_off + 15.0);
            {
                lit::CellLook sheen = on;
                sheen.spec[static_cast<size_t>(ElementType::Oil)] = 0.8f;
                std::vector<uint32_t> sheen_px;
                draw_look(sheen, sheen_px);
                const double before = cell_luma(on_px, 100, 50, 15, 1);
                const double after = cell_luma(sheen_px, 100, 50, 15, 1);
                std::printf("  oil surface: luma %.1f plain, %.1f with sheen\n", before, after);
                check("oil's spec puts a sheen on its surface", after > before + 4.0);
            }

            // The slab's left edge (open to the air on its side) against its
            // interior, each relative to the same cells without the look.
            const double edge_gain = cell_luma(on_px, 1, 33, 1, 6) / cell_luma(off_px, 1, 33, 1, 6);
            const double inner_gain =
                cell_luma(on_px, 20, 35, 20, 10) / cell_luma(off_px, 20, 35, 20, 10);
            std::printf("  rim: edge x%.3f, interior x%.3f\n", edge_gain, inner_gain);
            check("a rim brightens an exposed edge", edge_gain > 1.05);
            check("a rim leaves the interior alone", std::abs(inner_gain - 1.0) < 0.01);

            // A tile on the wall moves single cells but not the material's mean.
            // The slab's interior is 64 x 22 cells; three draws with the
            // anchor moved 22 rows each time cover the tile's every row, which
            // also shows the tile follows the world origin it is given.
            lit::CellLook tex = on;
            tex.rim[WALL] = 0.0f;
            tex.strength[WALL] = 0.6f;
            tex.texture[WALL] = "materials_rock";
            std::vector<uint32_t> tex_px;
            double mean_off = 0.0, mean_tex = 0.0, worst = 0.0;
            for (int shift = 0; shift < 66; shift += 22) {
                tex.origin_y = vy + shift;
                check("a lit frame with a tile resolves", draw_look(tex, tex_px), gl->error());
                mean_off += cell_luma(off_px, 2, 31, 64, 22) / 3.0;
                mean_tex += cell_luma(tex_px, 2, 31, 64, 22) / 3.0;
                for (int cy = 31; cy < 53; ++cy)
                    for (int cx = 2; cx < 66; ++cx)
                        worst = std::max(worst, std::abs(cell_luma(tex_px, cx, cy, 1, 1) -
                                                         cell_luma(off_px, cx, cy, 1, 1)));
            }
            std::printf("  tile: mean luma %.2f untextured, %.2f textured, cells move up to %.1f\n",
                        mean_off, mean_tex, worst);
            check("a tile keeps the material's mean luminance",
                  std::abs(mean_tex - mean_off) < mean_off * 0.02);
            check("a tile changes single cells", worst > 3.0);

            // --- a loose body is the cells it is made of (body.frag) ---
            //
            // A 20 x 10 slab in the open, three ways: as cells; as a body over its
            // own slab_cells cells, as the game draws one; and that body turned.
            {
                constexpr int BW = 20, BH = 10, AT_X = 40, AT_Y = 30, ATLAS = 64;
                constexpr int S = Camera::DEFAULT_SCALE;
                const gfx::Rect src{3, 5, BW, BH};
                Grid solid(WORLD_W, WORLD_H, 9u);
                std::vector<frame::HiddenCell> slab_cells;
                std::vector<uint32_t> art(static_cast<size_t>(ATLAS) * ATLAS, 0u);
                std::vector<uint32_t> body_pack(art.size(), 0u);
                std::vector<uint32_t> without(static_cast<size_t>(PADDED_W) * PADDED_H, 0u);
                for (int y = 0; y < BH; ++y)
                    for (int x = 0; x < BW; ++x) {
                        const int gx = vx + AT_X + x, gy = vy + AT_Y + y;
                        solid.set_element(gx, gy, ElementType::Wall);
                        slab_cells.push_back({gy * WORLD_W + gx, 0u, ElementType::Empty});
                        uint32_t open = 0, bit = 1;
                        for (int dy = -1; dy <= 1; ++dy)
                            for (int dx = -1; dx <= 1; ++dx) {
                                if (dx == 0 && dy == 0) continue;
                                if (x + dx < 0 || y + dy < 0 || x + dx >= BW || y + dy >= BH)
                                    open |= bit;
                                bit <<= 1;
                            }
                        const size_t at =
                            static_cast<size_t>(src.y + y) * ATLAS + static_cast<size_t>(src.x + x);
                        art[at] = solid.get_pixels()[static_cast<size_t>(gy) * WORLD_W + gx];
                        body_pack[at] = cell_pack::texel(static_cast<uint32_t>(ElementType::Wall),
                                                         open, open, 20u);
                    }
                gfx::Texture atlas =
                    gl->create_texture(ATLAS, ATLAS, gfx::Access::Streaming, gfx::Blend::Alpha);
                gl->update_texture(atlas, nullptr, art.data(), ATLAS * 4);

                const gfx::FPoint centre{BW * S * 0.5f, BH * S * 0.5f};
                const gfx::FRect where_at{AT_X * S, AT_Y * S, BW * S, BH * S};
                cell_pack::CellPack slab_pack;
                std::vector<uint32_t> slab_texels;
                // The light the slab stands in, and how hot it is.
                lit::LitFrame slab_light = neutral_frame(camera);
                uint32_t degrees = 20u;
                const auto draw_slab = [&](const lit::CellLook& look, bool as_body, double angle,
                                           gfx::BodyBlit body, std::vector<uint32_t>& out) {
                    slab_pack.pack(solid, vx, vy, PADDED_W, PADDED_H,
                                   as_body ? slab_cells : std::vector<frame::HiddenCell>{});
                    slab_texels = slab_pack.texels();
                    // Under a body too: its hidden cells are as hot as it is, and
                    // must not glow through it.
                    for (int y = 0; y < BH; ++y)
                        for (int x = 0; x < BW; ++x) {
                            uint32_t& t =
                                slab_texels[static_cast<size_t>(AT_Y + y) * PADDED_W + AT_X + x];
                            t = (t & 0xFF00FFFFu) | (degrees << 16);
                        }
                    gl->upload_cell_pack(slab_texels.data(), slab_pack.width(), slab_pack.height());
                    if (as_body)
                        gl->update_texture(colour, nullptr, without.data(), PADDED_W * 4);
                    else
                        gl->update_texture(colour, &visible,
                                           solid.get_pixels().data() + vy * WORLD_W + vx,
                                           WORLD_W * 4);
                    gl->set_cell_look(look);
                    gl->begin_lit_frame();
                    gl->set_blend(gfx::Blend::None);
                    gl->set_draw_color(220, 40, 40, 255);
                    gl->fill_rect(gfx::Rect{0, 0, W, H});
                    gl->blit_cells(colour, gfx::FRect{0.0f, 0.0f, PADDED_W * S, PADDED_H * S});
                    if (as_body) gl->blit_body(atlas, src, where_at, angle, centre, body);
                    const bool ok = gl->resolve_lit(slab_light);
                    gl->read_pixels(out);
                    return ok;
                };
                // The largest difference of any channel of any pixel.
                const auto worst_of = [](const std::vector<uint32_t>& a,
                                         const std::vector<uint32_t>& b) {
                    int most = a.size() == b.size() ? 0 : 256;
                    for (size_t i = 0; i < a.size() && i < b.size(); ++i)
                        for (int sh = 0; sh < 24; sh += 8)
                            most = std::max(most, std::abs(static_cast<int>((a[i] >> sh) & 0xFFu) -
                                                           static_cast<int>((b[i] >> sh) & 0xFFu)));
                    return most;
                };

                lit::CellLook full = on;
                full.tint[WALL][0] = 0.8f;
                full.strength[WALL] = 0.6f;
                full.texture[WALL] = "materials_rock";
                full.sun_dir[0] = -1.0f;  // the sun off to the right
                full.sun_dir[1] = 0.0f;
                const gfx::BodyBlit home{vx + AT_X, vy + AT_Y, 0.0f};

                std::vector<uint32_t> as_cells, as_body, plain;
                check("a slab of cells resolves", draw_slab(full, false, 0.0, home, as_cells));
                check("a slab as a body resolves", draw_slab(full, true, 0.0, home, as_body));
                // Before it is a body of the pack's size it is the plain sprite.
                check("without a body pack a body is the plain blit",
                      worst_of(as_cells, as_body) > 8);
                gl->upload_body_pack(ATLAS, ATLAS, gfx::Rect{0, 0, ATLAS, ATLAS}, body_pack.data(),
                                     ATLAS * 4);
                draw_slab(full, true, 0.0, home, as_body);
                const int level = worst_of(as_cells, as_body);
                // At rest the world's tile is what shows, wherever it came from.
                draw_slab(full, true, 0.0, gfx::BodyBlit{vx + 7, vy + 11, 1.0f}, as_body);
                const int rest = worst_of(as_cells, as_body);
                draw_slab(full, true, 0.0, gfx::BodyBlit{vx + 7, vy + 11, 0.0f}, as_body);
                const int moved = worst_of(as_cells, as_body);
                std::printf("  body: off its cells by %d loose, %d at rest, %d from another home\n",
                            level, rest, moved);
                check("a body just broken off is the cells it was", level <= 1);
                check("a body about to settle is the cells it will be", rest <= 1);
                check("a body carries the tile from where it broke off", moved > 8);

                // Turned a quarter clockwise, about its centre: 10 x 20 cells, and
                // texel (x, y) at cell (BH - 1 - y, x) of it.
                constexpr int TURNED_X = AT_X + (BW - BH) / 2, TURNED_Y = AT_Y - (BW - BH) / 2;
                lit::CellLook no_rim = full;
                no_rim.rim[WALL] = 0.0f;
                std::vector<uint32_t> turned, turned_flat, level_flat;
                draw_slab(full, true, 90.0, home, turned);
                draw_slab(no_rim, true, 90.0, home, turned_flat);
                draw_slab(no_rim, true, 0.0, home, level_flat);
                double tile_off = 0.0;
                for (int y = 0; y < BH; ++y)
                    for (int x = 0; x < BW; ++x)
                        tile_off = std::max(
                            tile_off, std::abs(cell_luma(level_flat, AT_X + x, AT_Y + y, 1, 1) -
                                               cell_luma(turned_flat, TURNED_X + BH - 1 - y,
                                                         TURNED_Y + x, 1, 1)));
                const auto gain = [&](int cx) {
                    return cell_luma(turned, TURNED_X + cx, TURNED_Y + 2, 1, BW - 4) /
                           cell_luma(turned_flat, TURNED_X + cx, TURNED_Y + 2, 1, BW - 4);
                };
                const double right = gain(BH - 1), left = gain(0), inside = gain(BH / 2);
                std::printf("  turned: tile off by %.2f, rim x%.3f right, x%.3f left, x%.3f in\n",
                            tile_off, right, left, inside);
                check("the tile turns with the body", tile_off <= 1.0);
                // The right side was the top, whose baked lip takes 0.4 of a rim, so
                // the fair comparison is the same edge under the sun from the left.
                full.sun_dir[0] = 1.0f;
                draw_slab(full, true, 90.0, home, turned);
                const double right_away = gain(BH - 1), left_lit = gain(0);
                check("a turned body's rim is on the side of the sun",
                      right > right_away + 0.04 && left_lit > left + 0.1 && left_lit > right_away,
                      std::to_string(left_lit) + " left, " + std::to_string(right_away) +
                          " right with the sun on the left");
                check("a turned body's inside has no rim", std::abs(inside - 1.0) < 0.01);

                // Outside the look -- a lit frame with it off, and a legacy frame
                // with it on -- a body is the plain turned blit, to the bit.
                const auto both_ways = [&](bool lit_frame, const lit::CellLook& look) {
                    std::vector<uint32_t> ways[2];
                    for (int k = 0; k < 2; ++k) {
                        gl->set_cell_look(look);
                        if (lit_frame) gl->begin_lit_frame();
                        gl->set_blend(gfx::Blend::None);
                        gl->set_draw_color(220, 40, 40, 255);
                        gl->fill_rect(gfx::Rect{0, 0, W, H});
                        if (k == 0)
                            gl->blit_body(atlas, src, where_at, 27.0, centre, home);
                        else
                            gl->blit_ex(atlas, &src, where_at, 27.0, &centre, gfx::Flip::None);
                        if (lit_frame) gl->resolve_lit(neutral_frame(camera));
                        gl->read_pixels(ways[k]);
                    }
                    return worst_of(ways[0], ways[1]);
                };
                check("a legacy frame's body is the plain blit", both_ways(false, full) == 0);
                check("a body with the look off is the plain blit", both_ways(true, off) == 0);

                // And F5 leaves the new program fit to draw with.
                check("the shaders reload after a body", gl->reload_shaders(), gl->error());
                full.sun_dir[0] = -1.0f;
                draw_slab(full, true, 0.0, home, as_body);
                check("a body is still its cells after a reload", worst_of(as_cells, as_body) <= 1);

                // --- the glow of a hot solid (material.glsl, heat_glow) ---
                //
                // The same slab as wood and as charcoal, at a given heat, standing
                // and loose.
                const auto make_slab = [&](ElementType type, uint32_t heat) {
                    degrees = heat;
                    for (int y = 0; y < BH; ++y)
                        for (int x = 0; x < BW; ++x) {
                            const int gx = vx + AT_X + x, gy = vy + AT_Y + y;
                            solid.set_element(gx, gy, type);
                            const size_t at = static_cast<size_t>(src.y + y) * ATLAS +
                                              static_cast<size_t>(src.x + x);
                            art[at] = solid.get_pixels()[static_cast<size_t>(gy) * WORLD_W + gx];
                            body_pack[at] = (body_pack[at] & 0x00FFFF00u) |
                                            static_cast<uint32_t>(type) | (heat << 24);
                        }
                    gl->update_texture(atlas, nullptr, art.data(), ATLAS * 4);
                    gl->upload_body_pack(ATLAS, ATLAS, gfx::Rect{0, 0, ATLAS, ATLAS},
                                         body_pack.data(), ATLAS * 4);
                };
                const size_t WOOD = static_cast<size_t>(ElementType::Wood);
                const size_t CHARRED = static_cast<size_t>(ElementType::Charred);
                full.texture[WOOD] = "materials_wood";
                full.texture[CHARRED] = "materials_charred";
                full.strength[WOOD] = full.strength[CHARRED] = 0.6f;
                full.rim[WOOD] = full.rim[CHARRED] = 0.3f;
                lit::LitFrame night = slab_light;
                for (float& a : night.ambient) a = 0.0f;
                lit::LightConstants no_glow = dark_cells;
                for (auto& c : no_glow.glow) c[0] = c[1] = c[2] = 0.0f;
                const lit::LitFrame day = slab_light;
                const auto slab_red = [&](const std::vector<uint32_t>& px) {
                    return red(px, AT_X, AT_Y, BW, BH);
                };

                std::vector<uint32_t> cold, hot, dark;
                make_slab(ElementType::Wood, 20u);
                draw_slab(full, false, 0.0, home, cold);
                gl->set_light_constants(no_glow);
                draw_slab(full, false, 0.0, home, dark);
                check("cold wood has no glow at all", worst_of(cold, dark) == 0);
                gl->set_light_constants(dark_cells);
                make_slab(ElementType::Wood, 130u);
                draw_slab(full, false, 0.0, home, hot);
                std::printf("  wood: red %.1f at 20 degrees, %.1f at 130\n", slab_red(cold),
                            slab_red(hot));
                check("wood reddens before it catches", slab_red(hot) > slab_red(cold) + 15.0);
                draw_slab(off, false, 0.0, home, hot);
                make_slab(ElementType::Wood, 20u);
                draw_slab(off, false, 0.0, home, cold);
                check("with the look off heat does not show", worst_of(cold, hot) == 0);

                // At night a glow is all there is to see: every cell of hot wood,
                // and of charcoal the cracks, with a trace on its face.
                slab_light = night;
                draw_slab(full, false, 0.0, home, dark);
                make_slab(ElementType::Wood, 130u);
                draw_slab(full, false, 0.0, home, hot);
                check("cold wood is black at night and hot wood is not",
                      slab_red(dark) < 1.0 && slab_red(hot) > 40.0,
                      std::to_string(slab_red(dark)) + " and " + std::to_string(slab_red(hot)));
                make_slab(ElementType::Charred, 240u);
                draw_slab(full, false, 0.0, home, hot);
                int cracks = 0;
                double crack_red = 0.0, face_red = 0.0;
                for (int y = 0; y < BH; ++y)
                    for (int x = 0; x < BW; ++x) {
                        const double r = red(hot, AT_X + x, AT_Y + y, 1, 1);
                        if (r > 120.0) ++cracks;
                        (r > 120.0 ? crack_red : face_red) += r;
                    }
                crack_red /= std::max(cracks, 1);
                face_red /= std::max(BW * BH - cracks, 1);
                std::printf("  charcoal: %d of %d cells are cracks, red %.1f against %.1f\n",
                            cracks, BW * BH, crack_red, face_red);
                check("charcoal glows in its cracks and barely on its face",
                      cracks > 10 && cracks < BW * BH / 2 && crack_red > 3.0 * face_red);

                // Breaking off and settling, by day and by night: no jump in either.
                int apart = 0;
                for (const lit::LitFrame& under : {day, night})
                    for (const ElementType type : {ElementType::Wood, ElementType::Charred}) {
                        slab_light = under;
                        make_slab(type, type == ElementType::Wood ? 120u : 225u);
                        draw_slab(full, false, 0.0, home, as_cells);
                        draw_slab(full, true, 0.0, home, as_body);
                        apart = std::max(apart, worst_of(as_cells, as_body));
                        draw_slab(full, true, 0.0, gfx::BodyBlit{vx + 7, vy + 11, 1.0f}, as_body);
                        apart = std::max(apart, worst_of(as_cells, as_body));
                    }
                std::printf("  hot body: off its cells by %d at most, loose or at rest\n", apart);
                check("a hot piece glows as the cells it was and will be", apart <= 1);
                gl->destroy_texture(atlas);
            }

            // Left on: the legacy frame below must not see it (the look applies
            // only inside a lit frame), and that check proves it.
            gl->set_cell_look(on);
            gl->destroy_texture(colour);
            gl->upload_cell_pack(pack.texels().data(), pack.width(), pack.height());
        }

        // And a legacy frame after all that is still the SDL frame.
        gl->set_light_constants(real);
        on_sdl.draw(sdl, true);
        on_gl.draw(*gl, true);
        gl->read_pixels(gl_px);
        check_parity("a legacy frame after lit frames still matches", surface, gl_px);

        on_sdl.release(sdl);
        on_gl.release(*gl);
    }
    SDL_DestroyRenderer(renderer);
    SDL_FreeSurface(surface);
    gl.reset();
    SDL_DestroyWindow(window);
    SDL_Quit();
    return report();
}
