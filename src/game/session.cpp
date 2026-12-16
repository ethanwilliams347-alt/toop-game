#include "game/session.h"

#include "game/boot.h"

Session::Session(uint64_t seed)
    : run_(boot::GRID_WIDTH, boot::GRID_HEIGHT, seed), world_w_(boot::GRID_WIDTH),
      world_h_(boot::GRID_HEIGHT) {
    // Recording is always on, and the game's F9 saves what has been recorded so
    // far. The alternative -- F9 starts recording -- does not work: a log has to
    // begin at a world state the replay can rebuild, and the only such state is a
    // level as start() leaves it. A recording started two minutes in would replay
    // from the scene as loaded into inputs that assume two minutes of dug tunnels
    // and poured water.
    recording_.header.grid_w = boot::GRID_WIDTH;
    recording_.header.grid_h = boot::GRID_HEIGHT;
    recording_.header.seed = seed;
    // The whole half hour up front, a few megabytes: the push in advance() is on
    // the step path, and the step path allocates nothing.
    recording_.steps.reserve(MAX_RECORDED_STEPS);
    remember_player();
}

level::Report Session::start(const scene_activation::Resolved& size,
                             const scene_list::SceneDef& def, const Scene& scene,
                             const level_list::LevelDef& level) {
    world_w_ = size.world_w;
    world_h_ = size.world_h;
    unclamped_ = size.unclamped;

    const level::Report built = level::start(run_, size, def, scene, level, seed());

    recording_.steps.clear();
    recording_full_ = false;
    // The grid's size restated each time, because a scene may resize it: a header
    // naming the old dimensions would describe a world the log cannot replay into.
    // All of this after the world is built, never before -- a header written first
    // would describe a world that does not exist yet, which is precisely the "log
    // that replays into the wrong world" failure the fingerprint exists to catch.
    recording_.header.grid_w = run_.grid.get_width();
    recording_.header.grid_h = run_.grid.get_height();
    recording_.header.scene = def.name;
    recording_.header.scene_cells = built.scene_cells;
    recording_.header.start_fingerprint = input_log::fingerprint(run_);

    remember_player();
    return built;
}

bool Session::queue_command(const Command& c) {
    if (queue_count_ == COMMAND_QUEUE_SIZE) return false;
    queue_[static_cast<size_t>((queue_head_ + queue_count_) % COMMAND_QUEUE_SIZE)] = c;
    ++queue_count_;
    return true;
}

Session::StepReport Session::step(Input input) {
    input.command = Command{};
    if (queue_count_ > 0) {
        input.command = queue_[static_cast<size_t>(queue_head_)];
        queue_head_ = (queue_head_ + 1) % COMMAND_QUEUE_SIZE;
        --queue_count_;
    }
    return advance(input);
}

Session::StepReport Session::replay(const Input& input) { return advance(input); }

Session::StepReport Session::advance(const Input& input) {
    StepReport report;
    ++steps_taken_;
    remember_player();

    // Captured here, inside the one place a step happens, and this placement is
    // the whole of what makes the log replayable. One record per step, never per
    // rendered frame: the same session played at any frame rate produces the same
    // list of records, because there is no sampling left in it.
    if (recording_.steps.size() < MAX_RECORDED_STEPS) {
        recording_.steps.push_back(input);
    } else if (!recording_full_) {
        recording_full_ = true;
        report.recording_stopped = true;
    }

    run_.step(input);
    if (!recording_full_ && recording_.steps.size() == MAX_RECORDED_STEPS) remember_end();
    report.poses_toggled = input.command.kind == Command::Kind::TogglePoseSnap;
    return report;
}

bool Session::save_recording(const char* path, std::string* error) {
    // A full recording ended some time ago, and advance() took its end state then.
    // Taking it again now would claim the log leads to a world it stops short of.
    if (recording_.steps.size() < MAX_RECORDED_STEPS) remember_end();
    return input_log::write(path, recording_, error);
}

void Session::remember_end() {
    recording_.header.end_fingerprint = input_log::fingerprint(run_);
    recording_.header.end_player_x = run_.player.cell_x();
    recording_.header.end_player_y = run_.player.cell_y();
}

void Session::remember_player() {
    prev_x_ = run_.player.cell_x();
    prev_y_ = run_.player.cell_y();
    prev_rem_x_ = run_.player.remainder_x();
    prev_rem_y_ = run_.player.remainder_y();
}
