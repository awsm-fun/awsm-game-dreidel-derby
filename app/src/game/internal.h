// YOUR GAME: start here
//
// internal.h — what the game's own files share. The runtime sees only game.h.

#ifndef GAME_INTERNAL_H
#define GAME_INTERNAL_H

#include <box3d/box3d.h>
#include <math.h>
#include <stdint.h>

#include "game/game.h"
#include "runtime/math3d.h"
#include "runtime/runtime.h"

// Shape roles (user data) and collision categories.
enum { ROLE_BOARD = 1, ROLE_TABLE = 2, ROLE_FEATURE = 3, ROLE_DREIDEL = 16 };
// The Pot's floor is only for what falls in: the board's rim lets it through.
enum { CATEGORY_WORLD = 1, CATEGORY_DREIDEL = 2, CATEGORY_POT = 8 };

// ── Small helpers ──────────────────────────────────────────────────────────

static inline uint32_t random_next(uint32_t *state) {
    // xorshift32
    uint32_t x = *state != 0 ? *state : 0x9E3779B9u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

static inline float random_unit(uint32_t *state) { // 0..1
    return (float)(random_next(state) >> 8) / 16777216.0f;
}

static inline float random_range(uint32_t *state, float lo, float hi) {
    return lo + (hi - lo) * random_unit(state);
}

static inline b3Vec3 to_b3(vec3 v) {
    return (b3Vec3){v.x, v.y, v.z};
}

static inline vec3 from_b3(b3Vec3 v) {
    return vec3_make(v.x, v.y, v.z);
}

static inline float planar_length(vec3 v) {
    return hypotf(v.x, v.z);
}

static inline float planar_distance(vec3 a, vec3 b) {
    return hypotf(a.x - b.x, a.z - b.z);
}

// The unit planar direction from `from` to `to`; zero if they coincide.
static inline vec3 direction_to(vec3 from, vec3 to) {
    vec3 d = vec3_make(to.x - from.x, 0.0f, to.z - from.z);
    float len = planar_length(d);
    return len > 1e-4f ? vec3_scale(d, 1.0f / len) : vec3_make(0.0f, 0.0f, 0.0f);
}

static inline vec3 clamp_unit(vec3 v) {
    float len = planar_length(v);
    return len > 1.0f ? vec3_scale(v, 1.0f / len) : v;
}

static inline float approach(float value, float target, float rate, float dt) {
    return value + (target - value) * (1.0f - expf(-rate * dt));
}

static inline float wrap_angle(float a) {
    while (a > MATH3D_PI) {
        a -= 2.0f * MATH3D_PI;
    }
    while (a < -MATH3D_PI) {
        a += 2.0f * MATH3D_PI;
    }
    return a;
}

// The heading (yaw of a root whose forward is -Z) that faces `dir`.
static inline float heading_of(vec3 dir) {
    return atan2f(-dir.x, -dir.z);
}

static inline quat yaw_rotation(float yaw) {
    return quat_from_axis_angle(vec3_make(0.0f, 1.0f, 0.0f), yaw);
}

static inline float edge_distance(vec3 p) {
    return BOARD_HALF - fmaxf(fabsf(p.x), fabsf(p.z));
}

static inline vec3 dreidel_position(const game_state *game, int i) {
    return from_b3(b3Body_GetPosition(game->dreidels[i].body));
}

static inline vec3 dreidel_velocity(const game_state *game, int i) {
    return from_b3(b3Body_GetLinearVelocity(game->dreidels[i].body));
}

static inline float dreidel_radius(const dreidel *d) {
    return DREIDEL_RADIUS * d->size;
}

// The yaw of an upright body's rotation (its spin, about +y).
static inline float upright_yaw(b3Quat q) {
    return 2.0f * atan2f(q.v.y, q.s);
}

// An upright rotation by `yaw` about +y, for Box3D.
static inline b3Quat upright_rotation(float yaw) {
    return (b3Quat){{0.0f, sinf(0.5f * yaw), 0.0f}, cosf(0.5f * yaw)};
}

static inline bool dreidel_in_play(const game_state *game, int i) {
    return !game->dreidels[i].benched;
}

// ── game.c ─────────────────────────────────────────────────────────────────

void round_knocked_out(runtime_state *runtime, game_state *game, int who);
// The HUD goes out with the next step, not on its 20 Hz beat.
void round_changed(game_state *game);
// The player's credit for a rival leaving the board, decided as it goes over:
// whether a knockout now would be one worth a cut-in.
bool round_knockout_is_big(const game_state *game, int who);

// ── nights.c ───────────────────────────────────────────────────────────────

uint32_t nights_features(int night);
// Tonight's par time: beaten, a bonus; passed, gelt and letters stop coming.
float nights_par(const game_state *game);
bool nights_past_par(const game_state *game);
void nights_title(runtime_state *runtime, game_state *game);
void nights_begin(runtime_state *runtime, game_state *game, int night);
void nights_update(runtime_state *runtime, game_state *game, float dt);
// A rival is off the board for good tonight.
void nights_rival_gone(runtime_state *runtime, game_state *game, int who);
// Testing: straight to tonight's boss, then the night cleared at once.
void nights_skip(runtime_state *runtime, game_state *game);
void nights_set_candles(runtime_state *runtime, game_state *game, int lit);
// The dreidel index a rival type is played by (the Twin only comes of a split).
int nights_actor_of(int type);

// ── arena.c ────────────────────────────────────────────────────────────────

void arena_build(runtime_state *runtime, game_state *game);
void arena_destroy(game_state *game);
void arena_bind(runtime_state *runtime, game_state *game);
// Makes `features` the table: the board swaps at once, the rest rises or
// sinks over FEATURE_RISE_SECONDS (or at once with `instant`).
void arena_set(runtime_state *runtime, game_state *game, uint32_t features, bool instant);
void arena_update(runtime_state *runtime, game_state *game, float dt);
// Bumper kicks and ramp banks, for every dreidel on the board.
void arena_touch(runtime_state *runtime, game_state *game, float dt);
bool arena_has_pot(const game_state *game);
// Whether a dreidel's tip at `p` is over the Pot's hole.
bool arena_over_pot(const game_state *game, vec3 p);
// How far `p` is from where it could fall: the nearer of the edge and the Pot.
float arena_danger_distance(const game_state *game, vec3 p);
// Whether a pickup or a spawn may go at `p` (`margin` beyond each obstacle).
bool arena_spot_free(const game_state *game, vec3 p, float margin);
// A bot's wish, turned from the Pot and the bumpers.
vec3 arena_steer_clear(const game_state *game, vec3 p, vec3 wish);
// A rival's steering grip at the Pot's lip: inward speed it may keep.
// `clear`: how far outside the lip the tip is held (a giant's body must clear
// it too, not just its tip).
vec3 arena_pot_grip(const game_state *game, vec3 p, vec3 v, float clear);
float arena_ramp_lift(const game_state *game, vec3 p);
vec3 arena_pot_center(void);

// ── dreidels.c ─────────────────────────────────────────────────────────────

void dreidels_build_world(runtime_state *runtime, game_state *game);
void dreidels_destroy(game_state *game);
// The hulls of a dreidel `size` times the usual (kept for the process): its
// body, and its handle.
b3HullData *dreidels_hull(float size);
b3HullData *dreidels_handle_hull(float size);
// Gives dreidel `who` a hull of `size` (bosses and minis).
void dreidels_resize(game_state *game, int who, float size);
// Throws dreidel `who` along `direction` at `speed`, staggered for `stagger`:
// the edge will not hold it (a blast, a landing's thump).
void dreidels_throw(game_state *game, int who, vec3 direction, float speed, float stagger);
void dreidels_place_for_round(runtime_state *runtime, game_state *game);
void dreidels_update(runtime_state *runtime, game_state *game, float dt);
// Where the player's ram would go if let go now at `level` (0..1), and how far
// it carries; `point` (may be null) is the board under the mouse, for a ram
// from the mouse. `assisted`: a rival pulled the aim onto itself.
vec3 dreidels_ram_preview(const game_state *game, const vec3 *point, float level, float *reach,
                          bool *assisted);
// The board under the pointer, at the player's height (game.c).
bool game_pointer_on_board(const runtime_state *runtime, const game_state *game, vec3 *out);
vec3 dreidels_start(int who);
// Takes a rival off tonight's table (or puts one on, at `where`).
void dreidels_bench(runtime_state *runtime, game_state *game, int who);
void dreidels_enter(runtime_state *runtime, game_state *game, int who, vec3 where, float protect);
vec3 dreidels_free_spot(const game_state *game, int who);
float dreidels_ram_level(const dreidel *d);
// Out of the hits: spawn protection, or the player held by a close-up.
bool dreidels_protected(const game_state *game, int who);

// ── bots.c ─────────────────────────────────────────────────────────────────

void bots_update(runtime_state *runtime, game_state *game, float dt);
float bots_speed(const game_state *game, int who);
// A ram of its own (d->charger): the windup, then the ram. Returns false when
// it is free to move (it says nothing about where).
bool bots_charger_step(runtime_state *runtime, game_state *game, int self, float dt);
// A bot's wish, turned back from the edge and round the table's pieces.
vec3 bots_edge_safe(const game_state *game, vec3 p, vec3 wish);

// ── bosses.c ───────────────────────────────────────────────────────────────

// Dresses tonight's boss (and its minis); writes the boss slots to queue into
// `queue` and returns how many.
int bosses_night(runtime_state *runtime, game_state *game, int night, int *queue);
// Whether a boss in the queue may come on now (the rivals are gone).
bool bosses_may_enter(game_state *game, float dt);
void bosses_enter(runtime_state *runtime, game_state *game, int who);
void bosses_think(runtime_state *runtime, game_state *game, int who, float dt);
void bosses_mini_think(game_state *game, int who, float dt);
// A ram by `by` lands on boss `who`: the share of the launch it takes.
float bosses_take(runtime_state *runtime, game_state *game, int who, int by);
// Boss `who` fell: tonight's score, its minis, its brother.
void bosses_gone(runtime_state *runtime, game_state *game, int who);
void bosses_clear(runtime_state *runtime, game_state *game);
bool bosses_is_boss(const dreidel *d);
float bosses_speed(const game_state *game, int who);
const char *bosses_name(int kind);
int bosses_points(int kind);
// The TYPE_* of a boss on the board, or -1.
int bosses_on_board(const game_state *game);

// ── pickups.c ──────────────────────────────────────────────────────────────

void pickups_bind(runtime_state *runtime, game_state *game);
void pickups_reset(runtime_state *runtime, game_state *game);
void pickups_update(runtime_state *runtime, game_state *game, float dt);
// Moves anything the table has just covered (a risen wall, the Pot).
void pickups_clear_of_arena(runtime_state *runtime, game_state *game);
void miracle_start(runtime_state *runtime, game_state *game);
void miracle_end(runtime_state *runtime, game_state *game);

// ── view.c ─────────────────────────────────────────────────────────────────

void view_bind(runtime_state *runtime, game_state *game);
void view_camera(runtime_state *runtime, game_state *game, float dt);
void view_update(runtime_state *runtime, game_state *game, float dt);
void view_publish(runtime_state *runtime, game_state *game, float dt);
// An event cue: `at` in the world goes out as a place on the screen.
void view_cue(runtime_state *runtime, const game_state *game, uint32_t cue, float value, vec3 at,
              float extra);
// The same, with the SOUND_* words for the sound (game.h): flags, the size of
// what made it and of what it met (0: unknown).
void view_cue_sound(runtime_state *runtime, const game_state *game, uint32_t cue, float value,
                    vec3 at, float extra, int flags, float size, float other);
// Where a world point is on screen (ndc; 9, 9 if behind the camera).
vec3 view_ndc(const game_state *game, vec3 at);
void view_snap_dreidel(runtime_state *runtime, game_state *game, int who);
// Draws dreidel `who` as its look (d->look) at its size: a boss or a mini.
void view_dress(runtime_state *runtime, game_state *game, int who);
void view_show_dreidel(runtime_state *runtime, game_state *game, int who, bool shown);
void view_impact(runtime_state *runtime, game_state *game, vec3 at, float shake);
void view_glint(runtime_state *runtime, game_state *game, vec3 at);
void view_burst(runtime_state *runtime, game_state *game, vec3 at);
void view_fell(runtime_state *runtime, game_state *game, int who);
// A hit: the body flashes white.
void view_flash(game_state *game, int who, float value);
// Not a hit (a telegraph, a fizzle): a pulse in the dreidel's own colour.
void view_glow(game_state *game, int who, float value);
// Slow motion and a low camera on `at` (no cut-in when the page asks for calm).
void view_cutin(runtime_state *runtime, game_state *game, int kind, vec3 at, vec3 facing);
// A boss's landing or Miracle Spin's start is on screen (the close-up, until
// the camera is back): the player, out of sight or not, cannot be hit, thrown
// or knocked off meanwhile, and a ram let go waits for the camera (dreidels.c
// protected, game.c read_ram).
bool view_closeup_holds_player(const game_state *game);

#endif // GAME_INTERNAL_H
