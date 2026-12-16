#include "shell/world_view.h"

#include <algorithm>
#include <cstdio>
#include "game/boot.h"
#include "game/debug_view.h"
#include "game/pacer.h"
#include "gpu/gl_canvas.h"
#include "present/present.h"
#include "render/overlay.h"
#include "ui/hotbar.h"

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
    const std::string path = sprites_.path_for(PLAYER_SHEET_KEY, PLAYER_SHEET_FILE);
    player_tex_ = load_art_texture(canvas_, path.c_str(), true);
    if (player_tex_) {
        const int sheet_w = player_tex_.w, sheet_h = player_tex_.h;
        const int need_w = player_sprite::SHEET_COLS * player_sprite::FRAME_W;
        const int need_h = player_sprite::SHEET_ROWS * player_sprite::FRAME_H;
        if (sheet_w != need_w || sheet_h != need_h) {
            std::fprintf(stderr,
                         "WARNING: %s is %dx%d, but the animation table expects %dx%d "
                         "(%d cols x %d rows of %dx%d).\n",
                         path.c_str(), sheet_w, sheet_h, need_w, need_h, player_sprite::SHEET_COLS,
                         player_sprite::SHEET_ROWS, player_sprite::FRAME_W, player_sprite::FRAME_H);
            std::fprintf(stderr, "         The figure will draw sliced. Either the sheet is the "
                                 "wrong art, or ANIMATIONS in tools/player_sheet.py needs "
                                 "updating and --header re-running.\n");
        }
    }

    // The enemies' bodies, painted every frame by present::paint_enemies into a
    // buffer this texture mirrors; present/present.h has the layout and why it is
    // built rather than loaded.
    enemy_atlas_ = canvas_.create_texture(present::ENEMY_ATLAS_W, present::ENEMY_ATLAS_H,
                                          gfx::Access::Streaming, gfx::Blend::Alpha);
    if (!enemy_atlas_) {
        // Loud, not fatal: the enemies are still simulated and can still be shot,
        // they are just invisible -- which is worse than a missing sprite and is
        // why this says so rather than falling back to nothing quietly.
        std::fprintf(stderr,
                     "WARNING: could not create the enemy texture (%s); "
                     "enemies will not be drawn.\n",
                     canvas_.error());
    }
    enemy_atlas_pixels_.assign(static_cast<size_t>(present::ENEMY_ATLAS_W) * present::ENEMY_ATLAS_H,
                               0u);
    enemy_sprites_.reserve(Run::MAX_ENEMIES);
    arrow_sprites_.reserve(Quiver::CAPACITY);

    // The loose bodies' pictures, the same way; present/present.h has the layout.
    // Without the texture the bodies are still drawn, as cells, the old way.
    body_atlas_ = canvas_.create_texture(present::BODY_ATLAS_W, present::BODY_ATLAS_H,
                                         gfx::Access::Streaming, gfx::Blend::Alpha);
    if (!body_atlas_) {
        std::fprintf(stderr,
                     "WARNING: could not create the body texture (%s); "
                     "moving structure will be drawn as cells.\n",
                     canvas_.error());
    }
    body_atlas_pixels_.assign(static_cast<size_t>(present::BODY_ATLAS_W) * present::BODY_ATLAS_H,
                              0u);
    if (gl_) body_pack_.assign(body_atlas_pixels_.size(), 0u);
}

WorldView::~WorldView() {
    canvas_.destroy_texture(player_tex_);
    canvas_.destroy_texture(enemy_atlas_);
    canvas_.destroy_texture(body_atlas_);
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

void WorldView::after_step(const Session& session, bool follow_player) {
    const Run& run = session.run();
    ++ticks_;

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
    player_anim::update(anim_, cond, 1);

    if (follow_player)
        feedback_.step(run, static_cast<float>(run.player.center_x()),
                       static_cast<float>(run.player.center_y()));
    else
        feedback_.step(run, camera_.view_fx() + 0.5f * static_cast<float>(padded_w()),
                       camera_.view_fy() + 0.5f * static_cast<float>(padded_h()));
}

bool WorldView::draw_world(const Session& session, float alpha, float time_s, bool follow_player) {
    const Run& run = session.run();
    if (ticks_ != session.steps_taken() && !ticks_reported_) {
        std::fprintf(stderr,
                     "WARNING: %u steps taken and %u animated; a step went by without "
                     "WorldView::after_step.\n",
                     session.steps_taken(), ticks_);
        ticks_reported_ = true;
    }

    // Where between the last two simulated states this frame falls, snapped
    // instead on a step the body reports it was relocated rather than moved
    // (Player::teleported -- resolve_overlap's several-cell shove). Both are
    // game/pacer.h. The previous position is the session's, which is what lets
    // alpha keep climbing on the frames that buy no step at all; the flag is the
    // last step's, which is the step that position was taken from.
    const present::Point was = present::visual_at(session.prev_cell_x(), session.prev_cell_y(),
                                                  session.prev_rem_x(), session.prev_rem_y());
    const present::Point now = present::player_visual(run.player);
    const pacer::Interpolated draw_player =
        pacer::interpolate(was.x, was.y, now.x, now.y, alpha, run.player.teleported());

    // Re-aimed at the interpolated position before drawing. main()'s own aim is
    // what its mouse-to-world conversion needs and runs before the step; this
    // one is what the render needs, and using the pre-step camera for it would
    // reintroduce a whole frame of lag between the player and the world.
    //
    // The detached camera has nothing to re-aim -- it is not tracking anything
    // that moved -- so this correction is the attached case's, and applying it to
    // a free camera would drag the view towards the player it was detached from.
    if (follow_player) {
        // follow_mode and not follow, for the reason stated at VERTICAL_ANCHOR:
        // this is the second of the two aiming calls in one rendered frame, and
        // a framing rule applied at one of them and not the other tears the
        // backdrop against the world every frame.
        camera_.follow_mode(draw_player.x + Player::WIDTH / 2.0f,
                            draw_player.y + Player::HEIGHT / 2.0f, padded_w(), padded_h(),
                            session.world_w(), session.world_h(), session.unclamped());
    }

    // What this frame is drawn through: the camera, shaken. A copy, because
    // camera_ is also what the cursor is read through, and a shake must not move
    // what the player is pointing at. The HUD is not drawn through either.
    const present::Feedback::Offset shake = feedback_.shake(alpha);
    const Camera eye =
        camera_.shifted(shake.x * shake_share_, shake.y * shake_share_, padded_w(), padded_h(),
                        session.world_w(), session.world_h(), follow_player && session.unclamped());

    // The camera's view of the grid, into the cell texture. Clamped to the grid's
    // own size so this stays correct if the grid is ever smaller than the
    // viewport; upload_cells has the rest.
    const int visible_w = std::min(padded_w(), run.grid.get_width());
    const int visible_h = std::min(padded_h(), run.grid.get_height());
    // The loose bodies first, because their cells are left out of the upload:
    // each is drawn whole as a sprite, where it continuously is.
    body_sprites_.clear();
    body_hidden_.clear();
    if (body_atlas_) {
        present::paint_bodies(run, alpha, body_atlas_pixels_, body_sprites_, body_hidden_,
                              gl_ ? &body_pack_ : nullptr);
        for (const frame::BodySprite& bs : body_sprites_) {
            const size_t first = static_cast<size_t>(bs.src.y) * present::BODY_ATLAS_W +
                                 static_cast<size_t>(bs.src.x);
            const int pitch = present::BODY_ATLAS_W * static_cast<int>(sizeof(uint32_t));
            canvas_.update_texture(body_atlas_, &bs.src, body_atlas_pixels_.data() + first, pitch);
            if (gl_)
                gl_->upload_body_pack(present::BODY_ATLAS_W, present::BODY_ATLAS_H, bs.src,
                                      body_pack_.data() + first, pitch);
        }
    }
    upload_cells(canvas_, targets_.cells, run.grid, eye, visible_w, visible_h, cell_window_,
                 &body_hidden_);
    if (gl_) {
        cell_material_.pack(run.grid, eye.view_x(), eye.view_y(), visible_w, visible_h,
                            body_hidden_);
        gl_->upload_cell_pack(cell_material_.texels().data(), cell_material_.width(),
                              cell_material_.height());
    }
    present::paint_spray(run, alpha, spray_drops_);
    // With the spray, and so lit and tinted as it is.
    feedback_.paint(alpha, spray_drops_);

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
    lit_ = gl_ && mood_light_ && mood_.light_model == mood::LightModel::Multiply;
    if (!lit_) targets_.light.update(run.grid, eye.view_x(), eye.view_y());
    if (!lit_ && targets_.light.any_light()) {
        canvas_.update_texture(targets_.light_texture, nullptr, targets_.light.pixels().data(),
                               targets_.light.cols() * static_cast<int>(sizeof(uint32_t)));
    }

    // --- the enemies and the arrows, at this frame's alpha ---
    //
    // Painted by the presenter; only the upload is SDL, one rectangle per body.
    present::paint_enemies(run, alpha, enemy_atlas_pixels_, enemy_sprites_);
    if (enemy_atlas_) {
        for (const frame::EnemySprite& es : enemy_sprites_)
            canvas_.update_texture(enemy_atlas_, &es.src,
                                   enemy_atlas_pixels_.data() +
                                       static_cast<size_t>(es.src.y) * present::ENEMY_ATLAS_W +
                                       es.src.x,
                                   present::ENEMY_ATLAS_W * static_cast<int>(sizeof(uint32_t)));
    }
    present::arrows(run, alpha, arrow_sprites_);

    // --- the world layers ---
    //
    // Everything from the clear to the light pass lives in render/frame.cpp, and
    // golden_frame_test checksums the result. What a caller draws after this is
    // UI, and that split is not filing: the light pass is the last thing in the
    // world, and anything drawn after it is deliberately not lit.
    frame::Params fp;
    fp.camera = &eye;
    fp.padded_w = padded_w();
    fp.padded_h = padded_h();
    fp.backdrop = &backdrop_;
    fp.props = &props_;
    fp.cells = targets_.cells;
    fp.has_objective = run.has_objective();
    fp.objective_x = run.objective_x();
    fp.objective_y = run.objective_y();
    fp.player_tex = player_tex_;
    fp.player_x = draw_player.x;
    fp.player_y = draw_player.y;
    fp.facing_left = facing_left_;
    fp.sheet_col = anim_.sheet_col();
    fp.sheet_row = anim_.sheet_row();
    fp.player_box_w = Player::WIDTH;
    fp.player_box_h = Player::HEIGHT;
    fp.enemy_atlas = enemy_atlas_;
    fp.enemies = &enemy_sprites_;
    fp.arrows = &arrow_sprites_;
    fp.body_atlas = body_atlas_;
    fp.bodies = &body_sprites_;
    fp.spray = &spray_drops_;
    fp.light = lit_ ? nullptr : &targets_.light;
    fp.light_texture = targets_.light_texture;

    // Where the backdrop is exactly the painting. Per frame, because a standing
    // anchor depends on the viewport, which the display mode can change under a
    // loaded scene; a corner-anchored set (the bg_valley family) is the painting at the
    // world's top-left, which is an anchor of (0, 0).
    if (backdrop_anchor_ == backdrop_set::Anchor::Standing)
        present::stand_backdrop_anchor(backdrop_, fp.padded_w, fp.padded_h, session.world_w(),
                                       session.world_h());
    fp.time_s = time_s;
    // The lit frame's numbers before the frame code draws: the backdrop's fog
    // is applied as each layer goes down. The cell pack's window is the
    // camera's view, placed on screen where frame::draw_cells puts the cells.
    // Weather and grain run on the simulation's step count, never the clock.
    lit::LitFrame lf;
    if (lit_) {
        mood::fill_lit(mood_, run.grid.environment(), lf);
        lf.origin_x = eye.view_x();
        lf.origin_y = eye.view_y();
        lf.screen_x = -eye.frac_x() * static_cast<float>(eye.scale());
        lf.screen_y = -eye.frac_y() * static_cast<float>(eye.scale());
        lf.scale = eye.scale();
        lf.time_s = fp.time_s;
        lf.step = run.grid.steps();
        if (lf.weather == lit::WEATHER_RAIN) {
            cell_pack::roofed_columns(run.grid, eye.view_x(), eye.view_y(), visible_w, roofed_);
            lf.roofed = roofed_.data();
            lf.roofed_count = static_cast<int>(roofed_.size());
        }
        present::lure_lights(run, alpha, lure_lights_);
        lit::append_lights(lf, lure_lights_.data(), lure_lights_.size());

        // The cells' look (R4a/R4b): the mood's material lines, anchored to
        // the pack's window, animated by the steps taken -- not the wall
        // clock, so a paused world's water stands still. Handed over before
        // the lit frame opens, because the cells draw during compose.
        lit::CellLook look;
        mood::fill_cell_look(mood_, look);
        look.origin_x = eye.view_x();
        look.origin_y = eye.view_y();
        look.step = session.steps_taken();
        gl_->set_cell_look(look);
        present::tint_spray(look, spray_drops_);
        gl_->begin_lit_frame();
        gl_->set_fog(lf);
    }
    frame::compose(canvas_, fp);
    const bool drawn = !lit_ || gl_->resolve_lit(lf);
    if (!drawn && !lit_failure_reported_) {
        std::fprintf(stderr, "WARNING: the lit frame failed (%s); drawing it unlit.\n",
                     gl_->error());
        lit_failure_reported_ = true;
    }
    return drawn;
}

// All of the drawing is render/overlay.cpp's, behind one call. This is the half
// that reads simulation state -- whether the cursor is in reach, what the readout
// says, which lines go under it, which hotbar slot the brush is in -- because
// nothing under src/render/ may ask a Run or a Grid anything.
void WorldView::draw_hud(const Session& session, const Hud& hud) {
    const Run& run = session.run();
    const int dx_cells = hud.cursor_x - run.player.center_x();
    const int dy_cells = hud.cursor_y - run.player.center_y();

    overlay::Params op;
    op.window_w = mode_.window_w;
    op.window_h = mode_.window_h;
    op.ui_scale = mode_.ui_scale();
    op.view_scale = scale_;

    op.show_reticle = hud.show_reticle;
    op.mouse_x = hud.mouse_x;
    op.mouse_y = hud.mouse_y;
    op.in_range = (dx_cells * dx_cells + dy_cells * dy_cells) <= DigTool::RANGE * DigTool::RANGE;

    // HP and the run's numbers first, then the engine's instruments.
    op.hud_text = present::run_readout(run) + "  " +
                  present::diagnostics(run, hud.fps, hud.brush, hud.brush_size);

    // The lines under the readout, pushed in the order they are drawn. A list
    // rather than three calls at three sites, for the reason the cursor in
    // overlay.cpp exists: all of these are conditional, and
    // independently-computed offsets are how two end up drawn on top of each
    // other in whichever combination nobody tried.

    // The recorder's line, drawn only while it has something to say. A permanent
    // REC indicator is worse: this records every session, so an always-on marker
    // would be furniture within a minute and invisible by the time it mattered.
    if (!hud.notice.empty()) op.hud_lines.push_back({hud.notice, 0xFFFFC080});

    // --- the debug lines ---
    //
    // The mode line first, because it is the one that explains why the game is not
    // responding the way it usually does, and a player who has hit the pause key
    // by accident has to be told before anything else.
    if (!hud.debug_modes.empty()) op.hud_lines.push_back({hud.debug_modes, 0xFF80D0FF});
    // GL only, with the inspector: what each pass of the lit frame cost on
    // the GPU two frames ago (gpu::Pipeline's timers never stall a frame).
    if (hud.inspector && gl_ && lit_) {
        float ms[gpu::Pipeline::TIMER_COUNT];
        gl_->gpu_ms(ms, false);
        std::string line = "GPU MS";
        for (int t = 0; t < gpu::Pipeline::TIMER_COUNT; ++t) {
            char part[32];
            std::snprintf(part, sizeof(part), "  %s %.2f", gpu::Pipeline::timer_name(t),
                          static_cast<double>(ms[t]));
            line += part;
        }
        op.hud_lines.push_back({line, 0xFF80D0FF});
    }
    if (hud.inspector) {
        // Reads the cell the cursor names, which the free camera can put outside
        // the world -- describe_cell says so rather than clamping, because "there
        // is no cell there" and "there is an empty cell there" are different
        // answers, and a debug tool that conflates them is the same failure as a
        // legend resolving an unknown colour to Empty.
        op.hud_lines.push_back({describe_cell(run.grid, hud.cursor_x, hud.cursor_y), 0xFFE0E0E0});
    }

    // --- the material hotbar ---
    //
    // The selected slot is looked up rather than stored, so the brush stays
    // the single fact about what is selected. A second index kept beside it is how
    // a highlight ends up on the wrong box after some later code path sets the
    // brush without going through a key.
    op.hotbar_selected = -1;
    for (int i = 0; i < ui::HOTBAR_COUNT; ++i) {
        if (ui::HOTBAR[i].type == hud.brush) op.hotbar_selected = i;
    }

    op.run_over = hud.run_over;
    op.won = run.outcome() == Run::Outcome::Won;

    op.settings_open = hud.settings_open;
    op.settings = hud.settings;
    op.notice = hud.menu_notice;

    overlay::draw(canvas_, op);
}

}  // namespace shell
