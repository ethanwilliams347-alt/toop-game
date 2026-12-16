#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include "game/run.h"
#include "render/frame.h"
#include "render/lit_frame.h"

// The presenter: what the frame shows, worked out from the simulation's state.
//
// Everything here reads a `const Run&` and writes plain buffers and records --
// the enemy atlas's pixels, the sprite lists, the HUD's text. It makes no SDL
// call and sees no SDL type: frame.h's record types carry gfx::Rect
// (render/canvas.h), which is SDL_Rect's layout without SDL. So present_test can
// paint a body into the atlas and read the pixels back without a window, which
// the same code inside main()'s frame loop could never be.
//
// It sits between the two halves the rest of the tree keeps apart: it may read
// the simulation (src/render/ may not) and it knows the frame's record types
// (src/physics/ and src/game/ may not). That is why it is its own directory and
// its own source set rather than a file in either. Nothing in it is ever an
// input to a step.
namespace present {

// --- the enemy atlas -------------------------------------------------------
//
// The enemies' bodies, one slot per Run::enemies slot, redrawn every frame from
// each body's surviving pixels in its current pose. A slot is the largest
// species' frame plus the most any pose reaches outside it (Enemy::MAX_POSE_PAD)
// on every side -- a troll's club raised over its head is well above its frame
// -- so any slot can hold any species in any pose. The slots sit in a grid
// rather than one row, which at that size would be wider than the smallest
// texture limit SDL promises.
//
// Built rather than loaded, because there is no fixed picture to load: an enemy
// looks like whatever is left of it, posed however it is standing, and both are
// simulation state (physics/enemy_art.h, physics/rig.h). Every frame rather than
// on change, and only the rectangle each pose covers is written: a few thousand
// pixels a body, against a cache keyed on which body is in which slot in which
// pose, which is a correctness problem in exchange for nothing measurable.
inline constexpr int ENEMY_SLOT_W = Enemy::MAX_FRAME_W + 2 * Enemy::MAX_POSE_PAD;
inline constexpr int ENEMY_SLOT_H = Enemy::MAX_FRAME_H + 2 * Enemy::MAX_POSE_PAD;
inline constexpr int ENEMY_SLOT_COLS = 6;
inline constexpr int ENEMY_SLOT_ROWS = (Run::MAX_ENEMIES + ENEMY_SLOT_COLS - 1) / ENEMY_SLOT_COLS;
inline constexpr int ENEMY_ATLAS_W = ENEMY_SLOT_W * ENEMY_SLOT_COLS;
inline constexpr int ENEMY_ATLAS_H = ENEMY_SLOT_H * ENEMY_SLOT_ROWS;
static_assert(ENEMY_ATLAS_W <= 2048 && ENEMY_ATLAS_H <= 2048,
              "the enemy atlas outgrew the texture size every SDL renderer supports");

// Paints every living enemy into `atlas` (ENEMY_ATLAS_W x ENEMY_ATLAS_H ARGB,
// row-major) and appends one sprite per body to `out`, interpolated to `alpha`
// between the last two steps. Each sprite's `src` is the rectangle of the atlas
// that was written, which is also the rectangle the caller has to upload.
void paint_enemies(const Run& run, float alpha, std::vector<uint32_t>& atlas,
                   std::vector<frame::EnemySprite>& out);

// One point light per lure that is out (Enemy::lure_tip), at its bulb,
// interpolated to `alpha` like the sprites, for the GL multiply light model's
// resolve (lit::append_lights). Read from the Run and never written back:
// the bulb lights the cave, it does not heat or wake anything. Under the legacy
// light model nothing reads these; the painted bulb is its light there.
void lure_lights(const Run& run, float alpha, std::vector<lit::PointLight>& out);

// --- the body atlas ----------------------------------------------------------
//
// Every loose body's picture, unturned, packed into one texture in rows, redrawn
// every frame from the cells it is made of now -- so a beam that chars as it
// falls is drawn charring. A body whose picture does not fit what is left of the
// atlas this frame is simply not packed, and its cells stay in the cell texture
// and are drawn there instead: drawn the old way, never not drawn.
inline constexpr int BODY_ATLAS_W = 1024;
inline constexpr int BODY_ATLAS_H = 1024;

// Paints every loose body into `atlas` (BODY_ATLAS_W x BODY_ATLAS_H ARGB) and
// appends one sprite per body packed to `out`, at `alpha` between the last two
// steps. `hidden` gets every cell of every body packed, for the cell upload to
// draw its fill in instead (frame::HiddenCell). Each sprite's `src` is the
// rectangle written.
//
// A body about to go back to being cells is drawn easing onto them over its last
// SETTLE_STEPS steps, so the hand-back is not a jump. Its cells are a whole-cell
// pose of where it continuously is -- up to half a cell off from rounding, and a
// staircase of shears at an angle -- and the sprite is the continuous pose, so
// without the ease the last frame of one and the first of the other differ by
// that much, all at once.
//
// `pack`, if given, gets the body pack: the same rectangles of the same size of
// atlas, one texel (cell_pack::texel, r first) per cell, for the GL canvas to
// shade a body as the cells it is made of (assets/shaders/body.frag):
//   R  ElementType, 0 outside the body.
//   G  which of its eight neighbours are open to the air, in the body's own
//      frame -- row by row from the top left, the middle skipped. Open is
//      cells.frag's open_air: nothing, steam or flame. What the body lies on
//      closes the edge it covers, as it does between cells; a cell of the body's
//      own the pose rounded into that place does not.
//   B  the same, but in the world's frame at the pose it will be set down in:
//      what cells.frag will find once it is cells. 0 until it starts settling.
//   A  Element::temperature.
inline constexpr int SETTLE_STEPS = 10;
void paint_bodies(const Run& run, float alpha, std::vector<uint32_t>& atlas,
                  std::vector<frame::BodySprite>& out, std::vector<frame::HiddenCell>& hidden,
                  std::vector<uint32_t>* pack = nullptr);

// One drop per drop of spray in the air, `alpha` of the way from where it was at
// the start of the last step to where it is, drawn as translucent as a cell
// holding that much liquid would be (Grid::pixel_of's rule).
void paint_spray(const Run& run, float alpha, std::vector<frame::SprayDrop>& out);

// The mood's tint for what each drop is made of, multiplied into its colour, so a
// splash is the colour of the water it left. Call it in a lit frame only, with
// the look the cells are given; a look that is off changes nothing.
void tint_spray(const lit::CellLook& look, std::vector<frame::SprayDrop>& drops);

// One sprite per arrow in flight or at rest, interpolated like the enemies but
// never snapped: an arrow is never relocated, only moved.
void arrows(const Run& run, float alpha, std::vector<frame::ArrowSprite>& out);

// --- the simulation's numbers, as the renderer reads them ----------------------
//
// The float conversions the simulation does not make. src/physics/ is fixed
// point throughout; these are where its numbers cross into the float the
// renderer multiplies by a screen scale and rounds to a pixel, so a last-bit
// difference here is a pixel that was going to be rounded anyway.

struct Point {
    float x = 0.0f;
    float y = 0.0f;
};

// A position held as a cell and a sub-cell remainder, in cells. The player's now,
// and the one the session remembers from a step ago, have to go through the same
// conversion, or a body standing still is drawn easing between two roundings.
inline Point visual_at(int cell_x, int cell_y, fx::v rem_x, fx::v rem_y) {
    return Point{static_cast<float>(cell_x) + fx::to_float(rem_x),
                 static_cast<float>(cell_y) + fx::to_float(rem_y)};
}

// The player's position including its sub-cell remainder, in cells.
inline Point player_visual(const Player& p) {
    return visual_at(p.cell_x(), p.cell_y(), p.remainder_x(), p.remainder_y());
}

// How far through its swing the dig tool is, 0 up to but not reaching 1, or -1
// between swings -- the form player_anim::Conditions takes.
inline float dig_progress(const DigTool& tool) { return fx::to_float(tool.swing_progress()); }

// --- the HUD's words ---------------------------------------------------------

// The run's readout: HP first, then the bearing to the objective, then the foes
// left and the kills -- the numbers a player is playing against, ahead of the
// diagnostics.
std::string run_readout(const Run& run);

// The engine's instruments: frame rate, brush and awake chunks, with +FALLING
// while the support queue is carrying a piece the chunk count cannot see.
std::string diagnostics(const Run& run, int fps, ElementType brush, int brush_size);

// --- the backdrop's anchor ---------------------------------------------------

// Where a standing-anchored backdrop is exactly the painting: the camera with the
// player standing on the rig's contact row, horizontally at the world's centre.
// Per frame, because it depends on the viewport, which the display mode can
// change under a loaded scene.
void stand_backdrop_anchor(frame::Backdrop& backdrop, int padded_w, int padded_h, int world_w,
                           int world_h);

} // namespace present
