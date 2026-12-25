// YOUR GAME: start here
//
// test_collision.c — two dreidels are never DRAWN inside each other: not in a
// ram at full speed, not spinning at a full charge beside one at rest, not a
// boss against a mini, not a boss dropping in on the player.
//
// "Drawn" is checked the way the renderer draws, from what the app sends it:
// the pose published for the slot that carries a dreidel's body (its bound
// body group, or a spawned copy), times the scale the slot was given
// (SET_SCALE) and the body's own authored scale, and, for a copy of a gallery
// skin, the stand's authored tip and turn between the copied node and the
// body. The body is the mesh's shape as measured off dreidel.glb (the scene's
// source for it): rounded squares at the cone, the box's rims, the bevel and
// the cap, and the handle. A bound node leaves its parent's hierarchy, scale
// included (renderer/src/slots.rs): that is what let the bodies be drawn at
// full size while their colliders were 0.87 of it.

#include <box3d/box3d.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "game/game.h"
#include "game/internal.h"
#include "runtime/bridge.h"
#include "runtime/check.h"
#include "runtime/headless.h"
#include "runtime/math3d.h"
#include "runtime/runtime.h"

constexpr float DT = 1.0f / (float)APP_STEP_HZ;
constexpr float MAX_DEPTH = 0.005f; // a hair, at a dreidel's size

// ── What the renderer is told ──────────────────────────────────────────────

typedef struct slot_seen {
    uint32_t node;
    float factor;
    bool used;
} slot_seen;

typedef struct fixture {
    bridge_header *bridge;
    runtime_state runtime;
    slot_seen slots[GAME_SLOT_COUNT];
    float worst;       // the deepest drawn overlap seen
    char worst_at[96]; // ... and where
    bool unknown_look; // a dreidel was drawn as a node not in LOOKS
} fixture;

static void drain(fixture *f) {
    bridge_record rec;
    bridge_ring *commands = bridge_get_ring(f->bridge, BRIDGE_RING_APP_TO_RENDERER);
    while (bridge_ring_pop(commands, &rec)) {
        uint32_t s = rec.u[0];
        if (s >= GAME_SLOT_COUNT && rec.type != BRIDGE_CMD_RELOAD_SCENE) {
            continue;
        }
        switch (rec.type) {
        case BRIDGE_CMD_BIND:
        case BRIDGE_CMD_SPAWN:
            f->slots[s] = (slot_seen){rec.u[1], 1.0f, true};
            break;
        case BRIDGE_CMD_DESPAWN:
            f->slots[s].used = false;
            break;
        case BRIDGE_CMD_SET_SCALE:
            f->slots[s].factor = rec.f[1];
            break;
        case BRIDGE_CMD_RELOAD_SCENE:
            memset(f->slots, 0, sizeof f->slots);
            break;
        default:
            break;
        }
    }
    bridge_ring *cues = bridge_get_ring(f->bridge, BRIDGE_RING_APP_TO_DOM);
    while (bridge_ring_pop(cues, &rec)) {
    }
}

// The scene's nodes a dreidel can be drawn as (view.c, bosses.c), and what the
// scene has between each and the body's meshes: its authored scale, and for
// a gallery skin's whole stand-in the stand's 6° tip and the skin's turn.
typedef struct look {
    const char *node;
    float scale; // authored, the node's own or below it
    float tip;   // about x, degrees
    float turn;  // about y, degrees, applied first
} look;

static const look LOOKS[] = {
    {"actors/dreidel_player/wobble/lean/spin/body", 1.45f, 0.0f, 0.0f},
    {"actors/dreidel_charger/wobble/lean/spin/body", 1.45f, 0.0f, 0.0f},
    {"actors/dreidel_wanderer/wobble/lean/spin/body", 1.45f, 0.0f, 0.0f},
    {"actors/dreidel_hound/wobble/lean/spin/body", 1.45f, 0.0f, 0.0f},
    {"skins_gallery/skin_marble/turn/lean/body", 1.45f, 0.0f, 0.0f},
    {"skins_gallery/skin_gold/turn/lean/body", 1.45f, 0.0f, 0.0f},
    {"skins_gallery/skin_starry/turn/lean/body", 1.45f, 0.0f, 0.0f},
    {"skins_gallery/skin_ice/turn/lean/body", 1.45f, 0.0f, 0.0f},
    {"skins_gallery/skin_holo/turn/lean/body", 1.45f, 0.0f, 0.0f},
    {"skins_gallery/skin_marble", 1.45f, -6.0f, 180.0f},
    {"skins_gallery/skin_gold", 1.45f, -6.0f, 0.0f},
    {"skins_gallery/skin_starry", 1.45f, -6.0f, 70.0f},
    {"skins_gallery/skin_ice", 1.45f, -6.0f, 90.0f},
    {"skins_gallery/skin_holo", 1.45f, -6.0f, -90.0f},
    {"skins_gallery/skin_olive", 1.45f, -6.0f, 0.0f},
};
enum { LOOK_COUNT = sizeof LOOKS / sizeof LOOKS[0] };

static const look *look_of(uint32_t hash) {
    for (int k = 0; k < LOOK_COUNT; ++k) {
        if (bridge_hash(LOOKS[k].node) == hash) {
            return &LOOKS[k];
        }
    }
    return nullptr;
}

// ── The drawn body ─────────────────────────────────────────────────────────

// The mesh in its own units (dreidel.glb), sliced across at these heights: the
// faces' half-width and how far its rounded corners reach along the diagonal.
static const float RINGS[][3] = {
    {0.1200f, 0.1043f, 0.1289f}, {0.2000f, 0.1671f, 0.2182f}, // the cone
    {0.2718f, 0.2236f, 0.2954f}, {0.2904f, 0.2300f, 0.3046f}, // the box's lower rim,
    {0.4000f, 0.2350f, 0.3046f}, {0.5250f, 0.2335f, 0.3081f}, // its letters, the trim
    {0.5699f, 0.2140f, 0.2885f}, {0.5841f, 0.1864f, 0.2574f}, // the bevel
    {0.6000f, 0.1271f, 0.1754f}, {0.6248f, 0.0347f, 0.0473f}, // the cap
};
enum { RING_COUNT = sizeof RINGS / sizeof RINGS[0], ARC = 6, RING_POINTS = 4 * ARC };
static constexpr float HANDLE_RADIUS = 0.058f;
static constexpr float HANDLE_TOP = 0.85f;
enum { HANDLE_POINTS = 2 * 12 };

typedef struct piece {
    int n;
    vec3 p[1 + RING_COUNT * RING_POINTS];
} piece;

typedef struct drawn {
    bool live;
    piece body, handle;
    quat turn; // as drawn: its faces' ways
} drawn;

// A rounded square: its corners are arcs of radius r, the arc's middle on the
// diagonal at `diag`.
static int rounded_square(float half, float diag, float y, vec3 *out) {
    float r = (half * 1.41421356f - diag) / (1.41421356f - 1.0f);
    r = clampf(r, 0.0f, half);
    int n = 0;
    for (int c = 0; c < 4; ++c) {
        float cx = (c == 0 || c == 3) ? half - r : -(half - r);
        float cz = (c < 2) ? half - r : -(half - r);
        float a0 = (float)c * 0.5f * MATH3D_PI;
        for (int k = 0; k < ARC; ++k) {
            float a = a0 + 0.5f * MATH3D_PI * (float)k / (float)(ARC - 1);
            out[n++] = vec3_make(cx + r * cosf(a), y, cz + r * sinf(a));
        }
    }
    return n;
}

static vec3 place(vec3 local, float scale, quat offset, vec3 at, quat pose) {
    return vec3_add(at, quat_rotate(pose, quat_rotate(offset, vec3_scale(local, scale))));
}

static drawn draw_one(fixture *f, int i) {
    drawn out = {0};
    const dreidel *d = &f->runtime.game.dreidels[i];
    if (d->benched || d->mode == DREIDEL_OUT) {
        return out;
    }
    uint32_t slot = SLOT_BODY + (uint32_t)i;
    if (!f->slots[slot].used) {
        slot = SLOT_DREIDEL + (uint32_t)i;
    }
    const look *lk = f->slots[slot].used ? look_of(f->slots[slot].node) : nullptr;
    if (lk == nullptr) {
        // Drawn as a node this test does not know the shape below: say so, once.
        f->unknown_look = true;
        return out;
    }
    const runtime_body *b = &f->runtime.bodies[slot];
    float scale = lk->scale * f->slots[slot].factor;
    quat offset =
        quat_mul(quat_from_axis_angle(vec3_make(1.0f, 0.0f, 0.0f), lk->tip * MATH3D_PI / 180.0f),
                 yaw_rotation(lk->turn * MATH3D_PI / 180.0f));
    vec3 local[1 + RING_COUNT * RING_POINTS];
    int n = 0;
    local[n++] = vec3_make(0.0f, 0.0f, 0.0f);
    for (int r = 0; r < RING_COUNT; ++r) {
        n += rounded_square(RINGS[r][1], RINGS[r][2], RINGS[r][0], &local[n]);
    }
    for (int k = 0; k < n; ++k) {
        out.body.p[k] = place(local[k], scale, offset, b->position, b->rotation);
    }
    out.body.n = n;
    for (int k = 0; k < HANDLE_POINTS; ++k) {
        float a = 2.0f * MATH3D_PI * (float)(k % 12) / 12.0f;
        vec3 v = vec3_make(HANDLE_RADIUS * cosf(a), k < 12 ? 0.62f : HANDLE_TOP,
                           HANDLE_RADIUS * sinf(a));
        out.handle.p[k] = place(v, scale, offset, b->position, b->rotation);
    }
    out.handle.n = HANDLE_POINTS;
    out.turn = quat_mul(b->rotation, offset);
    out.live = true;
    return out;
}

// How far `a` reaches past `b` along `dir` (> 0: they overlap along it).
static float overlap_along(const piece *a, const piece *b, vec3 dir) {
    float amax = -1e30f, bmin = 1e30f;
    for (int k = 0; k < a->n; ++k) {
        amax = fmaxf(amax, vec3_dot(a->p[k], dir));
    }
    for (int k = 0; k < b->n; ++k) {
        bmin = fminf(bmin, vec3_dot(b->p[k], dir));
    }
    return amax - bmin;
}

static vec3 direction(float azimuth, float elevation) {
    return vec3_make(cosf(elevation) * cosf(azimuth), sinf(elevation),
                     cosf(elevation) * sinf(azimuth));
}

// The depth two convex pieces are inside each other: the least overlap over
// every direction (0 if one direction separates them).
// The ways two drawn dreidels' faces look (and their corners'): two boxes are
// usually kept apart along one of them, which a coarse search can miss.
enum { FACE_WAYS = 16 };

static float depth(const piece *a, const piece *b, const vec3 *ways, int way_count) {
    // Most pairs are well apart: their boxes, or the line between their
    // middles, say so at once.
    vec3 lo_a = a->p[0], hi_a = a->p[0], lo_b = b->p[0], hi_b = b->p[0];
    vec3 mid_a = vec3_make(0.0f, 0.0f, 0.0f), mid_b = mid_a;
    for (int k = 0; k < a->n; ++k) {
        lo_a =
            vec3_make(fminf(lo_a.x, a->p[k].x), fminf(lo_a.y, a->p[k].y), fminf(lo_a.z, a->p[k].z));
        hi_a =
            vec3_make(fmaxf(hi_a.x, a->p[k].x), fmaxf(hi_a.y, a->p[k].y), fmaxf(hi_a.z, a->p[k].z));
        mid_a = vec3_add(mid_a, vec3_scale(a->p[k], 1.0f / (float)a->n));
    }
    for (int k = 0; k < b->n; ++k) {
        lo_b =
            vec3_make(fminf(lo_b.x, b->p[k].x), fminf(lo_b.y, b->p[k].y), fminf(lo_b.z, b->p[k].z));
        hi_b =
            vec3_make(fmaxf(hi_b.x, b->p[k].x), fmaxf(hi_b.y, b->p[k].y), fmaxf(hi_b.z, b->p[k].z));
        mid_b = vec3_add(mid_b, vec3_scale(b->p[k], 1.0f / (float)b->n));
    }
    if (hi_a.x <= lo_b.x || hi_b.x <= lo_a.x || hi_a.y <= lo_b.y || hi_b.y <= lo_a.y ||
        hi_a.z <= lo_b.z || hi_b.z <= lo_a.z) {
        return 0.0f;
    }
    vec3 across = vec3_sub(mid_b, mid_a);
    if (vec3_length(across) > 1e-4f && overlap_along(a, b, vec3_normalize(across)) <= 0.0f) {
        return 0.0f;
    }
    for (int k = 0; k < way_count; ++k) {
        if (overlap_along(a, b, ways[k]) <= 0.0f ||
            overlap_along(a, b, vec3_scale(ways[k], -1.0f)) <= 0.0f) {
            return 0.0f;
        }
    }
    float best = 1e30f, best_az = 0.0f, best_el = 0.0f;
    for (int e = -4; e <= 4; ++e) {
        for (int s = 0; s < 48; ++s) {
            float az = (float)s * 2.0f * MATH3D_PI / 48.0f, el = (float)e * 0.35f;
            float v = overlap_along(a, b, direction(az, el));
            if (v <= 0.0f) {
                return 0.0f;
            }
            if (v < best) {
                best = v;
                best_az = az;
                best_el = el;
            }
        }
    }
    for (float step = 0.06f; step > 0.0005f; step *= 0.5f) {
        bool moved = true;
        while (moved) {
            moved = false;
            const float tries[4][2] = {{step, 0.0f}, {-step, 0.0f}, {0.0f, step}, {0.0f, -step}};
            for (int t = 0; t < 4; ++t) {
                float az = best_az + tries[t][0], el = clampf(best_el + tries[t][1], -1.57f, 1.57f);
                float v = overlap_along(a, b, direction(az, el));
                if (v <= 0.0f) {
                    return 0.0f;
                }
                if (v < best) {
                    best = v;
                    best_az = az;
                    best_el = el;
                    moved = true;
                }
            }
        }
    }
    return best;
}

static void measure(fixture *f) {
    drawn all[DREIDEL_COUNT];
    for (int i = 0; i < DREIDEL_COUNT; ++i) {
        all[i] = draw_one(f, i);
    }
    for (int i = 0; i < DREIDEL_COUNT; ++i) {
        for (int j = i + 1; j < DREIDEL_COUNT; ++j) {
            if (!all[i].live || !all[j].live) {
                continue;
            }
            vec3 ways[FACE_WAYS];
            for (int k = 0; k < FACE_WAYS; ++k) {
                float angle = (float)(k % 8) * 0.25f * MATH3D_PI;
                quat turn = k < 8 ? all[i].turn : all[j].turn;
                ways[k] = quat_rotate(turn, vec3_make(cosf(angle), 0.0f, sinf(angle)));
            }
            const piece *pi[2] = {&all[i].body, &all[i].handle};
            const piece *pj[2] = {&all[j].body, &all[j].handle};
            for (int s = 0; s < 2; ++s) {
                for (int t = 0; t < 2; ++t) {
                    float dd = depth(pi[s], pj[t], ways, FACE_WAYS);
                    if (dd > f->worst) {
                        f->worst = dd;
                        static const char *const part[2] = {"body", "handle"};
                        snprintf(f->worst_at, sizeof f->worst_at, "%d's %s and %d's %s at %.2f s",
                                 i, part[s], j, part[t], (double)f->runtime.game.time);
                    }
                }
            }
        }
    }
}

// ── Fixture ────────────────────────────────────────────────────────────────

static void run(fixture *f, float seconds) {
    int steps = (int)(seconds * (float)APP_STEP_HZ + 0.5f);
    for (int k = 0; k < steps; ++k) {
        runtime_step(&f->runtime, DT);
        drain(f);
        measure(f);
    }
}

static void press(fixture *f, uint32_t key) {
    headless_key(f->bridge, key, true);
    headless_key(f->bridge, key, false);
}

static void hold_still(dreidel *d) {
    d->think = 1e9f;
    d->windup = 0.0f;
    d->recover = 1e9f;
    d->trick = 1e9f;
    d->wish = vec3_make(0.0f, 0.0f, 0.0f);
}

static void put(dreidel *d, float x, float z) {
    b3Body_SetTransform(d->body, (b3Vec3){x, 0.0f, z}, b3Body_GetRotation(d->body));
    b3Body_SetLinearVelocity(d->body, b3Vec3_zero);
    d->waypoint = vec3_make(x, 0.0f, z);
    d->waypoint_age = -1e9f;
}

// A round under way, the rivals still, out of the way.
static fixture *playing(void) {
    fixture *f = calloc(1, sizeof *f);
    f->bridge = bridge_create((float)APP_STEP_HZ);
    runtime_init(&f->runtime, f->bridge, 1);
    headless_set_canvas(f->bridge, 1600, 900);
    game_headless_scene(f->bridge, false);
    run(f, 0.2f);
    press(f, BRIDGE_KEY_ENTER);
    run(f, COUNTDOWN_SECONDS + 0.1f);
    game_state *game = &f->runtime.game;
    game->letter_spawn = 1e9f;
    static const float corners[4][2] = {{0}, {-2.0f, -2.0f}, {2.0f, -2.0f}, {-2.0f, 2.0f}};
    for (int i = 1; i < 4; ++i) {
        hold_still(&game->dreidels[i]);
        put(&game->dreidels[i], corners[i][0], corners[i][1]);
    }
    f->worst = 0.0f;
    return f;
}

static void finish(fixture *f, const char *what) {
    if (f->worst > MAX_DEPTH) {
        fprintf(stderr, "%s: drawn %.1f mm deep (%s)\n", what, (double)(f->worst * 1000.0f),
                f->worst_at);
    }
    CHECK(f->worst <= MAX_DEPTH);
    CHECK(!f->unknown_look);
    runtime_destroy(&f->runtime);
    bridge_destroy(f->bridge);
    free(f);
}

// ── The cases ──────────────────────────────────────────────────────────────

// The player's full ram into a rival at rest, and a tap.
static void test_a_full_ram(void) {
    for (int full = 0; full < 2; ++full) {
        fixture *f = playing();
        game_state *game = &f->runtime.game;
        put(&game->dreidels[PLAYER], 0.0f, 1.0f);
        put(&game->dreidels[WANDERER], 0.0f, -0.2f);
        game->dreidels[PLAYER].heading = 0.0f; // facing -z, at it
        headless_key(f->bridge, BRIDGE_KEY_W, true);
        headless_key(f->bridge, BRIDGE_KEY_SPACE, true);
        run(f, full ? CHARGE_SECONDS + 0.05f : 0.05f);
        headless_key(f->bridge, BRIDGE_KEY_SPACE, false);
        run(f, 1.0f);
        headless_key(f->bridge, BRIDGE_KEY_W, false);
        finish(f, full ? "a full ram" : "a tap");
    }
}

// Two rivals' rams head on, at the fastest a dash goes, both ways.
static void test_rams_head_on(void) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    put(&game->dreidels[PLAYER], 2.2f, 2.2f);
    dreidel *a = &game->dreidels[CHARGER];
    dreidel *b = &game->dreidels[HOUND];
    put(a, -1.0f, 0.1f);
    put(b, 1.0f, -0.1f);
    for (int k = 0; k < 2; ++k) {
        dreidel *d = k == 0 ? a : b;
        d->dash_dir =
            vec3_normalize(k == 0 ? vec3_make(1.0f, 0.0f, -0.1f) : vec3_make(-1.0f, 0.0f, 0.1f));
        d->dash_speed = DASH_SPEED_FULL;
        d->dash_left = DASH_TIME_FULL;
        d->dash_power = RAM_POWER_FULL;
        d->dash_level = 1.0f;
    }
    run(f, 1.2f);
    finish(f, "rams head on");
}

// A full charge (the fastest spin there is) right beside a rival at rest, and
// pushing into it: the spinning box turns its corners into the other's face.
static void test_a_charged_spin_beside_a_rival(void) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    put(&game->dreidels[PLAYER], 0.0f, 0.4f);
    put(&game->dreidels[WANDERER], 0.0f, -0.25f);
    headless_key(f->bridge, BRIDGE_KEY_W, true); // into it, the whole time
    headless_key(f->bridge, BRIDGE_KEY_SPACE, true);
    run(f, CHARGE_SECONDS + OVERCHARGE_SECONDS - 0.05f);
    CHECK(game->dreidels[PLAYER].spin_rate > 30.0f);
    headless_key(f->bridge, BRIDGE_KEY_SPACE, false);
    run(f, 0.6f);
    headless_key(f->bridge, BRIDGE_KEY_W, false);
    finish(f, "a charged spin beside a rival");
}

// Walking into a rival and leaning on it: the drawn lean must not tip the
// box into it.
static void test_leaning_on_a_rival(void) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    put(&game->dreidels[PLAYER], 0.0f, 0.6f);
    put(&game->dreidels[WANDERER], 0.0f, -0.3f);
    headless_key(f->bridge, BRIDGE_KEY_W, true);
    run(f, 1.5f);
    headless_key(f->bridge, BRIDGE_KEY_W, false);
    finish(f, "leaning on a rival");
}

// A boss and its minis (the Mother Star's), pressed and rammed together.
static void test_a_boss_and_a_mini(void) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    nights_begin(&f->runtime, game, 3);
    game->phase = PHASE_PLAYING;
    game->night_time = 60.0f;
    for (int i = 1; i < BOSS; ++i) {
        dreidels_bench(&f->runtime, game, i);
    }
    put(&game->dreidels[PLAYER], 0.0f, 2.2f);
    dreidel *boss = &game->dreidels[BOSS];
    dreidel *mini = &game->dreidels[MINI_0];
    CHECK(mini->type == TYPE_MINI);
    dreidels_enter(&f->runtime, game, BOSS, vec3_make(-1.2f, 0.0f, -1.0f), 0.0f);
    dreidels_enter(&f->runtime, game, MINI_0, vec3_make(0.4f, 0.0f, -1.0f), 0.0f);
    hold_still(boss);
    hold_still(mini);
    mini->think = 0.0f;
    // The boss rams the mini ...
    boss->dash_dir = vec3_make(1.0f, 0.0f, 0.0f);
    boss->dash_speed = 6.6f;
    boss->dash_left = 0.4f;
    boss->dash_power = 1.3f;
    run(f, 1.0f);
    // ... then both go for the player, the mini in the way.
    put(boss, -0.7f, 0.4f);
    put(mini, 0.3f, 0.4f);
    put(&game->dreidels[PLAYER], 1.3f, 0.4f);
    boss->think = 0.0f;
    boss->trick = 1e9f;
    boss->recover = 0.0f;
    game->dreidels[PLAYER].invulnerable = 0.0f;
    run(f, 1.5f);
    finish(f, "a boss and a mini");
}

// A boss drops in where the player stands: it lands beside the player, not
// through it (it is protected while it drops: from hits, not from contact).
static void test_a_boss_drops_onto_the_player(void) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    nights_begin(&f->runtime, game, 1);
    game->phase = PHASE_PLAYING;
    for (int i = 1; i < BOSS; ++i) {
        dreidels_bench(&f->runtime, game, i);
    }
    bosses_enter(&f->runtime, game, BOSS);
    b3Vec3 at = b3Body_GetPosition(game->dreidels[BOSS].body);
    put(&game->dreidels[PLAYER], at.x + 0.2f, at.z);
    run(f, 2.0f);
    CHECK(!game->dreidels[BOSS].dropping);
    finish(f, "a boss dropping onto the player");
}

// A rival respawns (protected) beside the player standing still: they touch,
// they do not pass through each other.
static void test_protected_is_still_solid(void) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    put(&game->dreidels[PLAYER], 0.0f, 0.0f);
    dreidel *w = &game->dreidels[WANDERER];
    w->invulnerable = 2.0f;
    put(w, 1.2f, 0.0f);
    w->wish = vec3_make(-1.0f, 0.0f, 0.0f); // kept (it does not think): into the player
    run(f, 1.5f);
    CHECK(planar_distance(dreidel_position(game, PLAYER), dreidel_position(game, WANDERER)) >
          0.55f);
    finish(f, "a protected rival walking into the player");
}

// How far apart two dreidels' colliders are.
static float collider_gap_now(const game_state *game, int a, int b) {
    const dreidel *da = &game->dreidels[a];
    const dreidel *db = &game->dreidels[b];
    const b3HullData *ha = dreidels_hull(da->size);
    const b3HullData *hb = dreidels_hull(db->size);
    b3DistanceInput input = {
        .proxyA = {b3GetHullPoints(ha), ha->vertexCount, 0.0f},
        .proxyB = {b3GetHullPoints(hb), hb->vertexCount, 0.0f},
        .transform =
            b3InvMulTransforms(b3Body_GetTransform(da->body), b3Body_GetTransform(db->body)),
        .useRadii = false,
    };
    b3SimplexCache cache = {0};
    return b3ShapeDistance(&input, &cache, nullptr, 0).distance;
}

// Miracle Spin carries on through a line of rivals: the first one hit does
// not stop it (an ordinary ram ends where it lands), not even catching up
// with the one it just threw.
static void test_miracle_ploughs_through(void) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    dreidel *you = &game->dreidels[PLAYER];
    put(you, 0.0f, 1.3f);
    put(&game->dreidels[CHARGER], 0.0f, 0.3f);
    put(&game->dreidels[WANDERER], 0.05f, -1.0f);
    game->miracle = 5.0f;
    you->heading = 0.0f; // facing them: an unaimed ram goes straight down the line
    headless_key(f->bridge, BRIDGE_KEY_SPACE, true);
    run(f, CHARGE_SECONDS + 0.05f);
    headless_key(f->bridge, BRIDGE_KEY_SPACE, false);
    bool first = false, dashed = false;
    float from = 0.0f, ended = 0.0f;
    for (int k = 0; k < APP_STEP_HZ / 2; ++k) {
        run(f, DT);
        first = first || game->dreidels[CHARGER].stagger > 0.0f;
        if (!dashed && you->dash_left > 0.0f) {
            dashed = true;
            from = dreidel_position(game, PLAYER).z;
        }
        if (dashed && you->dash_left <= 0.0f && ended == 0.0f) {
            ended = dreidel_position(game, PLAYER).z;
        }
    }
    CHECK(first);
    CHECK(dashed);
    CHECK(from - ended > 0.9f * DASH_SPEED_FULL * DASH_TIME_FULL - 0.2f); // the whole burst
    game->miracle = 0.0f;
    finish(f, "Miracle Spin through a line");
}

// A ram into a protected rival stops where they meet, not short of it, does
// not move it, and does not cost the ram's lockout.
static void test_a_ram_meets_protection(void) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    dreidel *you = &game->dreidels[PLAYER];
    dreidel *w = &game->dreidels[WANDERER];
    put(you, 0.0f, 1.2f);
    put(w, 0.0f, -0.2f);
    w->invulnerable = 3.0f;
    you->heading = 0.0f; // facing it: an unaimed ram goes straight at it
    headless_key(f->bridge, BRIDGE_KEY_SPACE, true);
    run(f, CHARGE_SECONDS + 0.05f);
    headless_key(f->bridge, BRIDGE_KEY_SPACE, false);
    bool dashed = false;
    for (int k = 0; k < APP_STEP_HZ / 2 && !(dashed && you->dash_left <= 0.0f); ++k) {
        run(f, DT);
        dashed = dashed || you->dash_left > 0.0f;
    }
    CHECK(dashed);
    CHECK(you->dash_left <= 0.0f);
    CHECK(you->dash_cooldown == 0.0f); // blocked, not spent
    // Where they meet, not short of it.
    CHECK(collider_gap_now(game, PLAYER, WANDERER) < 0.015f);
    run(f, 0.3f);
    // Not shoved along: at most a corner slipping on a corner moves it a little.
    CHECK(planar_distance(dreidel_position(game, WANDERER), vec3_make(0.0f, 0.0f, -0.2f)) < 0.05f);
    CHECK(w->stagger == 0.0f);
    finish(f, "a ram into a protected rival");
}

// Neither side bulldozes the other off the board through spawn protection:
// a rival leaning on a protected player at the lip, and a protected player
// leaning on a rival there.
static void test_no_bulldozing_through_protection(void) {
    for (int protected_player = 0; protected_player < 2; ++protected_player) {
        fixture *f = playing();
        game_state *game = &f->runtime.game;
        dreidel *you = &game->dreidels[PLAYER];
        dreidel *w = &game->dreidels[WANDERER];
        if (protected_player) {
            // A rival pushes the (protected) player toward the edge.
            put(you, 0.0f, 2.45f);
            put(w, 0.0f, 1.8f);
            you->invulnerable = INVULNERABLE_SECONDS;
            w->wish = vec3_make(0.0f, 0.0f, 1.0f);
            run(f, INVULNERABLE_SECONDS - 0.05f);
            CHECK(you->mode == DREIDEL_ON_BOARD);
            CHECK(fabsf(dreidel_position(game, PLAYER).z - 2.45f) < 0.03f);
        } else {
            // The protected player pushes a rival toward the edge.
            put(you, 0.0f, 1.8f);
            put(w, 0.0f, 2.45f);
            you->invulnerable = INVULNERABLE_SECONDS;
            headless_key(f->bridge, BRIDGE_KEY_S, true); // toward +z
            run(f, INVULNERABLE_SECONDS - 0.05f);
            headless_key(f->bridge, BRIDGE_KEY_S, false);
            CHECK(w->mode == DREIDEL_ON_BOARD);
            CHECK(fabsf(dreidel_position(game, WANDERER).z - 2.45f) < 0.03f);
        }
        finish(f, protected_player ? "a protected player leaned on" : "a protected player leaning");
    }
}

// A boss tonight, the player near it, everyone else off the board.
static fixture *with_boss(int night, vec3 where) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    nights_begin(&f->runtime, game, night);
    game->phase = PHASE_PLAYING;
    game->night_time = 60.0f;
    for (int i = 1; i < BOSS; ++i) {
        dreidels_bench(&f->runtime, game, i);
    }
    game->queue_len = 0;
    dreidels_enter(&f->runtime, game, BOSS, where, 0.0f);
    hold_still(&game->dreidels[BOSS]);
    return f;
}

// Thrown over the lip with the player pressed against it from the board, a
// boss catches itself and is hauled back: through the player (who is shoved
// aside, not driven into), its save spent once, only when it is back. A ram
// the player makes into it while it is hauled stops there, unspent.
static void test_a_lip_save_with_the_player_pressed_on(void) {
    fixture *f = with_boss(1, vec3_make(0.0f, 0.0f, -2.7f));
    game_state *game = &f->runtime.game;
    dreidel *b = &game->dreidels[BOSS];
    dreidel *you = &game->dreidels[PLAYER];
    int saves = b->saves;
    CHECK(saves == 1);
    put(you, 0.0f, -2.7f + dreidel_radius(b) + DREIDEL_RADIUS - 0.05f);
    you->invulnerable = 0.0f;
    b->invulnerable = 0.0f;
    b3Body_SetLinearVelocity(b->body, (b3Vec3){0.0f, 0.0f, -2.5f});
    b->rammed = true; // thrown: the lip does not hold it
    b->stagger = 0.5f;
    headless_key(f->bridge, BRIDGE_KEY_W, true); // after it, toward the edge
    bool hauled = false, tapped = false;
    for (int k = 0; k < 2 * APP_STEP_HZ; ++k) {
        run(f, DT);
        if (b->haul > 0.0f) {
            hauled = true;
            CHECK(b->saves == saves); // not spent yet
            if (!tapped) {
                press(f, BRIDGE_KEY_SPACE);                   // a ram into it while it is hauled
                headless_key(f->bridge, BRIDGE_KEY_W, false); // (then let it be)
                tapped = true;
            }
        }
    }
    headless_key(f->bridge, BRIDGE_KEY_W, false);
    CHECK(hauled);
    CHECK(b->mode == DREIDEL_ON_BOARD);
    CHECK(b->saves == saves - 1);
    CHECK(you->mode == DREIDEL_ON_BOARD);
    finish(f, "a lip save with the player pressed on");
}

// A boss dropping square onto the player comes to rest on its handle's flat
// top: nudged off, it lands, and its night goes on.
static void test_a_boss_does_not_stay_perched(void) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    nights_begin(&f->runtime, game, 1);
    game->phase = PHASE_PLAYING;
    for (int i = 1; i < BOSS; ++i) {
        dreidels_bench(&f->runtime, game, i);
    }
    put(&game->dreidels[PLAYER], 0.0f, 1.5f);
    bosses_enter(&f->runtime, game, BOSS);
    dreidel *b = &game->dreidels[BOSS];
    b3Vec3 at = b3Body_GetPosition(b->body);
    put(&game->dreidels[PLAYER], at.x, at.z); // right under it
    run(f, 3.0f);
    CHECK(!b->dropping);
    CHECK(dreidel_position(game, BOSS).y < 0.05f);
    finish(f, "a boss dropping square onto the player");
}

// A rival entering where the player stands, beside a bumper: moved clear of
// the player, and not into the bumper's place either.
static void test_entering_clear_of_everything(void) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    nights_begin(&f->runtime, game, 4); // the Pot and the bumpers
    game->phase = PHASE_PLAYING;
    for (int i = 1; i < BOSS; ++i) {
        dreidels_bench(&f->runtime, game, i);
    }
    game->queue_len = 0;
    run(f, FEATURE_RISE_SECONDS + 0.1f);
    vec3 post = game->arena.bumper_at[0];
    vec3 in = direction_to(post, vec3_make(0.0f, 0.0f, 0.0f));
    vec3 spot = vec3_add(post, vec3_scale(in, 0.75f));
    put(&game->dreidels[PLAYER], spot.x, spot.z);
    game->dreidels[PLAYER].invulnerable = 0.0f;
    dreidels_enter(&f->runtime, game, WANDERER, spot, 0.0f);
    vec3 at = dreidel_position(game, WANDERER);
    CHECK(planar_distance(at, spot) > 0.3f);
    CHECK(arena_spot_free(game, at, 0.0f));
    run(f, 0.1f);
    finish(f, "a rival entering where the player stands");
}

int main(void) {
    test_a_full_ram();
    test_rams_head_on();
    test_a_charged_spin_beside_a_rival();
    test_leaning_on_a_rival();
    test_a_boss_and_a_mini();
    test_a_boss_drops_onto_the_player();
    test_protected_is_still_solid();
    test_miracle_ploughs_through();
    test_a_ram_meets_protection();
    test_no_bulldozing_through_protection();
    test_a_lip_save_with_the_player_pressed_on();
    test_a_boss_does_not_stay_perched();
    test_entering_clear_of_everything();
    return check_report();
}
