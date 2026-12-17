# Roadmap: one connected world

The open work, and the brief for the autonomous sessions that do it. Project rules are
in [CLAUDE.md](CLAUDE.md) and the map is [ARCHITECTURE.md](ARCHITECTURE.md); neither is
repeated here. When an item is done, delete it: git has the record. Item numbers are
kept, so gaps are finished items.

## What "unified" means here

**Every fact about the world is stated once, in the simulation. The picture, the
sound, the camera and the tests all read that one fact.**

Story, setting and characters stay out of this on purpose. The work is to build the
places where they will plug in, not to guess what they are.

### The scene that proves it

One short recorded session in the rainy night tarn, replayed the same way every time:

> A fire burns under a wooden shelter. The exposed half hisses out in the rain and
> steams; the sheltered half spreads. The beam reddens before it catches. It burns
> through, breaks, and is still visibly the same beam as it falls. It hits the pond:
> the water heaves, the camera jolts, you hear it. The lamp's shadow swings as the
> beam passes in front of it.

When the scene works, the engine is unified, and nothing in it depends on the story.
The lamp's shadow (item 15) is the last clause missing.

## Waiting on a playtest

Everything judged by feel since pieces began keeping their look as they fall (PR #37):
shake and dust, visible heat, rain on fire, sound. The checklist is
[PLAYTEST.md](PLAYTEST.md) (local).

## Known problems

| Problem | Where |
|---|---|
| Lamps shine through walls. Lamp light is distance only; sun and fire do respect walls. (Item 15) | light loop in `assets/shaders/resolve.frag` |
| The game opens on `empty`, the one scene without the lit renderer. (Item 15) | `assets/scenes.txt` |
| The noir night scene still has the sunset's sun in the sky. (Item 15) | it shares `bg_tarn`'s backdrop |
| Enemy placement is off, and its tests are written to pass while it is off, so placement is untested. (Item 18) | `src/game/level.h`, `tests/test_level.cpp` |
| `main()` is still one function of several hundred lines. | `src/main.cpp` |

Found by reading only, so confirm before fixing:

- A buried enemy probably ignores arrow knock-back (the dig-out branch zeroes it; the
  player had the same problem and was fixed).
- A body that hits `BODY_MAX_STEPS` is frozen where it is and nothing re-checks it.
- With all 255 piece tags in use, two pieces can share one.

Seen in the November playtest follow-ups and not rechecked since:

- Water draws about 0.2 rows high beside a floating body, and a sleeping raft can rest
  up to half a row off its float.
- A shove can still move the player about 15 cells in one step, when a post tips onto
  them.
- The shore grass near the noir lamps is almost unlit.

Already in good shape, leave alone: the `MATERIALS` and `REACTIONS` tables, `BoxBody`
movement, `Grid::queue_impulse`, `level::start`, the SDL/float boundary, the pass graph.

## The plan

Each item is about one PR.

### One matter
7. **Lifetimes as table columns,** so smoke or ash becomes a row, not a branch.

### One set of consequences
11. **Shared verbs.** One `Hit`, one knock, one heat rule, one `Target` for player,
    enemy and arrow. Arrows then catch fire from flames without special code.

Smaller additions to what is there: a hold (a few frozen frames) as a column of the
feedback table, and a bed of sound for fire once there is a cheap count of what is
burning.

### One environment
14. **Wind.** Pushes spray, steam and flame only. Wind 0 stays bit-identical.
15. **Light that respects the world.** Lamps cast shadows; a lit mood for `empty`; the
    night sky is a night sky. Adds day phase to the environment record
    (`src/physics/environment.h`), since this is the first thing to read it.

### Room for the story
16. **Items.** A fixed pool with a table row per kind, for pickups and thrown things.
17. **Regions and scene requests.** Named rectangles in level files that raise an event;
    `request_scene(name, entry)`.
18. **Placement on and tested,** per scene instead of one global switch.
19. **16-bit piece ids,** stored in bytes structural cells don't use.
20. **`Bodies` as its own type,** lifted out of `Grid` with no behaviour change.

### Deliberately not doing
- **A generic entity-component system.** Few kinds, small fixed pools, and replays
  depend on order. Shared verbs give the benefit without the rewrite.
- **Multithreading the simulation.** It breaks every recording and isn't needed: with
  sand and water pouring across the whole world, a step cost about 1.1 ms at `bg_tarn`'s
  size and 4.4 ms at `bg_tarn_wide`'s, out of 16.7 ms (2026-12-16).
- **Materials or enemies as data files.** Their compile-time checks are worth more.
- **New looks on the SDL renderer.** Frozen as fallback and test reference.
- **Water currents that carry bodies.** Tried and reverted: they capsized the raft in
  `player_test`.
- **Dialogue, quests, scripting, saves, inventory.** Nothing to design against yet.

## How a session runs

- **Cap:** at most 5 PRs, then stop with a report of what changed, what is untested and
  what is blocked.
- **Next session, proposed:** 15, then the recording of the proof scene itself, then 11,
  14 and 7.
- **Parallelism:** agents design, read and review in parallel; one writer at a time,
  because there is one checkout and one `build/`. Subagents: opus, low effort.
- **Gates for every PR:** the rules in CLAUDE.md. A refactor must leave every
  `replay_test` fingerprint unchanged. A behaviour change says so and re-blesses on
  purpose.
- **Every visible change** comes with before/after captures.
- **Anything judged by feel** goes into PLAYTEST.md and isn't called done until Ethan
  has played it.
- **If blocked,** skip to the next unblocked item and report it. Don't work around an
  invariant.

## Decisions for Ethan

| Question | Answer, or the default until there is one |
|---|---|
| May a session merge to `main` once its gates pass? | **Yes** (answered 2026-12-15). |
| Should weather change play, or stay scenery? | **It changes play** (answered 2026-12-15). |
| Placeholder synthesised sounds? | Default: yes, with a `SOUND` setting to turn them off. |
| Should enemies appear in levels again? | Default: stay off until item 18. |
| Softer falling-block damage since the throw cap (stone 41 -> 17)? | Default: keep it. |

## To start

> Read ROADMAP.md and check it against git. Run the next session: at most 5 PRs, stop
> with a report. Use subagents.
