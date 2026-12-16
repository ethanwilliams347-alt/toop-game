# Architecture

Map of the codebase: what each directory is for, which way includes may point,
where to start for a given task, and how one frame flows. Paths are given in
full from the repo root so they can be opened or grepped directly. Symbols are
named, never line numbers, so this file survives code moving.

The rules that hold across the whole tree, and their reasons, are under
*Invariants* below; the rest of this file shows where those lines fall.
The rationale for an individual design is in the header comment of the file
that holds it -- read that before changing the design.

## Invariants

These hold across the whole tree. Each exists for a reason given alongside it; if a
task seems to require breaking one, stop and say so rather than working around it.

- **The simulation has no SDL** — no header, type, or include. `slop_engine` (the
  OBJECT library built from `ENGINE_SOURCES`: all of `src/physics/` plus
  `game/run.cpp`, `game/level.cpp`, `game/input_log.cpp`, `scene/scene.cpp`) links
  nothing, so it never gets SDL's include dirs; that is what keeps the simulation
  headless-testable, and `sdl_boundary_test` fails if that ever changes. Linking
  SDL into `slop_engine`, or moving a file between the source sets in
  `CMakeLists.txt` to fix a build, means the boundary has been crossed.
- **`src/physics/` has no float.** Replay determinism needs every simulation number
  to be reproducible across compilers and `/fp` modes. Use `fx::v` (signed 16.16,
  `src/physics/fixed.h`); `fx::to_float` is for render and tests only.
- **Rendering never feeds simulation.** `light.cpp` and `player_anim.cpp`
  read the grid `const` and write only their own buffers.
  Includes run render → physics, never the reverse.
- **The step loop allocates nothing in steady state.** `Run::step()` /
  `Grid::update()` reuse persistent scratch vectors cleared with `.clear()`;
  those with a hard bound are reserved to it in the `Grid` constructor, and the
  few with none (the support queues, the body pool and its contacts) grow to a high-water mark
  and stay there. No local `std::vector`, `std::string`, or `std::function` in
  anything reachable from `Run::step()`. `alloc_test` counts allocations and
  fails if a replayed step makes any.
- **Parsers reject the whole file, never a single line.** `load_prop_list`,
  `load_level`, `backdrop_set::load`, `mood::load`, `load_scene_list`, and
  `load_sprite_manifest` return empty (a mood: `legacy()`) and set `*error` on
  the first malformed record; callers log to `stderr` and continue degraded. Don't
  add per-line skip-and-continue — a scene that renders wrong silently is the
  failure this design prevents (`src/scene/props.h` has the full argument).
- **Assets stage at build time.** A POST_BUILD step copies `assets/` (minus
  `assets/wip/`) next to the exe. Bind sprites with
  `python tools/load_sprite.py <key> <file.bmp>`; don't hardcode asset paths.

## Model in one paragraph

A falling-sand world: a grid of cells, one material each, advanced by a
cellular automaton at a fixed 60 Hz step. The player, enemies and arrows are
*not* cells -- they are bodies outside the grid that query it and change it only
through a few verbs (`Grid::set_element`, `swap_elements`, `displace`, the dig
tool). A run is a pure function of (seed, starting world, one `Input` per step),
so a recorded session replays exactly and nearly every decision is testable by a
headless C++ executable. SDL is a thin shell at the edge: window, event pump,
textures, draw calls.

## Where to start

| Task | Start in | Also touch / check |
|---|---|---|
| Cell behaviour (falling, flow, heat, burning) | `src/physics/grid.cpp`, `src/physics/material.h` | `grid_test`, `golden_frame_test`, `grid_bench --focus` |
| New material | `src/physics/material.h` (`MATERIALS`, including its `weight`, `grip`, `bounce`), `src/physics/element.h` | `src/scene/legend.h` if it can be painted in a scene BMP; `src/ui/hotbar.h` if it's on the hotbar |
| Reaction between materials | `src/physics/reaction.h` (`REACTIONS`, ordered) | `static_assert`s in `reaction.h` |
| Liquids (water, oil) | `src/physics/grid.cpp` (`step_liquid`, `transfer_liquid`, `level_liquid`, `disperse_liquid`) | see *Liquids* below; `tests/fluid_probe.cpp` |
| Structural collapse, toppling, loose bodies | `src/physics/grid.cpp` (support), `src/physics/bodies.cpp` | `collapse_test`, `tests/body_probe.cpp`, `TUNING.md` |
| Player movement or feel | `src/physics/player.h` / `.cpp` | `TUNING.md` in the same commit; `player_test`, `tuning_test` |
| Dig or bow | `src/physics/tool.h` / `.cpp`, `src/physics/arrow.*` | `tool_test` |
| Enemy behaviour | `src/physics/enemy.h` / `.cpp` (`species::GHOUL/TROLL/FISH/ANGLER`), `rig.h`, `tentacle.h` | `enemy_test` |
| Enemy body shape / hitbox | `src/physics/*_art.h`, `body_art.h` | the art *is* the hitbox |
| Per-step order, commands, win/loss | `src/game/run.cpp` (`Run::step`) | `src/game/events.h`; `run_test`, `alloc_test` |
| Scene start-up | `src/game/level.cpp` (`level::start`), `src/game/boot.h`, `scene_activation.h` | `level_test`, `boot_test` |
| Recording / replay | `src/game/session.*` (the step and the recorder), `src/game/input_log.*` (the file), `src/game/replay.h` (rebuilding the world) | `replay_test`, re-blessed by `replay_bless`; `grid_bench` replays `session.rec` |
| Camera, window modes, `settings.txt` | `src/game/camera.h`, `src/game/display.h` (decisions), `src/shell/shell.*` (SDL calls) | `camera_test`, `boot_test` (start-up choice, size lists, the file) |
| Debug keys, settings menu | `src/game/debug_view.h`, `src/game/settings_menu.h`, `src/main.cpp` (event switch) | `debug_test`, `shell_test` (the menu) |
| Asset file format | the parser in `src/scene/` (or `src/render/backdrop_set.*`, `src/render/mood.*`), `src/util/text_record.h` | the file's own header in `assets/`; `*_list_test`, `props_test`, `sprites_test`, `backdrop_set_test`, `mood_test` |
| Rain and wind over a world | `assets/scenes.txt` (`rain=`, `wind=`), `src/physics/environment.h`, `level::start`; drawn by `mood::fill_lit` | `scene_list_test`, `level_test`, `mood_test` |
| What rain does to fire | `Grid::step_rain`, `rain_reaches`, `RAIN_*` in `grid.h` | `grid_test`, `replay_test` (`rain`), `burn_probe` (its rain rows) |
| New scene | `assets/scenes.txt`, a level file, BMPs | `scene_test`, `scene_list_test` |
| Bind a sprite | `python tools/load_sprite.py <key> <file.bmp>` | never hardcode asset paths |
| What appears on screen from game state | `src/present/present.*` | `present_test` |
| How an event feels: shake, dust, which sound | `src/present/feedback.*` (`REACTIONS_TO`) | `feedback_test` (`trace` prints the shake), `TUNING.md` |
| What a sound is made of, or how sounds mix | `src/audio/sound.h` (`RECIPES`), `src/audio/mixer.*` | `audio_test`; `sound_probe` writes a WAV; `TUNING.md` |
| What the world reports doing | `src/physics/world_note.h`; `Grid::note*` in `grid.cpp` and `bodies.cpp` | `world_note_test` (`trace` prints each event); `replay_test` unchanged |
| Draw order, layers, light pass | `src/render/frame.cpp` (`frame::LAYERS`); on GL with a multiply mood, `src/gpu/pass_graph.h` | `golden_frame_test`, `gl_frame_test` |
| Lighting, atmosphere, material looks | `src/render/light.*` (CPU, the reference); `src/render/mood.*` (the scene's `*_mood.txt`); `src/gpu/pipeline.*` + `assets/shaders/light_*.frag`, `sun.frag`, `resolve.frag`, `weather*`, `bloom_*.frag`, `post.frag`, `cells.frag` (GL multiply model) | `light_test`, `gl_frame_test`, `preview_light.exe`, `replay_shot.exe`, `grid_bench --focus` light rows |
| Player animation | `src/render/player_anim.*` | `src/render/player_sprite.h` is generated -- regenerate with `python tools/player_sheet.py --header` |
| HUD, reticle, hotbar, menu drawing | `src/render/overlay.*`, `src/ui/*` | `golden_frame_test` |
| Parallax backdrops | `src/render/backdrop_set.*`, `backdrop_wrap.h`, `depth_rig.h`; generators in `tools/generate_bg_*.py` | `backdrop_test`, `backdrop_set_test`, `rig_test` |
| Textures, render targets, cell upload | `src/shell/shell.*` | `shell_test` |
| OpenGL backend, shaders | `src/gpu/` (`gl_canvas.*`, `pipeline.*`, `pass_graph.h`, loader list `gl_funcs.inl`), `assets/shaders/` | `gl_frame_test` (GL vs SDL within +-3 levels on 99.5% of pixels; the lit passes; skips without a GL context), `replay_shot.exe` |
| What a frame is drawn with, HUD wiring | `src/shell/world_view.*` | `replay_shot.exe`; the parts have their own suites |
| Frame loop, wiring | `src/main.cpp` (its header comment lists what moved out and where) | |
| Build / which target links what | `CMakeLists.txt` (each set has a comment explaining its boundary) | `sdl_boundary_test` |

## Layers and allowed includes

```
                 src/main.cpp  (frame loop, SDL event switch, wiring)
                    |
     +--------------+---------------+-----------------+
     |              |               |                 |
   shell/        render/         present/           game/
  (SDL)        frame,overlay:SDL  (const Run ->      (Run, boot, level,
               light,anim,         records; no       pacer, camera,
               backdrops: no SDL   SDL calls)        debug, menus, log)
                     |                 |                 |
                     +-- reads const --+-------+---------+
                                               v
                                           physics/   <--- scene/
                                                           (parsers for assets/)
           util/ (header-only, std only) is below scene/ and render/backdrop_set
           audio/ (std only) is below present/ (sound.h alone) and shell/ (the mixer)
```

Arrows point from includer to included.

| Directory | May include | Must not include | SDL |
|---|---|---|---|
| `src/physics/` | itself, std | anything else in `src/` | never |
| `src/scene/` | `physics/`, `util/` | `render/`, `game/`, `present/`, `shell/` | never |
| `src/util/` | std | everything in `src/` | never (and not includable from `physics/`: it uses float) |
| `src/audio/` | std | everything else in `src/` | never |
| `src/game/` | `physics/`, `scene/` | `render/` record types, `present/`, `audio/`, `shell/` | no |
| `src/present/` | `game/`, `physics/`, `render/frame.h` record types, `audio/sound.h` | `shell/`, `audio/mixer.h` | headers only (via `frame.h`), no calls |
| `src/render/` light, player_anim, cell_pack, hidden_cell, backdrop_set, backdrop_wrap, depth_rig, mood, lit_frame | `physics/` (read const), `util/`, each other | `game/run.h`, `present/`, `shell/` | never |
| `src/render/` frame, overlay; `src/ui/` | the above, `game/camera.h`, `game/display.h`, `game/settings_menu.h` (the menu's rows as text), `physics/material.h` (hotbar) | `game/run.h`, `present/`, `shell/` | yes |
| `src/gpu/` | `render/canvas.h`, `render/lit_frame.h` (both std-only), std | everything else in `src/` | yes (SDL's GL context and `SDL_opengl.h`; only `gl.h` includes the latter) |
| `src/shell/`, `src/main.cpp` | anything | | yes |

## Code map

### `src/physics/` -- the simulation (no SDL, no float; `fx` 16.16 from `fixed.h`)

- `grid.h` / `grid.cpp` -- `Grid`: falling, flowing, heat, reactions, structural
  support and collapse. Culled by 64x64 chunks that sleep when nothing moves.
  Cell writes go through `set_element` / `swap_elements` (`displace` resolves to
  `set_element`).
- `bodies.cpp` -- the non-cellular part of `Grid`: loose bodies. A piece that
  loses its support, topples, is knocked over or lands off balance becomes a
  rigid body (centre of mass, velocity, spin, mass and inertia from
  `Material::weight`), solved with sequential impulses, friction and
  restitution against contacts read off the grid, buoyancy and drag in liquid,
  and the weight of what rests on it. Bodies wake and push pieces at rest.
  A body cut, dug or burnt through becomes one body per part, each keeping the
  motion it had (`split_body`).
  Poses are Paeth shears, so cells are permuted, never resampled; the body lives
  in the grid throughout. Also the balance check, which weighs a piece with
  everything resting on it.
- `element.h` (what a cell holds), `material.h` (`MATERIALS`), `reaction.h`
  (ordered `REACTIONS`).
- `body_coupling.cpp` -- the loose bodies seen from outside the grid (the
  "Coupling" block at the bottom of `grid.h`): which body is at a cell, how it
  moved there last step (cells/second), its mass, a stable id, and
  `queue_impulse` -- a fixed queue of pushes from entities, applied on the next
  step by one call in `step_tipping` just before the contact solve. A push on a
  piece at rest that stands on something wakes it, by `gather_contacts`' rule.
- `box_body.h` -- AABB-vs-grid collision shared by player and enemies, and the
  box meeting what moves under it: shoved out of a body that moved into it
  (`shove`), riding one (`stick`, `ride`), a decaying knock velocity
  (`push_x`), buoyancy and drag in liquid (`wade`). Entities push bodies through
  `Grid::queue_impulse`; the player, which holds the grid const, reports its
  pushes (`Player::push`) and `Run::step` queues them.
- `player.h` / `.cpp` -- `Player`: movement, health. Holds the grid `const`;
  never writes a cell.
- `tool.h` / `.cpp` -- the player's verbs (dig, bow); the only player-side code
  that writes the grid.
- `enemy.h` / `.cpp`, `rig.h` -- enemies and the skeleton their pixels hang on.
- `tentacle.h` -- limbs that bend along their length: a chain of links, each a
  rig turn: a soft Verlet chain (`drift`) sprung toward its rest curl (`curl`),
  solved by FABRIK, with a travelling wave on top. A species opts in
  with `Species::tentacles`; each chain takes over one rig part. Also the
  second-order follower (`Response`, `follow`) the bulb and the body's lean
  and sink move on, and the swept test (`sweep_touches`) a lure strike hits by.
  Feet step from a planned home (`Enemy::plan_steps`), not on the stride, on a
  spring and with overlap; the body gathers speed (`Enemy::walk_speed`).
  After a sever (`Limb::intact`, `Limb::role`) the body hops on one leg or
  drags itself on its lure. The piece cut off stays in the body's own mask,
  posed by its own Verlet chain held in the same `Limb` (`Enemy::move_pieces`),
  so it is drawn and hit like any tentacle with no pool or render path of its
  own, and crumbles to sand when it times out or leaves the pad.
- `body_art.h`, `enemy_art.h`, `troll_art.h`, `fish_art.h`, `angler_art.h` --
  enemy bodies as character grids. Here, not in `assets/`, because the picture
  *is* the body: which pixels exist decides where an arrow hits. `troll_art.h`,
  `fish_art.h` and `angler_art.h` are generated by `tools/troll_art.py`,
  `tools/fish_art.py` and `tools/angler_art.py` (`--header`); don't edit them. The art is checked at compile time (every pixel
  connected, every row the right width, one `static_assert` per rule over
  `species::ALL`), which is why MSVC builds with a raised `/constexpr:steps`.
- `arrow.h` / `.cpp` -- arrows, as points outside the grid.
- `world_note.h` -- what `Grid::update` reports having done: a piece coming
  loose, landing or splashing, something catching or being doused. Output only,
  a fixed array cleared each step. The rules for what counts as one occurrence
  (a tumble, a raft, a spreading fire) are in `grid.h`, "telling what happened".
- `environment.h` -- the weather as the simulation's own fact: `env::Def` (rain
  percent, wind degrees) from the scene's row, held by `Grid`, and
  `env::at(def, step)`, a pure integer function. `level::start` sets it, `Grid::reset`
  clears it, and the renderer reads it through `Grid::environment()`. A recording's
  start fingerprint includes it when it is not calm and dry.
- Rain is a rate, not cells (`Grid::step_rain`, the "rain" block in `grid.h`). Where the
  column above is open (`rain_reaches`: wood soaks a few cells through) it puts out
  Fire and Charred in steam that holds no water, cools anything else hot but oil, and
  stops wood catching (`try_react`). It acts only on cells the sweep already visits,
  so it wakes nothing and a dry world pays one branch a cell. What stops it is
  `stops_rain` in `material.h`, held equal to `material_look::stops_rain` by a
  `static_assert`, so the drawn rain and the simulation's agree.
- `random.h` -- stateless randomness: f(position, step, seed).
- `fixed.h`, `fixed_trig.h`, `int_math.h` -- integer arithmetic for all of the above.

### `src/game/` -- the run (SDL-free; `run`, `session`, `level`, `input_log` are .cpp, the rest header-only)

- `run.h` / `.cpp` -- `Run`: one playthrough; owns `Grid`, `Player`, enemies
  (and the tentacled ones' `Enemy::Chains`, a smaller pool of their own, so
  `Run` is not copyable), quiver, dig tool. `Run::step(const Input&)` advances one step. `Input` is plain
  bools + cursor (no SDL keycodes) and carries one-shot `Command`s, so every
  world change is in the recorded stream.
- `session.h` / `.cpp` -- `Session`: a `Run` plus its recording, the queue of
  commands waiting for a step, and the player's previous position. The only
  thing that steps the game: `main()` and every replay go through it, and it
  hands out the `Run` const.
- `events.h` -- what happened in a step (kills, hits, slams, digs, and the grid's
  world notes) for shake, dust and sound to react to.
- `level.h` / `.cpp` -- `level::start`: everything between choosing a scene and
  its first step.
- `boot.h`, `scene_activation.h` -- decisions `main()` makes before the first
  frame and on scene switch, extracted for testing.
- `pacer.h` -- fixed-step pacer: steps per wall-clock frame and interpolation
  alpha. Told the elapsed time; never reads a clock.
- `camera.h` (cell -> screen pixel), `display.h` (window sizes and modes,
  `settings.txt`, the start-up choice).
- `debug_view.h` (pause, single-step, free camera, cell inspector),
  `settings_menu.h` (state machine: values, apply, confirm-or-revert).
- `input_log.h` / `.cpp` -- `SLOPREC` recording: seed, starting world, one
  `Input` per step. F9 writes `session.rec`. Also the fingerprints replays are
  compared by.
- `replay.h` -- loads the scene a log names and starts it. Calls the scene
  loaders, so its users link `slop_scene_props` too.

### `src/scene/` -- authored files into records (no SDL; each parser rejects a malformed file whole)

- `scene_list.*` -- `assets/scenes.txt`: five positional fields, then named
  (`mode=`, `size=WxH`, `scale=`, `level=`, `backdrop=`, `mood=`, `rain=`,
  `wind=`).
- `bmp.*` -- reads material and albedo BMPs without SDL; `legend.h` is the
  frozen colour -> material table they're authored in.
- `scene.*` -- `Scene`, `load_scene` (stamps into a `Grid`).
- `level_list.*` -- level file: player start, objective, enemy placements.
- `level_files.*` -- loads everything a scene row names; shared by game and
  replay bench.
- `props.*` (non-simulated props), `sprites.*` (`assets/sprites.txt` manifest).

### `src/util/`

- `text_record.h` -- shared reading for every line-per-record file: `#`
  comments, the name check that keeps paths inside `assets/`, strict number
  readers (whole field or error), the `path:line: why` error format. Used by
  `scene/`, `render/backdrop_set` and `render/mood`. Header-only, in no source set.

### `src/present/`

- `present.h` / `.cpp` -- the one place that reads both `const Run&` and the
  frame record types: paints the enemy atlas, builds enemy/arrow sprite lists,
  writes HUD text. No SDL calls.
- `feedback.h` / `.cpp` -- `Feedback`: one table from `Event::Kind` to a camera
  shake, a burst of specks and a sound, stepped once per simulation step. The
  specks go out with the spray, so they are lit. `heard()` is the sounds the last
  step asked for, at most one of each; nothing here plays them. Adding an event
  kind without a row does not compile.

### `src/audio/` -- no SDL, no engine

- `sound.h` -- `Sound`, and `RECIPES`: how each one is synthesised, a row apiece.
  Header-only, so naming a sound needs no link.
- `mixer.h` / `.cpp` -- `Mixer`: voices, the rain bed, master level and limiter,
  into a buffer of stereo floats. Runs on the device's thread, so no allocation,
  lock or clock. The samples don't depend on the size of the buffer asked for.

### `src/render/`

- SDL-free: `light.*` (emissive light field), `player_anim.*` (which sheet
  frame), `backdrop_set.*` (parses `backdrop.txt`), `backdrop_wrap.h`,
  `depth_rig.h` (parallax arithmetic), `cell_pack.*` (the visible window as
  one RGBA8UI texel per cell -- type, amount or ticks, temperature, flags --
  for a cell shader; reads `Grid::cell_data()` const and never
  `Element::color`; the bit layout a shader mirrors is in its header),
  `hidden_cell.h` (`frame::HiddenCell`, split out of `frame.h` so this layer
  can read it; `fill_type` is set by `present::paint_bodies`), `mood.*` (parses a scene's
  `*_mood.txt`: light model, ambient/sun, fog, bloom, grade LUT, vignette,
  grain, fog or dust in dry air, rain speed, point lights, per-material looks; `mood::legacy()` is
  today's look and what a scene with no `mood=` gets). The mood is loaded on
  scene switch (`WorldView::enter_scene`); on GL a `light_model multiply` mood is drawn
  by the light pipeline (`src/gpu/`, below), which reads all of it: ambient,
  sun and point lights in the resolve, fog on the backdrop layers, bloom,
  grade LUT, vignette and grain in post, weather in its own pass, and the
  per-material looks in `cells.frag`. A legacy mood, and every mood on the
  SDL renderer, draws today's look. `mood::fill_lit` turns one, with the
  world's rain and wind (`Grid::environment()`), into the
  pipeline's numbers (`lit::LitFrame`) and the cell look
  (`lit::CellLook`). F3 (GL) reloads the active scene's mood file in place. Format: `src/render/mood.h`, summary in `assets/README.md`.
- `material_look.h` -- how each material is drawn: a constexpr row per
  `ElementType` with its class (`Shade`: air, powder, solid, clear, film, vapour,
  flame), emission, material-view colour and glow when hot (`Heat`: colour, the
  degrees it runs between, how much shows off the tile's cracks). The only place a class is stated;
  `occludes`, `open_air`, `stops_rain` and `takes` (which `material` fields a mood
  may set) derive from it. The shaders get it as uniforms by type and name classes,
  never materials.
- `lit_frame.h` -- std-only records the GL light pipeline is told:
  `lit::LightConstants` (filled by `LightField::gpu_constants()` from the CPU
  field's own tables, so the GPU port propagates with the same numbers, and from
  `material_look.h`) and
  `lit::LitFrame` (the mood's ambient/sun/point lights plus where the cell
  pack sits this frame, plus the fog, bloom, post and weather numbers),
  `lit::CellLook` (the mood's `material` lines -- tint, tile texture, rim,
  reflect, spec, depth per type -- plus the sun direction, the pack's world
  origin and the step, handed to `GlCanvas::set_cell_look` before compose),
  and `lit::append_lights` (a frame's dynamic lights, the anglers' lures from
  `present::lure_lights`, after the mood's own). Shared by `render/light`, `render/mood` and `src/gpu/`
  without any of them including the others.
- `canvas.h` -- `gfx::Canvas`, the drawing seam (draw colour/blend, clear,
  fill_rect, blit, blit_ex, textures as `gfx::Texture` handles). No SDL.
  `blit_cells` is the cell layer's one draw: a plain blit by default (all
  `SdlCanvas` does), overridden by `GlCanvas` to draw through `cells.frag`;
  `blit_body` is the same for one loose body (a turned blit, or `body.frag`).
  `sdl_canvas.*` -- `gfx::SdlCanvas`, the SDL_Renderer backend, and the only render
  file that calls SDL's renderer; golden_frame_test checksums it over a software
  renderer. The other backend is `gpu::GlCanvas` (below).
- Draw through `gfx::Canvas`: `frame.*` -- `frame::compose`, walks `frame::LAYERS`
  in draw order; `overlay.*` -- screen-space layer (reticle, HUD, hotbar, run-over
  wash, settings screen) drawn after the world.
- `player_sprite.h` -- generated; don't edit.

### `src/gpu/` -- the OpenGL 3.3 core backend

- `gl_canvas.*` -- `gpu::GlCanvas`, a `gfx::Canvas` that batches every fill and
  blit as quads (one shader, `assets/shaders/sprite.*`; fills sample a 1x1 white
  texture) into an offscreen framebuffer the window's size, then blits it to
  the window and swaps on `present()`. Its plain draws are a parity backend: same blend
  equations as SDL, and destination rects truncated field by field the way
  SDL's software renderer does, so the frame matches `SdlCanvas`'s. Reads the
  drawable size at the first draw of each frame, so `shell::apply_window` resizing
  the window is all a mode change needs. `reload_shaders()` (F5) keeps the old
  program on a failed compile; `read_pixels()` feeds `gl_frame_test` and F12.
- The cells (R1): `blit_cells` draws the cell texture with
  `assets/shaders/cells.frag` (on `sprite.vert`), sampling the colour texture
  on unit 0 and the material pack on unit 1 -- an RGBA8UI texture filled by
  `upload_cell_pack()` from `cell_pack::CellPack::texels()`, which `WorldView`
  packs each frame only when `display.gl` is set (same window as
  `shell::upload_cells`, the colour still uploaded straight from
  `Grid::get_pixels()` with `GL_UNPACK_ROW_LENGTH`). `CellView` picks the
  shader's mode: `Legacy` (default) outputs the colour exactly as a blit would;
  `Material` (F10) flat-colours cells by type and flags; `Raw` writes the pack's
  bytes, which `gl_frame_test` reads back against `CellPack` byte for byte.
  `cells.frag` mirrors the bit layout in `render/cell_pack.h`. With a
  `lit::CellLook` on (R4a/R4b, a multiply mood with `material` lines) it also
  draws the material look: world-anchored tiles from `assets/materials/`, a
  sun-facing rim, water that shows and reflects the "behind" copy of the
  albedo (with caustics stepped by simulation step), oil and steam.
- Loose bodies: in such a frame `blit_body` draws a body with `body.frag`, one
  draw each, so it keeps the look it had as cells. The tint, tile and rim
  arithmetic is `material.glsl`, included by both shaders (`build_program`
  expands `#include "file"`, one level). Its data is the body pack, an RGBA8UI
  atlas over the bodies' colour atlas (`upload_body_pack`; layout at
  `present::paint_bodies`). The tile is anchored to where the piece broke off
  (`Grid::BodyState::home_x/y`) and fades to the world's as it settles. In a
  legacy frame a body is the plain blit.
- The multiply light model (R3): `pass_graph.h` is the lit frame as a
  constexpr table (`PASSES`) -- backdrop -> behind -> world (albedo +
  emissive MRT) -> light -> resolve -> weather -> bloom -> post -> UI -- with static_asserts that nothing is read
  before it is written, there is exactly one Resolve, and UI comes after Post.
  `WorldView::draw_world` calls `GlCanvas::begin_lit_frame()` before `frame::compose` (every
  draw then also writes attachment 1, a linear emissive buffer: `cells.frag`
  emits a flame's own colour and, under a mood's look, the glow of hot wood and
  charcoal (`heat_glow` in `material.glsl`, so `body.frag` gives a loose piece the
  same from the temperature in the body pack); `sprite.frag` covers it with zero) and
  `resolve_lit(lit::LitFrame)` after it, which runs `gpu::Pipeline`
  (`pipeline.*`): the GPU port of `LightField` (gather, propagate, smooth, at
  block resolution, from the cell pack), a sun-visibility march per cell, then
  `albedo x (ambient + sun + fire light + point lights) + emissive` in linear
  half-float, then back to display encoding into the target the UI draws over.
  Fog (R5) is applied as the backdrop layers draw: `sprite.frag` blends each
  toward the fog colour by its aerial depth (`frame.cpp` derives it from the
  layer's factor; `GlCanvas::set_fog`). Weather (R6, `weather.vert/.frag`) is
  instanced and stateless -- rain, wisps, dust as a function of index and
  step -- lit, and stopped at the first solid in each column
  (`weather_top.frag`), or kept out of it altogether by a roof above the window
  (`cell_pack::roofed_columns`, `LitFrame::roofed`). Bloom (R5) is a half- to 1/16-resolution chain
  (`bloom_down/up.frag`) of over-threshold light; post (`post.frag`) adds it,
  tonemaps, grades through the mood's LUT strip (`tools/make_lut.py`),
  vignettes, adds per-step grain, then encodes. `Pipeline` times each pass
  with double-buffered `GL_TIME_ELAPSED` queries (canvas, light, resolve,
  weather, bloom, post); F8's inspector shows them as a `GPU MS` HUD line. `targets.*` is
  a texture + FBO pair; `program.*` compiles a vert/frag pair. Any pipeline
  shader or target failing at creation fails `GlCanvas::create`, so the game
  falls back to SDL; failing mid-run draws the frame unlit. The CPU
  `LightField` stays the legacy model's light and the reference
  `gl_frame_test` holds the GPU field to. F11 (GL) toggles a scene's mood light
  off and on.
- `gl.h` / `gl.cpp` / `gl_funcs.inl` -- the loader: an X-macro list of every
  entry point used, as `gpu::gl::Name` pointers filled by
  `SDL_GL_GetProcAddress`. No GLAD/GLEW, nothing links opengl32.lib. A function
  must be listed before it is called; a driver missing one fails creation.
- Selected by `renderer=gl|sdl` in `settings.txt` (default `gl`; the settings
  menu writes it, applied on restart) or
  `--renderer=gl|sdl`; `shell::open_display` falls back to SDL on any GL
  failure (no context, missing entry point, shader compile, incomplete FBO),
  printing `OpenGL renderer unavailable (...); falling back to SDL.` to stderr.

### `src/ui/`, `src/shell/`, `src/main.cpp`

- `ui/text.*` (3x5 bitmap font), `ui/hotbar.*` (the eight number-key materials
  and icons): ASCII art drawn to a `gfx::Canvas`.
- `shell/shell.*` -- opening the window with its backend (`open_display`, GL
  with SDL fallback), render targets, display-mode switching, BMP textures,
  backdrop textures, visible-grid upload, F12 frame BMPs.
- `shell/world_view.*` -- `WorldView`: owns everything the world is drawn with
  (targets, camera, backdrop, mood, props, walk cycle, enemy and body atlases)
  and draws a `const Session`: `draw_world`, then `draw_hud` from a plain
  `shell::Hud`. The game and `replay_shot` both draw through it. Every step needs
  its `after_step`, and it must be destroyed before the display. A frame is drawn
  through a shaken copy of its camera; the cursor is read through the camera.
- `shell/audio_out.*` -- `AudioOut`: the SDL audio device and the `Mixer` behind it,
  touched only under the device lock. With no device every call does nothing. Only
  `main.cpp` makes one, so headless tools are silent.
- `main.cpp` -- creates the window, owns the state the event switch dispatches
  to (menu, debug keys, scene index), runs the frame loop.

## One frame

1. **Events** -- `SDL_PollEvent` -> event switch in `main.cpp` -> menu/debug
   state and an `Input`.
2. **Pace** -- `pacer::Pacer` turns elapsed seconds into N fixed steps;
   `pacer::world_advances` freezes the world while paused, in settings, or after
   the run ends.
3. **Step** (xN) -- `Session::step(input)` takes the oldest waiting command,
   records the input and calls `Run::step`: commands, brush, `Grid::update()`,
   player, dig tool, bow and arrows, enemies, win/loss check. Emits `events.h`
   records. `WorldView::after_step` turns them into shake, dust and sounds before
   the next step clears them, and `AudioOut::play` takes the sounds then, per step.
4. **Interpolate** -- player draw position blended by the pacer's alpha; camera
   follows.
5. **Present** -- `present::paint_bodies` (loose bodies, drawn as turned
   sprites; their cells go out as `frame::HiddenCell`s, each carrying the
   colour of the nearest liquid or powder within 2 cells so the space a turned
   sprite doesn't cover reads as the water around it instead of a gap; over its
   last `SETTLE_STEPS` a body eases onto the pose its cells will take; on GL it
   also fills the body pack, each cell's type and open neighbours),
   `present::paint_spray` (and, in a lit frame, `present::tint_spray`), `present::paint_enemies`, `present::arrows`,
   `present::run_readout` read the `Run` const.
6. **Draw** -- `shell::upload_cells` (and, on GL, the cell pack);
   `frame::compose` walks `frame::LAYERS` (backdrop, props, cells, bodies, spray,
   objective, enemies, player, arrows, foreground, light pass); `overlay::draw`;
   `canvas.present()`. On GL with a multiply mood, `compose` runs inside a lit
   frame with the CPU light pass skipped, and `GlCanvas::resolve_lit` lights the
   frame before `overlay::draw` (`src/gpu/pass_graph.h`): first `WorldView`
   hands the canvas the cell look and the fog, then after compose the
   pipeline runs light, resolve, weather, bloom and post.

Only step 3 changes the world; 4-6 read the `Run` const, in
`shell::WorldView` (all but the final `present()`, which is `main.cpp`'s).

## Liquids

Water and oil are the one part of the grid that doesn't move as whole cells.

- **State:** `Element::mass` (amount; `Grid::LIQUID_FULL` = 4096 is a full
  cell), `Element::flow` (sideways velocity) and, in `Element::ticks`, an
  upward velocity (`TickRole::Rise`). The upward velocity is zero in any pool at
  rest; only a body pushing water or spray landing sets it, so it costs a
  sleeping pool nothing.
- **Conservation:** liquid moves only by amounts passing between two cells
  (`Grid::transfer_liquid`). A cell left with none becomes Empty; Empty that
  receives some becomes liquid. Moves between *unlike* materials (water through
  oil, a grain through water) are still whole-cell swaps.
- **`Grid::step_liquid` order:**
  1. Down -- as much as the cell below holds.
  2. Sideways -- a share (material's `spread`) of the difference to each lower
     side, plus momentum along `flow`. `flow` is pushed by the side difference
     and damped each step, so a resting pool has none and sleeps; it's what
     makes a dam break slosh instead of slump.
  3. Up -- whatever exceeds full. Rows sweep bottom to top, so pressed water
     surfaces in one sweep.
  4. Level -- only if 1-3 moved nothing: `Grid::level_liquid` searches the body
     breadth-first for a lower surface with room and sends half the height
     difference. This is pressure; it levels a U-tube through full cells.
- **Grains into liquid:** `Grid::disperse_liquid` first pushes the cell's amount
  into same-or-lower liquid within three cells, up to 2x full; only the rest
  rides up with the swap. That's why pouring sand raises a pool instead of
  lifting its water up the stream. Steam carries the amount across boiling and
  condensing.
- **Rise (`Grid::step_rise`):** a cell with upward velocity skips the rest of
  `step_liquid` while it climbs. Buried, it hands the velocity to the cell on
  top (pressure carries a push up the column in one sweep); at the surface it
  heaves part of itself into the empty cell above, under gravity, or past
  `SPRAY_MIN_RISE` throws a drop of spray.
- **Spray (`Grid::Spray`, `Grid::step_spray`):** drops fly as points in a
  fixed pool (`SPRAY_MAX`, reserved in the constructor) until they meet
  anything that is not empty, then go back into the grid as an amount. Stepped
  after the bodies and before the sweep. A world's liquid is the cells' plus
  `Grid::spray_mass()`.
- **Bodies push water (`Grid::tip_move`):** liquid in the cells a body enters
  goes out beside it with the body's momentum (`push_aside`): to the side
  cells, else around to the ends of its leading face and up past full cells
  there. Cells it leaves draw water in from beside them (`draw_in`). What has
  no room still goes into the cells it left, as before, so liquid is conserved.
  Below `SPLASH_MIN_SPEED` a body gives the water no motion.
- **Incompressible on purpose:** a full cell holds `LIQUID_FULL` regardless of
  depth. A compressible model was tried and dropped: U-tubes need it stiff,
  deep bodies need it soft, and no value served both (at 3%/cell a U-tube took
  ~1000 steps and a 339-deep lake settled to 118). Constants and reasons: the
  liquid section of `src/physics/grid.h`.
- **Rendering:** a part-full cell draws translucent (`Grid::pixel_of`).

## Build targets

Source sets in `CMakeLists.txt` mirror the layers; a target gets only the sets
it links, so crossing a boundary is a build error. Shared sets are OBJECT
libraries, and each target names every library it uses (CMake doesn't pass
object code through another library, so a missing one is a link error on that
target).

| Set | Library | Contents | SDL |
|---|---|---|---|
| `ENGINE_SOURCES` | `slop_engine` | `physics/*.cpp`, `game/run`, `game/session`, `game/level`, `game/input_log`, `scene/scene` | no -- links nothing |
| `RENDER_SOURCES` | `slop_render` | `render/light`, `render/player_anim`, `render/cell_pack` (need engine) | no |
| `BACKDROP_SOURCES` | `slop_backdrop` | `render/backdrop_set`, `render/mood` (no engine) | no |
| `SCENE_PROP_SOURCES` | `slop_scene_props` | rest of `scene/` | no |
| `PRESENT_SOURCES` | `slop_present` | `present/present`, `present/feedback` (needs engine) | include path only |
| `AUDIO_SOURCES` | `slop_audio` | `audio/mixer` (no engine) | no |
| `FRAME_SOURCES` | `slop_frame` | `render/frame`, `render/overlay`, `ui/*` | yes |
| `GPU_SOURCES` | `slop_gpu` | `gpu/gl`, `gpu/gl_canvas`, `gpu/pipeline`, `gpu/program`, `gpu/targets` | yes |
| `SHELL_SOURCES` | `slop_shell` | `shell/shell`, `shell/world_view`, `shell/audio_out` (needs all the others) | yes |

`SlopPhysics` links all of them plus SDL2. Each test links the fewest sets it
can (see its comment in `CMakeLists.txt`). `sdl_boundary_test` runs the
compiler on a one-line probe with `slop_engine`'s include path and fails if
`SDL.h` is found.

## Tests and tools

- `tests/test_<name>.cpp` -> ctest target `<name>_test` (exception:
  `test_depth_rig.cpp` -> `rig_test`). Plain executables returning non-zero on
  failure; shared helpers in `test_util.h`, `liquid.h`, `world_match.h`.
  Suites that read `assets/` run with the repo root as working directory.
  Suites keep each `Run` on the heap, so the ASan build (`just asan`) needs no
  raised stack.
- Guards worth knowing: `golden_frame_test` (checksum of a composited frame --
  any visible change), `gl_frame_test` (the same kind of frame through
  `GlCanvas` vs `SdlCanvas`, cells via `cells.frag`, plus a byte-exact
  readback of the uploaded cell pack, and the lit passes: a neutral lit frame
  equals the unlit SDL frame, the GPU light field equals `LightField`'s, light
  raises luminance, the sun's march shades under a slab; a slab drawn as cells
  and as a loose body is the same picture; post with an identity
  LUT is identity, fog grows with depth and leaves the world plane as painted,
  bloom only adds light, weather stops at solids, the cell look's water lets
  the backdrop through; needs a GL 3.3
  context, returns 77 = skipped without one), `alloc_test` (allocations in a replayed step),
  `replay_test` (four committed recordings in shipped scenes, fingerprinted
  along the way; `replay_bless` rewrites them, by hand only),
  `tuning_test` (`TUNING.md` vs. the constants it names), `sdl_boundary_test`.
- `tests/bench_grid.cpp` -> `grid_bench`: timings incl. a replayed session. Not
  a test.
- `tests/*_probe.cpp`, `tests/preview_*.cpp`: print numbers or dump frames for
  judging by eye; assert nothing. Don't make them `add_test()`.
  `replay_shot <scene|log.rec> <out.bmp> [WxH] [step=N] [hud=off] [shake=off]
  [view=X,Y|view=stand] [mood=<path>|mood=legacy]` saves one true GL frame of a
  scene or a recording (hidden window), the same bytes every time, for
  side-by-side looks; F12 in the game saves the presented GL frame.
  `sound_probe <scene|log.rec|all> <out.wav> [steps]` does the same for sound, and
  counts what was played.
- `tools/*.py`: asset pipeline -- backdrop generators (`generate_bg_*.py`),
  props (`generate_props.py`), fixture scene (`generate_test_scene.py`), palette
  (`snap_to_palette.py`, `validate_palette.py`), player sheet
  (`player_sheet.py`), troll and fish art (`troll_art.py`, `fish_art.py`),
  sprite binding (`load_sprite.py`). `pixel_art.py` is
  their shared base: palette, BMP/PNG codecs, periodic primitives (`wsin`,
  `wnoise`, `rnd`), and `write_layered_backdrop`. `code_cleanup.py` is the
  pre-PR pass behind `just code_cleanup`.

## Assets

`assets/` is copied next to the exe at build time (minus `assets/wip/`), and the
game loads it from there wherever it is launched, or from `--root=<folder>`
(`shell::enter_game_folder`; `just run` passes the repo root); source
art is in `art_src/`. `assets/scenes.txt` lists scenes (material BMP, albedo
BMP, optional prop list, then `mode=`, `size=`, `scale=`, `backdrop=` a
`bg_*/backdrop.txt` directory, `level=`, `mood=` a `*_mood.txt` in that
directory; a mood variant such as `bg_tarn_noir` is a row that reuses its
set's maps and backdrop and differs only in `mood=`, `rain=` and `wind=`). `assets/shaders/` holds
the GL renderer's GLSL and `assets/materials/` the cell look's tiles.
`assets/sprites.txt` maps sprite keys
to BMPs. Each format is documented at the top of its file and in its parser.
