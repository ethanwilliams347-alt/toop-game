#pragma once
#include <string>
#include <vector>
#include "game/boot.h"
#include "game/input_log.h"
#include "game/level.h"
#include "game/scene_activation.h"
#include "game/session.h"
#include "scene/level_files.h"
#include "scene/scene_list.h"

// Rebuilding the world a recording was made in, from the scene its header names.
//
// One copy, for the replay bench, the replay test and the tool that blesses its
// fixtures: a world rebuilt a second way is a replay of a session nobody played.
//
// Header-only and not in ENGINE_SOURCES because it calls the scene loaders, and
// a suite that links the engine alone does not have them. Include it only from a
// target that links slop_scene_props as well.
namespace replay {

// A scene as it was read from disk, ready to be started any number of times.
struct World {
    scene_list::SceneDef def;
    level_files::Loaded loaded;
    // Resolved once, from the same inputs main.cpp's activate_scene gives it.
    scene_activation::Resolved size;
};

// Reads scene `name` the way the game does, from `assets_dir` (with its slash).
// False, with the reason in `why`, when the list does not name it or a file it
// names will not load: the game plays on with the part missing, but a replay into
// half a world is worse than none.
inline bool load(const std::string& name, const std::string& assets_dir, World& out,
                 std::string& why) {
    std::string scene_error;
    const std::vector<scene_list::SceneDef> scenes =
        scene_list::load_scene_list((assets_dir + "scenes.txt").c_str(), &scene_error);
    for (const scene_list::SceneDef& d : scenes) {
        if (d.name != name) continue;
        out.def = d;
        out.loaded = level_files::load(d, assets_dir, level::is_species);
        if (!out.loaded.errors.empty()) {
            why = out.loaded.errors.front();
            return false;
        }
        out.size = scene_activation::resolve(d, out.loaded.scene.width, out.loaded.scene.height,
                                             boot::GRID_WIDTH, boot::GRID_HEIGHT, d.scale);
        return true;
    }
    why = "scene '" + name + "' is not listed in " + assets_dir + "scenes.txt" +
          (scene_error.empty() ? "" : " (" + scene_error + ")") +
          ". Run this from a directory where " + assets_dir + " is";
    return false;
}

// Whether a world that came out as `scene_cells` and `start_fingerprint` is the
// one the log started in: same terrain, same bodies, same objective. Two facts
// because they fail differently -- see input_log::Header.
inline bool same_start(const input_log::Header& log, int scene_cells, uint64_t start_fingerprint) {
    return scene_cells == log.scene_cells && start_fingerprint == log.start_fingerprint;
}

// Starts `world` in `session`, which has to have been made on the log's seed, and
// says whether it is the world the log started in.
inline bool start(Session& session, const World& world, const input_log::Header& log) {
    session.start(world.size, world.def, world.loaded.scene, world.loaded.level);
    const input_log::Header& now = session.recording().header;
    return now.seed == log.seed && same_start(log, now.scene_cells, now.start_fingerprint);
}

}  // namespace replay
