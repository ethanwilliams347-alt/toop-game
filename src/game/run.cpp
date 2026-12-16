#include "run.h"

namespace {

// What each kind of note is called as an event.
Event::Kind event_of(WorldNote::Kind kind) {
    switch (kind) {
        case WorldNote::Kind::PieceLoosed: return Event::Kind::PieceLoosed;
        case WorldNote::Kind::PieceLanded: return Event::Kind::PieceLanded;
        case WorldNote::Kind::Splash:      return Event::Kind::Splash;
        case WorldNote::Kind::Ignite:      return Event::Kind::Ignite;
        case WorldNote::Kind::Douse:       break;
    }
    return Event::Kind::Douse;
}

// The most one step can report, so EventLog::dropped() stays 0: every arrow
// ending, five things about each enemy (killed, winding up or slamming, struck, and
// hurting and throwing the player), the world's notes, and a handful for the player.
static_assert(EventLog::CAPACITY >=
                  Quiver::CAPACITY + 5 * Run::MAX_ENEMIES + Grid::NOTE_CAPACITY + 8,
              "a step could report more than EventLog holds");

}  // namespace

Run::Run(int width, int height, uint64_t seed)
    : grid(width, height, seed)
    , player(width / 2, height / 4)
{
}

void Run::reset(uint64_t seed, int new_width, int new_height) {
    // Both or neither, and only when it is actually a different size -- a resize to
    // the size already held would throw away the allocation for nothing.
    if (new_width > 0 && new_height > 0 &&
        (new_width != grid.get_width() || new_height != grid.get_height())) {
        grid = Grid(new_width, new_height, seed);
    } else {
        grid.reset(seed);
    }
    player = Player(grid.get_width() / 2, grid.get_height() / 4);
    dig_tool = DigTool();
    quiver = Quiver();
    enemies.fill(Enemy{});
    kill_count = 0;
    snap_poses = true;
    events_.clear();
    run_outcome = Outcome::Playing;
    // objective_set, goal_x and goal_y are deliberately not cleared -- see the field
    // comment in run.h.
}

bool Run::spawn_enemy(int x, int y, const Species& kind) {
    Enemy::Chains* free_chains = nullptr;
    if (kind.tentacles) {
        for (Enemy::Chains& c : chains) {
            bool used = false;
            for (const Enemy& e : enemies) used = used || (e.is_alive() && e.chain_slot() == &c);
            if (!used) {
                free_chains = &c;
                break;
            }
        }
        if (!free_chains) return false;
    }
    for (Enemy& e : enemies) {
        if (e.is_alive()) continue;
        // Asked of the slot as the new species: the test is the box, and the box
        // is the species'.
        e.spawn(x, y, kind, free_chains);
        e.set_snapped_poses(snap_poses);
        if (e.overlaps_solid(grid, x, y)) {
            e = Enemy{};
            return false;
        }
        return true;
    }
    return false;
}

int Run::enemies_alive() const {
    int n = 0;
    for (const Enemy& e : enemies)
        if (e.is_alive()) ++n;
    return n;
}

void Run::set_objective(int x, int y) {
    goal_x = x;
    goal_y = y;
    objective_set = true;
}

void Run::clear_objective() {
    objective_set = false;
    goal_x = 0;
    goal_y = 0;
}

void Run::step(const Input& input) {
    // The spawn first of all, before the brush and the grid, for the brush's own
    // reason: what is put into the world on a step should not also move on it.
    events_.clear();

    if (input.command.kind == Command::Kind::SpawnEnemy) {
        if (const Species* kind = species::at(input.command.arg))
            spawn_enemy(input.cursor_x - kind->width / 2, input.cursor_y - kind->height, *kind);
    } else if (input.command.kind == Command::Kind::TogglePoseSnap) {
        snap_poses = !snap_poses;
        for (Enemy& e : enemies) e.set_snapped_poses(snap_poses);
    }

    // A filled circle of radius brush_size, painted before physics runs so a freshly
    // placed cell does not move on the same step it was placed.
    //
    // displace rather than set_element: the brush is the one writer that has to move
    // what it lands on instead of deleting it.
    //
    // Bottom row first, and the order is load-bearing for exactly one brush.
    // Displacement lifts the occupant to the first Empty above it and gives up at
    // anything static, so painting top-down with the Wall brush would build a lid
    // over the rest of the disc a row at a time, and every row under it would find
    // no room and be deleted. Bottom-up, each row escapes before the row above it
    // exists. No other brush shows it, because everything else the brush paints is
    // movable and a climb walks straight through it.
    if (input.brush_active) {
        for (int dy = input.brush_size; dy >= -input.brush_size; --dy) {
            for (int dx = -input.brush_size; dx <= input.brush_size; ++dx) {
                if (dx * dx + dy * dy <= input.brush_size * input.brush_size) {
                    grid.displace(input.cursor_x + dx, input.cursor_y + dy, input.brush_type);
                }
            }
        }
    }

    grid.update();
    for (int i = 0; i < grid.note_count(); ++i) {
        const WorldNote& n = grid.world_note(i);
        events_.push(Event{event_of(n.kind), n.x, n.y, n.amount, static_cast<int>(n.material)});
    }

    // After the grid, so the player collides against the world as it now is rather
    // than as it was a step ago. Player::update() takes its own PlayerInput, built
    // here rather than widening PlayerInput's job, since the brush is a run-level
    // concern the player has no business knowing about.
    PlayerInput player_input;
    player_input.left = input.left;
    player_input.right = input.right;
    player_input.jump = input.jump;
    const int health_before = player.health();
    player.update(grid, player_input);
    // Whatever the world did to the body this step -- a burn, a hard landing, a
    // loose body striking it. Enemies hurt it below, and say so themselves.
    if (player.health() < health_before)
        events_.push(Event{Event::Kind::PlayerHurt, player.center_x(), player.center_y(),
                           health_before - player.health(), -1});
    const BoxStrike& struck = player.struck();
    if (struck.hit && struck.speed > Player::IMPACT_SAFE_SPEED)
        events_.push(Event{Event::Kind::Struck, struck.x, struck.y, -1, fx::trunc(struck.speed)});

    // What the body did to the loose bodies -- stood on one, jumped off one,
    // walked into one, was shoved by one and shoved back. The player holds the
    // grid const, so it reports them and they are queued here. Every push queued
    // on this step, by anything, lands in the next step's Grid::update, inside
    // the bodies' solve (grid.h, "Coupling"): a step late, and the same step
    // late for everyone.
    for (int i = 0; i < player.push_count(); ++i) {
        const BoxPush& p = player.push(i);
        grid.queue_impulse(p.x, p.y, p.jx, p.jy);
    }

    // Last, so the dig is aimed from where the body actually ended up this step.
    // Called every step whether or not the button is held, because that is what
    // advances the tool's cooldown.
    if (dig_tool.update(grid, input.dig, player.center_x(), player.center_y(), input.cursor_x,
                        input.cursor_y))
        events_.push(Event{Event::Kind::Dug, input.cursor_x, input.cursor_y, 0, 0});

    // The bow, then the arrows, then the bodies. Arrows before enemies so a shot is
    // tested against the enemy where it stood at the start of the step, which is
    // where the player saw it when they let go; the enemy then moves with whatever
    // it has left.
    //
    // Loosed from a little above the body's centre -- the chest the bow is held
    // at, rather than the belt.
    std::array<bool, MAX_ENEMIES> was_alive{};
    for (int i = 0; i < MAX_ENEMIES; ++i) was_alive[i] = enemies[i].is_alive();

    const int bow_x = player.center_x(), bow_y = player.center_y() - Player::HEIGHT / 5;
    if (quiver.update_bow(input.shoot, bow_x, bow_y, input.cursor_x, input.cursor_y))
        events_.push(Event{Event::Kind::ArrowLoosed, bow_x, bow_y, 0, 0});
    quiver.update_arrows(grid, enemies.data(), MAX_ENEMIES);
    for (int i = 0; i < quiver.impact_count(); ++i) {
        const ArrowImpact& hit = quiver.impact(i);
        if (hit.enemy >= 0)
            events_.push(Event{Event::Kind::ArrowHit, hit.x, hit.y, hit.enemy, hit.pixels});
        else
            events_.push(Event{Event::Kind::ArrowStuck, hit.x, hit.y, 0, 0});
    }

    for (int i = 0; i < MAX_ENEMIES; ++i) {
        Enemy& e = enemies[static_cast<size_t>(i)];
        if (!e.is_alive()) continue;
        const int windup_before = e.windup_left();
        const bool landed = e.update(grid, player.cell_x(), player.cell_y(), player.is_alive());

        // The slam's two moments, read off the wind-up counter rather than asked
        // of the enemy: it starting (the telegraph) and it running out with the
        // club down (the blow, which lands whether or not anyone was under it).
        if (e.is_alive() && e.species().attack == Attack::Slam) {
            int ix = 0, iy = 0;
            e.impact_point(ix, iy);
            if (windup_before == 0 && e.windup_left() > 0)
                events_.push(Event{Event::Kind::SlamWindup, ix, iy, i, 0});
            else if (windup_before > 0 && e.windup_left() == 0 && e.attack_recovery() == 0)
                events_.push(Event{Event::Kind::Slam, ix, iy, i, 0});
        }

        // A loose body that crushed part of it.
        if (e.crushed_this_step() > 0)
            events_.push(Event{Event::Kind::Struck, e.crush_x(), e.crush_y(), i,
                               fx::trunc(e.crush_speed())});

        if (landed) {
            const int before = player.health();
            player.take_hit(e.species().damage);
            if (player.health() < before)
                events_.push(Event{Event::Kind::PlayerHurt, player.center_x(), player.center_y(),
                                   before - player.health(), species::index_of(e.species())});
            // And thrown by it: out of the crater, off the claws. From the next
            // step on, as the damage is this one's.
            fx::v kx = 0, ky = 0;
            e.blow(player.cell_x(), kx, ky);
            if (kx != 0 || ky != 0) {
                player.knock(kx, ky);
                events_.push(Event{Event::Kind::Knocked, player.center_x(), player.center_y(),
                                   fx::trunc(kx), species::index_of(e.species())});
            }
        }
    }

    // Counted after both passes, because both can kill: an arrow through the head,
    // or the last of the legs burning away while it walks through a fire. A slot
    // alive before them and dead after them is one kill, whichever did it.
    for (int i = 0; i < MAX_ENEMIES; ++i) {
        const Enemy& e = enemies[static_cast<size_t>(i)];
        if (!was_alive[static_cast<size_t>(i)] || e.is_alive()) continue;
        ++kill_count;
        events_.push(Event{Event::Kind::EnemyKilled, e.center_x(), e.center_y(), i,
                           species::index_of(e.species())});
    }

    // --- has the run ended? ---
    //
    // Asked after everything else has moved, against the world and the body as this
    // step left them -- the same reason the player updates after the grid.
    //
    // Death is checked before the objective, so a body that reaches the marker on
    // the step its last health goes has lost rather than won. That is an arbitrary
    // call between two things that cannot both be true, written down here so it is a
    // decision rather than an accident of ordering: being killed by the thing you
    // were escaping is the more legible reading, and the one a player would
    // describe.
    if (run_outcome == Outcome::Playing) {
        if (!player.is_alive()) {
            run_outcome = Outcome::Lost;
            events_.push(
                Event{Event::Kind::PlayerDied, player.center_x(), player.center_y(), 0, 0});
        } else if (objective_set) {
            // Distance from the objective to the nearest point of the body's box,
            // clamped per axis -- the standard box/point distance, in integers,
            // squared so there is no root and therefore no float.
            const int bx0 = player.cell_x(), bx1 = bx0 + Player::WIDTH - 1;
            const int by0 = player.cell_y(), by1 = by0 + Player::HEIGHT - 1;
            const int dx = (goal_x < bx0) ? bx0 - goal_x : (goal_x > bx1 ? goal_x - bx1 : 0);
            const int dy = (goal_y < by0) ? by0 - goal_y : (goal_y > by1 ? goal_y - by1 : 0);
            if (dx * dx + dy * dy <= OBJECTIVE_REACH * OBJECTIVE_REACH) {
                run_outcome = Outcome::Won;
                events_.push(Event{Event::Kind::ObjectiveReached, goal_x, goal_y, 0, 0});
            }
        }
    }
}
