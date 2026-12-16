# Roadmap: one connected world

Written 2026-12-15; updated the same day after the first session. This is the brief for
the autonomous sessions that follow. Project rules are in [CLAUDE.md](CLAUDE.md) and the
map is [ARCHITECTURE.md](ARCHITECTURE.md); neither is repeated here.

## What "unified" means here

**Every fact about the world is stated once, in the simulation. The picture, the
sound, the camera and the tests all read that one fact.**

When this was written the two halves were each good and barely talked to each other.
The first session connected two things: the world now reports what happened and the
camera and dust answer it, and a piece of wall stays the same wall while it falls.

Story, setting and characters stay out of this on purpose. The work is to build the
places where they will plug in, not to guess what they are.

### The scene that proves it

One short recorded session in the rainy night tarn, replayed the same way every time:

> A fire burns under a wooden shelter. The exposed half hisses out in the rain and
> steams; the sheltered half spreads. The beam reddens before it catches. It burns
> through, breaks, and is still visibly the same beam as it falls. It hits the pond:
> the water heaves, the camera jolts, you hear it. The lamp's shadow swings as the
> beam passes in front of it.

Each clause needs one connection that doesn't exist yet. When the scene works, the
engine is unified, and nothing in it depends on the story.

## Where things stand

- Release build clean, 32/32 tests pass (2026-12-16).
- Stages 0 and 1 and items 4, 5, 6, 8, 9, 10, 12 and 13 are on `main`. Everything judged by
  feel since item 4 is waiting on a playtest ([PLAYTEST.md](PLAYTEST.md), local).
- `grid_bench --focus` after item 13, placement on, 5 reps. Rain cost `cascading` about 4.5%
  (17.5 to 18.3) in a dry world too, and held in three code layouts; nothing else since the
  first session has moved a row beyond its code-layout band:

| Row | Median | Spread |
|---|---|---|
| churning | 24.74 ms/step | 0.6% |
| cascading | 18.35 ms/step | 0.6% |
| light/fire | 4.76 ms/frame | 6.4% |
| light/dark | 0.64 ms/frame | 2.2% |

Those rows use a 1920x1080-cell world. Real scenes are far smaller. With sand and water
pouring across the whole world, a step costs about **1.1 ms** at `bg_tarn`'s size and
**4.4 ms** at `bg_tarn_wide`'s, out of 16.7 ms. There is room to add systems.

## What the audit found

Checked by running something, or by reading the exact lines. This is the state before the
first session; the plan below says what has been fixed:

| Finding | Where |
|---|---|
| **Bug.** A grain or water cell that slept an exact multiple of 256 steps hangs in mid-air when its support is dug out. Reproduced at 256, 512, 768 and 1024, for both sand and water; every other length from 1 to 1100 falls. The comment calling this harmless is wrong. | `frame_tag` in `src/physics/grid.h`; `Grid::step_cell` |
| **Nothing reads the event log.** All 12 kinds are written each step; the only readers are tests. No world events exist (collapse, splash, ignition). | `src/game/events.h`, `src/game/run.cpp` |
| There is no audio at all. Fixed by item 10. | `SDL_Init` in `src/main.cpp` |
| Loose pieces lose their material look: drawn as plain sprites, no tile, tint or rim. | `draw_bodies` in `src/render/frame.cpp`; `assets/shaders/sprite.frag` |
| Lamps shine through walls. Lamp light is distance only; sun and fire do respect walls. | light loop in `assets/shaders/resolve.frag` |
| The game opens on `empty`, the one scene without the lit renderer. | `assets/scenes.txt` |
| The noir night scene still has the sunset's sun in the sky. | frame capture; it shares `bg_tarn`'s backdrop |
| Four commits changed the simulation or scene loading without bumping `FORMAT_VERSION`, so older recordings would load and may diverge. Fixed in stage 0. | `src/game/input_log.h` |
| Enemy placement is off, and its tests are written to pass while it is off, so placement is untested. | `src/game/level.h`, `tests/test_level.cpp` |
| Mood settings that do nothing: `spec` on solids, `reflect` on oil. Fixed: the parser refuses them. | `takes()` in `src/render/material_look.h` |
| `main()` is one 1,530-line function with 11 capturing lambdas. | `src/main.cpp` |

Found by reading only, so confirm before fixing:

- A buried enemy probably ignores arrow knock-back (the dig-out branch zeroes it; the
  player had the same problem and was fixed).
- A body that hits `BODY_MAX_STEPS` is frozen where it is and nothing re-checks it.
- With all 255 piece tags in use, two pieces can share one.
- Water under a raft probably draws too shallow.

Already in good shape, leave alone: the `MATERIALS` and `REACTIONS` tables, `BoxBody`
movement, `Grid::queue_impulse`, `level::start`, the SDL/float boundary, the pass graph.

## The plan

Each line is about one PR. Stages are in order because each one protects the next.

### Stage 0 -- Land what is open
Done: PR #32, the raft bob and the water palette, with `FORMAT_VERSION` 15 covering the
four bumps that were missed.

### Stage 1 -- Make autonomy trustworthy (done: PRs #34, #35, #36)
An agent can only be left alone if it can see and replay the real game. Now it can:
`replay_test` guards behaviour and `replay_shot` draws the true frame headlessly.
1. **Missed wake-up fix.** Regression test: sweep sleep lengths 1-1100 over a plugged
   shaft. Candidate: when a sleeping chunk wakes, keep its rect one extra step. Avoid
   extra work in `step_cell`, the hottest path. Bump `FORMAT_VERSION`.
2. **`Session`.** Move the step, command queue and recorder out of `main.cpp` into an
   SDL-free type. Add `replay_test`: two or three short committed recordings with
   fingerprints every N steps, and an explicit command to re-bless them.
3. **`WorldView`.** Move frame drawing out of `main.cpp`. Add
   `replay_shot <log> step=N out.bmp`, the true frame with player, enemies and HUD. It
   replaces `preview_frame`, which draws none of those.

### Stage 2 -- One matter
4. **Pieces stay themselves.** Done, PR #37. Loose bodies and spray use the same material shading as
   cells. Proof: a slab drawn as cells and as an unrotated body match.
5. **One look table.** Done. `src/render/material_look.h`, constexpr, one row per
   material (shading class, emission, debug colour, glow when hot).
   Shaders get it as uniforms and no longer name material numbers. Mood settings that
   can't have an effect are refused.
6. **Visible heat.** Done. Wood reddens before it catches; charcoal glows in its cracks,
   standing or loose. GL with a multiply mood only. The warning lasts 5 to 10 steps; a
   longer one is a simulation change.
7. **Lifetimes as table columns,** so smoke or ash becomes a row, not a branch.

### Stage 3 -- One set of consequences
8. **World events.** Done. Collapse, landing, splash, ignition, dousing. Merged per chunk and
   capped, output only.
9. **Feedback table.** Done for shake, particles and sound; a hold is a column to
   add. `src/present/feedback.*`: one row per event. Shake moves a drawing copy of the camera, never the one
   the cursor aims with.
10. **Audio foundation.** Done. `src/audio/` is a pure mixer tested on buffers, with a table
    of synthesised placeholder sounds and a bed of rain; `src/shell/audio_out.*` is SDL2's
    own device, and a missing one means silence, not an error. A bed for fire waits for a
    cheap count of what is burning.
11. **Shared verbs.** One `Hit`, one knock, one heat rule, one `Target` for player,
    enemy and arrow. Arrows then catch fire from flames without special code.

### Stage 4 -- One environment
12. **`Environment` in the simulation.** Done. `src/physics/environment.h`: rain and wind
    as a pure function of (scene definition, step), stated as `rain=` and `wind=` on the
    scene's row. The mood keeps the look; the simulation owns the facts. Day phase joins
    the record when 15 gives it a reader.
13. **Rain that matters.** Done. Puts out exposed fire, cools, makes steam, and keeps
    exposed wood from catching. Nothing is wetted or stored, so a settled scene in the
    rain still reports 0 awake chunks, and rain adds no water (`Grid::step_rain`).
14. **Wind.** Pushes spray, steam and flame only. Wind 0 stays bit-identical.
15. **Light that respects the world.** Lamps cast shadows; a lit mood for `empty`; the
    night sky is a night sky. Adds day phase to the environment record (12), since
    this is the first thing to read it.

### Stage 5 -- Room for the story
16. **Items.** A fixed pool with a table row per kind, for pickups and thrown things.
17. **Regions and scene requests.** Named rectangles in level files that raise an event;
    `request_scene(name, entry)`.
18. **Placement on and tested,** per scene instead of one global switch.
19. **16-bit piece ids,** stored in bytes structural cells don't use.
20. **`Bodies` as its own type,** lifted out of `Grid` with no behaviour change.

### Deliberately not doing
- **A generic entity-component system.** Few kinds, small fixed pools, and replays
  depend on order. Shared verbs give the benefit without the rewrite.
- **Multithreading the simulation.** Possible, but it breaks every recording and the
  numbers above say it isn't needed.
- **Materials or enemies as data files.** Their compile-time checks are worth more.
- **New looks on the SDL renderer.** Frozen as fallback and test reference.
- **Dialogue, quests, scripting, saves, inventory.** Nothing to design against yet.

## How a session runs

- **Cap:** at most 5 PRs, then stop with a report of what changed, what is untested and
  what is blocked.
- **First session:** done. Items 1, 2, 3, 4 and 8+9.
- **Second session:** done. Items 5 (one look table), 6 (visible heat), 12 (the environment
  record), 13 (rain that matters) and 10 (audio foundation).
- **Third session, proposed:** 15 (light that respects the world), which is the proof scene's
  last missing clause, then the recording of that scene itself, 11 (shared verbs), 14 (wind)
  and 7 (lifetimes as table columns).
- **Parallelism:** agents design, read and review in parallel; one writer at a time,
  because there is one checkout and one `build/`. Subagents: opus, low effort.
- **Gates for every PR:** the rules in CLAUDE.md, plus `replay_test` once it exists. A
  refactor must leave every fingerprint unchanged. A behaviour change says so and
  re-blesses on purpose.
- **Every visible change** comes with before/after captures.
- **Anything judged by feel** goes into PLAYTEST.md and isn't called done until Ethan
  has played it.
- **If blocked,** skip to the next unblocked item and report it. Don't work around an
  invariant.

## Decisions for Ethan

| Question | Default if unanswered |
|---|---|
| May a session merge to `main` once its gates pass? | **Yes** (answered 2026-12-15). |
| Should weather change play (rain kills fire), or stay scenery? | **It changes play** (answered 2026-12-15). |
| Placeholder synthesised sounds? | Yes, easy to turn off. In, with a `SOUND` setting. |
| Should enemies appear in levels again? | Stay off until item 18. |
| Softer falling-block damage since the throw cap (stone 41 -> 17)? | Keep it. |

## To start

> Read ROADMAP.md and check it against git. Run the third session: at most 5 PRs, stop
> with a report. Use subagents.
