# Tuning

The knobs worth turning by feel, where they live, and what each one costs.
Update the row when you retune something. Why a value is what it is, and what was
tried instead, is in the comment above the constant; what changed when is in
`git log -p TUNING.md`.

Scope is deliberately narrow. This lists constants you change to make the game
*feel* different — weight, speed, timing, animation. It is not an index of every
constant in the codebase. Simulation-correctness numbers (`MAX_SUPPORT_CELLS`,
`LIQUID_LEVEL_HEAD`, reaction thresholds) are documented at their point of use.

The movement values below represent an initial baseline for feel tuning.

Rules that apply to everything below:

- **Speeds are `fx` fixed point, not floats — write them as exact rationals.**
  `fx::from_int(500)` is 500 cells/s; `fx::from_ratio(225, 2)` is 112.5.
  Avoid `fx::v(112.5f * 65536)`: compile-time float folding can vary across
  platforms. The value in the `Now` column below is the intended number; the code
  writes it as the rational that produces it exactly. `MAX_STEP_HEIGHT` and
  `FLAP_INTERVAL_STEPS` are plain `int` (counting cells and steps).
- **Velocities are in cells per second, and one cell is 4 screen pixels**
  (`Camera::DEFAULT_SCALE`, [camera.h](src/game/camera.h); a scene may
  override it). The player
  body is 8x20 cells, so "a body height" is 20 cells.
- **Anything measured in `steps` is a fixed simulation step, not a rendered
  frame.** The sim runs at 60 steps/s regardless of display framerate (60 steps = 1 second).
- **Each row links the file that declares the knob, never a line in it.** Line
  links went stale with every unrelated edit above them, and every branch that
  re-pointed them conflicted with every other branch that did. `tuning_test`
  finds an upper-case constant's declaration in the linked file by name, so a
  row whose constant is renamed or removed still fails, and a row whose constant
  merely moved does not. A `#L` link anywhere in this file fails the test.

---

## Player weight and movement

[src/physics/player.h](src/physics/player.h)

| Knob | File | Now | What it does |
|---|---|---|---|
| `MOVE_SPEED` | [player.h](src/physics/player.h) | 112.5 | Horizontal speed. Applied directly to `vel_x` on Left/Right. Instant acceleration and instant stop — there is no inertia. |
| `JUMP_SPEED` | [player.h](src/physics/player.h) | 175.0 | Standing jump. Set out of `GRAVITY` to give a 4-cell jump height. |
| `GRAVITY` | [player.h](src/physics/player.h) | 500.0 | Downward acceleration. At 500 cells/s² it is ~1.5x Earth gravity (treating 1 cell as ~10 cm). |
| `MAX_FALL_SPEED` | [player.h](src/physics/player.h) | 400.0 | Terminal velocity. Higher reads as heavier. |
| `MAX_STEP_HEIGHT` | [player.h](src/physics/player.h) | 3 | Cells of vertical rise the player steps over automatically. 0 is caught on every pebble; 3 walks up powder slopes. |

---

## Flight weight

[src/physics/player.h](src/physics/player.h)

Flight is a deliberate flap mechanic rather than a jetpack: discrete pulses with
cooldown, governed by three constants:

| Knob | File | Now | What it does |
|---|---|---|---|
| `FLAP_IMPULSE` | [player.h](src/physics/player.h) | 177.0 | Upward impulse added to `vel_y` on a flap. |
| `FLAP_MAX_CLIMB` | [player.h](src/physics/player.h) | 98.0 | Ceiling on upward velocity after a flap. Caps sustained ascent rate. |
| `FLAP_INTERVAL_STEPS` | [player.h](src/physics/player.h) | 14 | Steps between flaps while holding the flap key (~4.3 flaps/s). |

---

## Damage and losing the run

[src/physics/player.h](src/physics/player.h)

| Knob | File | Now | What it does |
|---|---|---|---|
| `MAX_HEALTH` | [player.h](src/physics/player.h) | 100 | Maximum health points. |
| `BURN_TEMPERATURE` | [player.h](src/physics/player.h) | 100 | Temperature above which touching cells inflict burn damage. |
| `BURN_DAMAGE` | [player.h](src/physics/player.h) | 2 | Damage per burn tick while in contact with hot cells. With `BURN_INTERVAL_STEPS` this is 20/s: five seconds in flame is death. |
| `BURN_INTERVAL_STEPS` | [player.h](src/physics/player.h) | 6 | Steps between burn ticks. |

---

## Bodies among loose bodies, and in water

[src/physics/player.h](src/physics/player.h), [src/physics/box_body.h](src/physics/box_body.h),
[src/physics/enemy.h](src/physics/enemy.h)

The player and the enemies are boxes outside the grid; the loose bodies are in
it. Where they meet -- standing on a raft, being struck by a falling slab,
walking into a crate, being thrown by a blow -- and how a box moves in water.
Weights are in the loose bodies' units (`Material::weight`: stone 26 a cell,
wood 6, water 10), so a crate against the player is a comparison of two numbers
in one unit. None of these act on a box in a dry world with nothing moving in
it; walking, jumping and flying are unchanged there.

| Knob | File | Now | What it does |
|---|---|---|---|
| `WEIGHT` | [player.h](src/physics/player.h) | 240 | What the player weighs: what a raft it stands on carries, what it pushes back on a body that shoves it with, its share of a blow. Forty cells of wood: a 30x3 raft still floats under it. |
| `DENSITY` | [player.h](src/physics/player.h) | 12 | Per cell. Over water's 10, so the player sinks -- slowly, a sixth of its gravity left -- and walks a pool's bottom. Under 10 floats it, and breaks the `player_test` pool case on purpose (asserted). |
| `PUSH_STRENGTH` | [player.h](src/physics/player.h) | 1000 | How hard walking into a body pushes it, as the weight whose pressing down it equals. Against a crate's grip times its weight: a 10x10 wooden crate (360) slides at about half a walk, a 16x12 stone (3494) does not move. Eases to nothing at walking pace. |
| `SWIM_IMPULSE` | [player.h](src/physics/player.h) | 70 | A wing beat all the way under water. Partly under, the beat is the share of this and `FLAP_IMPULSE`, so a bird breaking the surface climbs out. |
| `SWIM_MAX_CLIMB` | [player.h](src/physics/player.h) | 45 | The climb a beat underwater is capped at; `FLAP_MAX_CLIMB` in water. About 15 cells/s up a pool. |
| `IMPACT_SAFE_SPEED` | [player.h](src/physics/player.h) | 60 | A loose body striking the player slower than this, cells/s, does nothing. Also what crushes enemy pixels (`Enemy::IMPACT_SAFE_SPEED`). |
| `IMPACT_DAMAGE_DIVISOR` | [player.h](src/physics/player.h) | 4 | Damage is the speed over the safe one, times the body's share of the two weights, over this. The speed is held to `MAX_SHOVE_SPEED` first, so a falling stone slab takes a bit under 20 from any height. |
| `KNOCK_STAGGER_STEPS` | [player.h](src/physics/player.h) | 15 | Steps a blow's throw takes the walk key away for, so the walk does not undo the throw. |
| `KNOCK_GROUND_DECEL` | [box_body.h](src/physics/box_body.h) | 900 | How fast a knock skids out on the ground, cells/s². |
| `KNOCK_AIR_DRAG` | [box_body.h](src/physics/box_body.h) | 1/64 | Share of a knock lost a step in the air: a thrown box flies an arc. |
| `MAX_SHOVE_SPEED` | [box_body.h](src/physics/box_body.h) | 150 | Fastest a loose body throws, carries off or strikes a box, cells/s per axis: the troll club's throw. |
| `RIDE_SNAP` | [box_body.h](src/physics/box_body.h) | 2 | Cells a box standing on a body follows it down in a step. What keeps a player on a bobbing raft from flickering into the fall pose. |
| `WADE_FORM_DRAG` | [box_body.h](src/physics/box_body.h) | 1/8 | Speed-squared drag on a box in liquid, v / (1 + k v) with v in cells/step. What slows a dive into a pool. |
| `WADE_DRAG` | [box_body.h](src/physics/box_body.h) | 1/32 | Viscous share of a box's speed lost a step all the way under. Sets the slow sink. |
| `WADE_SLOW` | [box_body.h](src/physics/box_body.h) | 1/2 | Share of its walking speed a box loses all the way under. |
| `PIXEL_WEIGHT` | [enemy.h](src/physics/enemy.h) | 1 | An enemy's weight a surviving pixel: a ghoul (238) weighs what the player does, a troll (2270) ten times that. What an arrow's momentum is divided by. |

---

## Animation timing

[src/render/player_sprite.h](src/render/player_sprite.h) (authored via `tools/player_sheet.py`)

| Animation | Now | Notes |
|---|---|---|
| `idle` | 2 frames, wait 30 | 30 simulation steps per frame (0.5 s). |
| `walk` | 6 frames, wait 6 | 6 steps per frame (36 steps = 0.6 s per walk cycle). |
| `rise` / `fall` | 1 frame, wait 0 | Single-frame directional flight/fall poses. |
| `dig` | 3 frames, wait 8 | 8 steps per frame, non-looping. Runs during dig action. |
| `fly` | 6 frames, wait 3 | 3 steps per frame. Flap cycle. |

---

## Dig tool

[src/physics/tool.h](src/physics/tool.h)

| Knob | File | Now | What it does |
|---|---|---|---|
| `RANGE` | [tool.h](src/physics/tool.h) | 3 body heights | Maximum reach distance from player body center to cursor. |
| `RADIUS` | [tool.h](src/physics/tool.h) | 3/4 body width | Excavation brush radius in cells. |
| `SWING_STEPS` | [tool.h](src/physics/tool.h) | 36 | Length of one dig swing in steps; the dig and its animation share this one clock. Longer than the walk cycle so a swing reads heavier than a stride. |

---

## Fire and steam timing

[src/physics/grid.h](src/physics/grid.h)

| Knob | File | Now | What it does |
|---|---|---|---|
| `STEAM_LIFETIME_MEAN` | [grid.h](src/physics/grid.h) | 200 | Average lifetime in steps for steam cells in contact with surfaces. |
| `STEAM_LIFETIME_SPREAD` | [grid.h](src/physics/grid.h) | 40 | Random jitter range (mean ± spread) for steam lifespan. |
| `FLAME_LIFETIME_MEAN` | [grid.h](src/physics/grid.h) | 13 | Average lifetime in steps for an emitted flame particle. |
| `FLAME_RISE_SKIP_PERCENT` | [grid.h](src/physics/grid.h) | 10 | Percentage chance per step that a flame cell skips rising (produces ragged top edge). |

---

## Liquids

[src/physics/grid.h](src/physics/grid.h). Amounts are in `LIQUID_FULL` units:
4096 is one full cell.

| Knob | File | Now | What it does |
|---|---|---|---|
| `LIQUID_ACCEL` | [grid.h](src/physics/grid.h) | 64 | How hard a difference in amount pushes a cell's sideways velocity, /256 per step. Higher runs faster, but 96 or more stops pools sleeping. |
| `LIQUID_DAMP` | [grid.h](src/physics/grid.h) | 224 | Velocity kept per step, /256. Higher carries a surge further; 244 or more stops pools sleeping. |
| `LIQUID_SPEED_PER_SPREAD` | [grid.h](src/physics/grid.h) | 256 | A liquid's top sideways speed is its `spread` times this, in units a step. Water's spread is 6 ([material.h](src/physics/material.h)), which is 1536, three-eighths of a cell; oil's is 3. A liquid's spread also sets how much of a difference it passes on each step (`2 + 10 / spread`), so a higher spread is runnier both ways. |
| `LIQUID_FLOW_SCALE` | [grid.h](src/physics/grid.h) | 16 | Units per step of the one-byte velocity, so the byte tops out at 127 times this. That has to stay above water's own ceiling, or the byte caps water instead. |
| `LIQUID_DEAD` | [grid.h](src/physics/grid.h) | 16 | A difference smaller than this moves nothing sideways, so a level surface sleeps. Lower levels flatter and settles slower. |
| `LIQUID_MIN_SPREAD` | [grid.h](src/physics/grid.h) | 1024 | A cell holding less than this does not spread onto dry ground: how thin a puddle gets before it stops. |
| `LIQUID_LEVEL_HEAD` | [grid.h](src/physics/grid.h) | 1024 | The smallest difference between two surfaces of one body that pressure moves water across. |
| `LIQUID_LEVEL_RATE` | [grid.h](src/physics/grid.h) | 1024 | The most pressure moves from one surface cell per step: how fast a U-tube is seen to flow. |
| `LIQUID_DISPERSE_RADIUS` | [grid.h](src/physics/grid.h) | 3 | How far a sinking grain reaches to press its water into the pool. Smaller lets a pour lift water out of the pool. |
| `LIQUID_RISE_SCALE` | [grid.h](src/physics/grid.h) | 32 | Steps per cell of a liquid cell's one-byte upward velocity (kept in `ticks`), so it tops out near four cells a step. Zero in any pool at rest. |
| `LIQUID_RISE_GRAVITY` | [grid.h](src/physics/grid.h) | 7 | Taken off a surface cell's upward velocity each step: `BODY_GRAVITY` at that scale, so heaved water falls back like a thrown body. |
| `LIQUID_RISE_DAMP` | [grid.h](src/physics/grid.h) | 224 | Upward velocity kept per step, /256, including as it is handed up a buried column to the surface. Higher carries a deep push further. |
| `SPRAY_MIN_RISE` | [grid.h](src/physics/grid.h) | 24 | A surface cell rising at least this fast (3/4 cell a step) throws a drop of spray instead of heaving. Lower splashes more and sooner. |
| `SPRAY_MASS` | [grid.h](src/physics/grid.h) | 2048 | Most a single drop takes from its cell: half a cell. Bigger drops read as blocks. |
| `SPRAY_MAX` | [grid.h](src/physics/grid.h) | 2048 | Most drops in the air at once; a fixed pool, so past it water heaves instead. |
| `SPLASH_SHARE` | [grid.h](src/physics/grid.h) | 1 | Share of a body's speed (over `SPLASH_MIN_SPEED`) the water it pushes aside is given: out from the body and back along its path. Lower makes a plunge quieter. |
| `SPLASH_MIN_SPEED` | [grid.h](src/physics/grid.h) | 1/4 cell/step | Below this a body displaces water without moving it. At 0 a floating raft's bobs fed waves that kept it bobbing for ever. |
| `MAX_AROUND` | [grid.h](src/physics/grid.h) | 24 cells | How far along a fast body's leading face, and then up beside it, the water in front of the face's middle looks for room. Past it, that water goes behind the body. |

---

## Loose bodies

[src/physics/grid.h](src/physics/grid.h), [src/physics/material.h](src/physics/material.h)

A piece going anywhere other than straight down -- toppling, tumbling, sliding,
being knocked over, floating -- is a rigid body with momentum and spin (see
"loose bodies" in `grid.h`). The per-material columns `weight`, `grip`,
`bounce` and `strength` in `MATERIALS` are physical properties rather than
knobs: real bulk densities in tenths of g/cm³ (stone 26, wood 6, charcoal 4,
sand 16, water 10), friction and restitution in percent, and bending strength
(wood 20000 all but never snaps, stone 3000 cracks on a hard landing, charcoal
300 crumbles). `tests/body_probe.cpp` shows
what each scene does in numbers and pictures; run it after turning any of these.

| Knob | File | Now | What it does |
|---|---|---|---|
| `BODY_GRAVITY` | [grid.h](src/physics/grid.h) | 9/40 cell/step² | Gravity on every loose piece, falling or toppling (falling pieces are bodies too). Higher topples, tumbles and falls faster. |
| `AIR_DRAG` | [grid.h](src/physics/grid.h) | 1/250 | Air drag, per step, times speed squared. Sets the speed a fall eases into, sqrt(gravity / drag), about 7.5 cells/step. Higher falls slower and floatier. |
| `WARM_START` | [grid.h](src/physics/grid.h) | 1/4 | Share of last step's contact impulse each contact starts from. What lets a stack carry its top block's weight to the bottom one. At 1 a toppling stack threw its blocks across the scene; at 1/2 it scattered. |
| `GRIP_ROUGHNESS` | [grid.h](src/physics/grid.h) | 20 | Percent either way a surface's grip varies from spot to spot, so a slide catches and slips. 0 is perfectly uniform. |
| `NUDGE_SPIN` | [grid.h](src/physics/grid.h) | 1/1500 rad/step | Most spin a piece is given as it comes loose. 0 makes every topple of a shape identical. |
| `BALANCE_MARGIN` | [grid.h](src/physics/grid.h) | 1/2 cell | A loose piece whose centre is this close to the edge of its footing is left to the solver instead of being ruled standing. 0 is the knife edge. |
| `IMPACT_LOAD_MAX` | [grid.h](src/physics/grid.h) | 6 | Most times its own weight a landing loads a body with when deciding whether an overhang snaps. Higher breaks more on landing. Strength itself is per material: `strength` in [material.h](src/physics/material.h). |
| `BODY_SOLVER_PASSES` | [grid.h](src/physics/grid.h) | 32 | Contact solver passes per step. At 8 a six-block stack could not carry its top blocks' weight down to the bottom one and never went over. Cost is per contact (about two per face), so it is cheap. |
| `BODY_SLEEP_DRIFT` | [grid.h](src/physics/grid.h) | 1/2 cell | A body held by something that has drifted less than this over `BODY_SLEEP_STEPS` has stopped. |
| `BODY_SLEEP_STEPS` | [grid.h](src/physics/grid.h) | 30 | Half a second. Shorter risks stopping a topple that starts from the very edge of balance before it is past half a cell. |
| `ROLLING_ARM` | [grid.h](src/physics/grid.h) | 1/16 cell | Rolling resistance. Higher stops discs and rubble sooner, but a post only just past its balance point needs more torque than this to get going. |
| `BOUNCE_MIN_SPEED` | [grid.h](src/physics/grid.h) | 3/4 cell/step | Impacts slower than this do not bounce. Lower makes landings livelier and resting bodies jitter. |
| `WAKE_SPEED` | [grid.h](src/physics/grid.h) | 3/8 cell/step | How fast a body must strike a piece at rest to wake it and push it. |
| `PUSH_WAKE` | [grid.h](src/physics/grid.h) | 1/64 cell/step | How hard a body must lean sideways on a piece at rest to wake it -- a domino gone over onto the next. |
| `LIQUID_DRAG` | [grid.h](src/physics/grid.h) | 40 | Viscous share of a fully submerged body's velocity lost per step, /256. Only the settling now: it damps the last of a bob. `LIQUID_FORM_DRAG` does the work at speed. |
| `LIQUID_SPIN_DRAG` | [grid.h](src/physics/grid.h) | 40 | The same for spin, /256. Higher stops a piece turning in water sooner. |
| `LIQUID_FORM_DRAG` | [grid.h](src/physics/grid.h) | 5 | Speed-squared drag in liquid, applied as v / (1 + k v). Sets terminal speed: an 8x6 stone sinks at about 0.6 cells/step. Higher sinks slower and slaps harder into a pool. |
| `LIQUID_ADDED_MASS` | [grid.h](src/physics/grid.h) | 1 | Share of the displaced liquid's weight a body must move along with itself. Why stone gathers speed instead of starting at it, and wood held under rises gently instead of popping. |
| `WATERLINE_SLACK` | [grid.h](src/physics/grid.h) | 3/4 cell | How far above the liquid on a floating body's lower side the waterline it is lifted by may stand. Higher believes more of the side-to-side bob (rafts with a rider buck); lower sinks a raft by the bob and leaves a splashed block bobbing longer. |
| `WATERLINE_EASE` | [grid.h](src/physics/grid.h) | 1/128 a step | How fast the waterline a floating body is lifted by follows the water it sees beside it. Higher follows the water lagging its own bob, which pumps a raft in a narrow pond into bobbing for ever (1/32 still did); lower is slower to notice a pond filling or draining. |
| `FLOAT_SLEEP_DRIFT` | [grid.h](src/physics/grid.h) | 1/8 cell | `BODY_SLEEP_DRIFT` for a body held only by liquid. At 1/2 a floater was stopped mid-bob, found floating and relaunched -- the pop. |
| `REST_SQUARE_ANGLE` | [grid.h](src/physics/grid.h) | 1/10 rad | A body coming to rest within about six degrees of a quarter turn is set down exactly square, so its cells match its sprite and the hand-back does not jump. 0 leaves every rest at its own angle. |
| `SETTLE_STEPS` | [present.h](src/present/present.h) | 10 | Steps over which a body's sprite eases onto the pose its cells will take. Shorter snaps; longer looks like sliding into place. Presentation only. |
| `LOAD_SCAN` | [grid.h](src/physics/grid.h) | 48 | Tallest column of sand counted as load on a piece. Taller is a ceiling that holds itself. |
| `BODY_MAX_STEPS` | [grid.h](src/physics/grid.h) | 1800 | Safety cap: a body still moving after this many steps is frozen where it is. |
| `NOTE_MIN_MASS` | [grid.h](src/physics/grid.h) | 100 | Lightest body (in `weight` units) whose coming loose, landing or splashing is reported to the outside: 4 cells of stone, 17 of wood, 25 of charcoal. Lower and a burning beam's crumbs all raise dust. Reports only; the motion never reads it. |
| `LAND_QUIET_STEPS` | [grid.h](src/physics/grid.h) | 12 | Hits this close together are one landing, unless a later one is over twice as fast. Longer swallows a tumble's separate knocks. Reports only. |
| `SPLASH_QUIET_STEPS` | [grid.h](src/physics/grid.h) | 30 | The same for a body going into liquid. Reports only. |
| `FIRE_QUIET_STEPS` | [grid.h](src/physics/grid.h) | 120 | How long a place and its neighbours must go without anything catching before the next counts as a new fire. Dousing likewise. Reports only. |

---

## Rain on fire

`Grid::step_rain`. Rates are per myriad per step at 100% rain; a scene's `rain=` scales
them. Measure with `burn_probe` (its `rain:` rows).

| Knob | File | Now | What it does |
|---|---|---|---|
| `RAIN_QUENCH_PER_MYRIAD` | [grid.h](src/physics/grid.h) | 200 | How fast rain puts out a burning cell in the open. Higher is out sooner with more wood left. Below about 130 a burning beam at 60% rain breaks up before it is out. |
| `RAIN_COOL_PER_MYRIAD` | [grid.h](src/physics/grid.h) | 1000 | How often a drop halves the heat of anything else it lands on but oil. |
| `RAIN_SOAK_CELLS` | [grid.h](src/physics/grid.h) | 4 | Cells of wood rain soaks down through. Wood up to one cell thicker goes out right through; the heart of anything thicker smoulders. |
| `RAIN_DRIP_CELLS` | [grid.h](src/physics/grid.h) | 2 | The widest gap wet wood drips across onto wood below. Past it, wood is a roof. |

---

## Light

[src/render/light.h](src/render/light.h), [src/render/light.cpp](src/render/light.cpp)

| Knob | File | Now | What it does |
|---|---|---|---|
| `TRANSMIT_CLEAR` | [light.cpp](src/render/light.cpp) | 0.77 | Light transmission factor through empty/air cells per sample block. |
| `ITERATIONS` | [light.h](src/render/light.h) | 24 | Number of propagation passes for the light field. |
| `BLOCK` | [light.h](src/render/light.h) | 4 | Cell block size per light sample (4x4 cells). |

The GL multiply light model (`light_model multiply` moods, `renderer=gl`) runs a
port of this field with the same constants (`LightField::gpu_constants`), so the
rows above tune both. Its own knob:

| Knob | File | Now | What it does |
|---|---|---|---|
| `SUN_MARCH_CELLS` | [pipeline.h](src/gpu/pipeline.h) | 96 | How far the sun's shadow march looks toward the sun, in cells. A cell with no occluder within this many is in full sun; longer finds taller overhangs and costs that many texel reads per visible cell. |
| `lamp_backdrop` (mood default) | [mood.h](src/render/mood.h) | 0.25 | The share of a point light a backdrop layer just behind the world takes; it falls with the square of (1 - depth), so far layers and the sky take almost none. A mood file can set its own (`lamp_backdrop <k>`). |

How hot wood and charcoal glow, in the same light model. These are the `heat` of a
row in the look table, drawing only: what catches and when is the simulation's.

| Knob | File | Now | What it does |
|---|---|---|---|
| wood glow from / full | [material_look.h](src/render/material_look.h) | 60 / 130 degrees | Where wood starts to redden and where it is as red as it gets. It catches at 110 to 150. Lower `from` is a longer warning and a deeper band; under 60, wood a flame only brushed shows it. |
| wood glow colour | [material_look.h](src/render/material_look.h) | 0.24, 0.014, 0.002 | Linear, added to the lit wood. About twice this reads as salmon by day and competes with the flame. |
| charcoal glow from / full | [material_look.h](src/render/material_look.h) | 150 / 245 degrees | Charcoal holds itself at 200 and sits near 240 in a fire, so its edges are duller than its heart. |
| charcoal glow colour | [material_look.h](src/render/material_look.h) | 0.60, 0.075, 0.007 | Linear, in the cracks of its tile. Much more and bloom closes the gaps between them. |
| charcoal glow skin | [material_look.h](src/render/material_look.h) | 0.02 | The share of that on the scales between the cracks. At 0.06 the whole piece went pink. |

---

## Perspective rig (bg_tarn)

[assets/bg_tarn/backdrop.txt](assets/bg_tarn/backdrop.txt), [src/render/depth_rig.h](src/render/depth_rig.h)

Layer parallax factors in a rig set are **not** knobs: each is derived from the
row the layer stands on (`foot_row`). Move the horizon or contact row and every
factor moves together. The knobs are the camera and the motion.

| Knob | File | Now | What it does |
|---|---|---|---|
| `rig` horizon | [backdrop.txt](assets/bg_tarn/backdrop.txt) | 200 | Art row where the ground plane vanishes (factor 0). Must match `HORIZON` in `tools/generate_bg_tarn.py`. |
| `rig` contact | [backdrop.txt](assets/bg_tarn/backdrop.txt) | 264 | Art row where the plane meets the world (factor 1); the terrain surface. |
| `rig` vertical strength | [backdrop.txt](assets/bg_tarn/backdrop.txt) | 0.75 | Share of honest vertical parallax. 1.0 = true camera (plane magnifies 3.2x at the ceiling, 1080p); 0 = bg_valley's locked vertical. |
| `ripple` | [backdrop.txt](assets/bg_tarn/backdrop.txt) | 0.6 cells | Sideways shimmer of lake rows and the sun glint. Keep under 1 cell or rows visibly tear. |
| clouds `drift` | [backdrop.txt](assets/bg_tarn/backdrop.txt) | -0.6 cells/s | Cloud drift with no camera motion. |
| reeds `factor` | [backdrop.txt](assets/bg_tarn/backdrop.txt) | 1.30 | Foreground speed. Above 1.00 is legal only because rig layers wrap. |
| scene `scale` | [scenes.txt](assets/scenes.txt) | 8 | Screen pixels per cell for `bg_tarn` and `bg_tarn_wide`: how close the camera frames the lake (430x180 cells at 3440x1440). 8 is as far out as the current art allows; at 7 `bg_tarn_wide`'s hills tile repeats on screen. |

---

## Camera framing

[src/game/camera.h](src/game/camera.h)

| Constant | Value | What it does |
|---|---|---|
| `Camera::VERTICAL_ANCHOR` | 0.80 | Viewport fraction where player sits vertically (0.5 is centered, 0.80 frames player in lower portion to emphasize sky and terrain). |

---

## Shake and dust

[src/present/feedback.h](src/present/feedback.h)

What the player feels when the world does something. One table, `REACTIONS_TO`,
has a row per kind of event: shake, the size it starts at and the size it is
full at, specks, their speed and their fall. Most rows are zero. The player's
`SHAKE` setting scales the shake and not the dust. `feedback_test trace` prints
the shake of a crate, a slab and a collapse, step by step.

| Knob | File | Now | What it does |
|---|---|---|---|
| `REACTIONS_TO` | [feedback.h](src/present/feedback.h) | landing 0.50, splash 0.30, slam 0.35, knocked 0.25, hurt 0.20; the rest 0 | Trauma each event adds at full strength; the shake is its square. A landing is first felt at 500 (weight times cells a step) and full at 64000, on a log scale. |
| `SHAKE_CELLS` | [feedback.h](src/present/feedback.h) | 1.5 cells | How far the view goes at a trauma of 1; half that sideways. A 70x6 slab moves it about a third of a cell. |
| `TRAUMA_DECAY` | [feedback.h](src/present/feedback.h) | 1/40 a step | How fast a shake dies. A slab is over in a third of a second, the heaviest in two thirds. |
| `SHAKE_STEPS` | [feedback.h](src/present/feedback.h) | 4 steps | Half a swing. Lower buzzes, higher sways. |
| `FELT_WHOLE` | [feedback.h](src/present/feedback.h) | 40 cells | Nearer than this an event is felt whole. |
| `FELT_NOT_AT_ALL` | [feedback.h](src/present/feedback.h) | 200 cells | Further than this it is not felt, and raises no dust. |
| `DUST_GRAVITY` | [feedback.h](src/present/feedback.h) | 1/60 cell/step² | A thirteenth of a loose body's gravity, so dust hangs. |

---

## Sound

[src/audio/sound.h](src/audio/sound.h)

Every sound is made from its row in `RECIPES`: a gliding sine, gliding noise, one
envelope. Which event makes which is the last column of `REACTIONS_TO`. These are
starting guesses, checked for level and length and **not yet tuned by ear**.
`sound_probe all sounds.wav` writes every one of them in a row, and
`sound_probe <log.rec> out.wav` a whole session.

| Knob | File | Now | What it does |
|---|---|---|---|
| `RECIPES` | [sound.h](src/audio/sound.h) | gains 0.09 (dig) to 0.40 (slam) | Length, attack, loudness, pitch, brightness and the fewest steps between repeats, for each sound. |
| `HEARD_WHOLE` | [feedback.h](src/present/feedback.h) | 60 cells | Nearer than this an event is heard whole. |
| `HEARD_NOT_AT_ALL` | [feedback.h](src/present/feedback.h) | 320 cells | Further than this it is silent. Further than a shake is felt, so what happens off screen can be heard. |
| `RAIN_GAIN` | [mixer.cpp](src/audio/mixer.cpp) | 0.10 | How loud the heaviest rain is. A scene's `rain=` scales it. |
| `RAIN_CUTOFF` | [mixer.cpp](src/audio/mixer.cpp) | 3500 Hz | Higher hisses, lower roars. |
| `CEILING` | [mixer.h](src/audio/mixer.h) | 0.8 | No sample is louder than this; past it everything is turned down together. |

---

## Debug camera

[src/game/debug_view.h](src/game/debug_view.h)

| Knob | File | Now | What it does |
|---|---|---|---|
| `PAN_CELLS_PER_SECOND` | [debug_view.h](src/game/debug_view.h) | 200 | Free camera pan speed in cells per second. |
| `PAN_FAST_MULTIPLIER` | [debug_view.h](src/game/debug_view.h) | 4 | Multiplier applied when holding Shift during free camera pan. |

---

## Enemies

[src/physics/enemy.h](src/physics/enemy.h). Each kind of enemy is a `Species`
row (`species::GHOUL`, `species::TROLL`, `species::FISH`, `species::ANGLER`);
the art, and so which pixels can be hit, is the grid in
[src/physics/enemy_art.h](src/physics/enemy_art.h) (ghoul),
[src/physics/troll_art.h](src/physics/troll_art.h) (troll, generated by
`tools/troll_art.py`), [src/physics/fish_art.h](src/physics/fish_art.h)
(fish, generated by `tools/fish_art.py`) and
[src/physics/angler_art.h](src/physics/angler_art.h) (angler, generated by
`tools/angler_art.py`). Every row is checked by the `static_assert`s over
`species::ALL` at the bottom of enemy.h, one a rule.

### Ghoul (`species::GHOUL`) -- the player's 8x20 box

| Knob | File | Now | What it does |
|---|---|---|---|
| patrol speed | [enemy.h](src/physics/enemy.h) | 22 | Wandering walk speed, cells/s. |
| chase speed | [enemy.h](src/physics/enemy.h) | 45 | Speed once it has noticed you. Asserted below the player's `MOVE_SPEED`, so it can always be walked away from. |
| jump speed | [enemy.h](src/physics/enemy.h) | 120 | The hop it makes at a wall it cannot step over while chasing. |
| notice x | [enemy.h](src/physics/enemy.h) | 12 body widths | How close you have to be, horizontally, before it chases. |
| ledge drop | [enemy.h](src/physics/enemy.h) | 1 body height | A wandering enemy turns back at a drop deeper than this. |
| damage | [enemy.h](src/physics/enemy.h) | 8 | Damage per swipe when the boxes touch (needs an arm). |
| attack interval | [enemy.h](src/physics/enemy.h) | 40 | Steps between swipes. |
| collapse percent | [enemy.h](src/physics/enemy.h) | 40 | Below this share of its pixels it collapses into sand. |
| burn pixels per tick | [enemy.h](src/physics/enemy.h) | 2 | Pixels burned away per burn tick, lowest first. |
| knock speed / lift | [enemy.h](src/physics/enemy.h) | 90 / 50 | The swipe's throw, cells/s, away from the ghoul and up: shoves the player off it. |

### Troll (`species::TROLL`) -- a 24x66 box, 52x70 frame

| Knob | File | Now | What it does |
|---|---|---|---|
| box | [enemy.h](src/physics/enemy.h) | 24 x 66 | Asserted over 2.5x the player's height. |
| patrol / chase speed | [enemy.h](src/physics/enemy.h) | 14 / 32 | Slower than the ghoul both ways; its reach does the work. |
| jump speed | [enemy.h](src/physics/enemy.h) | 140 | Heaves itself up a ledge of about 20 cells. |
| max step height | [enemy.h](src/physics/enemy.h) | 6 | Steps over what stops the player. |
| notice x / y | [enemy.h](src/physics/enemy.h) | 20 body widths / 90 | Sees farther, because its slam is slow. |
| damage | [enemy.h](src/physics/enemy.h) | 30 | Per slam. A third of the bar. |
| attack interval | [enemy.h](src/physics/enemy.h) | 50 | Steps it stands spent after a slam -- the window to punish it. |
| wind-up | [enemy.h](src/physics/enemy.h) | 42 | Steps from deciding to slam to the club landing. Asserted long enough to walk out from under. |
| reach | [enemy.h](src/physics/enemy.h) | 20 | How far past its front edge the slam lands. |
| crush radius | [enemy.h](src/physics/enemy.h) | 5 | Radius of ground the slam breaks and throws. Asserted to fit inside the reach with the debris clear of its feet. |
| burn pixels per tick | [enemy.h](src/physics/enemy.h) | 4 | Twice the ghoul's; it has ten times the pixels. |
| wades | [enemy.h](src/physics/enemy.h) | true | Powder never stops it; it shoves sand out of its box. |
| knock speed / lift | [enemy.h](src/physics/enemy.h) | 150 / 130 | The club's throw, forward and up. The crater's own debris stops most of the forward part when the player is in it; the lift remains. |

### Fish (`species::FISH`) -- a 30x66 box, 94x84 frame

| Knob | File | Now | What it does |
|---|---|---|---|
| frame | [fish_art.h](src/physics/fish_art.h) | 94 x 84 | A fifth taller than the troll's 70 rows (asserted). The arm's crown to the soles is 80 cells against the troll's 66. |
| box | [enemy.h](src/physics/enemy.h) | 30 x 66 | The fish's middle and the legs. Tail, snout and lure arm overhang it. |
| patrol / chase speed | [enemy.h](src/physics/enemy.h) | 18 / 40 | Between the troll and the ghoul: long legs walking, not a giant lumbering. |
| jump speed | [enemy.h](src/physics/enemy.h) | 140 | The troll's. |
| max step height | [enemy.h](src/physics/enemy.h) | 6 | The troll's. |
| notice x / y | [enemy.h](src/physics/enemy.h) | 20 body widths / 90 | The troll's: its attack is a wind-up too. |
| damage | [enemy.h](src/physics/enemy.h) | 20 | Per cast. A fifth of the bar: a slap, not a club. |
| attack interval | [enemy.h](src/physics/enemy.h) | 36 | Steps it stands spent after a cast. |
| wind-up | [enemy.h](src/physics/enemy.h) | 36 | Steps from deciding to cast to the hand landing. Asserted long enough to walk out from under. |
| reach | [enemy.h](src/physics/enemy.h) | 18 | How far past its front edge the hand lands. |
| crush radius | [enemy.h](src/physics/enemy.h) | 0 | None: a hand breaks no ground, and `Enemy::attack` skips the crater. |
| burn pixels per tick | [enemy.h](src/physics/enemy.h) | 4 | The troll's. |
| wades | [enemy.h](src/physics/enemy.h) | true | The troll's reason: its own arm shot off is a pile deeper than a step. |
| knock speed / lift | [enemy.h](src/physics/enemy.h) | 110 / 80 | The cast's throw, forward and up, between the swipe and the club. Nothing in its way, so it carries the player about 26 cells. |

### Angler (`species::ANGLER`) -- the fish on tentacles (experimental)

Every row of the fish's table holds for the angler too, value for value (box,
speeds, notice, damage, wind-up, reach, wades, knock): the body and how it hunts are
the fish's. What differs is that its legs and lure are chains of links
([src/physics/tentacle.h](src/physics/tentacle.h)) that bend along their length,
moved by `ANGLER_TENTACLES` in [enemy.h](src/physics/enemy.h):

| Knob | File | Now | What it does |
|---|---|---|---|
| links | [angler_art.py](tools/angler_art.py) | 12 a leg, 12 the lure | Links per tentacle. More bend more smoothly; the lure is nearly twice as long and hooks on itself. A leg's art is still drawn along 8 (`LEG_DRAW_LINKS`), so the finer links changed no pixel. |
| wave steps / amplitude / spread / length | [enemy.h](src/physics/enemy.h) | 110, 1.5, 45 deg, 34 | The travelling wave down each tentacle (two sines, the second three times as quick at a third the size): steps per wave, cells either side at its fullest (midway along, none at the ends) for a tentacle `length` cells long -- longer ones wave further -- phase from one joint to the next. |
| iterations | [enemy.h](src/physics/enemy.h) | 3 | FABRIK rounds a step. The chain carries on from where it stopped, so it need not converge in one step. |
| keep / sag | [enemy.h](src/physics/enemy.h) | 7/8 / 1/20 | The soft chain: share of last step's movement each joint carries on with (Verlet), and cells a step it sags. Higher keep swings on longer after the body; 1 never settles. |
| curl | [enemy.h](src/physics/enemy.h) | 1/8 | Share of the way each joint is sprung toward its smoothed rest bend before the solve. Higher is stiffer; 0 leaves folds to the bend limit. |
| max bend | [enemy.h](src/physics/enemy.h) | 35 deg | The furthest any joint may bend: a safety clamp now, the curl keeps chains inside it. Just over the lure's sharpest joint at rest (34); also bounds the gap filled at the outside of a bend. |
| step lift | [enemy.h](src/physics/enemy.h) | 5 | Cells a foot rises mid-swing. |
| bow | [enemy.h](src/physics/enemy.h) | 1 | Cells a step each leg's middle is pushed outward (rear back, front forward), so slack bows the same way every time -- and so a near-straight leg can buckle toward a foot brought in closer. |
| swing steps | [enemy.h](src/physics/enemy.h) | 12 | Steps a foot's aim takes to reach home, whatever the speed: faster walking makes longer strides, not quicker ones. The foot lands once it is within a cell of home after that, or a whole swing late regardless. |
| swing follow | [enemy.h](src/physics/enemy.h) | 8 steps, zeta 4/5, r 1/2 | Second-order follower the foot chases its swing's aim on, so it lags into a step and settles onto the ground. |
| overlap steps | [enemy.h](src/physics/enemy.h) | 8 | Steps into one foot's swing before the other may lift too. At `swing steps` the gait is strictly one foot at a time. |
| step / settle / brace trigger | [enemy.h](src/physics/enemy.h) | 10 / 3 / 6 | Cells a planted foot may fall behind its home before it steps; once the body has stopped, before it steps to tidy itself under the body; while a strike winds up, before it shuffles to brace. A foot dragged past the leg's reach is pulled after the hip, not teleported. |
| step lead | [enemy.h](src/physics/enemy.h) | 1/2 | Share of a swing's travel home is led ahead by, so a foot lands where the body is going. |
| foot probe | [enemy.h](src/physics/enemy.h) | 4 | Columns either side of home searched for a foothold, nearest first; solid ground is preferred to powder within it. |
| stride | [enemy.h](src/physics/enemy.h) | 24 | Not read by the angler: its feet step on `step trigger` and its bob comes from its feet. Kept because every rig has one. |
| body follow | [enemy.h](src/physics/enemy.h) | 30 steps, zeta 3/4, r 0 | Second-order follower (period, damping, response -- see `tentacle::response`) the body's lean and sink take from the feet. |
| body sink / tilt | [enemy.h](src/physics/enemy.h) | 2 / 12 deg | Most the body sinks or rises with the feet's average height, and tilts toward the lower foot. |
| footfall dip | [enemy.h](src/physics/enemy.h) | 1/4 | Cells a step of downward speed each footfall knocks into the body. |
| walk accel / accel lean | [enemy.h](src/physics/enemy.h) | 4 / 1/2 deg | Cells a second the body gains or loses a step toward its walking speed times the share of legs planted (a foot in the air is a foot not pushing), and radians of lean into each cell a second gained. A stop is dead, not eased. |
| lure follow | [enemy.h](src/physics/enemy.h) | 22 steps, zeta 9/26, r 0 | Second-order follower the bulb swings on. The same motion as the spring it replaced (1/12 of the gap, 1/5 of the speed a step): loose and underdamped, it sways past and swings back. |
| lure sway / reach | [enemy.h](src/physics/enemy.h) | 3 / 10 | Cells the bulb drifts with each breath; cells further forward it is held while chasing. |
| lure raise / arc | [enemy.h](src/physics/enemy.h) | (32,-26) / (88,-24) | Frame points: where the wind-up rears the bulb to (near the lure's full length, so it cannot fold), and what the strike curves over on its way to the ground -- no further out than 6 past where it is aimed. |
| lure hold | [enemy.h](src/physics/enemy.h) | 6 | Steps the bulb is held, trembling, at the top of the wind-up before the whip. |
| lure crack / flourish | [enemy.h](src/physics/enemy.h) | 4 / 3 | Cells across of the bend rolled down the stalk through the whip, and extra wave of the thrash after it lands. |
| lure live / bulb radius | [enemy.h](src/physics/enemy.h) | 3 / 3 | The bulb hurts through the whip and this many steps after it lands, and only what its swept path (this many cells round) touches. The strike is aimed when the wind-up starts, at the target's spot within `reach`. An arrow in the bulb calls a wind-up off and doubles the recovery. |
| hop rest / hop speed | [enemy.h](src/physics/enemy.h) | 30 / 90 | On one leg (the other's foot cut or shot off) it moves only in hops: this many steps stood gathering itself, then a jump at this many cells a second -- about seven cells high, six along at a wander. |
| legless sink / crawl share | [enemy.h](src/physics/enemy.h) | 26 / 1/3 | With no leg left it walks on its lure, which can then no longer strike: the body slumps this many cells down its box onto the ground and moves at this share of its speed. |
| piece steps / wriggle / wriggle steps / push | [enemy.h](src/physics/enemy.h) | 120 / 3 / 50 / 1/16 | A tentacle cut off falls and lies as a chain of its own for this many steps, writhing slowly -- this many cells either side at its free tip, none at the cut, easing out with the square of the time left -- about once every this many steps (speed and size pushed about by a two-octave noise), then crumbles to sand. `push` is the share of the writhe put into its Verlet chain each step, so it flops and rolls. |
| `pad` | [enemy.h](src/physics/enemy.h) | 40 | Under the troll's 56, so the renderer's atlas slots are unchanged. |

### Animation (`Species::rig`, see [src/physics/rig.h](src/physics/rig.h))

Angles are degrees, clockwise on screen with the body facing right: a positive
lean tips forward, a negative arm angle swings the hand forward. The pose moves
where pixels are drawn and hit, never what the body is made of.

| Knob | File | Now (ghoul / troll / fish) | What it does |
|---|---|---|---|
| `stride` | [enemy.h](src/physics/enemy.h) | 14 / 34 / 40 | Cells walked per full step cycle. The gait runs on distance covered, so the feet never skate. |
| `leg_swing` | [enemy.h](src/physics/enemy.h) | 28 / 20 / 24 | Each leg's angle at the far end of a stride. |
| `arm_swing` | [enemy.h](src/physics/enemy.h) | 24 / 8 / 6 | Arms swung against their own side's leg. |
| `bob` | [enemy.h](src/physics/enemy.h) | 1 / 1 / 1 | Cells the body sinks at the far end of a stride. |
| `chase_lean` | [enemy.h](src/physics/enemy.h) | 8 / 6 / 5 | Forward lean while chasing. |
| `chase_arms` | [enemy.h](src/physics/enemy.h) | -80 / 0 / 12 | Arms held out in front while chasing (0 = keep swinging). The fish's is clockwise from its rest pose: the lure held further out and down toward you. |
| `breathe_steps` / `breathe` | [enemy.h](src/physics/enemy.h) | 96, 3 / 150, 2 / 90, 5 | One breath every N steps, heaving the body and swaying the arms. |
| `raise` | [enemy.h](src/physics/enemy.h) | -160 / 150 / -130 | Where the attacking arm starts its stroke: over the head forward (ghoul), back over the shoulder (troll), back over the head toward the tail (fish). |
| `strike` | [enemy.h](src/physics/enemy.h) | 25 / -14 / 25 | Where the stroke ends. Always reached turning clockwise, over the top and down the front. |
| `strike_steps` | [enemy.h](src/physics/enemy.h) | 8 / 6 / 6 | Steps the stroke takes. For the troll and the fish, the last steps of the wind-up. |
| `windup_lean` / `strike_lean` | [enemy.h](src/physics/enemy.h) | 0, 10 / -8, 10 / -4, 14 | Leaning away into the wind-up, then over the blow. |
| `flinch_steps` / `flinch` | [enemy.h](src/physics/enemy.h) | 12, -14 / 12, -5 / 12, -6 | Rocking back when an arrow takes pixels. |
| `pad` | [enemy.h](src/physics/enemy.h) | 14 / 56 / 16 | How far a pose reaches outside the frame. `enemy_test` checks every pose stays inside it; `Enemy::MAX_POSE_PAD` ([enemy.h](src/physics/enemy.h)), the largest of these, sizes the renderer's atlas slots. |

## Bow and arrows

[src/physics/arrow.h](src/physics/arrow.h)

| Knob | File | Now | What it does |
|---|---|---|---|
| `LAUNCH_SPEED` | [arrow.h](src/physics/arrow.h) | 480 | Arrow speed at release, cells/s (8 cells a step). |
| `GRAVITY` | [arrow.h](src/physics/arrow.h) | 150 | Arrow drop. About 8 cells over a 160-cell shot. |
| `DRAW_STEPS` | [arrow.h](src/physics/arrow.h) | 20 | Steps between shots while `E` is held. |
| `STUCK_STEPS` | [arrow.h](src/physics/arrow.h) | 240 | How long a stuck arrow stays in a wall. |
| `BITE_RADIUS` | [arrow.h](src/physics/arrow.h) | 2 | Radius of body an arrow takes out where it lands. Asserted wider than an arm. |
| `FLUID_DRAG_PERCENT` | [arrow.h](src/physics/arrow.h) | 80 | Speed kept per step through water or oil. |
| `WEIGHT` | [arrow.h](src/physics/arrow.h) | 8 | An arrow's weight (`Material::weight`), for the momentum it hands on where it stops: knocks a ghoul back about a quarter of a cell a step, a troll a tenth of that, and tips a post that was only just standing. |
