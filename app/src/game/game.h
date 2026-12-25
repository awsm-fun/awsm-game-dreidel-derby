// YOUR GAME: start here
//
// game.h — Dreidel Derby: what the runtime needs to know about the game at
// compile time (its pose slots, cues, state, step rate and physics world),
// and every tuning number.
//
// The rules a player has to understand, and all there are:
//
//   NIGHTS  eight of them. Each night is a line of rivals; knock them all
//           off the table to clear it, light a candle and win a life back.
//           Clear the eighth and the game is won (and may go on, endless).
//   MOVE    WASD. Direct: full speed in about a tenth of a second. The edge
//           is a cliff: walk off it, or be shoved off, and you fall.
//   RAM     hold Space to charge, let go to ram: Space always charges. A tap
//           is a weak jab; a full charge launches far and wins a head-on
//           clash; held too long at full, it fizzles. A ram LAUNCHES what
//           it hits; walking into someone only bumps them. Rivals keep their
//           footing at the lip unless a ram (or a bumper) throws them.
//   COMBO   knockouts in quick succession multiply, up to ×5.
//   BOSS    every night ends with one: a giant with a trick of its own. A ram
//           only shoves it, so it takes a few, ending at the edge.
//   LETTERS one each of נ ג ה פ starts MIRACLE SPIN: 8 seconds of unstoppable,
//           every touch a ram, knockouts worth double. Some rivals race you
//           for them, and a letter a rival reaches is gone.
//
// The files:
//
//   game.c       the run of nights, scoring, and the hooks the runtime calls
//   nights.c     what each night brings: its rivals, its table, the interlude
//   arena.c      the table: boards, the Pot, bumpers, walls, ramps
//   dreidels.c   steering, the ram, hits, splits, falling and respawn
//   bots.c       the rivals' minds, one per kind
//   bosses.c     the eight bosses: who they are, their tricks, their minis
//   pickups.c    the letter director, Miracle Spin
//   view.c       camera and cut-ins, poses, effects, what the page is told
//
// Box3D owns the bodies, contacts with the board and each other, and every
// fall. The game sets the velocities of a hit (dreidels.c says why).

#ifndef GAME_H
#define GAME_H

#include <box3d/box3d.h>
#include <stdint.h>

#include "runtime/camera.h"
#include "runtime/math3d.h"

// Fixed simulation rate, steps per second. Every rate in the game is per
// second, so changing this changes the precision, not the game speed.
enum { APP_STEP_HZ = 240 };

// 1: a hot-swapped app build reloads the scene (see the template's notes).
#define GAME_RELOAD_SCENE_ON_HOT_SWAP 1

// 1: input applies in the first step after it arrives, not a frame later.
// (The template holds it back for an evenly turning orbit camera; this
// camera is not steered.)
#define GAME_IMMEDIATE_INPUT 1

// ── The physics world ──────────────────────────────────────────────────────

static constexpr float GAME_GRAVITY = 14.0f; // brisker than life: falls read fast
static constexpr float GAME_HIT_MIN_SPEED = 0.4f;
// Four solver sub-steps (960 a second) let the contacts between dreidels be
// stiff: Box3D caps a contact's stiffness at an eighth of the sub-step rate,
// and at one sub-step (30 Hz) two dreidels pressed together sank a centimetre
// into each other, which the drawing showed. At 120 Hz it is a few millimetres.
static constexpr int GAME_SOLVER_SUB_STEPS = 4;
static constexpr float GAME_CONTACT_HERTZ = 120.0f;

// ── The dreidels ───────────────────────────────────────────────────────────
//
// One body per look. The first four are the brief's actors; the next five
// are the scene's bonus skins, given minds of their own; the Twin is a copy of
// the Splitter, spawned, for the half a split throws off. The bosses and their
// minis are spawned copies too, dressed each night as that night's boss
// (bosses.c), drawn bigger or smaller (runtime_set_scale).
enum {
    PLAYER = 0,
    CHARGER = 1,
    WANDERER = 2,
    HOUND = 3,
    BULLY = 4,    // white marble
    HEAVY = 5,    // brushed gold
    SPLITTER = 6, // starry enamel
    DODGER = 7,   // ice
    PRISM = 8,    // iridescent
    TWIN = 9,     // a copy of the Splitter
    BOSS = 10,    // tonight's boss
    BOSS_2 = 11,  // the second of a pair (the Hound Brothers)
    MINI_0 = 12,  // little ones a boss hatches
    MINI_COUNT = 4,
    DREIDEL_COUNT = MINI_0 + MINI_COUNT,
};

// The bosses, one a night (and round again after the eighth).
enum {
    BOSS_TOP = 0,    // the Big Top: a plain giant, to learn the shove
    BOSS_SKATER = 1, // sidesteps a charge it sees coming; then it wobbles
    BOSS_MOTHER = 2, // hatches minis that get in the way
    BOSS_BULL = 3,   // a giant Charger: a long ram that does not stop at the edge
    BOSS_GOLDEN = 4, // only a PERFECT ram moves it
    BOSS_WHIRL = 5,  // spins up and blasts everything outward; a ram stops it
    BOSS_HOUNDS = 6, // two of them, taking turns
    BOSS_GRAND = 7,  // the last: hatches, then rams, then whirls
    BOSS_KINDS = 8,
};

// What a dreidel is, for the rules and for the page (GAME_CUE_TRACK).
enum {
    TYPE_YOU = 0,
    TYPE_CHARGER = 1,
    TYPE_WANDERER = 2,
    TYPE_HOUND = 3,
    TYPE_BULLY = 4,
    TYPE_HEAVY = 5,
    TYPE_SPLITTER = 6,
    TYPE_TWIN = 7,
    TYPE_DODGER = 8,
    TYPE_PRISM = 9,
    TYPE_MINI = 10,
    TYPE_BOSS = 11, // + BOSS_*: TYPE_BOSS + BOSS_GRAND is the last
    TYPE_COUNT = TYPE_BOSS + BOSS_KINDS,
};

// ── Pose slots ─────────────────────────────────────────────────────────────

enum {
    GELT_COUNT = 6,   // the scene's coins: kept off the table
    LETTER_COUNT = 4, // nun, gimel, heh, peh
    BUMPER_COUNT = 4,
    WALL_COUNT = 2,
    RAMP_COUNT = 2,

    SLOT_DREIDEL = 0,                         // the root: ground effects, heading
    SLOT_BODY = SLOT_DREIDEL + DREIDEL_COUNT, // the rig's lean node: spin and lean
    SLOT_GELT = SLOT_BODY + DREIDEL_COUNT,
    SLOT_LETTER = SLOT_GELT + GELT_COUNT,
    SLOT_NUN_HALO = SLOT_LETTER + LETTER_COUNT, // copies of gimel's: the scene's nun has none
    SLOT_NUN_RING,
    SLOT_FX_SPARKS,
    SLOT_FX_GLINT,
    SLOT_FX_BURST,
    SLOT_FX_KO,
    SLOT_KEY_LIGHT, // turned for the play camera (view.c)
    SLOT_BUMPER,
    SLOT_WALL = SLOT_BUMPER + BUMPER_COUNT,
    SLOT_RAMP = SLOT_WALL + WALL_COUNT,
    GAME_SLOT_COUNT = SLOT_RAMP + RAMP_COUNT,
};

// ── Cues for the page ──────────────────────────────────────────────────────
//
// dom/game.js has the matching table. An event cue's position is already on
// screen: where = (ndc x, ndc y, extra), so the page needs no camera.
//
// For the sound, which is placed in the world around a listener that follows
// the camera (audio/src/sound.rs), every event cue (view_cue) also carries
// the WORLD position in f[5..7] and, where a sound wants them, the SOUND_*
// words in f[8..10]: SOUND_WORD_FLAGS (SOUND_* bits), SOUND_WORD_SIZE and
// SOUND_WORD_OTHER (the two bodies' sizes, × a dreidel). GAME_CUE_LISTENER
// gives the camera, every few steps.
enum {
    GAME_CUE_CLASH = 1,   // value = strength 0..1 (a ram's charge and the closing speed),
                          // extra = HIT_*; f[5..13] = where (3), SOUND_* flags, winner's
                          // size, loser's size, closing speed (m/s), winner, loser
    GAME_CUE_EDGE = 2,    // value = who left the board, extra = 1 into the Pot; SOUND_*:
                          // flags, its size, how fast it went (0..1)
    GAME_CUE_LAND = 3,    // value = intensity
    GAME_CUE_LIFE = 4,    // the player lost a life: value = lives left, extra = 1 if thrown
    GAME_CUE_RESPAWN = 5, // value = who
    GAME_CUE_COIN = 6,    // (unused: gelt is gone)
    GAME_CUE_LETTER = 7,  // value = which letter (0 nun .. 3 peh), extra = points
    GAME_CUE_MIRACLE = 8, //
    GAME_CUE_DASH = 9,    // value = who, extra = the player's charge (2: PERFECT)
    GAME_CUE_KO = 10,     // value = points, extra = who fell
    GAME_CUE_HUD = 11,    // value = score, where = (night, lives, letter bits)
    GAME_CUE_HUD2 = 12,   // value = phase, where = (phase timer, miracle left, ram ready 0..1)
    GAME_CUE_HUD3 = 13,   // value = 1 if paused, where = (knockouts, miracles, bosses beaten)
    GAME_CUE_TRACK = 14,  // value = who, where = (ndc x, ndc y, TRACK_* flags + 4096 × TYPE_*);
                          // f[5..13] = TRACK_WORDS (below): x, z, vx, vz, size, spin,
                          // along, lat, skid × 1000 + wobble
    GAME_CUE_LANE = 15,   // unused: a rival's aim is not shown (2026-12-03)
    GAME_CUE_TELEGRAPH = 16,
    GAME_CUE_STEAL = 17,     // a rival reached a letter first: value = who, extra = letter
    GAME_CUE_NOT_READY = 18, // value = 1 if a charge fizzled
    GAME_CUE_MIRACLE_END = 19,
    GAME_CUE_HUD4 =
        20, // value = rivals left tonight, where = (tonight's total, combo ×, combo time 0..1)
    GAME_CUE_HUD5 = 21,    // value = charge 0..1 (then to 2 held at full) or -1, where = (boss
                           // on the board: TYPE_* or -1, best combo, CAMERA_*)
    GAME_CUE_KO_INFO = 22, // just before KO: value = KO_* flags, where = (×, TYPE_*, bonus)
    GAME_CUE_NIGHT = 23,   // value = night, where = (NIGHT_CUE_*, clear bonus, FEATURE_* bits)
    GAME_CUE_CHARGE = 24,  // value = 1 charging began, 0 it ended
    GAME_CUE_BUMPER = 25,  // value = intensity, extra = 1 the player; SOUND_*: flags, size
    GAME_CUE_SPLIT = 26,
    GAME_CUE_DODGE = 27,
    GAME_CUE_SHOVE = 28,     // value = intensity, extra = 1 if the player was shoved;
                             // SOUND_*: flags, the shover's size
    GAME_CUE_COMBO = 29,     // value = multiplier reached
    GAME_CUE_POT = 30,       // value = 0 (-1: no Pot), where = the Pot on screen
    GAME_CUE_CUTIN = 31,     // value = 1 start / 0 end, extra = CUTIN_*
    GAME_CUE_SLINGSHOT = 32, //
    GAME_CUE_CANDLE = 33,    // value = candles lit
    // Your ram's aim while it charges (view.c, send_tracks): value 1 = from
    // (your dreidel's centre, on the axis of its stick; extra = the charge,
    // 0..1), 2 = to (where the ram would carry; extra = 1 if a rival
    // pulled the aim onto itself), 0 = hidden.
    GAME_CUE_AIM = 34,
    GAME_CUE_BOSS = 35, // value = BOSS_CUE_*, where = (ndc x, ndc y, TYPE_*); SOUND_*:
                        // flags, its size, (a clang: the ram's strength)
    // The camera, for the sound's listener: value = CAMERA_* (-1 the title's
    // or a cut-in's), where = the eye, f[5..7] = the point it looks at.
    GAME_CUE_LISTENER = 36,
    // A ram that arrived at a protected dreidel (spawn protection, or a giant
    // being hauled back) and stopped there, refunded (dreidels.c hold_off):
    // value = who rammed, where = (ndc x, ndc y of the protected one, its
    // slot); SOUND_*: flags, the protected one's size, and in the other word
    // why it is protected (SHIELD_*).
    GAME_CUE_SHIELD = 37,
};

// GAME_CUE_SHIELD's other word: why the ram could not land.
enum {
    SHIELD_LANDED = 1, // spawn protection: it has just landed (or stepped on)
    SHIELD_HAULED = 2, // a giant being hauled back from the lip
};

// A TRACK cue's extra words, from payload word 5: x, z, vx, vz, size, spin
// (rad/s), along and lat (m/s², peak-held), and skid, press, wobble packed
// into one: round(skid × 63) × 4096 + round(press × 63) × 64 + round(wobble × 63).
enum { TRACK_WORDS = 9 };

// The extra words of an event cue (view_cue_sound), from payload word 8.
enum {
    SOUND_WORD_FLAGS = 0,
    SOUND_WORD_SIZE = 1,
    SOUND_WORD_OTHER = 2,
    SOUND_WORDS = 3,
};

// SOUND_WORD_FLAGS's bits.
// A cue's dreidel slot rides the flags word from this bit (the bumper's
// and the shove's: whose body sounds).
enum { SOUND_SLOT_SHIFT = 8 };

enum {
    SOUND_PERFECT = 1, // a PERFECT ram
    SOUND_MIRACLE = 2, // Miracle Spin's
    SOUND_ARMORED = 4, // it did not move it: a Heavy's or the Golden Giant's armour
    SOUND_BOSS = 8,    // a boss is in it
    SOUND_MINE = 16,   // the player is in it
};

// GAME_CUE_BOSS's kinds.
enum {
    BOSS_CUE_INTRO = 0,   // it drops in
    BOSS_CUE_LAND = 1,    // ... and lands
    BOSS_CUE_DOWN = 2,    // it fell: beaten
    BOSS_CUE_CLANG = 3,   // a ram that did not move it (the Golden Giant)
    BOSS_CUE_HATCH = 4,   // a mini
    BOSS_CUE_SPIN_UP = 5, // the whirlwind is coming
    BOSS_CUE_BLAST = 6,   // ... and goes
    BOSS_CUE_STOPPED = 7, // a ram broke its spin-up
    BOSS_CUE_DODGE = 8,   // the Skater stepped aside
    BOSS_CUE_ANGRY = 9,   // its brother fell: the other one is faster now
    BOSS_CUE_TEETER = 11, // it caught itself on the lip: one more ram
    BOSS_CUE_PHASE = 10,  // the Grand Dreidel's next trick
};

// GAME_CUE_CLASH's extra.
enum {
    HIT_BUMP = 0,   // nobody was rammed
    HIT_LANDED = 1, // the player rammed a rival
    HIT_TAKEN = 2,  // the player was rammed
    HIT_RIVALS = 3, // a rival rammed a rival
};

// GAME_CUE_TRACK's flags.
enum {
    TRACK_VISIBLE = 1,
    TRACK_SAFE = 2,    // spawn protection
    TRACK_WINDUP = 4,  // about to ram
    TRACK_DIZZY = 8,   // open to a ram
    TRACK_DANGER = 16, // at the edge or the Pot
    TRACK_CHARGING = 32,
    TRACK_SHOVING = 64,
    TRACK_ARMORED = 128,   // the Heavy: only a charged ram moves it
    TRACK_BOSS = 256,      // a boss: its name always shows
    TRACK_SPINNING = 512,  // spinning up a whirlwind: ram it now
    TRACK_TEETER = 1024,   // a boss on the lip: one more ram
    TRACK_HATCHING = 2048, // a mini is coming
};

// GAME_CUE_KO_INFO's flags.
enum {
    KO_CAROM = 1,  // a rival the player launched took it off
    KO_POT = 2,    // into the Pot
    KO_BAITED = 4, // it threw itself off, going for the player
    KO_MIRACLE = 8,
    KO_BANK = 16,    // off a bumper
    KO_LAST = 32,    // the night's last
    KO_PERFECT = 64, // a PERFECT ram (let go just as it filled)
};

// GAME_CUE_NIGHT's kinds.
enum {
    NIGHT_CUE_INTRO = 0,
    NIGHT_CUE_CLEARED = 1,
    NIGHT_CUE_OVER = 2,
    NIGHT_CUE_VICTORY = 3,
};

// GAME_CUE_CUTIN's kinds.
enum {
    CUTIN_KO = 0,
    CUTIN_MIRACLE = 1,
    CUTIN_NIGHT = 2,
    CUTIN_BOSS = 3, // a boss lands
};

// The play cameras, in the order C goes through them.
enum {
    CAMERA_OVERVIEW = 0, // the whole board
    CAMERA_CLOSE = 1,    // the same angle, nearer, following
    CAMERA_CHASE = 2,    // behind the player, turning with them
    CAMERA_EYE = 3,      // the dreidel's own view, over its handle
    CAMERA_MODES = 4,
};

// The mouse on the overview and close cameras (game_pointer).
static constexpr float LOOK_YAW_PER_PIXEL = 0.008f;
static constexpr float LOOK_PITCH_PER_PIXEL = 0.005f;
static constexpr float LOOK_PITCH_LOW = -0.55f; // from the camera's own pitch
static constexpr float LOOK_PITCH_HIGH = 0.6f;
static constexpr float LOOK_ZOOM_PER_PIXEL = 0.0015f;
static constexpr float LOOK_ZOOM_IN = -0.7f;
static constexpr float LOOK_ZOOM_OUT = 0.45f;

// What is on the table (GAME_CUE_NIGHT's last word).
enum {
    FEATURE_POT = 1,
    FEATURE_BUMPERS = 2,
    FEATURE_WALLS = 4,
    FEATURE_RAMPS = 8,
};

// Phases (GAME_CUE_HUD2's value).
enum {
    PHASE_TITLE = 0, // attract mode: everyone is a bot, the camera drifts
    PHASE_COUNTDOWN = 1,
    PHASE_PLAYING = 2,
    PHASE_OVER = 3,    // out of dreidels, or the eighth night won
    PHASE_CLEARED = 4, // between nights: a candle is lit, the table changes
};

// ── Tuning. Every rate is per second, every distance in board metres. ──────

static constexpr float BOARD_HALF = 3.0f;  // 6 × 6, its top at y = 0
static constexpr float TABLE_TOP = -0.80f; // the dining table under it
static constexpr float DREIDEL_SCALE = 1.45f;
// A dreidel is drawn at 0.87 of its authored size, so that the circle its
// corners sweep is DREIDEL_RADIUS (0.389 = the mesh's 0.308 x DREIDEL_SCALE x
// 0.87): growing the old round collider to the full-size corners (0.45)
// changed too much of the tuned play (the boss fights above all). The rules
// (hits, reach) still use that circle; the collider is the drawn shape itself
// (dreidels.c make_hull), turning with the spin.
// 2026-12-04: until now the rigs' bodies were drawn at the FULL size anyway
// (a bound node leaves its parent's scale behind: view.c scales the body's
// own slot now), turned against their colliders by the rigs' authored yaws,
// and leaned through their neighbours; together, up to 17 cm of one drawn
// dreidel inside another. Measured, not guessed: see app/tests/game/
// test_collision.c.
static constexpr float DREIDEL_DRAWN = 0.87f;
static constexpr float DREIDEL_RADIUS = 0.39f;
static constexpr float KO_HEIGHT = -0.30f;

// The run.
static constexpr int NIGHT_COUNT = 8;
static constexpr int START_LIVES = 5; // all a run gets: none are won back
static constexpr int MAX_LIVES = 5;
static constexpr float COUNTDOWN_SECONDS = 3.0f;
static constexpr float RETRY_COUNTDOWN_SECONDS = 1.8f;
static constexpr float NIGHT_COUNTDOWN_SECONDS = 1.6f;
static constexpr float CLEARED_SECONDS = 4.6f;      // the interlude between nights
static constexpr float RESULTS_LOCK_SECONDS = 1.0f; // so a mashed Space cannot skip the score
static constexpr float RIVAL_ENTRY_GAP = 0.9f;      // between rivals stepping onto the board
static constexpr float NIGHT_PAR_BASE = 20.0f;      // par: this, plus NIGHT_PAR_PER_RIVAL each;
static constexpr float NIGHT_PAR_PER_RIVAL = 6.0f;  // sooner earns a bonus, later no more pickups

// Movement: the velocity follows the keys through a short exponential.
static constexpr float MOVE_SPEED = 3.0f;
static constexpr float STEER_GAIN = 24.0f; // 90% of full speed in 0.1 s
static constexpr float COAST_GAIN = 16.0f; // and stopped almost as fast
static constexpr float STEER_ACCEL_MAX = 60.0f;
static constexpr float BOT_STEER_GAIN = 7.0f;
static constexpr float BOT_STEER_ACCEL_MAX = 16.0f;
static constexpr float EDGE_GRIP = 2.82f;     // a rival's steering does not push its tip past this
static constexpr float EDGE_GRIP_GAIN = 8.0f; // outward speed allowed per metre left
static constexpr float LIP_GRIP_GAIN = 16.0f; // the same for a bump: later, harder
static constexpr float EDGE_DANGER = 0.55f;

// The ram: hold to charge, let go to ram. Everything runs from a tap (0) to
// a full charge (1). Space always starts a charge; a release during the
// lockout after a ram (or while thrown) goes the moment it can. The cost of
// charging: you are slowed, and a full charge held too long fizzles.
static constexpr float CHARGE_SECONDS = 0.6f;
static constexpr float CHARGE_MOVE_SCALE = 0.55f; // steering while charging
static constexpr float DASH_SPEED_TAP = 6.0f;
static constexpr float DASH_SPEED_FULL = 9.0f;
static constexpr float DASH_TIME_TAP = 0.12f;
static constexpr float DASH_TIME_FULL = 0.20f;
static constexpr float DASH_COOLDOWN = 0.45f;     // the lockout after a ram
static constexpr float RAM_RELEASE_BUFFER = 1.5f; // a release waits out the lockout (or a throw)
static constexpr float OVERCHARGE_SECONDS = 0.9f; // at full before it fizzles …
static constexpr float FIZZLE_SECONDS = 0.6f;     // … leaving you wobbling, slowed
// Let go in the first moments at full: a PERFECT ram. Held past that, the
// ram goes weaker until it fizzles. Timing, not holding.
static constexpr float PERFECT_SECONDS = 0.36f;   // the window (the page's 1.4 on GAME_CUE_HUD5)
static constexpr float STRAINED_LEVEL = 0.75f;    // a ram held past it
static constexpr float DASH_BUFFER = 0.18f;       // a bot's ram, wanted this long
static constexpr float DASH_ASSIST_RANGE = 2.1f;  // an aimed ram bends to a rival this close …
static constexpr float DASH_ASSIST_ANGLE = 0.17f; // … and this near the line (~10°), radians
static constexpr float RAM_POWER_TAP = 0.6f;      // who wins a head-on clash of rams
static constexpr float RAM_POWER_FULL = 1.6f;

// Hits.
static constexpr float HIT_REACH = 0.04f; // beyond two radii
static constexpr float HIT_MIN_CLOSING = 0.5f;
static constexpr float HIT_PAIR_GAP = 0.18f; // seconds between hits of one pair
static constexpr float BUMP_BASE = 1.2f;
static constexpr float BUMP_GAIN = 0.6f;
static constexpr float BUMP_STAGGER = 0.14f;
static constexpr float RAM_LAUNCH_TAP = 2.8f; // on a rival
static constexpr float BOT_RAM_LAUNCH = 4.3f; // a rival's ram on another rival
static constexpr float RAM_LAUNCH_FULL = 7.2f;
static constexpr float RAM_STAGGER_TAP = 0.3f;
static constexpr float RAM_STAGGER_FULL = 0.52f;
static constexpr float MIRACLE_LAUNCH = 7.5f;
static constexpr float RAMMED_LAUNCH = 3.7f; // on the player
static constexpr float RAMMED_STAGGER = 0.28f;
static constexpr float STAGGER_DRAG = 1.3f;      // speed lost per second while thrown
static constexpr float STAGGER_INFLUENCE = 5.0f; // m/s² the player keeps while thrown
static constexpr float SHOVE_SPEED = 3.1f;       // a Bully's or a Heavy's bump, on the player
static constexpr float SHOVE_STAGGER = 0.2f;

static constexpr float MIRACLE_SECONDS = 8.0f;
static constexpr float MIRACLE_SPEED_SCALE = 1.30f;

static constexpr float INVULNERABLE_SECONDS = 1.5f;
static constexpr float SHIELD_SECONDS = 0.35f;  // the glow of a ram turned away by protection
static constexpr float ENTRY_PROTECTION = 0.6f; // a rival stepping on cannot be hit at once
static constexpr float KO_CREDIT_SECONDS = 3.0f;
static constexpr float PLAYER_RESPAWN_SECONDS = 0.7f;
static constexpr float BOT_RESPAWN_SECONDS = 0.9f;

// Score.
static constexpr int SCORE_LETTER_NEW = 15;
static constexpr int SCORE_LETTER_DUPLICATE = 5;
static constexpr int SCORE_KO_MIRACLE_FACTOR = 2;
static constexpr int SCORE_CAROM = 100;
static constexpr int SCORE_BANK = 75;
static constexpr int SCORE_BAITED = 50;
static constexpr int SCORE_PERFECT = 50;
static constexpr int SCORE_POT = 100;
static constexpr int SCORE_MINI = 50;
static constexpr int SCORE_MINI_POP = 25;     // each mini left when its boss falls
static constexpr int SCORE_NIGHT = 250;       // × the night
static constexpr int SCORE_NIGHT_SECOND = 10; // per second under par
static constexpr float COMBO_SECONDS = 4.5f;
static constexpr int COMBO_MAX = 5;

static constexpr float PICKUP_RADIUS = 0.55f;
static constexpr float PICKUP_INSET = 0.75f;
static constexpr int LETTERS_LIVE_MAX = 3;
static constexpr int LETTERS_OPENING = 2; // up at once when a set begins
static constexpr float LETTER_AFTER_MIRACLE = 7.0f;
static constexpr float LETTER_FIRST_SECONDS = 0.4f;
static constexpr float LETTER_SPAWN_MIN = 4.5f;
static constexpr float LETTER_SPAWN_MAX = 7.0f;
static constexpr float LETTER_LIFETIME = 16.0f;
static constexpr float LETTER_MISSING_BIAS = 0.9f;

// The table (arena.c). The Pot is a hole in the middle of the Derby board.
static constexpr float POT_RADIUS = 0.56f; // the hole
static constexpr float POT_LIP = 0.62f;    // the brass rim, flush with the board
static constexpr float POT_FLOOR = -0.45f;
static constexpr float POT_DANGER = 0.45f;  // beyond the lip
static constexpr float BOT_POT_SHY = 1.25f; // bots keep this far from the Pot's middle
static constexpr float BUMPER_RADIUS = 0.28f;
static constexpr float BUMPER_HEIGHT = 0.385f;
static constexpr float BUMPER_KICK = 4.6f;        // on a rival
static constexpr float BUMPER_KICK_PLAYER = 3.2f; // on the player
static constexpr float BUMPER_STAGGER = 0.3f;
static constexpr float RAMP_INNER = 1.0f; // the bank, about its corner bumper
static constexpr float RAMP_OUTER = 1.45f;
static constexpr float RAMP_RAIL = 1.38f; // the rail turns anything back here
static constexpr float RAMP_BOOST = 1.35f;
static constexpr float RAMP_BOOST_MAX = 6.0f;
static constexpr float FEATURE_RISE_SECONDS = 1.0f;

// Bots.
static constexpr float BOT_SHY = 1.5f;    // a forager sidles off from a player this close
static constexpr float BOT_INSET = 1.15f; // and bots turn back this far from the edge
static constexpr float CHARGER_SPEED = 2.3f;
static constexpr float WANDERER_SPEED = 1.8f;
static constexpr float HOUND_SPEED = 2.2f;
static constexpr float BULLY_SPEED = 2.4f;
static constexpr float HEAVY_SPEED = 1.9f;
static constexpr float SPLITTER_SPEED = 2.2f;
static constexpr float TWIN_SPEED = 2.6f;
static constexpr float DODGER_SPEED = 2.4f;
static constexpr float PRISM_SPEED = 2.5f;
static constexpr float NIGHT_SPEED_STEP = 0.03f; // bots are this much quicker each night
static constexpr float CHARGER_GRACE = 4.0f;     // no attacks this early in a night
static constexpr float CHARGER_RANGE = 1.8f;
static constexpr float CHARGER_WINDUP = 0.7f;
static constexpr float CHARGER_LOCK = 0.4f; // the aim stops following this long before the ram
static constexpr float CHARGER_DASH_SPEED = 6.0f;
static constexpr float CHARGER_DASH_TIME = 0.34f;
static constexpr float CHARGER_POWER = 1.0f; // head-on: a ram charged past 40% beats it
static constexpr float CHARGER_DIZZY = 1.1f; // the opening
static constexpr float CHARGER_RECOVER = 1.7f;
static constexpr float PRISM_WINDUP = 0.5f;
static constexpr float PRISM_DASH_SPEED = 6.8f;
static constexpr float PRISM_DASH_TIME = 0.3f;
static constexpr float PRISM_POWER = 1.25f;
static constexpr float HEAVY_LAUNCH_SCALE = 0.4f; // what an uncharged ram does to it
static constexpr float HEAVY_CHARGE = 0.75f;      // a ram charged this far launches it
static constexpr float SPLIT_CHARGE = 0.6f;       // a ram charged this far splits a Splitter
static constexpr float SPLIT_SPEED = 3.4f;
static constexpr float TWIN_LAUNCH_SCALE = 1.2f;
static constexpr float DODGE_RANGE = 2.4f;
static constexpr float DODGE_SPEED = 5.2f;
static constexpr float DODGE_TIME = 0.2f;
static constexpr float DODGE_COOLDOWN = 2.2f;
static constexpr float DODGER_STEER_GAIN = 2.6f; // it skates

// Bosses (bosses.c). A boss is a giant: a ram shoves it rather than throwing
// it, further for each ram that follows quickly on the last (the chain), and
// it reels a moment after each. At the edge, the shove is a fall.
static constexpr float BOSS_SIZE = 1.8f;       // × a dreidel
static constexpr float BOSS_GRAND_SIZE = 2.2f; // the eighth night's
static constexpr float BOSS_PAIR_SIZE = 1.45f; // the Hound Brothers
static constexpr float MINI_SIZE = 0.6f;
static constexpr float BOSS_TAKE = 0.34f;         // a ram's launch on a boss, as a share
static constexpr float BOSS_STAGGER_SCALE = 0.8f; // ... and its stagger
static constexpr float BOSS_CHAIN_STEP = 0.25f;   // each quick ram after the first: this much more
static constexpr float BOSS_CHAIN_MAX = 2.0f;
static constexpr float BOSS_CHAIN_SECONDS = 2.5f; // a ram within this of the last chains
static constexpr float BOSS_REEL_SECONDS = 0.7f;  // after a ram: it does not come at you
static constexpr float BOSS_PUSH_SCALE = 0.25f;   // walking into one barely moves it
static constexpr float BOSS_SHOVE_SPEED = 3.6f;   // its bump, on the player
static constexpr float BOSS_DROP_HEIGHT = 3.2f;   // it drops in from up here
static constexpr float BOSS_LANDING_PUSH = 2.2f;  // the thump pushes you back
static constexpr float BOSS_PAR_SECONDS = 30.0f;  // tonight's par: this more for its boss
static constexpr float GOLDEN_TAKE = 0.08f;       // what anything but a PERFECT ram does to it
static constexpr float SKATER_SEE_RANGE = 3.4f;
static constexpr float SKATER_SEE_CHARGE = 0.3f; // a charge this full, aimed at it, is seen
static constexpr float SKATER_WOBBLE = 1.4f;     // after a sidestep: open to a ram
static constexpr float HATCH_SECONDS = 0.6f;     // the warning before a mini
static constexpr float HATCH_EVERY = 3.4f;
static constexpr float WHIRL_SPIN_UP = 1.4f;
static constexpr float WHIRL_EVERY = 4.6f;
static constexpr float WHIRL_RADIUS = 2.9f;
static constexpr float WHIRL_PUSH = 5.2f; // at its middle, falling off to 1 at the radius
static constexpr float WHIRL_STOPPED_DIZZY = 1.8f;
static constexpr float MINI_SPEED = 2.7f;
static constexpr float MINI_LAUNCH_SCALE = 1.3f;
static constexpr float TEETER_SECONDS = 2.2f; // on the lip before it climbs back
static constexpr int GRAND_PHASE_HITS = 3;    // rams landed on it before its next trick

// Cut-ins: a beat of slow motion and a low camera on the moments that earn it.
static constexpr float CUTIN_SECONDS = 0.9f; // real time
static constexpr float CUTIN_TIME_SCALE = 0.3f;
static constexpr float CUTIN_GAP = 6.0f; // between knockout cut-ins (the night's last excepted)

// ── State ──────────────────────────────────────────────────────────────────

typedef enum dreidel_mode {
    DREIDEL_ON_BOARD, // upright, steering
    DREIDEL_FALLING,  // left the board: free to tumble
    DREIDEL_OUT,      // knocked out, waiting to respawn
} dreidel_mode;

typedef struct dreidel {
    b3BodyId body;
    b3ShapeId shape;   // the body, tip to cap
    b3ShapeId handle;  // ... and its handle
    b3JointId upright; // keeps it from tipping on the board (dreidels.c lock_upright)
    float mass;
    int type; // TYPE_*: fixed but for the Splitter, which becomes a Twin
    dreidel_mode mode;
    float timer;  // FALLING / OUT: time in this mode
    bool benched; // not in tonight's play: hidden, disabled
    bool shown;   // what the page was last told about benched
    bool in_pot;  // FALLING: into the Pot

    // Control.
    vec3 wish;         // wanted planar direction, length 0..1
    float dash_buffer; // seconds a requested ram stays wanted
    float dash_cooldown;
    float dash_left; // seconds of the burst left
    vec3 dash_dir;
    float dash_speed;
    float dash_level;  // the ram's charge, 0 a tap .. 1 full
    bool dash_perfect; // let go in the PERFECT window (the player's)
    float dash_power;  // who wins a clash of rams
    float stagger;     // seconds left being thrown
    bool resting;      // disabled: out for good
    bool rammed;       // … by a ram: the edge will not hold it
    bool kicked;       // … by a bumper, since it was last steering
    float dodge_left;  // the Dodger's sidestep: the edge will not hold it either
    vec3 dodge_dir;
    float invulnerable;
    float shielded; // seconds left of the glow a ram that stopped against it shows (view.c)

    // The player's ram charge.
    bool charging;
    float charge;     // 0..1
    float overcharge; // seconds held at full

    // The player's credit for this one's knockout.
    float credit_time; // game time of the player's last contact with it
    bool credit_miracle;
    uint32_t credit_flags; // KO_CAROM, KO_BAITED, KO_BANK

    // Look.
    float heading;
    float spin; // radians
    float spin_rate;
    // The body's yaw when it was knocked off the board (its spin), so the
    // tumble is drawn without it twice.
    float spin_at_release;
    vec3 lean;
    float lift;        // a ramp's bank under it
    float lift_drawn;  // ... as drawn: no higher than its neighbours leave room for (view.c)
    bool ramp_boosted; // this pass along a ramp has slung it already
    float boost;       // seconds left of a ramp's extra speed
    float flash;       // white, a hit's (view.c update_flash): decays
    float glow;        // in its own colour, a pulse (a telegraph, a fizzle): decays
    float flash_sent;  // the body material's `flash` as last sent
    float tint_sent;   // ... and its `tint`
    bool shadow_shown;
    bool swirl_shown;

    // Bots.
    vec3 waypoint;
    float waypoint_age;
    float think;
    float windup;
    float windup_full; // the windup's length when it began (its progress, for the spin)
    float dizzy;
    float recover;
    float dodge_cooldown;
    float shove_gap;
    float shoving; // seconds left showing SHOVING
    vec3 aim;
    uint32_t rng;

    // Size, and a ram of its own (a Charger's, a boss's).
    float size;       // × a dreidel: a boss's is bigger, a mini's smaller
    bool charger;     // winds up and rams, as a Charger does
    float ram_windup; // seconds of windup before a ram
    float ram_range;  // it starts a windup this close
    float ram_speed;  // its dash
    float ram_time;
    float ram_power;   // against a ram, head-on
    float ram_dizzy;   // after its dash
    float ram_recover; // before it may wind up again

    // A boss's, a mini's.
    int boss_kind;          // BOSS_*, for a boss
    const char *look;       // the scene node a spawned copy is of (bosses, minis)
    const char *look_shown; // the look its slot was last spawned as
    float look_size;        // the size it was last drawn at
    bool dropping;          // falling in from above, not yet landed
    float reel;             // seconds since a ram that it does not steer
    int chain;              // quick rams in a row on it
    float chain_time;       // game time of the last
    int hits;               // rams landed on it tonight
    int phase;              // the Grand Dreidel's trick
    float trick;            // seconds to the next trick
    float spin_up;          // a whirlwind coming, seconds left
    float hatch;            // a mini coming, seconds left
    bool angry;             // its brother fell
    int saves;              // times it may yet catch itself at the edge
    float teeter;           // caught on the lip: seconds left; one ram sends it over
    float haul;             // being brought back (from the lip, the Pot): seconds left
    vec3 haul_to;           // ... to here
    bool haul_saves;        // ... from the lip: a save, spent once it is back
    int haul_misses;        // hauls from the lip that did not get it back, in a row
    int parent;             // a mini's boss
    // For the sound of its movement (view.c motion_for_sound): the last
    // velocity, and peak-held accelerations along and across it (m/s²), a
    // skid (thrown: stagger or dodge, 0..1) and a wobble (lean changing, 0..1).
    vec3 snd_v;
    float snd_along;
    float snd_lat;
    float snd_skid;
    float snd_wobble;
    vec3 snd_lean;
    // Pressed against another dreidel without a fresh hit (pushing, grinding):
    // this step's raw closing (dreidels.c find_hits) and its smoothed level.
    float press_raw;
    bool held_off; // touching a dreidel that is out of the shoving (dreidels.c hold_off)
    float snd_press;
} dreidel;

typedef struct pickup {
    bool live;
    vec3 position;
    float timer; // its age
} pickup;

typedef struct fx_timer {
    float left;
    bool shown;
} fx_timer;

enum { QUEUE_MAX = 24 };

typedef struct arena_state {
    b3BodyId classic; // the flat board
    b3BodyId derby;   // the board with the Pot's hole, and its floor
    b3BodyId bumpers[BUMPER_COUNT];
    b3BodyId walls[WALL_COUNT];
    uint32_t features;     // what is up and solid now
    uint32_t board_shown;  // FEATURE_POT if the Derby board is the one on screen
    float rise[4];         // per feature bit 0..3: 0 sunk .. 1 up (eased)
    uint32_t pieces_shown; // feature bits whose pieces are drawn: none sunk all the way (arena.c)
    float bumper_pop[BUMPER_COUNT];
    vec3 bumper_at[BUMPER_COUNT];  // where each post is now (they move: arena.c)
    vec3 bumper_vel[BUMPER_COUNT]; // and how fast, for their kick
    float bumper_clock;            // seconds of bumper motion
    float orbit_angle;             // the carousel's turn
} arena_state;

typedef struct game_state {
    b3HullData *dreidel_hull;
    dreidel dreidels[DREIDEL_COUNT];
    b3BodyId anchor; // static, no shapes: the dreidels' `upright` joints hold to it
    float pair_gap[DREIDEL_COUNT][DREIDEL_COUNT];
    pickup letters[LETTER_COUNT];
    float letter_spawn;
    arena_state arena;

    int phase;
    float phase_timer; // countdown: seconds left; results / interlude: seconds shown
    float countdown;   // this countdown's length
    float time;
    int score;
    int lives;
    int knockouts;
    int miracles;
    int bosses_beaten;
    uint32_t letter_bits;
    float miracle;
    bool paused;
    b3Vec3 paused_velocity[DREIDEL_COUNT];
    b3Vec3 paused_spin[DREIDEL_COUNT];
    bool calm; // the page reports reduced motion
    uint32_t rng;

    // The nights.
    int start_night;      // where a run starts: 1, or a later one (?dev&night=N)
    int night;            // 1.. (0 on the title)
    bool victory;         // the eighth night is won: the results are a celebration
    int queue[QUEUE_MAX]; // tonight's rivals still to come, as dreidel indices
    int queue_len;
    int night_total; // rivals tonight, splits included
    int night_left;  // still to knock out
    int onboard_max;
    float entry_timer;
    float night_time; // seconds into tonight's play
    int candles;      // candles lit on the chanukiah
    int candles_shown;
    bool interlude_done[4];
    float pot_sent;     // seconds to the Pot's label
    bool player_thrown; // the player's last fall was a throw, not a misstep

    // Tonight's boss.
    int boss_kind;    // BOSS_*
    bool boss_called; // it is on its way, or on the board
    float boss_wait;  // seconds before it drops in, once the rivals are gone

    // Combos.
    int combo;         // knockouts in this chain
    float combo_timer; // seconds left to extend it
    int best_combo;

    // View.
    float camera_blend; // 0 title shot .. 1 gameplay
    float trauma;       // camera shake
    vec3 camera_fit_target;
    float camera_fit_radius;
    float camera_fit_aspect;
    float lens_sent;
    mat4 view_projection;
    int camera_mode;   // CAMERA_*
    float control_yaw; // the camera's turn: the keys are relative to it
    float chase_yaw;   // the chase and dreidel's-eye cameras' smoothed heading
    float mode_blend;  // 0 .. 1 from mode_from to the mode's camera
    orbit_camera mode_from;
    orbit_camera mode_camera; // the last one, for the next switch
    bool player_hidden;       // in the dreidel's-eye view
    int mode_shown;           // the mode mode_blend is easing into
    vec3 follow_point;        // where the player last stood
    vec3 close_target;
    // The mouse's turn on the overview and close cameras: drag to orbit, the
    // wheel to zoom (look_zoom is a log scale on the radius). C clears it.
    float look_yaw;
    float look_pitch;
    float look_zoom;
    // The mouse as a pointer (game_pointer): the left button rams as Space
    // does, aimed at the board under the pointer. Right-drag turns a camera.
    bool mouse_ram;    // the left button is down
    bool mouse_tapped; // ... went down since the last step (a quick click)
    bool ram_by_mouse; // this charge was started with it
    float pointer_x;   // where the pointer last was, NDC
    float pointer_y;
    bool aim_set; // the next ram goes toward aim_point (then cleared)
    vec3 aim_point;
    float night_view; // 0 .. 1: the chanukiah shot between nights
    // A cut-in: slow motion and a low camera on a moment.
    float cutin_left; // real seconds
    float cutin_blend;
    int cutin_kind;
    vec3 cutin_target;
    float cutin_yaw;
    bool cutin_sent;
    float time_scale;
    float cutin_last; // game time of the last knockout cut-in
    // A boss landed (or Miracle Spin began) during a knockout's close-up: the
    // player is held until that one is over (view_closeup_holds_player).
    bool closeup_pending;
    // A ram let go in a close-up waits for the camera (game.c read_ram).
    bool ram_waits_for_camera;

    // Effects.
    fx_timer sparks, glint, burst, ko;
    int ko_target;
    bool dash_trail_shown;
    bool edge_danger_shown;
    bool ring_hidden;
    bool miracle_shown;
    float miracle_power_sent;
    bool aim_shown; // GAME_CUE_AIM is up
    float hud_timer;
} game_state;

#endif // GAME_H
