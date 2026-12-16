#pragma once
#include <string>
#include <utility>
#include <vector>
#include "game/camera.h"
#include "game/display.h"
#include "game/scene_activation.h"
#include "physics/grid.h"
#include "render/backdrop_set.h"
#include "render/canvas.h"
#include "render/frame.h"
#include "render/mood.h"
#include "scene/props.h"
#include "scene/scene_list.h"
#include "scene/sprites.h"
#include "shell/shell.h"

namespace gpu {
class GlCanvas;
}

namespace shell {

// Everything the world is drawn with, and the drawing of it: the render targets,
// the camera, the scene's backdrop, mood and props.
//
// Why a type. All of it used to be locals of main(), so the only true frame --
// the player, the enemies, the props and the HUD over a lit world -- was the one
// in the game's window, and the headless previews each drew a part of it by a
// copy of the code. The game and the capture tool now draw through here, so what
// a capture shows is what the game shows.
//
// Borrows the canvas and owns every texture it makes on it, so it has to be
// destroyed before the display it draws to is closed.
class WorldView {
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

    // What main() still draws with, until the drawing moves here too.
    RenderTargets& targets() { return targets_; }
    frame::Backdrop& backdrop() { return backdrop_; }
    backdrop_set::Anchor backdrop_anchor() const { return backdrop_anchor_; }
    const mood::Mood& mood() const { return mood_; }
    bool mood_light() const { return mood_light_; }
    const std::vector<frame::Prop>& props() const { return props_; }
    const SpriteManifest& sprites() const { return sprites_; }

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
};

}  // namespace shell
