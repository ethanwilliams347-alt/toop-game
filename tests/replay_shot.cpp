// One true frame, saved as a BMP: the world, the player, enemies, loose bodies,
// props and the HUD, drawn by the game's own shell::WorldView after a number of
// steps taken by the game's own Session -- so a change can be looked at, before
// and after, without a human playing to the spot.
//
//     build/Release/replay_shot bg_tarn tarn.bmp
//     build/Release/replay_shot tests/fixtures/replay_tarn.rec fight.bmp step=240
//     build/Release/replay_shot bg_tarn night.bmp mood=bg_tarn/bg_tarn_noir_mood.txt
//     build/Release/replay_shot bg_tarn tarn.bmp 3440x1440 view=120,140 step=60 hud=off
//
// The first argument is a scene from assets/scenes.txt, stepped with nothing
// pressed, or a session log (*.rec), stepped with what was. Options, any order,
// after the two required arguments:
//   WxH          the window (default 1920x1080), framed at the scene's scale=
//   step=N       steps before the shot; steps=N is the same (default: none for a
//                scene, all of them for a log)
//   mood=<path>  a *_mood.txt under assets/ instead of the scene's own, or
//                `legacy` for the CPU light and no mood. The look only: rain and
//                wind are the scene's, so the night mood on bg_tarn is a dry night,
//                and the rain is in bg_tarn_noir
//   view=X,Y     the camera's top-left world cell, clamped to the world
//   view=stand   the middle of the world, at the height the player starts at
//                (default: following the player, as the game does)
//   hud=off      the world alone
//   shake=off    the view where the camera is, for comparing two steps
//
// Every number in the picture comes from the step count -- the clock that drifts
// the clouds is steps at 60 a second, and the frame rate reads a fixed 60 -- so
// the same command writes the same bytes. Two things can differ from the frame a
// player saw at that step: a log does not say which way the figure faced before
// its first key, nor how many steps the game had taken before the recording
// began, which is the phase of the water.
//
// GL in a hidden window, so it needs a GL 3.3 driver; it exits 1 without one. Not
// an add_test(): it asserts nothing, and what it produces is for a person to
// judge. Run from the repo root, so assets/ resolves.
#define SDL_MAIN_HANDLED
#include <SDL.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

#include "game/input_log.h"
#include "game/replay.h"
#include "game/session.h"
#include "gpu/gl_canvas.h"
#include "render/light.h"
#include "render/mood.h"
#include "shell/shell.h"
#include "shell/world_view.h"

namespace {

// Draws per shot. The GPU timings printed are then a warm frame's -- the first
// pays for target allocation and shader warm-up -- and the image saved is the
// last, identical to the first.
constexpr int FRAMES = 4;

constexpr int SHOWN_FPS = 60;

struct Options {
    std::string source, out;
    int w = 1920, h = 1080;
    long step = -1;  // -1: the source's own default
    std::string mood;
    bool mood_given = false;
    enum class View { Player, At, Stand } view = View::Player;
    long view_x = 0, view_y = 0;
    bool hud = true;
    bool shake = true;
};

bool whole(const char* text, char end_char, long& value, const char** rest) {
    char* end = nullptr;
    value = std::strtol(text, &end, 10);
    *rest = end + 1;
    return end != text && *end == end_char;
}

bool parse_pair(const char* text, char sep, long& a, long& b) {
    const char* rest = nullptr;
    return whole(text, sep, a, &rest) && whole(rest, '\0', b, &rest);
}

bool parse(int argc, char** argv, Options& o) {
    if (argc < 3) return false;
    o.source = argv[1];
    o.out = argv[2];
    for (int i = 3; i < argc; ++i) {
        const std::string a = argv[i];
        const std::string value = a.substr(a.find('=') + 1);
        const char* rest = nullptr;
        long w = 0, h = 0;
        if (a.compare(0, 5, "mood=") == 0) {
            o.mood = value;
            o.mood_given = true;
        } else if (a == "view=stand") {
            o.view = Options::View::Stand;
        } else if (a.compare(0, 5, "view=") == 0 &&
                   parse_pair(value.c_str(), ',', o.view_x, o.view_y)) {
            o.view = Options::View::At;
        } else if ((a.compare(0, 5, "step=") == 0 || a.compare(0, 6, "steps=") == 0) &&
                   whole(value.c_str(), '\0', o.step, &rest) && o.step >= 0) {
        } else if (a == "hud=off") {
            o.hud = false;
        } else if (a == "shake=off") {
            o.shake = false;
        } else if (parse_pair(a.c_str(), 'x', w, h) && w > 0 && h > 0) {
            o.w = static_cast<int>(w);
            o.h = static_cast<int>(h);
        } else {
            std::fprintf(stderr, "unknown option '%s'\n", a.c_str());
            return false;
        }
    }
    return true;
}

int shoot(const Options& o, gpu::GlCanvas& gl, const DisplayMode& size) {
    const bool is_log =
        o.source.size() > 4 && o.source.compare(o.source.size() - 4, 4, ".rec") == 0;
    std::string why;
    input_log::Log log;
    if (is_log && !input_log::read(o.source.c_str(), log, &why)) {
        std::fprintf(stderr, "%s\n", why.c_str());
        return 1;
    }
    replay::World world;
    if (!replay::load(is_log ? log.header.scene : o.source, "assets/", world, why)) {
        std::fprintf(stderr, "%s\n", why.c_str());
        return 1;
    }
    const long steps = o.step >= 0 ? o.step : static_cast<long>(log.steps.size());
    if (is_log && steps > static_cast<long>(log.steps.size())) {
        std::fprintf(stderr, "%s has %d steps, not %ld\n", o.source.c_str(),
                     static_cast<int>(log.steps.size()), steps);
        return 1;
    }

    shell::WorldView view(gl, &gl);
    if (!view.resize(size)) return 1;
    // replay::load resolves against the scene's own scale, having no view to
    // compare it with; this view starts at the default.
    world.size.scale_changed = world.size.scale != view.scale();
    view.enter_scene(world.def, world.size);
    if (o.mood_given) {
        const mood::Mood m =
            o.mood == "legacy" ? mood::legacy() : mood::load_for_scene(o.mood, "assets/", &why);
        if (!why.empty()) {
            std::fprintf(stderr, "%s\n", why.c_str());
            return 1;
        }
        view.set_mood(m);
    }

    // On the heap: a Session holds two entity pools by value.
    const auto session =
        std::make_unique<Session>(is_log ? log.header.seed : uint64_t{Grid::DEFAULT_SEED});
    if (!is_log) {
        session->start(world.size, world.def, world.loaded.scene, world.loaded.level);
    } else if (!replay::start(*session, world, log.header)) {
        std::fprintf(stderr, "scene '%s' no longer starts as it did when %s was recorded\n",
                     log.header.scene.c_str(), o.source.c_str());
        return 1;
    }
    view.plant_props(world.def, session->run().grid);
    const int start_y = session->run().player.center_y();

    Input last;
    last.brush_size = 3;  // what the game starts with; for the readout
    for (long i = 0; i < steps; ++i) {
        if (is_log) last = log.steps[static_cast<size_t>(i)];
        view.face(last);
        session->replay(last);
        // Felt from the player wherever the shot is taken from: the camera is not
        // aimed until the last step is done.
        view.after_step(*session, true);
    }

    view.set_shake(o.shake ? 1.0f : 0.0f);
    const Run& run = session->run();
    Camera& camera = view.camera();
    if (o.view == Options::View::At)
        camera.follow(static_cast<float>(o.view_x) + static_cast<float>(view.padded_w()) / 2.0f,
                      static_cast<float>(o.view_y) +
                          static_cast<float>(view.padded_h()) * Camera::VERTICAL_ANCHOR,
                      view.padded_w(), view.padded_h(), session->world_w(), session->world_h());
    else if (o.view == Options::View::Stand)
        camera.follow(static_cast<float>(session->world_w()) / 2.0f, static_cast<float>(start_y),
                      view.padded_w(), view.padded_h(), session->world_w(), session->world_h());

    const float time_s = static_cast<float>(static_cast<double>(steps) * Run::FIXED_DT);
    int code = 0;
    for (int k = 0; k < FRAMES; ++k) {
        // Alpha 1: the state the last step left, which is what a paused game shows.
        if (!view.draw_world(*session, 1.0f, time_s, o.view == Options::View::Player)) code = 1;
        if (!o.hud) continue;
        shell::Hud hud;
        // The reticle where the recorded cursor was. With nothing recorded there is
        // no cursor, and a made-up one would be read as part of the look.
        hud.show_reticle = is_log && steps > 0;
        hud.cursor_x = last.cursor_x;
        hud.cursor_y = last.cursor_y;
        hud.mouse_x = static_cast<int>(camera.world_to_screen_x(static_cast<float>(last.cursor_x)));
        hud.mouse_y = static_cast<int>(camera.world_to_screen_y(static_cast<float>(last.cursor_y)));
        hud.brush = last.brush_type;
        hud.brush_size = last.brush_size;
        hud.fps = SHOWN_FPS;
        hud.run_over = run.outcome() != Run::Outcome::Playing;
        view.draw_hud(*session, hud);
    }

    if (view.lit()) {
        float ms[gpu::Pipeline::TIMER_COUNT];
        gl.gpu_ms(ms, true);
        float total = 0.0f;
        std::printf("gpu ms at %dx%d:", gl.target_w(), gl.target_h());
        for (int t = 0; t < gpu::Pipeline::TIMER_COUNT; ++t) {
            std::printf(" %s %.3f", gpu::Pipeline::timer_name(t), static_cast<double>(ms[t]));
            total += ms[t];
        }
        std::printf("  total %.3f\n", static_cast<double>(total));
    }
    if (!shell::save_frame_bmp(gl, o.out.c_str())) return 1;
    std::printf("%s: scene %s, step %ld, %s light, view (%d, %d), %dx%d\n", o.out.c_str(),
                world.def.name.c_str(), steps, view.lit() ? "multiply" : "legacy", camera.view_x(),
                camera.view_y(), gl.target_w(), gl.target_h());
    return code;
}

}  // namespace

int main(int argc, char** argv) {
    Options o;
    if (!parse(argc, argv, o)) {
        std::fprintf(
            stderr,
            "usage: replay_shot <scene|log.rec> <out.bmp> [WxH] [step=N] [hud=off] [shake=off]\n"
            "                   [view=X,Y|view=stand] [mood=<path>|mood=legacy]\n"
            "mood= changes the look only; rain and wind come from the scene's row\n");
        return 2;
    }

    // As the game does, so that WxH is pixels whatever the desktop's scaling.
    SDL_SetHint(SDL_HINT_WINDOWS_DPI_AWARENESS, "permonitorv2");
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        std::fprintf(stderr, "no video: %s\n", SDL_GetError());
        return 1;
    }
    gpu::GlCanvas::set_window_attributes();
    SDL_Window* window =
        SDL_CreateWindow("replay_shot", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, o.w, o.h,
                         SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN | SDL_WINDOW_ALLOW_HIGHDPI);
    std::string why;
    std::unique_ptr<gpu::GlCanvas> gl =
        window ? gpu::GlCanvas::create(window, "assets/shaders", false, why) : nullptr;
    int code = 1;
    if (!gl) {
        std::fprintf(stderr, "no GL renderer: %s\n", window ? why.c_str() : SDL_GetError());
    } else {
        DisplayMode size{0, 0};
        SDL_GL_GetDrawableSize(window, &size.window_w, &size.window_h);
        if (size != DisplayMode{o.w, o.h}) {
            // A shot at another size is not the one asked for, and two of them
            // would be compared as if they were.
            std::fprintf(stderr, "asked for %dx%d, and the window system gave %dx%d\n", o.w, o.h,
                         size.window_w, size.window_h);
        } else {
            gl->set_light_constants(LightField::gpu_constants());
            code = shoot(o, *gl, size);
        }
    }
    gl.reset();  // before its window
    if (window) SDL_DestroyWindow(window);
    SDL_Quit();
    return code;
}
