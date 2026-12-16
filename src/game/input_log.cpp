#include "game/input_log.h"
#include <cstdio>
#include <cstring>

namespace input_log {
namespace {

// "SLOPREC" plus a NUL, so a log opened in a text editor names itself. The
// version is a field rather than a digit in the magic: a refusal that can say
// "version 1, this build reads 2" is more useful than one that can only say the
// file is unrecognised.
constexpr char MAGIC[8] = {'S', 'L', 'O', 'P', 'R', 'E', 'C', '\0'};

// One record is thirteen bytes, written field by field in little-endian rather
// than by dumping the struct. Input has padding and its layout is a compiler's
// choice; a log written by one build and read by another has to agree about
// bytes, not about a struct.
constexpr size_t RECORD_BYTES = 13;

void put8(std::vector<uint8_t>& b, uint8_t v) { b.push_back(v); }
void put32(std::vector<uint8_t>& b, uint32_t v) {
    for (int i = 0; i < 4; ++i) b.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xFF));
}
void put64(std::vector<uint8_t>& b, uint64_t v) {
    for (int i = 0; i < 8; ++i) b.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xFF));
}

uint32_t get32(const std::vector<uint8_t>& b, size_t& off) {
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) v |= static_cast<uint32_t>(b[off + i]) << (8 * i);
    off += 4;
    return v;
}
uint64_t get64(const std::vector<uint8_t>& b, size_t& off) {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v |= static_cast<uint64_t>(b[off + i]) << (8 * i);
    off += 8;
    return v;
}

bool fail(std::string* error, const std::string& msg) {
    if (error) *error = msg;
    return false;
}

// Fixed part only; the scene name's bytes follow its length field.
constexpr size_t HEADER_BYTES = 8 + 4 + 4 + 4 + 8 + 4 + 4 + 8 + 8 + 4 + 4 + 4;  // + step count
// What follows the name: scene_cells, both fingerprints, the end position and
// the step count.
constexpr size_t AFTER_NAME_BYTES = 4 + 8 + 8 + 4 + 4 + 4;

} // namespace

uint64_t fingerprint(const Grid& grid) {
    // FNV-1a, 64-bit. Not a checksum with any cryptographic claim -- it answers
    // "is this the same world" and nothing else.
    uint64_t h = 1469598103934665603ull;
    auto mix = [&h](uint64_t v) {
        for (int i = 0; i < 8; ++i) {
            h ^= (v >> (8 * i)) & 0xFF;
            h *= 1099511628211ull;
        }
    };
    for (int y = 0; y < grid.get_height(); ++y) {
        for (int x = 0; x < grid.get_width(); ++x) {
            const Element e = grid.get_element(x, y);
            mix(static_cast<uint64_t>(e.type));
            mix(e.color);
            mix(e.updated_tag);
            mix(e.ticks);
            mix(e.temperature);
            mix(e.piece_tag);
            mix(e.mass);
            mix(static_cast<uint8_t>(e.flow));
        }
    }
    return h;
}

uint64_t fingerprint(const Run& run) {
    uint64_t h = fingerprint(run.grid);
    auto mix = [&h](uint64_t v) {
        for (int i = 0; i < 8; ++i) {
            h ^= (v >> (8 * i)) & 0xFF;
            h *= 1099511628211ull;
        }
    };
    auto mix_int = [&mix](int v) { mix(static_cast<uint64_t>(static_cast<int64_t>(v))); };
    mix_int(run.player.cell_x());
    mix_int(run.player.cell_y());
    mix_int(run.player.health());
    mix_int(run.has_objective() ? 1 : 0);
    mix_int(run.objective_x());
    mix_int(run.objective_y());
    for (const Enemy& e : run.enemies) {
        if (!e.is_alive()) {
            mix_int(-1);
            continue;
        }
        mix_int(species::index_of(e.species()));
        mix_int(e.cell_x());
        mix_int(e.cell_y());
        mix_int(e.pixel_count());
    }
    // A scene row whose rain was edited since the recording starts with every cell in
    // its place and burns differently. Only when it has weather, so that a dry world's
    // fingerprint is what it was before there was any.
    if (const env::Now weather = run.grid.environment(); weather != env::Now{}) {
        mix_int(weather.rain_percent);
        mix_int(weather.wind_degrees);
    }
    return h;
}

uint64_t motion_fingerprint(const Run& run, uint64_t so_far) {
    uint64_t h = so_far;
    // Four bytes a value, where the grid's hash spends eight: every value here is
    // an int or narrower, and this runs on every step of a replay.
    auto mix = [&h](int v) {
        const uint32_t u = static_cast<uint32_t>(v);
        for (int i = 0; i < 4; ++i) {
            h ^= (u >> (8 * i)) & 0xFF;
            h *= 1099511628211ull;
        }
    };

    const Player& p = run.player;
    for (int v : {p.cell_x(), p.cell_y(), p.remainder_x(), p.remainder_y(), p.velocity_x(),
                  p.velocity_y(), p.push_velocity(), p.carry_velocity_x(), p.submerged(),
                  p.health(), p.is_on_ground() ? 1 : 0, p.is_riding() ? 1 : 0})
        mix(v);
    mix(run.dig_tool.swing_progress());
    mix(run.kills());
    mix(static_cast<int>(run.outcome()));
    mix(run.snapped_poses() ? 1 : 0);

    mix(run.quiver.is_ready() ? 1 : 0);
    for (const Arrow& a : run.quiver.arrows()) {
        mix(a.live ? 1 : 0);
        if (!a.live) continue;
        for (int v : {a.stuck ? 1 : 0, a.x, a.y, a.rem_x, a.rem_y, a.vel_x, a.vel_y, a.life,
                      a.in_body, static_cast<int>(a.serial)})
            mix(v);
    }

    for (const Enemy& e : run.enemies) {
        mix(e.is_alive() ? species::index_of(e.species()) : -1);
        if (!e.is_alive()) continue;
        // The pose's bounds stand for the pose: every limb is inside them, and a
        // limb that turns moves one of the four.
        const rig::Box b = e.pose_bounds();
        for (int v : {e.cell_x(), e.cell_y(), e.remainder_x(), e.remainder_y(), e.pixel_count(),
                      e.facing_left() ? 1 : 0, e.is_chasing() ? 1 : 0, e.on_ground() ? 1 : 0,
                      e.windup_left(), e.attack_recovery(), b.x0, b.y0, b.x1, b.y1})
            mix(v);
    }

    mix(run.grid.tipping_count());
    for (int i = 0; i < run.grid.tipping_count(); ++i) {
        const Grid::BodyState b = run.grid.body_state(i);
        for (int v : {b.x, b.y, b.vx, b.vy, b.theta, b.omega, b.cells, b.age, b.steps_to_sleep})
            mix(v);
    }
    mix(static_cast<int>(run.grid.spray().size()));
    for (const Grid::Spray& d : run.grid.spray())
        for (int v : {d.x, d.y, d.vx, d.vy, static_cast<int>(d.mass), static_cast<int>(d.type)})
            mix(v);
    return h;
}

bool write(const char* path, const Log& log, std::string* error) {
    if (log.header.scene.size() > MAX_SCENE_NAME)
        return fail(error, std::string(path) + ": scene name '" + log.header.scene +
                               "' is longer than a log can hold");
    // Checked before anything is written, so a refused log leaves no file behind.
    // The record has one byte for the radius, and a cast would keep its low byte:
    // a step painted at 300 would be saved as 44 and replay as a session that
    // never happened. Refusing the whole log is the parsers' rule -- a log with
    // one wrong step is not a log of what was played.
    for (size_t i = 0; i < log.steps.size(); ++i) {
        const int size = log.steps[i].brush_size;
        if (size < BRUSH_MIN || size > BRUSH_MAX)
            return fail(error, std::string(path) + ": step " + std::to_string(i) +
                                   " has a brush size of " + std::to_string(size) + ", outside " +
                                   std::to_string(BRUSH_MIN) + "-" + std::to_string(BRUSH_MAX));
    }

    std::vector<uint8_t> buf;
    buf.reserve(HEADER_BYTES + log.steps.size() * RECORD_BYTES);

    for (char c : MAGIC) buf.push_back(static_cast<uint8_t>(c));
    put32(buf, FORMAT_VERSION);
    put32(buf, static_cast<uint32_t>(log.header.grid_w));
    put32(buf, static_cast<uint32_t>(log.header.grid_h));
    put64(buf, log.header.seed);
    put32(buf, static_cast<uint32_t>(log.header.scene.size()));
    for (char c : log.header.scene) buf.push_back(static_cast<uint8_t>(c));
    put32(buf, static_cast<uint32_t>(log.header.scene_cells));
    put64(buf, log.header.start_fingerprint);
    put64(buf, log.header.end_fingerprint);
    put32(buf, static_cast<uint32_t>(log.header.end_player_x));
    put32(buf, static_cast<uint32_t>(log.header.end_player_y));
    put32(buf, static_cast<uint32_t>(log.steps.size()));

    for (const Input& in : log.steps) {
        const uint8_t buttons = static_cast<uint8_t>(
            (in.left ? 1 : 0) | (in.right ? 2 : 0) | (in.jump ? 4 : 0) | (in.dig ? 8 : 0) |
            (in.brush_active ? 16 : 0) | (in.shoot ? 32 : 0));
        put8(buf, buttons);
        put8(buf, static_cast<uint8_t>(in.command.kind));
        put8(buf, in.command.arg);
        put8(buf, static_cast<uint8_t>(in.brush_type));
        put8(buf, static_cast<uint8_t>(in.brush_size));
        put32(buf, static_cast<uint32_t>(in.cursor_x));
        put32(buf, static_cast<uint32_t>(in.cursor_y));
    }

    std::FILE* f = std::fopen(path, "wb");
    if (!f) return fail(error, std::string(path) + ": could not be opened for writing");
    const size_t put = std::fwrite(buf.data(), 1, buf.size(), f);
    const bool closed_ok = std::fclose(f) == 0;
    if (put != buf.size() || !closed_ok)
        return fail(error, std::string(path) + ": the log was not fully written");
    return true;
}

bool read(const char* path, Log& log, std::string* error) {
    log = Log{};

    std::FILE* f = std::fopen(path, "rb");
    if (!f) return fail(error, std::string(path) + ": no such file");
    std::fseek(f, 0, SEEK_END);
    const long size = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (size < static_cast<long>(HEADER_BYTES)) {
        std::fclose(f);
        return fail(error, std::string(path) + ": too small to hold a header");
    }
    std::vector<uint8_t> buf(static_cast<size_t>(size));
    const size_t got = std::fread(buf.data(), 1, buf.size(), f);
    std::fclose(f);
    if (got != buf.size()) return fail(error, std::string(path) + ": short read");

    if (std::memcmp(buf.data(), MAGIC, sizeof(MAGIC)) != 0)
        return fail(error, std::string(path) + ": not a session log");

    size_t off = sizeof(MAGIC);
    Header h;
    h.version = get32(buf, off);
    if (h.version != FORMAT_VERSION)
        return fail(error, std::string(path) + ": written by format version " +
                               std::to_string(h.version) + ", this build reads version " +
                               std::to_string(FORMAT_VERSION) + " - re-record it");
    h.grid_w = static_cast<int32_t>(get32(buf, off));
    h.grid_h = static_cast<int32_t>(get32(buf, off));
    h.seed = get64(buf, off);
    {
        const uint32_t name_len = get32(buf, off);
        if (name_len > MAX_SCENE_NAME || buf.size() - off < name_len + AFTER_NAME_BYTES)
            return fail(error, std::string(path) + ": header names a scene of impossible length");
        h.scene.assign(reinterpret_cast<const char*>(buf.data() + off), name_len);
        off += name_len;
    }
    h.scene_cells = static_cast<int32_t>(get32(buf, off));
    h.start_fingerprint = get64(buf, off);
    h.end_fingerprint = get64(buf, off);
    h.end_player_x = static_cast<int32_t>(get32(buf, off));
    h.end_player_y = static_cast<int32_t>(get32(buf, off));
    const uint32_t count = get32(buf, off);

    if (h.grid_w <= 0 || h.grid_h <= 0)
        return fail(error, std::string(path) + ": header names a zero-sized world");
    if (buf.size() - off != static_cast<size_t>(count) * RECORD_BYTES)
        return fail(error, std::string(path) + ": header claims " + std::to_string(count) +
                               " steps, which does not match the file's length - the log is truncated");

    log.header = h;
    log.steps.resize(count);
    for (uint32_t i = 0; i < count; ++i) {
        Input& in = log.steps[i];
        const uint8_t buttons = buf[off++];
        in.left = (buttons & 1) != 0;
        in.right = (buttons & 2) != 0;
        in.jump = (buttons & 4) != 0;
        in.dig = (buttons & 8) != 0;
        in.brush_active = (buttons & 16) != 0;
        in.shoot = (buttons & 32) != 0;
        if (buttons & ~63u)
            return fail(error, std::string(path) + ": step " + std::to_string(i) +
                                   " sets a button bit no input uses");
        const uint8_t kind = buf[off++];
        in.command.arg = buf[off++];
        if (kind >= static_cast<uint8_t>(Command::Kind::Count))
            return fail(error, std::string(path) + ": step " + std::to_string(i) +
                                   " names command " + std::to_string(kind) +
                                   ", which is not a command");
        in.command.kind = static_cast<Command::Kind>(kind);
        if (in.command.kind == Command::Kind::SpawnEnemy && !species::at(in.command.arg))
            return fail(error, std::string(path) + ": step " + std::to_string(i) +
                                   " spawns species " + std::to_string(in.command.arg) +
                                   ", which is not a species");

        const uint8_t type = buf[off++];
        // A brush type outside the table would index MATERIALS out of range on the
        // first painted step. Refused here rather than clamped: a log this corrupt
        // is not a session, and a clamped one would replay as a session that never
        // happened.
        if (type >= static_cast<uint8_t>(ElementType::Count))
            return fail(error, std::string(path) + ": step " + std::to_string(i) +
                                   " names material " + std::to_string(type) +
                                   ", which is not a material");
        in.brush_type = static_cast<ElementType>(type);

        // The range write() refuses to leave, so a log this build could not
        // have written is not read either.
        in.brush_size = buf[off++];
        if (in.brush_size < BRUSH_MIN || in.brush_size > BRUSH_MAX)
            return fail(error, std::string(path) + ": step " + std::to_string(i) +
                                   " has a brush size of " + std::to_string(in.brush_size) +
                                   ", outside " + std::to_string(BRUSH_MIN) + "-" +
                                   std::to_string(BRUSH_MAX));

        in.cursor_x = static_cast<int32_t>(get32(buf, off));
        in.cursor_y = static_cast<int32_t>(get32(buf, off));
    }
    return true;
}

} // namespace input_log
