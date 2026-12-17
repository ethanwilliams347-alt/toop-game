#pragma once
#include <array>
#include <cstdint>
#include "angler_art.h"
#include "body_art.h"
#include "box_body.h"
#include "enemy_art.h"
#include "fish_art.h"
#include "fixed.h"
#include "grid.h"
#include "player.h"
#include "rig.h"
#include "tentacle.h"
#include "troll_art.h"

// A body that comes apart where it is hit.
//
// The same kind of thing as the Player -- a box that lives outside the cell grid,
// with its own position and velocity, colliding against is_solid -- plus one
// thing the player does not have: the sprite is not a picture laid over the box
// but a set of pixels the body actually consists of, each of which can stop
// existing. When one does, it is written into the grid as a grain of Sand in the
// pixel's own colour, at the cell the pixel was covering. From there it is
// ordinary matter: it falls, piles, sinks in water and buries things, and nothing
// about it remembers having been an arm.
//
// The pixel-to-cell mapping is one to one because the art is drawn at one BMP
// pixel per world cell, like everything else in assets/. That is the whole reason
// a hit can be local: the arrow lands on a cell, the cell names a pixel, and the
// bite is a disc of pixels around it.
//
// One class for every kind of enemy. What differs between a ghoul and a troll --
// the art, the box, the gait, the attack -- is a Species, a constexpr table the
// body holds a pointer to; what is the same -- that a hit is a bite of pixels,
// that a bite severs what it cuts off from the heart, that every pixel lost is a
// grain of sand -- is this class, once. A second class per species would be a
// second copy of the part of this file that has to be right.
//
// Not a Player with an AI bolted on, although the collision is the same shape.
// Player's speed is a single constant tuned for the character's feel, its jump key
// is a wing beat, and its damage model is two `if`s about health. An enemy walks at
// a different speed, does not fly, and has no health number at all: what it has
// left is what it has left, and it dies when a part it cannot live without is gone.
// How a species attacks.
//
// Swipe: the ghoul's. Lands the step the boxes touch, rate-limited, nothing to
// see coming -- it is small and the damage is small.
//
// Slam: the troll's. It stops, winds up for `windup_steps`, and brings the club
// down on the ground in front of it -- hurting whatever is standing there and
// shaking the ground itself loose into sand -- then stands spent for
// `attack_interval` steps. The wind-up is the counterplay a big hit needs: a blow
// that takes a third of the bar has to be one the player saw coming and could
// have stepped out of, and the recovery is the window to punish it in. It is
// the Elden Ring troll's rhythm, and it is the thing that makes a body this size
// a fight rather than a wall that hurts.
enum class Attack : uint8_t { Swipe, Slam };

// Everything that differs between kinds of enemy. Velocities in cells/second,
// times in fixed steps, lengths in cells, as for Player.
struct Species {
    // What a level file calls it (`enemy troll 520`) and what the HUD and the
    // log print. Lower case, one word: scene/level_list.cpp reads it as a token.
    const char* name;

    const body_art::Art* art;
    int pixel_count;

    // The collision box. The art anchors on it bottom-centre, like the player's.
    int width;
    int height;

    fx::v patrol_speed;
    fx::v chase_speed;
    fx::v jump_speed;
    int max_step_height;

    // How close the player has to be, per axis and centre to centre, before it
    // is noticed; and the drop a wandering body turns back at rather than walking
    // off. A chase does not check -- following you off a ledge is the point.
    int notice_x;
    int notice_y;
    int ledge_drop;

    Attack attack;
    int damage;
    // Swipe: steps between swipes. Slam: steps it stands spent after one lands.
    int attack_interval;
    // Slam only: steps from deciding to slam to the club landing.
    int windup_steps;
    // How far past the front of the box the attack lands, in cells.
    int reach;
    // Slam only: the radius of ground shaken loose where the club lands.
    int crush_radius;

    // Below this share of the pixels it was born with, it collapses -- the "it is
    // mostly sand now" rule.
    int collapse_percent;
    // At most this many pixels burn per burn tick, lowest first. With no cap, a
    // flame took every pixel it touched at once: both feet, on contact.
    int burn_pixels_per_tick;

    // Powder does not stop it: it stands on whatever is under a drift and
    // shoves the drift's grains out of its box, every step, instead of climbing
    // a pile or waiting to be dug out of one. See Enemy::shove_powder.
    bool wades;

    // The skeleton the art hangs on and how it moves -- see rig.h. Every pose is
    // the same pixels in different places, so this changes where a body is drawn
    // and hit, never what it is made of.
    rig::Rig rig;

    // Limbs that bend along their length instead of turning whole -- see
    // tentacle.h. Each chain takes over one rig part: its pixels are placed by
    // the chain's links, and the rig's angle for that part goes unused. Null
    // for a species whose limbs are all rigid.
    const tentacle::Set* tentacles = nullptr;

    // What its attack does to the player besides hurting it: a throw, in cells
    // per second -- sideways, away from where the blow came from (Enemy::blow),
    // and up. Last, and defaulted, so a species that does not throw says nothing.
    fx::v knock_speed = 0;
    fx::v knock_lift = 0;

    constexpr int frame_w() const { return art->w; }
    constexpr int frame_h() const { return art->h; }
    constexpr int offset_x() const { return (art->w - width) / 2; }
    constexpr int offset_y() const { return art->h - height; }

    // The bottom rows of the box in which powder collides. Above them a falling
    // grain passes through the body -- see Enemy::overlaps_solid. One more than a
    // step, so a pile the body could climb is always inside the band that sees it.
    constexpr int footing_rows() const { return max_step_height + 1; }
};

namespace species {

// The moss ghoul: the player's box and the player's scale, a wander and a chase
// both under the player's walk, and a swipe when it touches you.
inline constexpr Species GHOUL{
    .name = "ghoul",
    .art = &enemy_art::ART,
    .pixel_count = enemy_art::PIXEL_COUNT,
    .width = Player::WIDTH,
    .height = Player::HEIGHT,
    // A wander and a chase, both well under the player's MOVE_SPEED: the player
    // has to be able to walk away from one, and has to be able to stand still and
    // line up a shot at one that is coming. The chase is the faster of the two so
    // that noticing you reads as a change of gait rather than as nothing.
    .patrol_speed = fx::from_int(22),
    .chase_speed = fx::from_int(45),
    // A hop, not the player's leap: enough to clear the lip of a dug trench or a
    // sand pile taller than a step, which is all it is for.
    .jump_speed = fx::from_int(120),
    .max_step_height = Player::MAX_STEP_HEIGHT,
    // A dozen body widths: well inside the screen at every scale the shipped
    // scenes use (half the view at the zoomed-in 10x scenes, a fifth of it at
    // 4x), because an enemy that starts chasing from off-screen is one the player
    // never saw decide to.
    .notice_x = 12 * Player::WIDTH,
    .notice_y = 3 * Player::HEIGHT,
    .ledge_drop = Player::HEIGHT,
    // A swipe, landed when the boxes touch, and only while it still has an arm
    // to swipe with. Rate-limited for the reason Player's burn is: per-step
    // contact damage empties the bar before the player has seen what hit them.
    // Reach is the arms' overhang either side of the box, so a swipe lands where
    // the drawn claws are rather than where the collision box is.
    .attack = Attack::Swipe,
    .damage = 8,
    .attack_interval = 40,
    .windup_steps = 0,
    .reach = enemy_art::BOX_LEFT,
    .crush_radius = 0,
    // Losing the whole head, the whole heart, or both feet kills it, or falling
    // below this share of its pixels: what stops a body whittled to a torso and
    // one shoulder walking about as a floating lump.
    .collapse_percent = 40,
    // Without a cap, a fire three cells deep takes every pixel in it on the first
    // tick, which is both feet at once and a body that is simply gone the step it
    // touches a flame. Two per tick is a body that visibly smoulders from the
    // ground up for most of a second before the feet give way.
    .burn_pixels_per_tick = 2,
    .wades = false,
    // Moss ghoul. Short legs swinging wide, so its scuttle reads at four screen
    // pixels per cell; arms held out in front once it has seen you, which is the
    // read that says "it is coming for you" from across the screen; and a swipe
    // that is a slash from overhead down past its hip.
    .rig =
        rig::Rig{
            .hip_row = 21,
            .leg_split = 7,
            .neck_row = 10,
            .waist = {7, 20},
            .neck = {7, 9},
            .rear_shoulder = {2, 11},
            .front_shoulder = {11, 11},
            .rear_hip = {5, 20},
            .front_hip = {9, 20},
            // A body length and a half per cycle: at the patrol speed a cycle and a
            // half a second, a shuffle; at the chase, three, a scurry.
            .stride = 14,
            .leg_swing = rig::deg(28),
            .arm_swing = rig::deg(24),
            .bob = 1,
            .chase_lean = rig::deg(8),
            .chase_arms = rig::deg(-80),
            .breathe_steps = 96,
            .breathe = rig::deg(3),
            // From up over its head and forward, down and past the hip: a big arc for
            // a small body, because the swipe itself has no wind-up to read and the
            // stroke is the whole of what the player sees of it.
            .raise = rig::deg(-160),
            .strike = rig::deg(25),
            .strike_steps = 8,
            .windup_lean = 0,
            .strike_lean = rig::deg(10),
            .flinch_steps = 12,
            .flinch = rig::deg(-14),
            // An arm's length (nine cells) plus the lean, rounded up.
            .pad = 14,
        },
    // A swipe shoves: about a body's width of throw and a hop, enough that a
    // ghoul's claws push the player off it rather than holding it in place for
    // the next swipe.
    .knock_speed = fx::from_int(90),
    .knock_lift = fx::from_int(50),
};

// The troll: nearly three times the player's height, slow, and hitting hard
// enough that the fight is about not being under the club when it lands.
inline constexpr Species TROLL{
    .name = "troll",
    .art = &troll_art::ART,
    .pixel_count = troll_art::PIXEL_COUNT,
    // The torso and legs. The arms and the club hang outside it, as the ghoul's
    // claws do; an arrow finds them, terrain does not.
    .width = 24,
    .height = 66,
    // Slower than the ghoul both ways. It does not need to be fast: its reach is
    // two of the player's bodies, and a chase that closes slowly is what gives
    // the player time to look up at it.
    .patrol_speed = fx::from_int(14),
    .chase_speed = fx::from_int(32),
    // Enough to heave itself up a ledge of about twenty cells, under the player's
    // gravity. A troll that a two-body ledge stops dead is one the player farms
    // from the top of it.
    .jump_speed = fx::from_int(140),
    // Its legs step over what would stop the player: a mound of sand, a fallen
    // plank, the lip of a crater it made itself.
    .max_step_height = 6,
    // It sees farther because it is taller -- and because its slam is slow, it
    // has to start closing in sooner to be a threat at all.
    .notice_x = 20 * Player::WIDTH,
    .notice_y = 90,
    .ledge_drop = 33,
    .attack = Attack::Slam,
    // A third of the bar. Survivable twice; the third is the lesson.
    .damage = 30,
    // Spent after a slam for most of a second: the window to get a shot into
    // the eyes, or to get out from under it.
    .attack_interval = 50,
    // Seven-tenths of a second from deciding to landing. Long enough to see and
    // walk out of at the player's speed (more than eighty cells), short enough
    // that standing still to aim through it is a decision with a price.
    .windup_steps = 42,
    // The club's length past the front of the box, which is the fist's overhang
    // plus the club swung out at arm's length: everything from the troll's front
    // edge to here is under it. Two and a half of the player's bodies.
    .reach = 20,
    // The crater. Radius 5 is a bite eleven cells across out of whatever it
    // lands on: visible, enough to break a thin floor or a plank bridge, not
    // enough to dig the troll a pit to fall into in a few swings. At 4 the hole
    // sat under the club's own head and read as nothing.
    .crush_radius = 5,
    .collapse_percent = 40,
    // Twice the ghoul's: a body ten times the size smouldering at the ghoul's
    // rate would stand in a fire for a minute.
    .burn_pixels_per_tick = 4,
    // Its own arm, shot off, is a pile of a few hundred grains around its feet,
    // far deeper than any step. Colliding with it, the first version stood
    // buried in it for the rest of the run -- the fight ended in a statue -- and
    // once it could climb out, it stood perched on the cone's tip with its legs
    // in the air. A body this heavy goes through sand, not over it.
    .wades = true,
    // The troll. A slow, heavy stride -- the feet swing less and the cycle is
    // long, so each step reads as weight -- and the slam as the Elden Ring
    // troll does it: the club goes back and up over the head as it leans away,
    // hangs, and comes over and down in the last tenth of a second, the body
    // following it forward.
    .rig =
        rig::Rig{
            .hip_row = 57,
            .leg_split = 26,
            // No separate head: it is sunk into the shoulders, and a head that
            // turned on its own would tear the hair from the hump.
            .neck_row = 0,
            .waist = {26, 56},
            .neck = {26, 0},
            .rear_shoulder = {9, 23},
            .front_shoulder = {43, 23},
            .rear_hip = {19, 56},
            .front_hip = {32, 56},
            .stride = 34,
            .leg_swing = rig::deg(20),
            .arm_swing = rig::deg(8),
            .bob = 1,
            .chase_lean = rig::deg(6),
            .chase_arms = 0,
            .breathe_steps = 150,
            .breathe = rig::deg(2),
            // Back over the shoulder until the club's head is behind the troll's
            // own, then through to a little past straight down: the club lands
            // forward of the hand, in the crater Enemy::slam digs.
            .raise = rig::deg(150),
            .strike = rig::deg(-14),
            .strike_steps = 6,
            .windup_lean = rig::deg(-8),
            .strike_lean = rig::deg(10),
            .flinch_steps = 12,
            .flinch = rig::deg(-5),
            // The club arm is 46 cells from shoulder to club-foot, and the lean
            // carries the shoulder six more.
            .pad = 56,
        },
    // The club throws: up and out of the crater, about two of the player's
    // bodies, landing at well under a hurting fall. A troll that leaves the
    // player standing where it hit has hit nothing heavy.
    .knock_speed = fx::from_int(150),
    .knock_lift = fx::from_int(130),
};

// The fish: a largemouth bass on a man's legs, with a man's arm growing out of
// the top of its head and the hand dangling in front of its mouth like an
// anglerfish's lure. A fifth taller than the troll, quicker on its feet, and
// hitting by casting: the arm goes back over its head, then whips over and down
// in front of it, the hand landing where the lure hung.
//
// The cast is a Slam -- it stops, winds up and stands spent after -- for the
// troll's reason: a blow from a body this size has to be one the player saw
// coming. It is a hand, not a club, so it breaks no ground (crush_radius 0, see
// Enemy::attack), and it hits less hard and comes round sooner.
inline constexpr Species FISH{
    .name = "fish",
    .art = &fish_art::ART,
    .pixel_count = fish_art::PIXEL_COUNT,
    // The fish's middle and the legs. The tail, the snout and the arm overhang
    // it, as the troll's arms do: an arrow finds them, terrain does not.
    .width = 30,
    .height = 66,
    // Faster than the troll and slower than the ghoul: legs this long walking,
    // not a giant lumbering. Under the player's walk, as every chase is.
    .patrol_speed = fx::from_int(18),
    .chase_speed = fx::from_int(40),
    .jump_speed = fx::from_int(140),
    .max_step_height = 6,
    // The troll's, for the troll's reasons: tall enough to see over things, and
    // an attack slow enough that it has to start closing early.
    .notice_x = 20 * Player::WIDTH,
    .notice_y = 90,
    .ledge_drop = 33,
    .attack = Attack::Slam,
    // A fifth of the bar: a slap, not a club.
    .damage = 20,
    // Spent for half a second after a cast, the arm still down in front of it.
    .attack_interval = 36,
    // Six-tenths of a second from deciding to landing -- the arm going back over
    // the head is the tell. Asserted escapable below, as the troll's is.
    .windup_steps = 36,
    // Where the hand lands past the front of the box: the lure's own distance
    // out, about two of the player's bodies.
    .reach = 18,
    // A hand breaks nothing; see Enemy::attack.
    .crush_radius = 0,
    .collapse_percent = 40,
    .burn_pixels_per_tick = 4,
    // The troll's reason: its own arm shot off is a pile far deeper than a step.
    .wades = true,
    // A long, loose human stride under a body that rocks with it; the lure
    // swaying ahead of the mouth with every breath and bobbing with every step,
    // held out further toward you once it has seen you; and the cast, back over
    // the head and then over and down the front, the body leaning into it.
    .rig =
        rig::Rig{
            .hip_row = fish_art::HIP_ROW,
            .leg_split = fish_art::LEG_SPLIT,
            // No separate head: the arm is what moves up there.
            .neck_row = 0,
            .waist = {47, 52},
            .neck = {47, 0},
            // No rear arm; the lettered arm is the front one (rig::part_of).
            .rear_shoulder = {fish_art::SHOULDER_X, fish_art::SHOULDER_Y},
            .front_shoulder = {fish_art::SHOULDER_X, fish_art::SHOULDER_Y},
            .rear_hip = {38, 52},
            .front_hip = {53, 52},
            // Long legs, a long stride: two box widths a cycle.
            .stride = 40,
            .leg_swing = rig::deg(24),
            .arm_swing = rig::deg(6),
            .bob = 1,
            .chase_lean = rig::deg(5),
            // Clockwise from the rest pose -- forward and down -- holding the lure
            // out toward what it has seen.
            .chase_arms = rig::deg(12),
            // A quicker breath than the troll's and a wider sway, which on this
            // body is mostly the lure swinging: it is never still.
            .breathe_steps = 90,
            .breathe = rig::deg(5),
            // Back over the head toward the tail, then over the top and down the
            // front: a cast. At -80 the arm only lifted over the snout, which read
            // as a wave and not a wind-up.
            .raise = rig::deg(-130),
            .strike = rig::deg(25),
            .strike_steps = 6,
            .windup_lean = rig::deg(-4),
            .strike_lean = rig::deg(14),
            .flinch_steps = 12,
            .flinch = rig::deg(-6),
            // The hand over the head at the top of the wind-up reaches about a
            // dozen cells above the frame.
            .pad = 16,
        },
    // A slap shoves, between the swipe and the club.
    .knock_speed = fx::from_int(110),
    .knock_lift = fx::from_int(80),
};

// The angler's tentacles: the chains its art was drawn along, and how they
// move. The first species built on them, and an experiment in how far bending
// limbs go toward making a body feel alive; see tentacle.h.
inline constexpr tentacle::Set ANGLER_TENTACLES{
    .chain = {{
        tentacle::chain_of(rig::RearLeg, tentacle::Role::Leg, angler_art::REAR_CHAIN,
                           angler_art::REAR_RADIUS),
        tentacle::chain_of(rig::FrontLeg, tentacle::Role::Leg, angler_art::FRONT_CHAIN,
                           angler_art::FRONT_RADIUS),
        tentacle::chain_of(rig::FrontArm, tentacle::Role::Lure, angler_art::LURE_CHAIN,
                           angler_art::LURE_RADIUS),
    }},
    .count = 3,
    .motion =
        tentacle::Motion{
            // A slow wave, a cell and a half either side at its fullest, with
            // about a third of a wavelength down each tentacle at once: enough
            // that a tentacle standing still is visibly not still, not so much
            // that a leg reads as wobbling under the weight.
            // The amplitude is a leg's (about 34 cells long); the lure, twice
            // that, waves twice as far.
            .wave_steps = 110,
            .wave_amplitude = fx::from_ratio(3, 2),
            .wave_spread = rig::deg(45),
            .wave_length = 34,
            .iterations = 3,
            // Seven eighths of last step's movement kept: a body that stops
            // has its tentacles swing on after it for a few steps and settle in
            // about half a second. A twentieth of a cell's sag a step, which the
            // solve mostly takes back out, so slack hangs rather than bows up.
            // An eighth of the way back to the rest curl each step: soft enough
            // to give under a step or a strike, firm enough that a fold irons
            // out in a dozen steps. The bend limit is just over the sharpest
            // joint of the lure's own hook at rest (34 degrees), so the art's
            // pose is always one the limit allows; it is also what keeps a cell
            // filled in at the outside of a bend within two cells of its pixel
            // (tentacle.h). The curl keeps the legs' twelve finer links far
            // inside it.
            .keep = fx::from_ratio(7, 8),
            .sag = fx::from_ratio(1, 20),
            .curl = fx::from_ratio(1, 8),
            .max_bend = rig::deg(35),
            // A fifth of a second a swing. At chase speed the body covers
            // eight cells in that; at patrol, under four. The foot chases its
            // aim on a quick spring that just overshoots, so it lags into the
            // step and lands with a little settle. A second foot may lift
            // once the first is eight steps in, two thirds of its swing. A
            // foot steps once it is ten cells from home: about a box width's
            // stride at a walk, longer at a run, inside what a leg reaches
            // either way; bracing for a strike it shuffles at six.
            .swing_steps = 12,
            .swing_follow = tentacle::response(8, fx::from_ratio(4, 5), fx::from_ratio(1, 2)),
            .overlap_steps = 8,
            .step_trigger = 10,
            .settle_trigger = 3,
            .brace_trigger = 6,
            .step_lead = fx::from_ratio(1, 2),
            .foot_probe = 4,
            .step_lift = 5,
            // At a third, a near-straight front leg could not buckle toward a foot
            // brought in closer, and was drawn never lifting.
            .bow = fx::ONE,
            // A body that settles in about half a second and just overshoots,
            // so a footfall reads as weight landing rather than a spring. Two
            // cells and twelve degrees either way: enough to see on a slope and
            // in a hollow, not so much the box it stands in shows.
            .body_follow = tentacle::response(30, fx::from_ratio(3, 4), 0),
            .body_sink = 2,
            .body_tilt = rig::deg(12),
            .footfall_dip = fx::from_ratio(1, 4),
            // Up to chase speed in about ten steps and to patrol in five: a
            // lunge that builds rather than a switch. Half a degree of lean
            // for each cell a second gained in a step, so setting off pitches it
            // forward about two degrees; at a whole one the body was tilted three
            // pixels on flat ground.
            .walk_accel = fx::from_int(4),
            .accel_lean = rig::deg(1) / 2,
            // About a third of a second to swing across to a new spot, and a
            // little past it. The spring this replaced (1/12 of the gap, 1/5
            // of the speed lost a step) is a 22-step swing damped at 9/26,
            // with no response term; kept that, so the idle sway is unchanged.
            .lure_follow = tentacle::response(22, fx::from_ratio(9, 26), 0),
            .lure_sway = 3,
            .lure_reach = 10,
            // Back over the head, high above the dorsal fin -- near the lure's
            // full length from its root, because a tentacle drawn back short of
            // its length has slack to fold -- and over the top forward of the
            // snout on the way down.
            .lure_raise = {32, -26},
            .lure_arc = {88, -24},
            // Six steps held at the top of the wind-up: a tenth of a second of
            // stillness before the whip, on top of the thirty of rearing back.
            // A crook four cells across rolling down the stalk, and a thrash
            // three cells fuller on landing. Live for three steps past the
            // landing, which is the whip's follow-through, and three cells
            // round: the glow, not just the core.
            .lure_hold = 6,
            .lure_crack = fx::from_int(4),
            .lure_flourish = fx::from_int(3),
            .lure_live = 3,
            .bulb_radius = 3,
            // A hop every half second, about seven cells high: slow enough
            // that it reads as a struggle, high enough to clear a step. The
            // slump puts the belly about on the ground, and the drag goes at a
            // third of the walk.
            .hop_rest = 30,
            .hop_speed = fx::from_int(90),
            .legless_sink = 26,
            .crawl_share = fx::from_ratio(1, 3),
            // Two seconds of slow writhing -- about one wave every five sixths
            // of a second, three cells either side at the tip -- easing to
            // still by the end. A sixteenth of it pushed into the chain each
            // step is enough to roll the piece over without crawling it off.
            .piece_steps = 120,
            .piece_wriggle = fx::from_int(3),
            .piece_wriggle_steps = 50,
            .piece_push = fx::from_ratio(1, 16),
        },
};

// The angler: the fish, on tentacles. The bass body and its box, eye and heart
// are the fish's, and so is everything about how it hunts -- the notice, the
// chase, the cast built on the slam's rhythm. What differs is that its limbs
// bend: it walks on two octopus arms whose tips plant on the ground and step
// in turn, and strikes with a lure tentacle that arches out of its head, sways
// in front of its mouth on a spring, rears back over its head in the wind-up
// and whips over and down onto the ground in front of it.
inline constexpr Species ANGLER{
    .name = "angler",
    .art = &angler_art::ART,
    .pixel_count = angler_art::PIXEL_COUNT,
    .width = 30,
    .height = 66,
    .patrol_speed = fx::from_int(18),
    .chase_speed = fx::from_int(40),
    .jump_speed = fx::from_int(140),
    .max_step_height = 6,
    .notice_x = 20 * Player::WIDTH,
    .notice_y = 90,
    .ledge_drop = 33,
    .attack = Attack::Slam,
    .damage = 20,
    .attack_interval = 36,
    .windup_steps = 36,
    // Where the bulb lands past the front of the box, as the fish's hand does.
    .reach = 18,
    .crush_radius = 0,
    .collapse_percent = 40,
    .burn_pixels_per_tick = 4,
    .wades = true,
    .rig =
        rig::Rig{
            .hip_row = angler_art::HIP_ROW,
            .leg_split = angler_art::LEG_SPLIT,
            .neck_row = 0,
            .waist = {47, 52},
            .neck = {47, 0},
            .rear_shoulder = {angler_art::SHOULDER_X, angler_art::SHOULDER_Y},
            .front_shoulder = {angler_art::SHOULDER_X, angler_art::SHOULDER_Y},
            .rear_hip = {38, 52},
            .front_hip = {53, 52},
            // The tentacle feet step when they need to (Motion::step_trigger),
            // not on this cycle, and the body's bob comes from the feet
            // (pose_parts), so nothing of the angler reads the stride. Kept at
            // the 24 it walked on before, because every rig must have one.
            .stride = 24,
            // The legs and the lure are chains (ANGLER_TENTACLES), so the rig's
            // swings and strike angles for them are never read. Zero, so the
            // table does not claim a motion it does not make.
            .leg_swing = 0,
            .arm_swing = 0,
            .bob = 1,
            .chase_lean = rig::deg(5),
            .chase_arms = 0,
            .breathe_steps = 90,
            .breathe = rig::deg(3),
            .raise = 0,
            .strike = 0,
            // The strike: the last six steps of the wind-up, the bulb whipping
            // from over the head to the ground in front.
            .strike_steps = 6,
            .windup_lean = rig::deg(-6),
            .strike_lean = rig::deg(14),
            .flinch_steps = 12,
            .flinch = rig::deg(-6),
            // The lure reared back over the head reaches about twenty cells
            // above the frame and the strike sixty out from the shoulder; a
            // tentacle bunched up can loop out from its root by half its
            // length. Under the troll's 56, so the atlas slots stay the size
            // they were.
            .pad = 40,
        },
    .tentacles = &ANGLER_TENTACLES,
    // The lure strike shoves the way the whip comes down, as the fish's slap.
    .knock_speed = fx::from_int(110),
    .knock_lift = fx::from_int(80),
};

// Every species, in a fixed order. The order is an index the session log
// records (Command::arg for SpawnEnemy), so a new species is appended, never
// inserted: inserting would make old logs spawn the wrong body.
inline constexpr const Species* ALL[] = {&GHOUL, &TROLL, &FISH, &ANGLER};
inline constexpr int COUNT = static_cast<int>(sizeof(ALL) / sizeof(ALL[0]));

constexpr bool same_name(const char* a, const char* b) {
    while (*a && *a == *b) {
        ++a;
        ++b;
    }
    return *a == *b;
}

// The species a level file or a log names, or nullptr. By name for the level
// file, by index for the log.
constexpr const Species* find(const char* name) {
    for (const Species* s : ALL)
        if (same_name(s->name, name)) return s;
    return nullptr;
}
constexpr const Species* at(int index) {
    return index >= 0 && index < COUNT ? ALL[index] : nullptr;
}
constexpr int index_of(const Species& kind) {
    for (int i = 0; i < COUNT; ++i)
        if (ALL[i] == &kind) return i;
    return -1;
}

constexpr bool names_are_unique() {
    for (int i = 0; i < COUNT; ++i)
        for (int j = i + 1; j < COUNT; ++j)
            if (same_name(ALL[i]->name, ALL[j]->name)) return false;
    return true;
}
static_assert(names_are_unique(), "two species share a name, so a level file "
                                  "naming one could mean either");

// The largest `of(s)` over every species. Enemy's pool sizes come from this
// rather than from a number typed beside them, so a new species with a bigger
// frame or a pose that reaches further grows every slot with it rather than
// overrunning one.
template <class Of> constexpr int most(Of of) {
    int m = 0;
    for (const Species* s : ALL)
        if (of(*s) > m) m = of(*s);
    return m;
}

}  // namespace species

class Enemy {
public:
    // The largest frame any species has. Every pool slot carries a pixel mask
    // this big, whichever species is in it, so a slot can hold any species and
    // the pool stays one fixed, allocation-free block.
    static constexpr int MAX_FRAME_W = species::most([](const Species& s) { return s.frame_w(); });
    static constexpr int MAX_FRAME_H = species::most([](const Species& s) { return s.frame_h(); });
    static constexpr int MAX_FRAME_PIXELS = MAX_FRAME_W * MAX_FRAME_H;

    // The most any species' pose reaches outside its frame (Rig::pad). The
    // renderer sizes an atlas slot as the largest frame plus this all round.
    static constexpr int MAX_POSE_PAD = species::most([](const Species& s) { return s.rig.pad; });

    // Shared by every species: the same gravity as the player, so bodies fall
    // alike and a shove of sand drops them all the same way; and the player's
    // burn threshold and clock, so standing two bodies in one fire hurts both on
    // the same clock -- but where the player loses a number, this loses the
    // pixels that are in the flame, so the feet go first when it walks into a
    // fire.
    static constexpr fx::v GRAVITY = Player::GRAVITY;
    static constexpr fx::v MAX_FALL_SPEED = Player::MAX_FALL_SPEED;
    static constexpr uint8_t BURN_TEMPERATURE = Player::BURN_TEMPERATURE;
    static constexpr int BURN_INTERVAL_STEPS = Player::BURN_INTERVAL_STEPS;

    // --- among loose bodies, and in water ---
    //
    // A body's mass is what it has left: PIXEL_WEIGHT a surviving pixel, in
    // Material::weight units. One, so the ghoul -- the player's box and scale,
    // 238 pixels -- weighs what the player does (Player::WEIGHT), and a troll
    // nearly ten times that. What it weighs is what a raft it stands on carries,
    // what it pushes back on a body that shoves it with, and what an arrow's
    // momentum is divided by: a whole troll shrugs an arrow off and a whittled
    // ghoul is knocked back by one.
    static constexpr int PIXEL_WEIGHT = 1;

    // How dense it is, per cell, for what it floats or sinks by: the player's,
    // a little over water, so an enemy walks into a pool and along its bottom,
    // slowly, rather than floating up out of reach of the bow or bobbing on the
    // surface it cannot climb out of.
    static constexpr int DENSITY = Player::DENSITY;

    // A loose body striking it faster than this, relative to it, crushes the
    // pixels it lands on: the player's threshold for being hurt by one, so a
    // block that would hurt the player is one that breaks a troll, and a raft
    // drifting against a ghoul breaks nothing.
    static constexpr fx::v IMPACT_SAFE_SPEED = Player::IMPACT_SAFE_SPEED;

    // The chains of a tentacled species (Species::tentacles), held outside the
    // body: see `chains` below. Defined further down, after the Limb it holds.
    struct Chains;

    // A dead slot. Run keeps a fixed pool of these so nothing on the step path
    // allocates; spawn() brings one to life.
    Enemy() = default;

    // Puts a whole, fresh body of the given species with its box's top-left at
    // (x, y). A tentacled species also needs `chains`, which spawn clears and
    // the body then uses as its own until it is spawned again; without them
    // the slot is left dead, as if refused. A body copied while it holds
    // chains shares them with the copy, so only one of the two may be stepped.
    void spawn(int x, int y, const Species& kind = species::GHOUL, Chains* chains = nullptr);

    // The chains this body was spawned with, or null. For Run, to tell which of
    // its chain slots a live body is using.
    const Chains* chain_slot() const { return chains; }

    bool is_alive() const { return alive; }
    const Species& species() const { return *kind; }

    // Advances one fixed step, after the grid. `target_*` is the player's box
    // top-left; `target_alive` stops a dead player being chased about. Mutable grid
    // because heat can take pixels, pixels become sand, and a slam shakes the
    // ground loose.
    //
    // Returns true on the step an attack lands on the target, and leaves the
    // damage (species().damage) to the caller: the enemy does not hold a Player&
    // for the same reason Player does not hold a Grid& it can write to.
    bool update(Grid& grid, int target_x, int target_y, bool target_alive);

    // The frame pixel covering world cell (wx, wy), as an index into the frame
    // (y * frame_w + x), or -1 if no surviving pixel is there. What an arrow asks
    // as it passes through each cell.
    int pixel_at(int wx, int wy) const;

    // The same question in posed frame space -- the frame as the art faces, before
    // the flip for facing left, with (0, 0) the rest frame's top-left and cells
    // outside the rest frame allowed. pixel_at is this after the anchoring and the
    // flip; the renderer calls it directly for every cell of pose_bounds(), so
    // what is drawn in a cell and what an arrow finds there are one answer.
    int posed_pixel(int px, int py) const;

    // Where frame pixel (x, y) is in the world in the current pose. Forwards, so
    // within a cell of where it is drawn rather than exactly (rig.h says why);
    // used for where a lost pixel's grain goes and for measuring a bite.
    void world_of(int x, int y, int& wx, int& wy) const;

    // The rectangle of posed frame space the current pose can draw into,
    // [x0, x1) x [y0, y1), already clipped to the species' Rig::pad.
    rig::Box pose_bounds() const { return bounds; }

    // Takes out every surviving pixel within `radius` cells of world cell (wx, wy),
    // then everything the bite cut off from the heart, then -- if that killed it --
    // the rest. Each pixel lost goes into the grid as sand. Returns the number of
    // pixels lost.
    int shatter(Grid& grid, int wx, int wy, int radius);

    // Top-left of the box, in cells.
    int cell_x() const { return body.x; }
    int cell_y() const { return body.y; }
    int center_x() const { return body.x + kind->width / 2; }
    int center_y() const { return body.y + kind->height / 2; }

    // The sub-cell remainder and last step's box, for the renderer's interpolation
    // and nothing else -- the same arrangement as Player::remainder_x, with the
    // float conversion on the render side (present::paint_enemies).
    fx::v remainder_x() const { return body.rem_x; }
    fx::v remainder_y() const { return body.rem_y; }
    int prev_cell_x() const { return prev_x; }
    int prev_cell_y() const { return prev_y; }
    fx::v prev_remainder_x() const { return prev_rem_x; }
    fx::v prev_remainder_y() const { return prev_rem_y; }
    // Where the lure's tip (the glowing bulb) was drawn last step and this one,
    // world fx, for the renderer's lure light (present::lure_lights) -- false for
    // a species without a lure, a lure walked on as a leg, or one cut off, whose
    // bulb is a falling piece rather than the thing the fish holds out.
    bool lure_tip(rig::Point& was, rig::Point& now) const {
        const int k = lure_limb();
        if (k < 0 || arm(k).cut >= 0) return false;
        was = arm(k).drawn_was;
        now = arm(k).drawn_now;
        return true;
    }

    // True on the step the stuck-lift in update() moved the box up out of its own
    // dust rather than the body walking or falling there -- Player::teleported's
    // counterpart, for the same reason: the renderer must snap across it, and only
    // the simulation knows it was not travel.
    bool teleported() const { return did_teleport; }

    bool facing_left() const { return face_left; }
    bool is_chasing() const { return chasing; }
    bool on_ground() const { return body.on_ground; }
    // Tentacle feet in the middle of a step, and feet put down since spawn.
    // Public for tests and the probe: "never two feet lifted at once" is a rule
    // about steps taken, and a foot left dangling over a drop it cannot reach
    // down to is not one, so it cannot be judged from where the feet are drawn.
    int feet_swinging() const {
        int n = 0;
        for (int k = 0; kind->tentacles && k < kind->tentacles->count; ++k) n += arm(k).swinging;
        return n;
    }
    int footfall_count() const { return footfalls; }

    // Held key poses rather than a continuous turn -- see "snapped poses" in
    // enemy.cpp. Where pixels are is where they are hit, so this is simulation
    // state: Run sets it, from a recorded Command, on every body it holds. It
    // shows from the end of the next update, where the pose is computed, so a
    // body never changes pose under the arrows of the step it is set on. spawn()
    // clears it like everything else; Run::spawn_enemy sets it back.
    void set_snapped_poses(bool on) { snap = on; }
    bool snapped_poses() const { return snap; }

    // Steps until a slam that is winding up lands, or 0 when none is. Public for
    // the renderer's telegraph -- the eyes flare as it winds up -- and for tests.
    int windup_left() const { return windup; }

    // Steps since the last attack landed, or -1 while it is not recovering from
    // one. For the renderer and tests; the pose already reads it.
    int attack_recovery() const {
        return attack_timer > 0 ? kind->attack_interval - attack_timer : -1;
    }

    // Whether frame pixel (x, y) is still there. The renderer builds the sprite from
    // this and the art's colours, so what is drawn is exactly what an arrow can
    // hit, with no second copy of the body to drift from it.
    bool has_pixel(int x, int y) const { return pixel(y * kind->frame_w() + x) != 0; }
    int pixel_count() const { return remaining; }

    // Where this body's slam lands: the crater's centre, given where it stands
    // and faces now. Public so the run can say where a wind-up is aimed.
    void impact_point(int& x, int& y) const;

    bool has_arms() const;
    bool has_feet() const;

    // What it weighs, Material::weight units: PIXEL_WEIGHT a surviving pixel.
    int64_t mass() const { return int64_t{remaining} * PIXEL_WEIGHT; }

    // Struck by an impulse (Material::weight units times fx cells per second):
    // an arrow's momentum. The speed it gains is that over its mass, sideways
    // onto the box's knock velocity (BoxBody::push_x) and up or down onto its
    // fall. Shows from the next update.
    void knock(int64_t jx, int64_t jy);

    // The throw its attack gives a target whose box's left edge is at
    // `target_x`, in fx cells per second (Species::knock_speed, knock_lift):
    // away from the claws, for a swipe; forward out of the crater, for a slam,
    // club, hand or lure -- and up. For Run, when update() reports an attack
    // landed.
    void blow(int target_x, fx::v& vx, fx::v& vy) const;

    // A loose body that moved into its box this step (BoxBody::shove); and how
    // many pixels a fast one crushed, where, and how fast it was going there.
    const BoxStrike& struck() const { return strike; }
    int crushed_this_step() const { return crushed; }
    int crush_x() const { return crushed_at_x; }
    int crush_y() const { return crushed_at_y; }
    fx::v crush_speed() const { return crushed_speed; }

    // The box's knock velocity, fx cells per second: for tests.
    fx::v push_velocity() const { return body.push_x; }
    bool is_riding() const { return body.riding; }

    // True if a box at (px, py) would overlap anything solid -- static matter
    // anywhere in the box, powder only in its footing rows. Public for the same
    // reason Player's is.
    bool overlaps_solid(const Grid& grid, int px, int py) const;

private:
    const Species* kind = &species::GHOUL;
    bool alive = false;
    // The box and its motion against the grid, shared with the player -- see
    // box_body.h. The species' BoxRule is what differs: powder only at the feet,
    // or not at all for a body that wades.
    BoxBody body;
    BoxRule rule() const {
        return BoxRule{kind->width, kind->height, kind->max_step_height,
                       kind->wades ? 0 : kind->footing_rows()};
    }
    bool face_left = false;
    bool chasing = false;
    bool did_teleport = false;

    int prev_x = 0;
    int prev_y = 0;
    fx::v prev_rem_x = 0;
    fx::v prev_rem_y = 0;

    // Swipe: steps until it may swipe again. Slam: steps it stands spent.
    int attack_timer = 0;
    // Slam only: steps until the club lands, 0 when not winding up.
    int windup = 0;
    // A lure strike (lure_strikes): how far past the front edge it is aimed,
    // fixed when the wind-up starts -- where the target stood then, within
    // reach -- and whether it has already hit this time.
    int strike_out = 0;
    bool strike_hit = false;
    // Steps of the strike's follow-through left, in which the bulb still hurts.
    int strike_follow = 0;
    int burn_timer = 0;

    // This step's meeting with the loose bodies, rebuilt every update: the
    // strike on the box, and the pixels a fast body crushed.
    BoxStrike strike{};
    int crushed = 0;
    int crushed_at_x = 0;
    int crushed_at_y = 0;
    fx::v crushed_speed = 0;

    // Four bits per frame pixel: 0 once it is gone, and while it exists, one
    // more than the rig::Part it belongs to -- looked up once at spawn, because
    // every pixel's part is asked for every step (where is it, is it burning)
    // and the answer never changes. Indexed y * frame_w + x for
    // the species' own frame. A fixed array on the body rather than a vector, so
    // a pool of enemies is one allocation-free block and the step never touches
    // the heap.
    //
    // Two pixels a byte rather than one because every slot is sized for the
    // largest frame, and the fish's 94x84 doubled it: at a byte a pixel a Run
    // grew from about 110 KB to 210 KB, nearly all of it masks that a ghoul's
    // 14x26 or an empty slot never reads. A part index fits in a nibble with
    // room to spare, so the second half of each byte was waste.
    std::array<uint8_t, (MAX_FRAME_PIXELS + 1) / 2> pixels{};
    static_assert(rig::PART_COUNT < 16, "a pixel's part, plus one, has to fit in four bits");
    uint8_t pixel(int i) const { return (pixels[i >> 1] >> ((i & 1) * 4)) & 0xF; }
    void set_pixel(int i, uint8_t v) {
        const int shift = (i & 1) * 4;
        uint8_t& b = pixels[i >> 1];
        b = static_cast<uint8_t>((b & ~(0xF << shift)) | (v << shift));
    }
    int remaining = 0;

    // --- the pose ------------------------------------------------------------
    //
    // Recomputed once at the end of every step and at spawn, and nowhere else, so
    // that within a step every arrow sees the body in one place. A hit therefore
    // never moves the body under the next arrow of the same volley; the flinch it
    // starts shows from the next step.
    rig::Pose pose{};
    // Each part's posed rectangle, for skipping the parts a cell cannot be in,
    // and their union clipped to the pad.
    std::array<rig::Box, rig::PART_COUNT> part_bounds{};
    rig::Box bounds{};
    // Distance along the stride cycle, in fx cells, [0, stride).
    fx::v gait = 0;
    // Steps into the current breath, [0, breathe_steps).
    int breath = 0;
    // Steps of flinch left.
    int flinch = 0;
    // See set_snapped_poses.
    bool snap = false;

    // --- tentacles -------------------------------------------------------------
    //
    // One per chain of Species::tentacles, in the Set's order; unused by a
    // species without them. The chain is the pose's memory: each step's solve
    // starts from where the last one left it, which is what makes a tentacle
    // trail and settle instead of snapping to its target. Where the tip is
    // going -- a planted foot, the bulb -- is kept in the world rather than the
    // frame, so a foot stays where it was put down however the body moves over
    // it, and the bulb swings behind a body that turns or lunges.
    //
    // Snapped poses (set_snapped_poses) do not hold the chains still: a
    // tentacle moves a cell or two a step, which never crawls the way a rigid
    // limb turning a degree does.
    struct Limb {
        tentacle::Points joint{};  // the solved chain, in posed frame space
        // Where each joint of it was last step, which makes it a Verlet chain
        // (tentacle::drift): what it moved is what it carries on moving.
        tentacle::Points joint_was{};
        // The links as placed this step -- with the wave, which the remembered
        // chain does not carry -- and the rectangle each can draw into.
        std::array<rig::Affine, tentacle::MAX_LINKS> fwd{};
        std::array<rig::Affine, tentacle::MAX_LINKS> bwd{};
        std::array<rig::Box, tentacle::MAX_LINKS> box{};
        // Backwards through each inner joint, turned halfway between the two
        // links that meet there: what fills the notch at the outside of a bend
        // (tentacle_pixel). Entry j - 1 is joint j.
        std::array<rig::Affine, tentacle::MAX_LINKS> joint_bwd{};
        rig::Point tip{};       // world fx: the foot, or the bulb
        rig::Point vel{};       // world fx per step: the bulb's swing, or the foot's
        rig::Point aim{};       // world fx: where the bulb (foot) wanted to be last step
        rig::Point lift_off{};  // world fx: where a swinging foot left the ground
        rig::Point home{};      // world fx: where this foot belongs now (plan_steps)
        int swing_t = 0;        // steps into the current swing
        bool swinging = false;
        bool grounded = false;  // home has ground under it within reach
        // The lure: where its tip was drawn last step and this one (world fx),
        // which the strike's sweep runs between; how far down the stalk the
        // whip's bend has rolled (0 root to ONE tip, -1 when not whipping);
        // and the extra wave of the thrash after it lands.
        rig::Point drawn_was{};
        rig::Point drawn_now{};
        fx::v crack = -1;
        fx::v flourish = 0;

        // After a sever (Motion's "after a sever"). What this tentacle does
        // now -- the chain's own role, until a legless body makes its lure a
        // leg -- and whether its tip link still has a pixel attached to the
        // body, which is what standing on it, or striking with it, needs.
        tentacle::Role role = tentacle::Role::Leg;
        bool intact = true;
        // The piece cut off it, while it wriggles: rest links from `cut` to
        // the tip, whose pixels stay in the mask -- drawn and hit like any
        // other, through these links' turns -- but are no longer the body's.
        // Its joints are a Verlet chain in the world (this step and last),
        // free of the body. -1 when there is none.
        int cut = -1;
        // The joint the last cut was at, which is not filled across until
        // the whole chain has been placed again: a piece that crumbles
        // between the stump's placing and the next leaves the joint's halfway
        // turn from before the cut. -1 once it has been.
        int seam = -1;
        int piece_left = 0;
        int piece_pixels = 0;
        // The piece's writhe: how far round its wave is, in fx radians,
        // advanced each step by a noisy speed, and the seed of that noise,
        // fixed when it is cut so a replay writhes the same.
        fx::v piece_phase = 0;
        uint64_t piece_seed = 0;
        tentacle::Points piece{};
        tentacle::Points piece_was{};
    };

public:
    // The Limbs, kept out of the body because they are most of a tentacled
    // body's size -- about 3.7 KB of the angler's 8.3 KB, the placed links being
    // a dozen affines each -- and nothing else uses them. Held in every slot
    // they grew a Run's 24 enemies from about 110 KB to 190 KB for the one
    // species that reads them, so Run keeps a smaller pool of these beside its
    // enemies (Run::MAX_CHAINED) and hands one to each tentacled body it
    // spawns. A pointer rather than an index into that pool so that a body
    // answers posed_pixel, which the renderer calls, without being told where
    // the pool is -- which is also why a Run cannot be copied.
    struct Chains {
    private:
        friend class Enemy;
        std::array<Limb, tentacle::MAX_TENTACLES> limb{};
    };

private:
    Chains* chains = nullptr;
    // Limb k of the chains. Only a tentacled body calls these, and spawn
    // leaves one of those dead unless it was given chains.
    Limb& arm(int k) { return chains->limb[static_cast<size_t>(k)]; }
    const Limb& arm(int k) const { return chains->limb[static_cast<size_t>(k)]; }
    // Steps into the current wave, [0, Motion::wave_steps).
    int wave_clock = 0;
    // Feet put down since spawn: the body reads a change in it as a footfall
    // to dip under (carry_body), and the probe counts steps by it.
    int footfalls = 0;
    int footfalls_felt = 0;
    // The body's lean and sink as its feet carry it (carry_body), in fx
    // radians and fx cells, read by pose_parts.
    tentacle::Follow carried_lean;
    tentacle::Follow carried_sink;
    // The facing the chains were last solved in: on a turn they are mirrored
    // with the frame, so they stay where they were in the world.
    bool limbs_face_left = false;
    // On one leg: steps until the next hop.
    int hop_wait = 0;
    // A tentacled body's walking speed, in fx cells a second, gathered and lost
    // at Motion::walk_accel rather than set; and what it gained this step, for
    // the lean into it (carry_body).
    fx::v walk_speed = 0;
    fx::v walk_gain = 0;

    // compute_pose, in the three pieces update() runs with the tentacles' step
    // between: the rig's angles, then the chains (which root on the body the
    // angles just placed), then the flattened maps and the bounds.
    void compute_pose();
    void pose_parts();
    void finish_pose();
    void rest_tentacles();
    void carry_body();
    void move_tentacles(const Grid& grid, int target_x, int target_y);
    void plan_steps(const Grid& grid, const tentacle::Points& roots);
    rig::Point foot_home(const Grid& grid, int limb, rig::Point root, bool& grounded) const;
    rig::Point leg_goal(const Grid& grid, int limb, rig::Point root);
    rig::Point lure_goal(int limb, int target_x, int target_y);
    // Places links [from, to) of the chain, and the joints between them.
    void place_links(int limb, const tentacle::Points& chain, int from, int to);
    int tentacle_pixel(int limb, int px, int py) const;

    // --- after a sever ---
    // Whether pixel `index` belongs to a cut-off piece rather than the body,
    // and whether it is the body's: there, and not in a piece.
    int piece_of(int index) const;  // the tentacle whose piece it is, or -1
    bool in_piece(int index) const { return piece_of(index) >= 0; }
    bool attached(int index) const { return pixel(index) != 0 && !in_piece(index); }
    // Settle's part for tentacles: what it cut off becomes pieces (marked in
    // `seen`, so they are not crumbled), then which tentacles are still whole.
    void cut_pieces(std::array<uint8_t, MAX_FRAME_PIXELS>& seen);
    void mark_intact();
    // Tentacles standing as legs, and whether the lure has become one.
    int legs_standing() const;
    bool crawling() const;
    // The pieces' step: fall, wriggle, and crumble at the end.
    void move_pieces(Grid& grid);
    // The slow noise a piece writhes by, in [-ONE, ONE] (enemy.cpp).
    static fx::v writhe_noise(uint64_t seed, int step, int period);
    void crumble_piece(Grid& grid, int limb);
    rig::Box pad_limit() const;
    // Posed frame space to world and back, in fx, sub-cell remainder included:
    // the body is drawn at its remainder (present::paint_enemies), so a foot
    // held still in these coordinates is held still on screen.
    rig::Point to_world(rig::Point frame) const;
    rig::Point to_frame(rig::Point world) const;

    void advance_gait();

    // Frame column x lands on world column (left + W-1-x) when facing left. The
    // renderer flips the sprite with SDL_FLIP_HORIZONTAL over its slot rect and
    // anchors it so the two agree; see main.cpp.
    int world_column(int frame_x) const;

    // Removes one pixel and writes its grain. A pixel whose cell is already solid --
    // a foot buried in the step it is climbing -- just goes: there is nowhere for the
    // grain to be, and conjuring room would push the world around.
    //
    // Returns whether a grain was written, and if so where, in (gx, gy). That is
    // not always the pixel's own cell: a grain landing on loose powder is put on
    // top of it, further up the column, so a caller that wants to do something to
    // the grain it just made has to ask here rather than look at the pixel's cell.
    bool crumble(Grid& grid, int index, int* gx = nullptr, int* gy = nullptr);

    // Everything no longer connected to the heart comes off, and then the death
    // rules are applied. Called after anything that removes pixels.
    void settle_after_loss(Grid& grid);

    // The attack, decided and landed. Returns true on the step it lands on the
    // target.
    bool attack(Grid& grid, int target_x, int target_y, bool target_alive);
    bool target_in_reach(int target_x, int target_y) const;
    // Which tentacle is a lure, or -1. A species whose slam is made with one
    // hits with the bulb itself (bulb_hits) rather than with its reach, and is
    // stung by an arrow there (is_bulb).
    int lure_limb() const;
    bool lure_strikes() const;
    bool strike_live() const;
    bool bulb_hits(int target_x, int target_y) const;
    bool is_bulb(int x, int y) const;
    void slam(Grid& grid);
    void shove_powder(Grid& grid);

    // The loose bodies, before anything else looks at the box: a fast one
    // crushes the pixels it is in, and one that has moved into the box pushes
    // the box out (BoxBody::shove) and is pushed back on. Then, after the move,
    // the body's weight on what it stands on.
    void meet_bodies(Grid& grid);
    void press_bodies(Grid& grid, bool was_on_ground, fx::v impact_speed);

    bool drop_ahead_is_deep(const Grid& grid, int sign) const;
};

// Speeds are lengths per unit time and the ghoul's body is the player's, so the
// relationships the comments above lean on are checked rather than trusted --
// for every species, since a new one is a new row of numbers that can break them.
// One assert a rule, so a failure names the rule; the message cannot name the
// species, but the rule narrows it to a field or two of each.
//
// A frame that fits Enemy::MAX_FRAME_* and a pad that fits MAX_POSE_PAD are not
// checked here: those maxima are computed from species::ALL, so they hold by
// construction.
template <class Rule> constexpr bool every_species(Rule rule) {
    for (const Species* s : species::ALL)
        if (!rule(*s)) return false;
    return true;
}
static_assert(every_species([](const Species& s) { return s.chase_speed < Player::MOVE_SPEED; }),
              "a species chases at least as fast as the player walks, and walking away is "
              "the whole counterplay to being noticed");
static_assert(every_species([](const Species& s) { return s.patrol_speed < s.chase_speed; }),
              "a species wanders at least as fast as it chases, so noticing the player "
              "does not show");
static_assert(every_species([](const Species& s) {
                  return s.offset_x() >= 0 && s.offset_y() >= 0;
              }),
              "a species' frame is smaller than its box, so the box cannot be anchored "
              "inside the art");
static_assert(every_species([](const Species& s) { return s.offset_x() == s.art->box_left; }),
              "a species' art has a box_left that is not where its box is anchored, so "
              "has_arms counts the wrong columns");
static_assert(every_species([](const Species& s) { return s.footing_rows() <= s.height; }),
              "a species' footing rows (max_step_height + 1) are more than its box is "
              "tall: the band where powder collides has to be the bottom of the box");
static_assert(every_species([](const Species& s) {
                  return s.rig.hip_row > s.art->arm_top && s.rig.hip_row < s.art->h;
              }),
              "a species' rig puts the hips above the arms' top row or off the bottom of "
              "the frame");
static_assert(every_species([](const Species& s) {
                  return s.rig.leg_split > s.art->box_left && s.rig.leg_split < s.art->box_right();
              }),
              "a species' rig splits the legs outside its box, so one leg has no pixels");
static_assert(every_species([](const Species& s) { return s.rig.neck_row <= s.art->arm_top; }),
              "a species' rig puts the neck below the top of the arms, so the head's rows "
              "overlap the arms'");
static_assert(every_species([](const Species& s) {
                  return s.rig.stride > 0 && s.rig.breathe_steps > 1 && s.rig.strike_steps > 0 &&
                         s.rig.flinch_steps > 0;
              }),
              "a species' rig has a stride, strike or flinch of zero steps, which the pose "
              "divides by, or a breath of one step, which never moves");
static_assert(every_species([](const Species& s) {
                  return s.attack != Attack::Slam || s.rig.strike_steps < s.windup_steps;
              }),
              "a slamming species' strike is longer than its wind-up, so the club comes "
              "down before it has gone up");
static_assert(every_species([](const Species& s) {
                  return s.rig.strike_steps < s.attack_interval;
              }),
              "a species' strike outlasts its attack_interval, so the arm is still "
              "striking when the next attack can start");

// The troll is meant to be imposing, and "imposing" is a ratio: well over twice
// the player's height, or it is a big ghoul.
static_assert(species::TROLL.height * 2 > Player::HEIGHT * 5,
              "the troll is no longer two and a half times the player's height");

// The slam's wind-up has to be escapable: at the player's walk, the wind-up has
// to carry the player out past the club's reach from anywhere under it.
static_assert(fx::per_step(Player::MOVE_SPEED) * species::TROLL.windup_steps >
                  fx::from_int(species::TROLL.reach + species::TROLL.width),
              "the troll's slam winds up too fast to walk out from under");

// And it has to reach past the ghoul-sized gap a player would stand in to shoot
// it from the front: a slam that cannot reach a body standing against its front
// edge is a troll the player hugs.
static_assert(species::TROLL.reach >= Player::WIDTH,
              "the troll's slam cannot reach a player standing against it");

// Enemy::slam puts the crater as far out along the reach as keeps it inside,
// and throws debris up to 2r+2 cells either side of its centre. This is what
// keeps the near-side debris off the troll's own feet: closer, and every slam
// would drop grains into its footing rows and lift it out of its own crater.
static_assert(species::TROLL.reach >= 3 * species::TROLL.crush_radius + 4,
              "the troll's crater is too big for its reach: the debris thrown back "
              "toward it would land in its own footing");

// The fish is the troll and a fifth: its art stands 80 cells from the crown of
// the arm to the soles against the troll's 66.
static_assert(fish_art::H * 5 == troll_art::H * 6,
              "the fish's frame is no longer a fifth taller than the troll's");

// Its box is what its art was drawn round, and its arm turns where it grows.
static_assert(species::FISH.width == fish_art::BOX_RIGHT - fish_art::BOX_LEFT &&
                  species::FISH.rig.front_shoulder.x == fish_art::SHOULDER_X &&
                  species::FISH.rig.front_shoulder.y == fish_art::SHOULDER_Y,
              "species::FISH and fish_art disagree on the box or the shoulder");

// The cast is a slam, so it is held to the slam's two promises: the wind-up is
// long enough to walk out from under, and it reaches a player standing against
// its front.
static_assert(fx::per_step(Player::MOVE_SPEED) * species::FISH.windup_steps >
                  fx::from_int(species::FISH.reach + species::FISH.width),
              "the fish's cast winds up too fast to walk out from under");
static_assert(species::FISH.reach >= Player::WIDTH,
              "the fish's cast cannot reach a player standing against it");
