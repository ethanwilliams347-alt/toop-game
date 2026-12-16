// The game: the frame loop, the input pump, and the wiring between the parts
// that do the work. The parts that live elsewhere, each with its own suite:
//
//   game/session.h      one fixed step, and the recording of it (replay_test)
//   game/level.h        putting a world together for a scene (headless; level_test)
//   present/present.h   what the frame shows, from a const Run (present_test)
//   shell/shell.h       render targets, display modes, textures from assets
//   render/frame.h      the world layers, in order (golden_frame_test)
//
// The SDL event switch is still here. It is dispatch to state this function owns
// -- the menu, the debug keys, the scene index -- and moving it
// behind a function would mean handing all of that over by reference, which is
// the lambda soup in another file. Its decisions are already in
// game/settings_menu.h and game/debug_view.h, which have suites.
#include <SDL.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <random>
#include <string>
#include <vector>
#include "game/boot.h"
#include "game/camera.h"
#include "game/debug_view.h"
#include "game/display.h"
#include "game/level.h"
#include "game/pacer.h"
#include "game/run.h"
#include "game/scene_activation.h"
#include "game/session.h"
#include "game/settings_menu.h"
#include "render/backdrop_set.h"
#include "render/cell_pack.h"
#include "render/frame.h"
#include "render/light.h"
#include "render/mood.h"
#include "render/overlay.h"
#include "render/player_anim.h"
#include "gpu/gl_canvas.h"
#include "present/present.h"
#include "scene/level_files.h"
#include "scene/scene.h"
#include "scene/scene_list.h"
#include "scene/sprites.h"
#include "shell/shell.h"
#include "shell/world_view.h"
#include "ui/text.h"
#include "ui/hotbar.h"

// The world's size, the objective column and the terrain scans that plant
// things on the ground live in game/boot.h, which is SDL-free and has a suite.
// What is left in this file is the SDL half: a window, a renderer, textures, the
// pump and the draw. Aliased here because the lines below read better as
// GRID_WIDTH than as a qualified name.
constexpr int GRID_WIDTH = boot::GRID_WIDTH;
constexpr int GRID_HEIGHT = boot::GRID_HEIGHT;

// The cell blit (render/frame.cpp) stretches the whole viewport-sized texture
// across the whole window. The texture is the padded viewport and the window is
// exactly the scale times that, so the blit is 1:1 whatever size the world and
// the window are.
//
// Camera owns every screen-to-world and world-to-screen conversion and the
// viewport's position in the world, so mouse and render coordinates are correct
// at any grid size and any camera offset. The texture is sized to the viewport
// rather than to the whole grid, so upload cost does not scale with world size.

// Ask hybrid-graphics laptops for the discrete GPU. The drivers look for these
// two names exported from the executable itself, so they are here and not in
// src/gpu/; they also steer the SDL renderer's Direct3D device, which is wanted.
#ifdef _WIN32
extern "C" {
__declspec(dllexport) unsigned long NvOptimusEnablement = 1;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
}
#endif

int main(int argc, char* argv[]) {
    // Everything settings.txt says (game/display.h has the format). The renderer
    // can be overridden for this run by --renderer=gl|sdl; the override is not
    // saved, and the menu goes on showing the stored choice.
    const DisplaySettings stored = load_settings();
    RendererChoice renderer_choice = stored.renderer;
    for (int i = 1; i < argc; ++i) {
        if (std::strncmp(argv[i], "--renderer=", 11) == 0 &&
            !parse_renderer_choice(argv[i] + 11, renderer_choice))
            std::fprintf(stderr, "Ignoring %s: expected --renderer=gl or --renderer=sdl.\n",
                         argv[i]);
    }

    // Per-monitor DPI awareness, and before SDL_Init because Windows fixes a
    // process's awareness the first time it is asked, which SDL does during
    // init. Without it, a process on a desktop scaled to 125% is told a
    // 3440x1440 monitor is 2752x1152, and whatever window it opens is stretched
    // back up by the compositor, blurring every cell edge. With it, every size
    // the game sees is the monitor's own pixels.
    SDL_SetHint(SDL_HINT_WINDOWS_DPI_AWARENESS, "permonitorv2");

    if (SDL_Init(SDL_INIT_VIDEO) < 0) {
        std::fprintf(stderr, "SDL could not initialize! SDL_Error: %s\n", SDL_GetError());
        return 1;
    }

    // The window and its backend, GL or SDL (shell::open_display falls back from
    // GL to SDL on its own), hidden until it is in its mode. Everything below
    // draws, and makes and fills textures, through `canvas` (render/canvas.h) and
    // never asks which it is, apart from the GL-only debug keys, which go through
    // display.gl.
    shell::Display display;
    if (!shell::open_display(renderer_choice, stored.vsync, display)) {
        SDL_Quit();
        return 1;
    }
    SDL_Window* window = display.window;
    gfx::Canvas& canvas = *display.canvas;
    // Which backend is actually drawing, which the stored choice is not always:
    // an override on the command line, or GL that fell back.
    const RendererChoice running_renderer = display.gl ? RendererChoice::Gl : RendererChoice::Sdl;
    // The GL light pass propagates with the CPU LightField's own numbers.
    if (display.gl) display.gl->set_light_constants(LightField::gpu_constants());

    // How the window is shown. shell::screen_options asks the display the hidden
    // window is on what it offers -- measured with the window's own title bar,
    // which is why the window exists first -- and choose_start decides. The
    // deciding is the half with the wrong answers in it -- a stored size that no
    // longer fits, a fullscreen mode the monitor no longer has, a desktop smaller
    // than every window size -- and it is in boot_test rather than in a checklist
    // step nobody can run without two monitors.
    //
    // `offered` is asked again whenever the menu opens, because by then the
    // window may be on a different display.
    ScreenOptions offered = shell::screen_options(window);
    const StartChoice start = choose_start(stored, offered);
    // Printed for the same reason the seed is: a size chosen by a fallback path
    // is invisible otherwise, and "it opened smaller than I asked for" is not
    // something a player can debug from the window alone.
    switch (start.why) {
        case StartChoice::Why::NothingFits:
            std::fprintf(stderr, "No window size fits this desktop; opening at %dx%d anyway.\n",
                         start.settings.size.window_w, start.settings.size.window_h);
            break;
        case StartChoice::Why::StoredTooBig:
            std::fprintf(stderr, "Stored size %dx%d does not fit this display; opening at %dx%d.\n",
                         stored.size.window_w, stored.size.window_h, start.settings.size.window_w,
                         start.settings.size.window_h);
            break;
        case StartChoice::Why::NotAMode:
            std::fprintf(
                stderr,
                "Stored fullscreen size %dx%d is not a mode of this display; using %dx%d.\n",
                stored.size.window_w, stored.size.window_h, start.settings.size.window_w,
                start.settings.size.window_h);
            break;
        case StartChoice::Why::DesktopWindow:
            std::printf("Stored window %dx%d is the whole desktop; opening borderless.\n",
                        stored.size.window_w, stored.size.window_h);
            break;
        case StartChoice::Why::Stored:
        case StartChoice::Why::Largest: break;
    }
    // What the window is showing now. The settings menu reads it on opening and
    // apply_display, below, is the only thing that changes it after this --
    // show_display writes into it only when the display refuses the mode and
    // the window opens windowed instead.
    DisplaySettings in_effect = start.settings;
    shell::show_display(display, in_effect, offered);

    // Everything the world is drawn with (shell/world_view.h), drawn at the
    // backend's output in physical pixels. Read back from the window rather than
    // taken from in_effect, because the window system has the last word -- a
    // fullscreen mode lands on the nearest one the monitor has -- and the frame has
    // to be the size it actually got.
    //
    // Behind a pointer only so that it can go before the display does, below.
    auto view_owner = std::make_unique<shell::WorldView>(canvas, display.gl);
    shell::WorldView& view = *view_owner;
    // Here a failure is fatal, unlike in the menu: there is no earlier size to
    // fall back to.
    if (!view.resize(shell::output_size(display))) {
        view_owner.reset();
        shell::close_display(display);
        SDL_Quit();
        return 1;
    }

    // With the desktop's size beside it, in pixels, because which sizes fit is
    // decided against that number and a DPI-unaware build would see a smaller one.
    std::printf("Display: %s %dx%d on a %dx%d desktop (%dx%d cells at %dx), vsync %s\n",
                window_mode_name(in_effect.window), view.mode().window_w, view.mode().window_h,
                offered.desktop.window_w, offered.desktop.window_h, view.mode().viewport_w(view.scale()),
                view.mode().viewport_h(view.scale()), view.scale(), in_effect.vsync ? "on" : "off");

    // A failed lit frame is reported once, not sixty times a second.
    bool lit_failure_reported = false;

    // Scratch for the cell upload when the window reaches past the grid. Resized
    // at the upload site rather than here, because the display mode can change
    // under a running scene.
    std::vector<uint32_t> cell_window;
    // The same window as per-cell material data, for cells.frag. GL only: the SDL
    // renderer has no shader to read it, so packing it there is wasted work.
    cell_pack::CellPack cell_material;

    // The player sheet, from tools/player_sheet.py. Colour-keyed like the props,
    // and like them one BMP pixel is one world cell. Every number about the
    // sheet's layout comes from the generated header rather than being retyped
    // here.
    //
    // The sprite is deliberately larger than the collision box, and the generated
    // offsets are the whole of that decoupling: the box stays the size every
    // movement constant is tuned to, and the larger frame is drawn anchored to the
    // box's bottom-centre, so the head overhangs upward into space that collides
    // with nothing and the sleeves hang outside the box's width. A sleeve visually
    // overlapping a wall is correct: it is art, not body.
    //
    // The aiming arm is not drawn, which is why nothing here reads a hotspot.
    // Bringing it back costs the hotspot image and a rotate-about-the-shoulder
    // draw.
    //
    // The path is a manifest lookup and the layout is not. Which BMP this is can
    // be changed from the command line (tools/load_sprite.py); how many frames it
    // holds and what they mean cannot, because that is the animation table in
    // tools/player_sheet.py and the header it generates. So the one thing worth
    // checking here is that the image fits the layout the code is compiled
    // against -- a sheet with the wrong frame size loads fine and draws fine, it
    // just draws the wrong rectangles.
    const std::string player_sheet_path = view.sprites().path_for(PLAYER_SHEET_KEY, PLAYER_SHEET_FILE);
    gfx::Texture player_tex = shell::load_art_texture(canvas, player_sheet_path.c_str(), true);
    if (player_tex) {
        const int sheet_w = player_tex.w, sheet_h = player_tex.h;
        const int need_w = player_sprite::SHEET_COLS * player_sprite::FRAME_W;
        const int need_h = player_sprite::SHEET_ROWS * player_sprite::FRAME_H;
        if (sheet_w != need_w || sheet_h != need_h) {
            std::fprintf(stderr,
                         "WARNING: %s is %dx%d, but the animation table expects %dx%d "
                         "(%d cols x %d rows of %dx%d).\n",
                         player_sheet_path.c_str(), sheet_w, sheet_h, need_w, need_h,
                         player_sprite::SHEET_COLS, player_sprite::SHEET_ROWS,
                         player_sprite::FRAME_W, player_sprite::FRAME_H);
            std::fprintf(stderr,
                         "         The figure will draw sliced. Either the sheet is the "
                         "wrong art, or ANIMATIONS in tools/player_sheet.py needs "
                         "updating and --header re-running.\n");
        }
    }
    player_anim::State anim_state;

    // The enemies' bodies, painted every frame by present::paint_enemies into a
    // buffer this texture mirrors; present/present.h has the layout and why it is
    // built rather than loaded.
    gfx::Texture enemy_atlas = canvas.create_texture(present::ENEMY_ATLAS_W, present::ENEMY_ATLAS_H,
                                                     gfx::Access::Streaming, gfx::Blend::Alpha);
    if (!enemy_atlas) {
        // Loud, not fatal: the enemies are still simulated and can still be shot,
        // they are just invisible -- which is worse than a missing sprite and is
        // why this says so rather than falling back to nothing quietly.
        std::fprintf(stderr,
                     "WARNING: could not create the enemy texture (%s); "
                     "enemies will not be drawn.\n",
                     canvas.error());
    }
    std::vector<uint32_t> enemy_atlas_pixels(
        static_cast<size_t>(present::ENEMY_ATLAS_W) * present::ENEMY_ATLAS_H, 0u);
    std::vector<frame::EnemySprite> enemy_sprites;
    std::vector<lit::PointLight> lure_lights;  // the lit frame's, per frame
    std::vector<frame::ArrowSprite> arrow_sprites;

    // The loose bodies' pictures, the same way; present/present.h has the layout.
    // Without the texture the bodies are still drawn, as cells, the old way.
    gfx::Texture body_atlas = canvas.create_texture(present::BODY_ATLAS_W, present::BODY_ATLAS_H,
                                                    gfx::Access::Streaming, gfx::Blend::Alpha);
    if (!body_atlas) {
        std::fprintf(stderr,
                     "WARNING: could not create the body texture (%s); "
                     "moving structure will be drawn as cells.\n",
                     canvas.error());
    }
    std::vector<uint32_t> body_atlas_pixels(
        static_cast<size_t>(present::BODY_ATLAS_W) * present::BODY_ATLAS_H, 0u);
    std::vector<frame::BodySprite> body_sprites;
    std::vector<frame::HiddenCell> body_hidden;
    std::vector<frame::SprayDrop> spray_drops;
    enemy_sprites.reserve(Run::MAX_ENEMIES);
    arrow_sprites.reserve(Quiver::CAPACITY);

    // Which way the figure faces. Tracked here rather than on Player because
    // Player is simulation and this is presentation: a facing flag on the body
    // would be state the determinism tests would have to account for. Sampled off
    // the same key state the input struct is built from, and sticky -- it holds
    // the last direction actually pressed, so a player standing still keeps
    // facing where they were going rather than snapping to a default.
    bool facing_left = false;

    // Which scenes exist, loaded before anything that depends on which one is
    // active. The format's reasoning is in scene/scene_list.h.
    //
    // A malformed list falls back to the built-in default rather than refusing to
    // start: the failure is loud on stderr, and a game that will not boot because
    // a debug convenience was mistyped is worse than one that boots into the
    // location it shipped with. The fallback lives in scene_list.cpp so that "the
    // file is missing" and "the file lists exactly the shipped location" are
    // provably the same world.
    std::string scene_list_error;
    std::vector<scene_list::SceneDef> scenes =
        scene_list::load_scene_list("assets/scenes.txt", &scene_list_error);
    if (!scene_list_error.empty()) {
        std::fprintf(stderr, "ERROR: %s\n", scene_list_error.c_str());
        std::fprintf(stderr, "       Falling back to the built-in scene.\n");
    }
    if (scenes.empty()) scenes = scene_list::default_scene_list();
    int active_scene = 0;

    // The reticle is the cursor, so the OS one would be a second pointer sitting
    // on top of it. SDL scopes this to its own window rather than globally, so the
    // desktop pointer is untouched the moment the mouse leaves.
    SDL_ShowCursor(SDL_DISABLE);

    // The only nondeterministic line in the project, and it is here rather than
    // inside Grid on purpose: the simulation is a pure function of its seed, and
    // exactly one place gets to choose that seed. Two draws because
    // std::random_device yields 32 bits at a time.
    //
    // Printed because a seed you cannot read is only half of determinism -- this
    // is the number that turns "it collapsed weirdly" into something that can be
    // reproduced.
    std::random_device rd;
    const uint64_t world_seed = (static_cast<uint64_t>(rd()) << 32) | rd();
    std::printf("World seed: %llu\n", static_cast<unsigned long long>(world_seed));

    // The world, the recording of it and the commands waiting for a step
    // (game/session.h). Empty, with the player in mid-air, until activate_scene
    // below puts a level in it.
    Session session(world_seed);
    const Run& run = session.run();

    // Shown under the HUD for a few seconds after F9, because a save that reports
    // only on stdout is a save a player in a fullscreen window cannot see happen.
    std::string record_notice;
    double record_notice_timer = 0.0;
    int saved_logs = 0;
    int saved_frames = 0;  // F12's frame_NNN.bmp counter, GL only

    // Everything building a world is, in the order it has to happen, and the only
    // caller of the steps above. Boot calls it once, the scene key calls it to
    // switch scenes, and restart_run calls it on a win or a loss. There is
    // deliberately no second path that puts a world together.
    //
    // The order is not arbitrary. The grid is wiped before it is stamped, stamped
    // before anything scans it for a surface, and the body is standing before the
    // camera is asked where to look. The objective is cleared inside its own step
    // rather than here, because "the level changed" is the fact that clears it and
    // this is the only place that fact exists.
    auto activate_scene = [&](int index) {
        if (index < 0 || index >= static_cast<int>(scenes.size())) return;
        active_scene = index;
        const scene_list::SceneDef& def = scenes[static_cast<size_t>(index)];

        // The files first, because a scene that states no size is the material
        // BMP's size, and that cannot be known until the BMP is open. The loader
        // is shared with the replay bench (scene/level_files.h), so the two read a
        // scene the same way.
        const level_files::Loaded loaded = level_files::load(def, "assets/", level::is_species);
        for (const std::string& e : loaded.errors) std::fprintf(stderr, "ERROR: %s\n", e.c_str());
        const scene_activation::Resolved resolved = scene_activation::resolve(
            def, loaded.scene.width, loaded.scene.height, GRID_WIDTH, GRID_HEIGHT, view.scale());

        // Before anything is stamped: the scale settles everything measured in cells.
        view.enter_scene(def, resolved);

        // The world itself: one call, shared with the replay bench and the tests,
        // so there is no second path that puts a world together. See game/level.h
        // for what it does and why it is not here.
        const level::Report built = session.start(resolved, def, loaded.scene, loaded.level);
        for (const level::Line& line : level::describe(built, def)) {
            if (line.warning)
                std::fprintf(stderr, "WARNING: %s\n", line.text.c_str());
            else
                std::printf("%s\n", line.text.c_str());
        }

        // Props after the world, because they are planted on the terrain it
        // stamped. Render-only, so not part of what level::start rebuilds.
        view.plant_props(def, run.grid);
    };
    activate_scene(active_scene);

    bool running = true;
    SDL_Event e;

    ElementType current_brush = ElementType::Sand;
    int brush_size = 3;
    // The one-shots key presses ask for (T, Y, U, I, F6) wait in the session for a
    // step to take them; a press that finds no room is reported rather than
    // dropped quietly.
    auto queue_command = [&](const Command& c) {
        if (!session.queue_command(c))
            std::fprintf(stderr,
                         "WARNING: %d commands are already waiting for a step; "
                         "this key press is ignored.\n",
                         Session::COMMAND_QUEUE_SIZE);
    };

    // The settings menu is a state, not an overlay with a flag: while it is open
    // the fixed-step loop below does not run, so the world is frozen rather than
    // continuing to simulate behind a screen the player cannot act through. It
    // still renders, because a settings screen over a black void gives no way to
    // judge a resolution change against the thing being resized.
    //
    // ESC opens this rather than quitting: a key that ends the session without
    // confirmation is the wrong key to leave next to a menu, so quitting is an item
    // in the menu, where it takes two deliberate presses.
    enum class Screen { Playing, Settings };
    Screen screen = Screen::Playing;

    // The navigation, the values and the confirm-or-revert countdown live in
    // game/settings_menu.h and have a suite. What is left here is the keysyms
    // and the calls that need a window or a file.
    menu::State menu_state;
    menu::open(menu_state, in_effect);

    // Shown under the menu for a few seconds after a switch is attempted, so a
    // refused mode says so instead of looking like a dead key.
    std::string menu_notice;
    double menu_notice_timer = 0.0;

    // A switch the menu asked for: the window into its new mode, then everything
    // sized in cells rebuilt to the output that mode gives. Either half failing
    // puts the window back as it was, so false from here means nothing changed --
    // which is what menu::applied is told it means.
    auto apply_display = [&](const DisplaySettings& want) {
        if (!shell::apply_window(display, in_effect, want, offered)) {
            shell::apply_window(display, want, in_effect, offered);
            return false;
        }
        const DisplayMode out = shell::output_size(display);
        if (!view.resize(out)) {
            shell::apply_window(display, want, in_effect, offered);
            return false;
        }
        in_effect = want;
        std::printf("Display: %s %dx%d (%dx%d cells at %dx), vsync %s\n",
                    window_mode_name(in_effect.window), view.mode().window_w, view.mode().window_h,
                    view.mode().viewport_w(view.scale()), view.mode().viewport_h(view.scale()), view.scale(),
                    in_effect.vsync ? "on" : "off");
        return true;
    };

    // Carries out what the menu asks for -- a switch, a save -- and reports how it
    // went, until the menu asks for nothing more; then shows its notice and leaves
    // the menu if it says to. Every outcome goes through here, from a key or from
    // the countdown running out, so a revert the clock asked for is carried out
    // by the same lines as one the player asked for.
    auto settle_menu = [&](menu::Outcome out) {
        for (;;) {
            if (out.act == menu::Act::Apply)
                out = menu::applied(menu_state, apply_display(out.settings));
            else if (out.act == menu::Act::Save)
                // Persisted at the point it is kept, not on the way out of the
                // menu: a crash between the two would otherwise lose a setting the
                // player watched succeed.
                out = menu::saved(save_settings(out.settings));
            else
                break;
        }
        if (out.notice) {
            menu_notice = out.notice;
            menu_notice_timer = out.notice_seconds;
        }
        if (out.act == menu::Act::Close)
            screen = Screen::Playing;
        else if (out.act == menu::Act::Quit)
            running = false;
    };

    uint64_t prev_counter = SDL_GetPerformanceCounter();
    const double counter_freq = static_cast<double>(SDL_GetPerformanceFrequency());

    // The accumulator, the freeze rule and the interpolation alpha live in
    // game/pacer.h. Reading the clock stays here; deciding what the elapsed seconds
    // mean does not.
    pacer::Pacer frame_pacer;

    int frames_this_second = 0;
    double fps_timer = 0.0;
    int fps_display = 0;

    // --- the debug tooling ---------------------------------------------
    //
    // The state and every decision in it are in game/debug_view.h, which is SDL-free
    // and has a suite; what is left here is the key bindings and the drawing.
    //
    // Above the two world rebuilds below, because putting the presentation back
    // after one includes the free camera.
    DebugView debug;

    // What the screen holds about the world it was last drawing, put back after
    // activate_scene has built a different one. One lambda for both callers, the
    // restart and the scene key, because they are the same reset and two copies of
    // it is how one of them comes to miss a line.
    //
    // The walk cycle and the accumulator start over because neither is about the
    // new world. The position the figure is eased from does too, and that is
    // Session::start's to do.
    //
    // `new_scene` decides the free camera, and it is the one way the two callers
    // differ. A detached camera after a scene switch is looking at a world that no
    // longer exists, so it re-attaches: re-aiming it at the same coordinates would
    // point a debug view at whatever happens to be at those cells now. A restart
    // rebuilds the same scene on the same seed, so the same coordinates are the same
    // cells, and a camera parked over the collapse being debugged stays there --
    // Ctrl+R is a debugging key, and re-attaching would throw away where you were
    // looking.
    auto reset_presentation = [&](bool new_scene) {
        anim_state = player_anim::State{};
        frame_pacer.accumulator = 0.0;
        if (new_scene && debug.free_camera) debug.attach_camera();
    };

    // --- starting the run over ---
    //
    // One path, Run::reset(seed), and not a second set of code that puts things
    // back. A win and a loss both come here, and so does the debug reset.
    //
    // The scene has to be re-stamped because Run::reset wipes the grid -- the run
    // does not own the level, main.cpp does -- and the objective has to be
    // re-derived because the terrain it was scanned off has just been rebuilt.
    //
    // The recording starts over too, for the reason at Session::start. saved_logs
    // is deliberately not reset, so a second save still writes a new file.
    auto restart_run = [&]() {
        // Delegated rather than duplicated. Re-stamping the scene and re-placing
        // the objective here would be the same lines activate_scene runs, minus
        // the spawn -- so a restart would drop the body back into mid-air and let
        // it fall, which is exactly what boot::stand_player_on_ground removes at
        // launch. Two paths is how that gets fixed in one of them.
        activate_scene(active_scene);
        reset_presentation(false);
    };

    // The walk cycle's half of a step, run once after each Session::step and
    // nowhere else. Not inside Session, which src/game/ keeps free of drawing.
    auto tick_animation = [&]() {
        // The animation clock. Advanced here, inside the one place a step
        // happens, and nowhere else -- see the timing note at the top of
        // render/player_anim.h. Driving it from the render loop would make the
        // walk cycle's speed a function of frame rate, which would present as an
        // art problem.
        player_anim::Conditions cond;
        cond.on_ground = run.player.is_on_ground();
        // != 0 rather than an epsilon, which is correct rather than merely tidy:
        // horizontal velocity is exactly zero or exactly +/-MOVE_SPEED, with no
        // float noise for an epsilon to absorb.
        cond.moving = run.player.velocity_x() != 0;
        cond.vel_y = run.player.velocity_y();  // sign only; see Conditions
        // Read off the tool rather than off the step's return value. Taking the
        // one step a dig landed on and restarting the swing there pins the figure
        // on frame 0 whenever the button is held, because the tool lands digs
        // faster than the swing's frames can play.
        //
        // The swing is a duration the simulation owns and this only reports where
        // in it the tool is. The direction still holds: rendering must not drive
        // simulation, and this is a read, on the fixed step, of a value the tool
        // would have computed with no window attached.
        cond.dig_progress = present::dig_progress(run.dig_tool);
        cond.flapped = run.player.flapped();
        player_anim::update(anim_state, cond, 1);
    };

    while (running) {
        while (SDL_PollEvent(&e) != 0) {
            if (e.type == SDL_QUIT) {
                running = false;
            } else if (e.type == SDL_WINDOWEVENT &&
                       e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED) {
                // The window system changed the window's size: a mode switch
                // landing a frame late, the display changing resolution under a
                // fullscreen window, a monitor's DPI changing. Everything sized in
                // cells is rebuilt to the new output, and the window is left where
                // the window system put it -- moving it back would be arguing with
                // the one party that knows what the display can show.
                const DisplayMode out = shell::output_size(display);
                if (out != view.mode() && out.window_w > 0 && out.window_h > 0) {
                    if (!view.resize(out)) {
                        std::fprintf(stderr,
                                     "WARNING: could not rebuild render targets at %dx%d; "
                                     "still drawing at %dx%d.\n",
                                     out.window_w, out.window_h, view.mode().window_w, view.mode().window_h);
                    }
                }
            } else if (screen == Screen::Settings && e.type == SDL_KEYDOWN) {
                // Keyboard-driven rather than click-driven, which is a scope decision:
                // this project has no widget layer, no hit-testing and no focus
                // model, and adding three of them to change a resolution would be a
                // larger feature than the one being built.
                //
                // This switch is only the binding -- which keysyms mean which of the
                // menu's six verbs. Every branch that would otherwise follow,
                // including which of them a held key repeats, is menu::key in
                // game/settings_menu.h, where shell_test can reach it.
                menu::Key mk = menu::Key::Back;
                bool bound = true;
                switch (e.key.keysym.sym) {
                    case SDLK_UP:
                    case SDLK_w: mk = menu::Key::Prev; break;
                    case SDLK_DOWN:
                    case SDLK_s: mk = menu::Key::Next; break;
                    case SDLK_LEFT:
                    case SDLK_a:        mk = menu::Key::Left; break;
                    case SDLK_RIGHT:
                    case SDLK_d:        mk = menu::Key::Right; break;
                    case SDLK_RETURN:
                    case SDLK_KP_ENTER:
                    case SDLK_SPACE: mk = menu::Key::Confirm; break;
                    case SDLK_ESCAPE: mk = menu::Key::Back; break;
                    default: bound = false; break;
                }
                if (bound) settle_menu(menu::key(menu_state, mk, e.key.repeat != 0, offered));
            } else if (e.type == SDL_MOUSEWHEEL) {
                brush_size = std::clamp(brush_size + e.wheel.y, BRUSH_MIN, BRUSH_MAX);
            } else if (e.type == SDL_KEYDOWN) {
                // Held keys repeat, and every binding below except the step key is a
                // toggle or a one-shot. SDL sends a KEYDOWN per repeat, so without
                // this a held pause key flickers at the OS repeat rate, a held reset
                // rebuilds the world dozens of times a second, a held F7 races
                // through the scene list and a held F9 writes a recording per
                // repeat -- all of which read as the key not working rather than
                // as working too well. The step key is the exception and wants the
                // repeats: stepping at the repeat rate is how you scrub through a
                // collapse. Movement is read from the key state, not from here.
                const bool repeat = e.key.repeat != 0;

                // The material keys are a loop over ui::HOTBAR rather than a switch
                // for one reason: the row drawn at the bottom of the screen has to
                // be telling the truth about what each key does, and the only way to
                // guarantee that is for the binding and the icon to come out of the
                // same table.
                for (int i = 0; i < ui::HOTBAR_COUNT && !repeat; ++i) {
                    if (e.key.keysym.sym == ui::HOTBAR[i].key) {
                        current_brush = ui::HOTBAR[i].type;
                        break;
                    }
                }
                if (e.key.keysym.sym == SDLK_ESCAPE && !repeat) {
                    screen = Screen::Settings;
                    // Asked again on every opening, because the window may have
                    // been dragged to another display since the last.
                    offered = shell::screen_options(window);
                    menu::open(menu_state, in_effect);
                }
                // Only while the run is over, so R is inert during play rather than a
                // key that throws a session away by mis-hitting it -- the same
                // argument that moved quitting off ESC and into the settings menu.
                //
                // The debug reset works mid-run, which is exactly the mis-hit R
                // refuses, so it takes a modifier: Ctrl+R is not a key anybody reaches
                // for while aiming for sand, and the two meanings stay apart without R
                // acquiring a second one.
                //
                // else if, because with the run over both branches match and a reset
                // that ran twice would be invisible -- the second one produces exactly
                // the world the first one did.
                const bool ctrl_held = (e.key.keysym.mod & KMOD_CTRL) != 0;
                if (e.key.keysym.sym == SDLK_r && ctrl_held && !repeat) {
                    // The same seed, not a fresh one, for two reasons. A debugging
                    // session is worth nothing if the world it is being debugged in
                    // changes underneath it. And the recorder's header seed is written
                    // once at startup, so a reset onto a new seed would silently make
                    // every session saved afterwards replay into the wrong world -- a
                    // log that is wrong rather than absent.
                    restart_run();
                    record_notice = "WORLD RESET";
                    record_notice_timer = 2.0;
                } else if (e.key.keysym.sym == SDLK_r && !repeat &&
                           run.outcome() != Run::Outcome::Playing) {
                    restart_run();
                }

                // --- pause, single-step, the free camera, the inspector ---
                // An enemy at the cursor. A development key like the brush, and a
                // request rather than a call on the Run: the spawn changes the world,
                // so it has to arrive through Input and be in the recording. See
                // Session::queue_command for how it reaches a step.
                //
                // The spawn keys are a run along the top letter row from T -- ghoul,
                // troll, fish, angler -- rather than one key per name's initial. A
                // row is learned once and read off the keyboard; initials collided
                // (F is the camera, so the fish had been B and the angler O) and
                // scattered the four across the board.
                if (e.key.keysym.sym == SDLK_t && !repeat)
                    queue_command(Command::spawn(species::GHOUL));
                // A troll at the cursor, standing on it -- point at the ground.
                if (e.key.keysym.sym == SDLK_y && !repeat)
                    queue_command(Command::spawn(species::TROLL));
                // A fish -- the bass -- likewise.
                if (e.key.keysym.sym == SDLK_u && !repeat)
                    queue_command(Command::spawn(species::FISH));
                // The angler -- the bass on tentacles.
                if (e.key.keysym.sym == SDLK_i && !repeat)
                    queue_command(Command::spawn(species::ANGLER));
                // Enemies' animation style: continuous turn or held key poses, for
                // comparing the two. A command for the spawn keys' reason -- the
                // pose is where arrows hit -- and a function key for F9's. The notice
                // is shown by the step that applies it, not here: while paused the
                // toggle has not happened yet.
                if (e.key.keysym.sym == SDLK_F6 && !repeat)
                    queue_command(Command{Command::Kind::TogglePoseSnap, 0});

                if (e.key.keysym.sym == SDLK_p && !repeat) debug.toggle_pause();
                if (e.key.keysym.sym == SDLK_PERIOD) debug.request_single_step();
                // F8 rather than I, which the angler's spawn key took: a function key
                // beside F6, F7 and F9, the other toggles that only a developer wants.
                if (e.key.keysym.sym == SDLK_F8 && !repeat) debug.inspector = !debug.inspector;
                // GL only. F5 recompiles assets/shaders/ -- the staged copy beside the
                // exe, so edit that one (a rebuild restages it) -- and keeps the
                // running program when the new one does not compile. F12 saves the
                // last presented frame as frame_NNN.bmp, for comparing looks.
                if (e.key.keysym.sym == SDLK_F5 && !repeat && display.gl) {
                    const bool took = display.gl->reload_shaders();
                    if (!took)
                        std::fprintf(stderr, "Shader reload failed:\n%s\n", display.gl->error());
                    record_notice = took ? "SHADERS RELOADED" : "SHADER RELOAD FAILED - SEE STDERR";
                    record_notice_timer = 2.0;
                }
                // GL only. F10 switches the cells between the shipped look and the
                // material view -- each cell flat-coloured by what the pack says it
                // is -- to see the material texture arrive and line up.
                // GL only. F3 reloads the scene's mood file, so a mood is tuned
                // with the game running: edit assets/<set>/<set>_mood.txt beside
                // the exe and press it. One that does not parse keeps the mood
                // already on screen and prints why.
                if (e.key.keysym.sym == SDLK_F3 && !repeat && display.gl) {
                    const scene_list::SceneDef& def = scenes[static_cast<size_t>(active_scene)];
                    std::string why;
                    mood::Mood fresh;
                    const bool took =
                        !def.mood.empty() && mood::load("assets/" + def.mood, fresh, &why);
                    if (took)
                        view.set_mood(fresh);
                    else
                        std::fprintf(stderr, "Mood reload failed: %s\n",
                                     def.mood.empty() ? "this scene names no mood" : why.c_str());
                    record_notice = took ? "MOOD RELOADED" : "MOOD RELOAD FAILED - SEE STDERR";
                    record_notice_timer = 2.0;
                }
                if (e.key.keysym.sym == SDLK_F10 && !repeat && display.gl) {
                    using View = gpu::GlCanvas::CellView;
                    const bool to_material = display.gl->cell_view() == View::Legacy;
                    display.gl->set_cell_view(to_material ? View::Material : View::Legacy);
                    record_notice = to_material ? "CELLS: MATERIAL VIEW" : "CELLS: LEGACY";
                    record_notice_timer = 2.0;
                }
                if (e.key.keysym.sym == SDLK_F11 && !repeat && display.gl) {
                    record_notice = view.toggle_mood_light() ? "LIGHT: SCENE MOOD" : "LIGHT: LEGACY";
                    record_notice_timer = 2.0;
                }
                if (e.key.keysym.sym == SDLK_F12 && !repeat && display.gl) {
                    char name[32];
                    std::snprintf(name, sizeof(name), "frame_%03d.bmp", saved_frames++);
                    const bool saved = shell::save_frame_bmp(*display.gl, name);
                    record_notice = saved ? std::string("SAVED ") + name : "FRAME SAVE FAILED";
                    record_notice_timer = 2.0;
                }
                if (e.key.keysym.sym == SDLK_f && !repeat) {
                    if (debug.free_camera) {
                        debug.attach_camera();
                    } else {
                        // Handed the player's centre rather than the camera's own, which are
                        // the same view: Camera::follow was given this exact number last
                        // frame and clamped it, and detach_camera clamps it the same way.
                        // Reading it back off the camera would mean deriving a centre from a
                        // clamped view, which is the one arithmetic here that could put the
                        // view somewhere it was not.
                        debug.detach_camera(static_cast<float>(run.player.center_x()),
                                            static_cast<float>(run.player.center_y()),
                                            view.padded_w(), view.padded_h(),
                                            session.world_w(), session.world_h());
                    }
                }
                // Cycles to the next scene in assets/scenes.txt. A function key
                // because every letter near the movement keys is a hotbar slot, and a
                // key that rebuilds the world is a worse thing to hit while reaching
                // for sand than one that writes a file.
                //
                // Cycle rather than a key per scene, because the list is authored and
                // a binding per row would be a fixed number of keys pretending to be
                // a variable-length list. One key, and the scene name is printed and
                // shown on the HUD so the cycle is never something to guess at.
                //
                // It does nothing when the list holds one scene. Silence is right
                // there: nothing changed, so nothing is reported.
                if (e.key.keysym.sym == SDLK_F7 && !repeat && scenes.size() > 1) {
                    activate_scene((active_scene + 1) % static_cast<int>(scenes.size()));
                    reset_presentation(true);

                    record_notice = "SCENE  " + scenes[static_cast<size_t>(active_scene)].name;
                    record_notice_timer = 2.0;
                }
                // Writes everything played so far to a session log. Deliberately not
                // bound to a letter: every letter within reach of the movement keys is
                // a hotbar slot, and a key that saves a file is a bad thing to hit
                // while reaching for sand.
                if (e.key.keysym.sym == SDLK_F9 && !repeat) {
                    // A second save in one session does not overwrite the first: two
                    // takes of a session are two measurements, and the interesting one
                    // is often the earlier.
                    const std::string path = saved_logs == 0
                        ? std::string("session.rec")
                        : "session_" + std::to_string(saved_logs + 1) + ".rec";

                    std::string log_error;
                    if (session.save_recording(path.c_str(), &log_error)) {
                        saved_logs++;
                        record_notice = "SAVED " + path + "  " +
                                        std::to_string(session.recording().steps.size()) + " STEPS";
                        std::printf("Recorded session written to %s: %d steps, seed %llu\n",
                                    path.c_str(),
                                    static_cast<int>(session.recording().steps.size()),
                                    static_cast<unsigned long long>(world_seed));
                    } else {
                        record_notice = "COULD NOT SAVE THE SESSION LOG";
                        std::fprintf(stderr, "ERROR: %s\n", log_error.c_str());
                    }
                    record_notice_timer = 4.0;
                }
            }
        }

        // Above the camera, because the free camera pans in real time and has to
        // have panned before the view is aimed -- otherwise the pan lands a frame
        // late and the mouse-to-world conversion below resolves the cursor against
        // last frame's view, which is a cell of aiming error at every pan speed and
        // several at a fast one.
        const uint64_t now_counter = SDL_GetPerformanceCounter();
        double frame_time = static_cast<double>(now_counter - prev_counter) / counter_freq;
        prev_counter = now_counter;
        frame_time = pacer::clamp_frame_time(frame_time);

        if (menu_notice_timer > 0.0) menu_notice_timer -= frame_time;
        if (record_notice_timer > 0.0) record_notice_timer -= frame_time;
        // The confirm-or-revert countdown, in the same clamped seconds as
        // everything else here. The clamp is what keeps a monitor's resync -- a
        // second or two in which no frame is drawn -- from eating the countdown
        // the player needs to answer it.
        if (screen == Screen::Settings) settle_menu(menu::tick(menu_state, frame_time));

        // Movement is read from live key state rather than key events, so holding a
        // key keeps moving instead of firing once and repeating on the OS key-repeat
        // delay. Sampled here, once, and used for both the free camera's pan and the
        // body's input below.
        const uint8_t* keys = SDL_GetKeyboardState(nullptr);

        // --- panning the free camera ---
        //
        // The same keys that move the body, because while the camera is detached the
        // body is not being driven. Two sets of movement keys, one of them dead
        // depending on a mode, is how you end up pressing the wrong one for a whole
        // session.
        //
        // Real seconds rather than fixed steps: the camera is presentation, it moves
        // while the world is paused, and a pan measured in simulated time would stop
        // dead exactly when you paused to look at something.
        if (debug.free_camera && screen == Screen::Playing) {
            float pan_x = 0.0f, pan_y = 0.0f;
            if (keys[SDL_SCANCODE_A] || keys[SDL_SCANCODE_LEFT])  pan_x -= 1.0f;
            if (keys[SDL_SCANCODE_D] || keys[SDL_SCANCODE_RIGHT]) pan_x += 1.0f;
            if (keys[SDL_SCANCODE_W] || keys[SDL_SCANCODE_UP])    pan_y -= 1.0f;
            if (keys[SDL_SCANCODE_S] || keys[SDL_SCANCODE_DOWN])  pan_y += 1.0f;
            const bool fast = keys[SDL_SCANCODE_LSHIFT] || keys[SDL_SCANCODE_RSHIFT];
            const float speed = DebugView::PAN_CELLS_PER_SECOND *
                                (fast ? DebugView::PAN_FAST_MULTIPLIER : 1.0f) *
                                static_cast<float>(frame_time);
            debug.pan(pan_x * speed, pan_y * speed, view.padded_w(),
                      view.padded_h(), session.world_w(), session.world_h());
        }

        // The viewport follows the player, clamped at the world's edges. Recomputed
        // once per rendered frame, same as the mouse and keyboard samples below it.
        //
        // Or follows the free camera, which is the whole of what detaching means:
        // Camera is unchanged and still owns every conversion and the clamp, it is
        // simply handed a different centre.
        if (debug.free_camera) {
            // The free camera stays clamped even in an unclamped scene, and that is
            // not an oversight: debug.pan already clamps its own centre to the world
            // rect, so an unclamped follow here would disagree with the thing feeding
            // it. This camera is for inspecting the world that exists.
            view.camera().follow(debug.cam_x, debug.cam_y, view.padded_w(),
                          view.padded_h(), session.world_w(), session.world_h());
        } else {
            view.camera().follow_mode(static_cast<float>(run.player.center_x()),
                               static_cast<float>(run.player.center_y()), view.padded_w(),
                               view.padded_h(), session.world_w(), session.world_h(),
                               session.unclamped());
        }

        // Handle continuous mouse pressing.
        int mouseX, mouseY;
        const uint32_t mouseState = SDL_GetMouseState(&mouseX, &mouseY);

        const int gridX = view.camera().screen_to_world_x(mouseX);
        const int gridY = view.camera().screen_to_world_y(mouseY);

        // Sampled once per rendered frame: a real mouse and keyboard cannot be
        // sampled at the simulation's fixed rate, since there is no such thing as
        // "the input for a step that has not happened yet". Every fixed step this
        // frame accumulates gets its own call to run.step() with this sample,
        // rather than the brush being painted once up here before the loop starts.
        //
        // The free camera drives the pan keys instead of the body, and the
        // suppression happens here rather than inside Run, for two reasons. The
        // body genuinely stands still while you look around, rather than walking
        // off the far side of the world unwatched. And what the recorder stores is
        // what the simulation was given, so a session with debug camera work in it
        // still replays exactly -- suppressing after the record would write a log
        // of keys the world never saw.
        Input input;
        input.left  = !debug.free_camera && (keys[SDL_SCANCODE_A] || keys[SDL_SCANCODE_LEFT]);
        input.right = !debug.free_camera && (keys[SDL_SCANCODE_D] || keys[SDL_SCANCODE_RIGHT]);
        input.jump  = !debug.free_camera &&
                      (keys[SDL_SCANCODE_SPACE] || keys[SDL_SCANCODE_W] || keys[SDL_SCANCODE_UP]);
        // Sticky facing, updated only when a direction is actually held. Both keys
        // down at once keeps the current facing rather than picking one, which
        // matches what the body does -- Player cancels the two against each other
        // and stands still.
        if (input.left != input.right) facing_left = input.left;
        input.cursor_x = gridX;
        input.cursor_y = gridY;
        input.dig   = (mouseState & SDL_BUTTON(SDL_BUTTON_LEFT)) != 0;
        // Right-click, not left. Digging is the game's action and gets the primary
        // button; the material brush is a development tool and moved out of its way.
        input.brush_active = (mouseState & SDL_BUTTON(SDL_BUTTON_RIGHT)) != 0;
        input.brush_type = current_brush;
        input.brush_size = brush_size;
        // The bow on E: held, it looses at the cursor on the bow's own draw. A key
        // rather than a mouse button because both buttons are taken -- the dig on
        // the left and the brush on the right -- and E sits under the finger that
        // is already on W.
        input.shoot = !debug.free_camera && keys[SDL_SCANCODE_E];

        // The camera's framing is fixed -- centred across, VERTICAL_ANCHOR down -- so
        // nothing per-frame is left to do to it besides the follow further down.
        //
        // A feature that moves the view from player input has an ordering problem:
        // it must update after the cursor is resolved, so that the aim is read
        // through the frame the player is actually looking at, or the aim moves the
        // view, which moves the aim -- a positive feedback loop.

        // The freeze rule is pacer::world_advances, and it is one function because it
        // is one mechanism. The argument -- that freezing means not accumulating time,
        // never skipping the step loop with the accumulator still filling -- is written
        // at the function rather than here, because that is where the next caller will
        // read it. The rejected version banks every frozen second and spends it in one
        // catch-up burst at the stall clamp, which matters most for a finished run,
        // where the last thing that happened is the thing the player has to look at.
        const bool run_over = run.outcome() != Run::Outcome::Playing;
        const int steps = frame_pacer.steps(
            frame_time,
            pacer::world_advances(screen == Screen::Settings, run_over, debug.paused));
        // Every step this frame buys takes the same sample; which waiting command,
        // if any, goes with each is Session::step's business. A frame that runs no
        // steps -- paused, or in the menu -- leaves them queued for the next frame
        // that does, rather than losing the keypresses.
        auto take_step = [&]() {
            const Session::StepReport did = session.step(input);
            tick_animation();
            if (did.recording_stopped)
                std::fprintf(stderr,
                             "Session recording stopped at %d steps (half an hour); "
                             "F9 still writes what was recorded up to that point.\n",
                             static_cast<int>(Session::MAX_RECORDED_STEPS));
            if (did.poses_toggled) {
                record_notice =
                    run.snapped_poses() ? "ENEMY POSES  SNAPPED" : "ENEMY POSES  SMOOTH";
                record_notice_timer = 2.0;
            }
        };
        for (int i = 0; i < steps; ++i) take_step();

        // The single-step. Outside the pacer's loop and spending none of its time,
        // which is what makes it advance the world by exactly one step and leave the
        // accumulator where the pause left it.
        while (debug.consume_single_step()) take_step();

        // Where between the last two simulated states this frame falls, snapped
        // instead on a step the body reports it was relocated rather than moved
        // (Player::teleported -- resolve_overlap's several-cell shove). Both are
        // game/pacer.h. The previous position is the session's, which is what lets
        // alpha keep climbing on the frames that buy no step at all; the flag is the
        // last step's, which is the step that position was taken from.
        const float alpha = frame_pacer.alpha(debug.paused);
        const present::Point was = present::visual_at(session.prev_cell_x(), session.prev_cell_y(),
                                                      session.prev_rem_x(), session.prev_rem_y());
        const present::Point now = present::player_visual(run.player);
        const pacer::Interpolated draw_player =
            pacer::interpolate(was.x, was.y, now.x, now.y, alpha, run.player.teleported());
        float draw_player_x = draw_player.x;
        float draw_player_y = draw_player.y;

        // Re-aimed at the interpolated position before drawing. The call above is
        // what the mouse-to-world conversion needed and runs before the step; this
        // one is what the render needs, and using the pre-step camera for it would
        // reintroduce a whole frame of lag between the player and the world.
        //
        // The detached camera has nothing to re-aim -- it is not tracking anything
        // that moved -- so this correction is the attached case's, and applying it to
        // a free camera would drag the view towards the player it was detached from.
        if (!debug.free_camera) {
            // follow_mode and not follow, for the reason stated at VERTICAL_ANCHOR:
            // this is the second of the two aiming calls in one rendered frame, and
            // a framing rule applied at one of them and not the other tears the
            // backdrop against the world every frame.
            view.camera().follow_mode(draw_player_x + Player::WIDTH / 2.0f,
                               draw_player_y + Player::HEIGHT / 2.0f, view.padded_w(),
                               view.padded_h(), session.world_w(), session.world_h(),
                               session.unclamped());
        }

        // The camera's view of the grid, into the cell texture. Clamped to the grid's
        // own size so this stays correct if the grid is ever smaller than the
        // viewport; shell::upload_cells has the rest.
        const int visible_w = std::min(view.padded_w(), run.grid.get_width());
        const int visible_h = std::min(view.padded_h(), run.grid.get_height());
        // The loose bodies first, because their cells are left out of the upload:
        // each is drawn whole as a sprite, where it continuously is.
        body_sprites.clear();
        body_hidden.clear();
        if (body_atlas) {
            present::paint_bodies(run, alpha, body_atlas_pixels, body_sprites, body_hidden);
            for (const frame::BodySprite& bs : body_sprites)
                canvas.update_texture(body_atlas, &bs.src,
                                      body_atlas_pixels.data() +
                                          static_cast<size_t>(bs.src.y) * present::BODY_ATLAS_W +
                                          bs.src.x,
                                      present::BODY_ATLAS_W * static_cast<int>(sizeof(uint32_t)));
        }
        shell::upload_cells(canvas, view.targets().cells, run.grid, view.camera(), visible_w, visible_h,
                            cell_window, &body_hidden);
        if (display.gl) {
            cell_material.pack(run.grid, view.camera().view_x(), view.camera().view_y(), visible_w, visible_h,
                               body_hidden);
            display.gl->upload_cell_pack(cell_material.texels().data(), cell_material.width(),
                                         cell_material.height());
        }
        present::paint_spray(run, alpha, spray_drops);

        // Computed against the same view origin the cell upload just used, and after
        // camera.follow for the same reason that upload is: a light field built from
        // last frame's view would slide against the world it is lighting.
        //
        // Recomputed from scratch every frame rather than carried between them. Not
        // cheap: grid_bench's light/fire row measured ~15 ms (91% of a 60 Hz frame)
        // before the propagate sweep was threaded and ~4.3 ms (26%) after, on a
        // 20-thread machine; a dark view is ~0.6 ms. Still the right trade, because
        // the alternative is a cache keyed on both the camera and every temperature in
        // view -- a correctness problem. If this needs to get cheaper, the sweep's
        // iteration count is the lever, not a cache.
        //
        // Not in a lit frame (the multiply light model on GL): there the GPU port
        // of this field lights the frame, and the CPU one is not drawn.
        const bool lit_frame =
            display.gl && view.mood_light() && view.mood().light_model == mood::LightModel::Multiply;
        if (!lit_frame) view.targets().light.update(run.grid, view.camera().view_x(), view.camera().view_y());
        if (!lit_frame && view.targets().light.any_light()) {
            canvas.update_texture(view.targets().light_texture, nullptr, view.targets().light.pixels().data(),
                                  view.targets().light.cols() * static_cast<int>(sizeof(uint32_t)));
        }

        // --- the world layers ---
        //
        // Everything from the clear to the light pass lives in render/frame.cpp, and
        // golden_frame_test checksums the result. What stays below this call is UI,
        // and that split is not filing: the light pass is the last thing in the world,
        // and anything drawn after it is deliberately not lit.
        // --- the enemies and the arrows, at this frame's alpha ---
        //
        // Painted by the presenter; only the upload is SDL, one rectangle per body.
        present::paint_enemies(run, alpha, enemy_atlas_pixels, enemy_sprites);
        if (enemy_atlas) {
            for (const frame::EnemySprite& es : enemy_sprites)
                canvas.update_texture(enemy_atlas, &es.src,
                                      enemy_atlas_pixels.data() +
                                          static_cast<size_t>(es.src.y) * present::ENEMY_ATLAS_W +
                                          es.src.x,
                                      present::ENEMY_ATLAS_W * static_cast<int>(sizeof(uint32_t)));
        }
        present::arrows(run, alpha, arrow_sprites);

        frame::Params fp;
        fp.camera = &view.camera();
        fp.padded_w = view.padded_w();
        fp.padded_h = view.padded_h();
        fp.backdrop = &view.backdrop();
        fp.props = &view.props();
        fp.cells = view.targets().cells;
        fp.has_objective = run.has_objective();
        fp.objective_x = run.objective_x();
        fp.objective_y = run.objective_y();
        fp.player_tex = player_tex;
        fp.player_x = draw_player_x;
        fp.player_y = draw_player_y;
        fp.facing_left = facing_left;
        fp.sheet_col = anim_state.sheet_col();
        fp.sheet_row = anim_state.sheet_row();
        fp.player_box_w = Player::WIDTH;
        fp.player_box_h = Player::HEIGHT;
        fp.enemy_atlas = enemy_atlas;
        fp.enemies = &enemy_sprites;
        fp.arrows = &arrow_sprites;
        fp.body_atlas = body_atlas;
        fp.bodies = &body_sprites;
        fp.spray = &spray_drops;
        fp.light = lit_frame ? nullptr : &view.targets().light;
        fp.light_texture = view.targets().light_texture;

        // Where the backdrop is exactly the painting. Per frame, because a standing
        // anchor depends on the viewport, which the display mode can change under a
        // loaded scene; a corner-anchored set (the bg_valley family) is the painting at the
        // world's top-left, which is an anchor of (0, 0).
        if (view.backdrop_anchor() == backdrop_set::Anchor::Standing)
            present::stand_backdrop_anchor(view.backdrop(), fp.padded_w, fp.padded_h, session.world_w(),
                                           session.world_h());
        // Wall clock, for drifting clouds and rippling water. Render-only; see
        // Params::time_s. Not wrapped: any wrap period that is not a whole number of
        // cloud tiles makes the clouds jump at the wrap, and a float second count
        // still resolves a millisecond after a day of play.
        fp.time_s = static_cast<float>(static_cast<double>(SDL_GetTicks64()) / 1000.0);
        // The lit frame's numbers before the frame code draws: the backdrop's fog
        // is applied as each layer goes down. The cell pack's window is the
        // camera's view, placed on screen where frame::draw_cells puts the cells.
        // Weather and grain run on the simulation's step count, never the clock.
        lit::LitFrame lf;
        if (lit_frame) {
            mood::fill_lit(view.mood(), lf);
            lf.origin_x = view.camera().view_x();
            lf.origin_y = view.camera().view_y();
            lf.screen_x = -view.camera().frac_x() * static_cast<float>(view.camera().scale());
            lf.screen_y = -view.camera().frac_y() * static_cast<float>(view.camera().scale());
            lf.scale = view.camera().scale();
            lf.time_s = fp.time_s;
            lf.step = run.grid.steps();
            present::lure_lights(run, alpha, lure_lights);
            lit::append_lights(lf, lure_lights.data(), lure_lights.size());

            // The cells' look (R4a/R4b): the mood's material lines, anchored to
            // the pack's window, animated by the steps taken -- not the wall
            // clock, so a paused world's water stands still. Handed over before
            // the lit frame opens, because the cells draw during compose.
            lit::CellLook look;
            mood::fill_cell_look(view.mood(), look);
            look.origin_x = view.camera().view_x();
            look.origin_y = view.camera().view_y();
            look.step = session.steps_taken();
            display.gl->set_cell_look(look);
            display.gl->begin_lit_frame();
            display.gl->set_fog(lf);
        }
        frame::compose(canvas, fp);
        if (lit_frame) {
            if (!display.gl->resolve_lit(lf) && !lit_failure_reported) {
                std::fprintf(stderr, "WARNING: the lit frame failed (%s); drawing it unlit.\n",
                             display.gl->error());
                lit_failure_reported = true;
            }
        }

        // --- the screen-space layer ---
        //
        // Everything drawn after frame::compose is UI, and all of it lives in
        // render/overlay.cpp behind one call. What stays here is the half that reads
        // simulation state -- whether the cursor is in reach, what the readout says,
        // which lines go under it, which hotbar slot the brush is in -- because
        // nothing under src/render/ may ask a Run or a Grid anything.
        const int dx_cells = gridX - run.player.center_x();
        const int dy_cells = gridY - run.player.center_y();

        overlay::Params op;
        op.window_w = view.mode().window_w;
        op.window_h = view.mode().window_h;
        op.ui_scale = view.mode().ui_scale();
        op.view_scale = view.scale();

        // Only while the pointer is actually over this window. SDL_GetMouseState
        // keeps reporting the last position inside the window after the mouse
        // leaves, so without this the reticle sticks to the edge and reads as a
        // frozen UI element rather than as a cursor that has gone elsewhere.
        op.show_reticle = (SDL_GetMouseFocus() == window);
        op.mouse_x = mouseX;
        op.mouse_y = mouseY;
        op.in_range =
            (dx_cells * dx_cells + dy_cells * dy_cells) <= DigTool::RANGE * DigTool::RANGE;

        // HP and the run's numbers first, then the engine's instruments.
        op.hud_text = present::run_readout(run) + "  " +
                      present::diagnostics(run, fps_display, current_brush, brush_size);

        // The lines under the readout, pushed in the order they are drawn. A list
        // rather than three calls at three sites, for the reason the cursor in
        // overlay.cpp exists: all of these are conditional, and
        // independently-computed offsets are how two end up drawn on top of each
        // other in whichever combination nobody tried.

        // The recorder's line, drawn only while it has something to say. A permanent
        // REC indicator is worse: this records every session, so an always-on marker
        // would be furniture within a minute and invisible by the time it mattered.
        if (record_notice_timer > 0.0 && !record_notice.empty()) {
            op.hud_lines.push_back({record_notice, 0xFFFFC080});
        }

        // --- the debug lines ---
        //
        // The mode line first, because it is the one that explains why the game is not
        // responding the way it usually does, and a player who has hit the pause key
        // by accident has to be told before anything else.
        {
            const std::string modes = debug_status(debug);
            if (!modes.empty()) op.hud_lines.push_back({modes, 0xFF80D0FF});
        }
        // GL only, with the inspector: what each pass of the lit frame cost on
        // the GPU two frames ago (gpu::Pipeline's timers never stall a frame).
        if (debug.inspector && display.gl && lit_frame) {
            float ms[gpu::Pipeline::TIMER_COUNT];
            display.gl->gpu_ms(ms, false);
            std::string line = "GPU MS";
            for (int t = 0; t < gpu::Pipeline::TIMER_COUNT; ++t) {
                char part[32];
                std::snprintf(part, sizeof(part), "  %s %.2f", gpu::Pipeline::timer_name(t),
                              static_cast<double>(ms[t]));
                line += part;
            }
            op.hud_lines.push_back({line, 0xFF80D0FF});
        }
        if (debug.inspector) {
            // Reads the cell the cursor names, which the free camera can put outside
            // the world -- describe_cell says so rather than clamping, because "there
            // is no cell there" and "there is an empty cell there" are different
            // answers, and a debug tool that conflates them is the same failure as a
            // legend resolving an unknown colour to Empty.
            op.hud_lines.push_back({describe_cell(run.grid, gridX, gridY), 0xFFE0E0E0});
        }

        // --- the material hotbar ---
        //
        // The selected slot is looked up rather than stored, so current_brush stays
        // the single fact about what is selected. A second index kept beside it is how
        // a highlight ends up on the wrong box after some later code path sets the
        // brush without going through a key.
        op.hotbar_selected = -1;
        for (int i = 0; i < ui::HOTBAR_COUNT; ++i) {
            if (ui::HOTBAR[i].type == current_brush) op.hotbar_selected = i;
        }

        op.run_over = run_over;
        op.won = run.outcome() == Run::Outcome::Won;

        op.settings_open = (screen == Screen::Settings);
        if (op.settings_open)
            op.settings = menu::view(menu_state, offered, running_renderer, view.scale());
        // An expired notice is handed over as no notice at all. The timer is a fact
        // about this loop, not about the drawing, and passing it would put a second
        // copy of "is it still showing" on the far side of the seam.
        if (menu_notice_timer > 0.0) op.notice = menu_notice;

        overlay::draw(canvas, op);

        canvas.present();

        // Surface the frame rate so performance regressions are visible while working.
        frames_this_second++;
        fps_timer += frame_time;
        if (fps_timer >= 1.0) {
            // Only the frame rate is cached -- it is a rate, and a rate needs an
            // interval to be measured over. The brush name and the awake-chunk count
            // are read straight from live state where the string is built above;
            // awake chunks in particular are shown because they explain the frame
            // rate, and a count that lags by a second cannot.
            fps_display = frames_this_second;
            frames_this_second = 0;
            fps_timer = 0.0;
        }
    }

    canvas.destroy_texture(player_tex);
    canvas.destroy_texture(enemy_atlas);
    canvas.destroy_texture(body_atlas);
    view_owner.reset();
    shell::close_display(display);
    SDL_Quit();

    return 0;
}
