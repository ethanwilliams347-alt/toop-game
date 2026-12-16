#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include "game/input_log.h"
#include "game/level.h"
#include "game/run.h"
#include "game/scene_activation.h"
#include "scene/level_list.h"
#include "scene/scene.h"
#include "scene/scene_list.h"

// A play session: the Run, the recording of it, and the commands waiting for a
// step -- everything one fixed step touches, with no window attached.
//
// Why a type. All of it used to be locals of main(), so the only way to take a
// step the way the game takes one was to sit at the game's window. A headless
// tool built its own Run and its own loop, which is a second copy of the one
// thing the recording depends on there being a single copy of. The game, the
// replay test and the capture tools all step through here.
//
// What is not here is anything that is about a frame rather than a step: the
// pacer, the camera, the input sampling, the player's walk cycle. The walk cycle
// does advance once per step, but it is drawing, and src/game/ may not include
// render/ -- so a caller that draws ticks it after each step().
//
// Not copied or moved, because Run is not. It is also large, for Run's reason
// (two entity pools held by value), so a tool should put it on the heap.
class Session {
public:
    // Half an hour of play. Recording stops here rather than dropping the oldest
    // steps, because a log missing its beginning is not a session and there is no
    // honest way to replay one.
    static constexpr size_t MAX_RECORDED_STEPS =
        static_cast<size_t>(fx::STEPS_PER_SECOND) * 60 * 30;

    // How many one-shots can wait for a step. See queue_command.
    static constexpr int COMMAND_QUEUE_SIZE = 8;

    // What a step did that a caller may want to say out loud. Facts rather than
    // printing in here, for level::Report's reason: the game has a HUD line and a
    // stderr to put them in, and a test has neither.
    struct StepReport {
        // This step was the first one the full recording had no room for. True
        // once per recording.
        bool recording_stopped = false;
        // This step ran Command::TogglePoseSnap. Reported by the step that applied
        // it and not by the key press, because while the world is paused the
        // toggle has not happened yet.
        bool poses_toggled = false;
    };

    // A world of the engine's default size, entirely empty, with the player in
    // mid-air. start() is what puts a level in it.
    explicit Session(uint64_t seed);
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    // Builds the level and starts the recording over. Boot, a scene switch and a
    // restart all come here, so there is no second path that puts a world
    // together.
    //
    // The recording starts over because the world did: a log replays by
    // rebuilding the world from the seed and the scene and replaying the inputs
    // into it, and one that spanned a rebuild would replay into a world several
    // minutes of play deep. The seed is the session's own every time, never a
    // fresh one, so a restart reproduces the world the recording started in --
    // and so the header's seed is always the one the world was built from.
    //
    // The previous position moves to the new body. Nothing else would stop the
    // figure being drawn easing across from where the old one stood:
    // interpolation snaps only on a step the body reports as a teleport, and a
    // rebuilt world is not a step.
    //
    // Waiting commands survive, as they survive a pause: they are key presses
    // that no step has answered yet.
    level::Report start(const scene_activation::Resolved& size, const scene_list::SceneDef& def,
                        const Scene& scene, const level_list::LevelDef& level);

    // Adds a one-shot for a later step to take. False when the queue is full, and
    // the request is dropped -- the caller reports it, so a lost key press is
    // never quiet.
    //
    // A queue rather than one slot, because a slot keeps only the last request: a
    // ghoul then a troll while paused spawned the troll and silently lost the
    // ghoul. Each step takes at most one -- Input carries one command per step,
    // which is what the session log records -- so a burst drains over consecutive
    // steps in the order it was pressed. Fixed, for the step loop's no-allocation
    // rule.
    bool queue_command(const Command& c);

    // Exactly one fixed step of live play: `input` with the oldest waiting command
    // on it, or none. Whatever command the caller left on `input` is ignored, so
    // a sample held across several steps cannot spawn the same body on each.
    //
    // The pacer's steps and the pause's single-step both call this. A second copy
    // under the step key is how the recorder ends up fed by one path and not the
    // other, and a log missing the steps taken while paused replays into a world
    // those steps had changed.
    StepReport step(Input input);

    // Exactly one fixed step of a recorded session: `input` as it stands, command
    // included. The queue is not consulted -- the log already says which step took
    // which command.
    StepReport replay(const Input& input);

    // Writes everything recorded so far, with the state the last recorded step
    // left: now, or the step the recording filled up on if it has.
    bool save_recording(const char* path, std::string* error);

    // Const, so the step is the only way the world changes: a write from anywhere
    // else is one the recording does not have.
    const Run& run() const { return run_; }
    const input_log::Log& recording() const { return recording_; }

    uint64_t seed() const { return recording_.header.seed; }
    // The loaded scene's size and paradigm. boot::GRID_WIDTH/HEIGHT are only the
    // engine default: a scene row may replace them, and everything downstream of
    // the camera has to be stated against these instead.
    int world_w() const { return world_w_; }
    int world_h() const { return world_h_; }
    bool unclamped() const { return unclamped_; }

    // Steps taken since the session was made, across restarts and scene switches.
    // For the cells' look only (lit::CellLook::step); free to wrap, and never
    // read by the simulation, which has Grid::steps().
    uint32_t steps_taken() const { return steps_taken_; }

    // Where the player was one step ago, for render interpolation: the simulation
    // steps at 60 Hz and the display may run far faster, so each simulated
    // position is shown for several frames. Cell and remainder, as Enemy and Arrow
    // keep theirs.
    int prev_cell_x() const { return prev_x_; }
    int prev_cell_y() const { return prev_y_; }
    fx::v prev_rem_x() const { return prev_rem_x_; }
    fx::v prev_rem_y() const { return prev_rem_y_; }

private:
    StepReport advance(const Input& input);
    void remember_player();
    void remember_end();

    Run run_;
    input_log::Log recording_;
    bool recording_full_ = false;

    std::array<Command, COMMAND_QUEUE_SIZE> queue_{};
    int queue_head_ = 0;
    int queue_count_ = 0;

    int world_w_;
    int world_h_;
    bool unclamped_ = false;
    uint32_t steps_taken_ = 0;

    int prev_x_ = 0;
    int prev_y_ = 0;
    fx::v prev_rem_x_ = 0;
    fx::v prev_rem_y_ = 0;
};
