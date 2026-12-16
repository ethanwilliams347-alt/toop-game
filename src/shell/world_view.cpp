#include "shell/world_view.h"

#include <cstdio>
#include "game/boot.h"
#include "gpu/gl_canvas.h"

namespace shell {

WorldView::WorldView(gfx::Canvas& canvas, gpu::GlCanvas* gl) : canvas_(canvas), gl_(gl) {
    // Which BMP each sprite key resolves to is data -- see src/scene/sprites.h.
    // The literals at the lookups are the fallback, so the code still says what
    // ships; the manifest is how a drawing dropped into assets/ gets in front of
    // them without a code change. A malformed manifest is reported and then
    // ignored wholesale rather than half-applied, because a half-applied rebinding
    // table is a scene where some art moved and some did not.
    std::string error;
    sprites_ = load_sprite_manifest("assets/sprites.txt", &error);
    if (!error.empty()) {
        std::fprintf(stderr, "WARNING: %s\n", error.c_str());
        std::fprintf(stderr, "         every sprite falls back to its shipped file.\n");
    }
}

WorldView::~WorldView() {
    // props_ holds borrowed copies of these, so the cache is what is destroyed.
    for (auto& entry : prop_textures_) canvas_.destroy_texture(entry.second);
    clear_backdrop(canvas_, backdrop_);
    canvas_.destroy_texture(targets_.light_texture);
    canvas_.destroy_texture(targets_.cells);
}

bool WorldView::resize(const DisplayMode& size) {
    if (!rebuild_targets(canvas_, size, scale_, targets_)) return false;
    mode_ = size;
    return true;
}

void WorldView::enter_scene(const scene_list::SceneDef& def,
                            const scene_activation::Resolved& resolved) {
    // The scene's screen scale, applied before anything measured in cells. Both
    // the render targets and the camera's viewport are functions of it, so it has
    // to move first or they are rebuilt to the previous scene's framing.
    //
    // The rebuild is skipped when the scale did not move -- that is
    // Resolved::scale_changed. A failure here is reported and then ignored: the
    // old targets are untouched on failure, so the scene still loads, framed at
    // the previous scale. That is wrong-looking and playable, which beats a black
    // window.
    if (resolved.scale_changed) {
        const int previous = scale_;
        scale_ = resolved.scale;
        if (!rebuild_targets(canvas_, mode_, scale_, targets_)) {
            std::fprintf(stderr,
                         "WARNING: could not rebuild render targets at %dx "
                         "for scene '%s'; staying at %dx.\n",
                         scale_, def.name.c_str(), previous);
            scale_ = previous;
        }
        camera_.set_scale(scale_);
        std::printf("Scale: %dx (%dx%d cells)\n", scale_, mode_.viewport_w(scale_),
                    mode_.viewport_h(scale_));
    }

    // A scene that kept the previous one's scale also kept its cell texture, and
    // the upload only ever rewrites the part the new grid covers.
    blank_cells(canvas_, targets_.cells);

    // After the scale: the stack is drawn in screen pixels, which the lines above
    // have just settled.
    backdrop_anchor_ = load_backdrop(canvas_, def, camera_.scale(), backdrop_);

    std::string mood_error;
    mood_ = mood::load_for_scene(def.mood, "assets/", &mood_error);
    if (!mood_error.empty())
        std::fprintf(stderr, "ERROR: %s\n         drawing scene '%s' in the legacy mood.\n",
                     mood_error.c_str(), def.name.c_str());
}

gfx::Texture WorldView::prop_texture(const std::string& sprite) {
    for (auto& entry : prop_textures_)
        if (entry.first == sprite) return entry.second;
    // A prop's name is already its own key, so the manifest can rebind one without
    // the scene file changing: the record still says `tree_a`, and which drawing
    // that is becomes a swap you can make from the command line.
    const std::string path = sprites_.path_for(sprite, sprite + ".bmp");
    const gfx::Texture tex = load_art_texture(canvas_, path.c_str(), true);
    if (!tex) {
        std::fprintf(stderr,
                     "WARNING: prop sprite '%s' did not load; "
                     "every prop naming '%s' is skipped.\n",
                     path.c_str(), sprite.c_str());
    }
    prop_textures_.emplace_back(sprite, tex);
    return tex;
}

// A malformed prop list is loud and costs every prop, not the bad line. The
// alternative -- skip the row that would not parse -- is a scene that renders,
// renders wrong, and says nothing. props.h has the argument in full.
void WorldView::load_props(const scene_list::SceneDef& def) {
    prop_defs_.clear();
    if (!def.props.empty()) {
        std::string error;
        prop_defs_ = load_prop_list("assets/" + def.props, &error);
        if (!error.empty()) {
            std::fprintf(stderr, "ERROR: %s\n", error.c_str());
            std::fprintf(stderr, "       No props are drawn. Fix the line above and re-run.\n");
        }
    }
    prop_tex_.assign(prop_defs_.size(), gfx::Texture{});
    prop_w_.assign(prop_defs_.size(), 0);
    for (size_t i = 0; i < prop_defs_.size(); ++i) {
        const gfx::Texture tex = prop_texture(prop_defs_[i].sprite);
        if (!tex) continue;  // already warned by prop_texture, once per name
        prop_tex_[i] = tex;
        prop_w_[i] = tex.w;
    }
}

void WorldView::plant_props(const scene_list::SceneDef& def, const Grid& grid) {
    load_props(def);
    props_.clear();
    const boot::PlantingReport planting = boot::plant_props(grid, prop_defs_, prop_w_);
    for (int i : planting.no_ground) {
        std::fprintf(stderr,
                     "WARNING: assets/%s: prop at x=%.1f has no ground "
                     "under it and is not drawn.\n",
                     def.props.c_str(), prop_defs_[static_cast<size_t>(i)].x);
    }
    props_.reserve(planting.planted.size());
    for (const boot::Planted& p : planting.planted) {
        const size_t i = static_cast<size_t>(p.def_index);
        props_.push_back(frame::Prop{prop_tex_[i], prop_tex_[i].w, prop_tex_[i].h, prop_defs_[i].x,
                                     static_cast<float>(p.anchor_y)});
    }
    // For whoever is reading the console; nothing parses it. Printed after
    // planting, so both ways a prop can be dropped -- a sprite that would not
    // load, and no ground under it -- are in the count.
    std::printf("Props: %d of %d placed\n", static_cast<int>(props_.size()),
                static_cast<int>(prop_defs_.size()));
}

}  // namespace shell
