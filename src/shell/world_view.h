#pragma once
#include <span>
#include <string>
#include <utility>
#include <vector>
#include "audio/sound.h"
#include "game/camera.h"
#include "game/display.h"
#include "game/scene_activation.h"
#include "game/session.h"
#include "game/settings_menu.h"
#include "physics/grid.h"
#include "present/feedback.h"
#include "render/backdrop_set.h"
#include "render/canvas.h"
#include "render/cell_pack.h"
#include "render/frame.h"
#include "render/lit_frame.h"
#include "render/mood.h"
#include "render/player_anim.h"
#include "scene/props.h"
#include "scene/scene_list.h"
#include "scene/sprites.h"
#include "shell/shell.h"

namespace gpu {
class GlCanvas;
}

namespace shell {

// What the HUD says that is not in the Session: facts about the window, the
// player's hand and the debug keys. Plain data, so a caller with no window can
// make one up.
struct Hud {
    bool show_reticle = false;
    int mouse_x = 0, mouse_y = 0;  // screen pixels
    // The cell under the pointer as it was when the input was sampled, which is
    // the one the step acted on. Not worked out again here: the camera has moved
    // since.
    int cursor_x = 0, cursor_y = 0;

    ElementType brush = ElementType::Sand;
    int brush_size = BRUSH_MIN;
    int fps = 0;

    std::string notice;       // the line under the readout; empty draws none
    std::string debug_modes;  // "PAUSED" and the like; empty draws none
    bool inspector = false;   // the cell under the cursor, and the GPU passes

    // Over as the frame began, so the banner comes up the frame after the step
    // that ended the run and not over the first sight of it.
    bool run_over = false;

    bool settings_open = false;
    menu::View settings;
    std::string menu_notice;
};

// Everything the world is drawn with, and the drawing of it: the render targets,
// the camera, the scene's backdrop, mood and props, the player's walk cycle and
// the sprites the enemies and loose bodies are painted into.
//
// Why a type. All of it used to be locals of main(), so the only true frame --
// the player, the enemies, the props and the HUD over a lit world -- was the one
// in the game's window, and the headless previews each drew a part of it by a
// copy of the code. The game and the capture tool now draw through here, so what
// a capture shows is what the game shows.
//
// Borrows the canvas and owns every texture it makes on it, so it has to be
// destroyed before the display it draws to is closed.
//
// There is one of these, so its fields are grouped by what they are for and not
// packed to save 32 bytes.
class WorldView {  // NOLINT(clang-analyzer-optin.performance.Padding)
public:
    // `gl` is the same canvas when the backend is OpenGL, for the lit frame and
    // the cell pack, and null otherwise. Nothing is drawable until resize() has
    // succeeded once.
    WorldView(gfx::Canvas& canvas, gpu::GlCanvas* gl);
    ~WorldView();
    WorldView(const WorldView&) = delete;
    WorldView& operator=(const WorldView&) = delete;

    // Draws at `size` from now on: everything sized in cells is rebuilt to it.
    // False when that fails, and then nothing has changed and the old size is
    // still being drawn -- except the first time, when there is no old size.
    bool resize(const DisplayMode& size);

    // Takes on a scene's look: its scale, backdrop and mood. Before the world is
    // built, because the scale settles everything measured in cells. A part that
    // will not load is reported and left out; the scene is still playable.
    void enter_scene(const scene_list::SceneDef& def, const scene_activation::Resolved& resolved);

    // Plants the scene's props on the terrain that is actually under them. After
    // the world is built and before its first step: props are not simulated, and
    // terrain that moves later must not drag them with it.
    void plant_props(const scene_list::SceneDef& def, const Grid& grid);

    Camera& camera() { return camera_; }
    const DisplayMode& mode() const { return mode_; }
    // Screen pixels per world cell, for the scene in view.
    int scale() const { return scale_; }
    // The view in cells, with the partial cell at the far edge.
    int padded_w() const { return mode_.padded_w(scale_); }
    int padded_h() const { return mode_.padded_h(scale_); }

    // The GL light pipeline is used for a `light_model multiply` mood only; a
    // legacy mood, and every mood on the SDL renderer, is drawn with the CPU light
    // field. Turning the mood's light off draws that way too, to compare against.
    void set_mood(const mood::Mood& mood) { mood_ = mood; }
    bool toggle_mood_light() { return mood_light_ = !mood_light_; }

    // --- the figure ---
    //
    // The player's walk cycle and facing. Here and not in the simulation because
    // they are presentation: state on the body would be state the determinism
    // tests had to account for.

    // Starts the walk cycle over, for a world that has been rebuilt.
    void reset_player() { anim_ = player_anim::State{}; }
    // Drops the shake, the dust and the sounds not yet taken of a world that is gone.
    void reset_feedback() { feedback_.reset(); }
    // Which way the figure faces: the last direction actually pressed, so a player
    // standing still keeps facing where they were going. Per sample of the keys
    // and not per step, so that it answers a key while the world is paused.
    void face(const Input& input) {
        if (input.left != input.right) facing_left_ = input.left;
    }
    // The drawing's half of a step -- the walk cycle, the shake and the dust, which
    // read what the step reported before the next one clears it: once after every Session::step or replay,
    // and nowhere else. Not inside Session, which src/game/ keeps free of drawing.
    //
    // `follow_player` as draw_world takes it: a shake is felt from the player, or
    // from the middle of a view that has been detached from them.
    void after_step(const Session& session, bool follow_player);
    // The sounds that step asked for, good until the next. Take them after every
    // after_step and not once a frame: a frame can hold several steps. Nothing here
    // plays them, so a headless tool that draws through this makes no noise.
    std::span<const audio::Play> heard() const { return feedback_.heard(); }
    // How much of the shake to draw, 0 to 1. The caller gives 0 whenever the world
    // is not advancing: a shake is stepped by the world, so under a pause, a menu
    // or the end of a run it would otherwise hold the view off its place.
    void set_shake(float share) { shake_share_ = share; }

    // --- drawing ---

    // The world as `session` stands, `alpha` of the way from the step before last
    // to the last. `time_s` drives what drifts and ripples and nothing else; the
    // game hands over the clock, a capture a count of steps. `follow_player`
    // re-aims the camera at the drawn player first; otherwise it is left where
    // camera() was put.
    //
    // Drawing changes nothing it draws from, so the same call twice is the same
    // frame. False if the lit pass failed and the world went down unlit, which is
    // also reported, once.
    bool draw_world(const Session& session, float alpha, float time_s, bool follow_player);

    // The UI over the world last drawn: the readout, the lines under it, the
    // hotbar, the reticle, the end-of-run banner and the settings menu. Never lit.
    void draw_hud(const Session& session, const Hud& hud);

    // Whether the last frame went through the GL light pipeline.
    bool lit() const { return lit_; }

private:
    gfx::Texture prop_texture(const std::string& sprite);
    void load_props(const scene_list::SceneDef& def);

    gfx::Canvas& canvas_;
    gpu::GlCanvas* gl_;

    // Everything sized in cells is a function of the pair (mode_, scale_): the two
    // render targets, the light field, the camera's viewport and the upload rect.
    // When either half moves, rebuild_targets rebuilds all of it.
    DisplayMode mode_{0, 0};
    int scale_ = Camera::DEFAULT_SCALE;
    RenderTargets targets_;
    Camera camera_;

    // The loaded scene's, replaced by every enter_scene. Empty for a scene that
    // names none.
    frame::Backdrop backdrop_;
    backdrop_set::Anchor backdrop_anchor_ = backdrop_set::Anchor::Corner;
    mood::Mood mood_ = mood::legacy();
    bool mood_light_ = true;

    SpriteManifest sprites_;
    // One texture per distinct sprite name, not one per record: nine trees are
    // three images. Across scenes, too -- two that name the same tree share it, so
    // switching needs no texture bookkeeping. It is also the destroy list.
    std::vector<std::pair<std::string, gfx::Texture>> prop_textures_;
    std::vector<PropDef> prop_defs_;
    // Parallel to prop_defs_, holding what only a canvas can answer: the sprite's
    // texture and its native width in world cells. A record whose sprite did not
    // load keeps its slot with a null texture and a width of 0, which is how
    // boot::plant_props -- which knows no textures -- is told about it.
    std::vector<gfx::Texture> prop_tex_;
    std::vector<int> prop_w_;
    // What is drawn: the records that loaded and found ground. Borrows textures.
    std::vector<frame::Prop> props_;

    gfx::Texture player_tex_;
    player_anim::State anim_;
    bool facing_left_ = false;
    present::Feedback feedback_;
    float shake_share_ = 1.0f;
    // after_step calls, against Session::steps_taken: a driver that steps without
    // the animation would otherwise show as an art problem.
    uint32_t ticks_ = 0;
    bool ticks_reported_ = false;

    // The enemies' and the loose bodies' pictures, painted every frame by
    // src/present/ into a buffer its texture mirrors. The rest of this is scratch
    // kept between frames so that drawing one does not allocate it again.
    gfx::Texture enemy_atlas_;
    std::vector<uint32_t> enemy_atlas_pixels_;
    std::vector<frame::EnemySprite> enemy_sprites_;
    std::vector<frame::ArrowSprite> arrow_sprites_;
    std::vector<lit::PointLight> lure_lights_;
    gfx::Texture body_atlas_;
    std::vector<uint32_t> body_atlas_pixels_;
    std::vector<uint32_t> body_pack_;  // GL only: the same atlas as material data
    std::vector<frame::BodySprite> body_sprites_;
    std::vector<frame::HiddenCell> body_hidden_;
    std::vector<frame::SprayDrop> spray_drops_;
    // For the cell upload when the window reaches past the grid.
    std::vector<uint32_t> cell_window_;
    // The same window as per-cell material data, for cells.frag. GL only: the SDL
    // renderer has no shader to read it.
    cell_pack::CellPack cell_material_;
    std::vector<uint8_t> roofed_;  // LitFrame::roofed, kept between frames

    bool lit_ = false;
    bool lit_failure_reported_ = false;  // once, not sixty times a second
};

}  // namespace shell
