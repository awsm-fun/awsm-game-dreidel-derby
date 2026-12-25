// YOUR GAME: start here
//
// dreidels.c — the bodies: steering, the ram, hits, splits, falling,
// respawn, and the bench (rivals not in tonight's play).
//
// Each dreidel is a Box3D body standing on its tip, two hulls shaped as the
// mesh is (its body and its handle: make_hull), locked upright while it is on
// the board and free to tumble once its tip has left it. It turns with its
// spin, and is drawn at exactly its pose (view.c), so two dreidels drawn meet
// where their colliders do. A body in play is moved by its velocity, not by
// setting where it is (one set down inside another is drawn inside it, until
// Box3D has pushed them apart): a giant back from the lip is hauled, and the
// halves of a split are set down clear of each other and of the rammer.
//
// Why hits set velocities. The solver's answer to two equal bodies meeting is
// symmetric, so a player who rammed someone was thrown back by their own ram
// and lost control, and a hit read off the velocities after the solve is
// already half gone. So a contact is found just before the step, from the
// velocities each body is driving with, and the rule is one a player can
// learn: the stronger ram wins (a charged one beats a quick one), else whoever
// drives harder; the loser is thrown along the line between them, the winner
// keeps control. Box3D then integrates and resolves that as usual (the pair
// is separating, so it has nothing to undo), and everything else — the
// board, the pile-ups, the falls — is the solver's.
//
// The edge. The player's own feet do not stop at the lip: the edge is a cliff.
// A rival's do, unless something threw it: a ram (anyone's, its own
// included), a bumper, or the Dodger's own sidestep.

#include "game/internal.h"

#include "runtime/bridge.h"
#include "runtime/camera.h"

static const vec3 PARKED = {0.0f, -20.0f, 0.0f};

vec3 dreidels_start(int who) {
    static const vec3 start[4] = {
        {0.0f, 0.0f, 1.2f},
        {0.0f, 0.0f, -1.8f},
        {-1.9f, 0.0f, -0.4f},
        {1.9f, 0.0f, -0.4f},
    };
    return who < 4 ? start[who] : PARKED;
}

// The fixed looks' types; a boss's or a mini's is set when it is dressed.
static int type_of(int who) {
    static const int types[BOSS] = {
        TYPE_YOU,   TYPE_CHARGER,  TYPE_WANDERER, TYPE_HOUND, TYPE_BULLY,
        TYPE_HEAVY, TYPE_SPLITTER, TYPE_DODGER,   TYPE_PRISM, TYPE_TWIN,
    };
    return who < BOSS ? types[who] : (who >= MINI_0 ? TYPE_MINI : TYPE_BOSS);
}

static bool is_charger(const dreidel *d) {
    return d->charger;
}

// The drawn body, as the mesh is: a point at the tip (the body's origin),
// then rings up the cone, the box (its gold letters and trim stand proud of
// the faces), the bevel and the low cap; the handle is a shape of its own
// (make_handle). Each ring is
// a square with its corners cut, measured off the mesh (dreidel.glb, in its
// own units: the scene draws it DREIDEL_SCALE x DREIDEL_DRAWN times that): the
// height, the faces' half-width and how far out the corners reach along the
// diagonal, each just enough that no vertex of the mesh is outside the hull.
// The body turns with the spin (drive_spin) and is drawn at exactly the
// body's pose (view.c), so this is where the drawn box is.
static const float BODY_RINGS[][3] = {
    {0.1200f, 0.1120f, 0.1310f}, // the cone, rounder near its tip
    {0.2718f, 0.2240f, 0.2970f}, //
    {0.2904f, 0.2352f, 0.3083f}, // the box: its lower rim ...
    {0.5355f, 0.2352f, 0.3083f}, // ... and its upper rim, with the trim
    {0.5699f, 0.2165f, 0.2915f}, // the bevel
    {0.5841f, 0.1975f, 0.2720f}, //
    {0.6248f, 0.0360f, 0.0480f}, // the cap, round the handle
};
enum { BODY_RING_COUNT = sizeof BODY_RINGS / sizeof BODY_RINGS[0] };

static b3HullData *make_hull(float size) {
    const float scale = DREIDEL_SCALE * DREIDEL_DRAWN * size;
    b3Vec3 points[1 + 8 * BODY_RING_COUNT];
    int n = 0;
    points[n++] = (b3Vec3){0.0f, 0.0f, 0.0f};
    for (int r = 0; r < BODY_RING_COUNT; ++r) {
        float y = BODY_RINGS[r][0] * scale;
        float half = BODY_RINGS[r][1] * scale;
        // The corner cut: |x| + |z| = diagonal * sqrt(2).
        float cut = BODY_RINGS[r][2] * scale * 1.41421356f - half;
        const float ring[8][2] = {
            {half, cut},   {cut, half},   {-cut, half}, {-half, cut},
            {-half, -cut}, {-cut, -half}, {cut, -half}, {half, -cut},
        };
        for (int s = 0; s < 8; ++s) {
            points[n++] = (b3Vec3){ring[s][0], y, ring[s][1]};
        }
    }
    return b3CreateHull(points, n, n);
}

// The handle, a shape of its own: a post up the middle, as wide as the
// handle's widest (0.058 in the mesh's units; the eight flats are out at
// that), from the cap to its top. Nothing comes down over a dreidel through it.
static b3HullData *make_handle(float size) {
    const float scale = DREIDEL_SCALE * DREIDEL_DRAWN * size;
    return b3CreateCylinder((0.85f - 0.60f) * scale, 0.0628f * scale, 0.60f * scale, 8);
}

// One hull per size, for the process. Box3D copies a hull into its world when
// a shape is made from it, so these are only read: by the shapes being made,
// and by the queries the game and the view run within a step. The game has
// five sizes (a dreidel, a mini, the three bosses'); should it ever have more
// than the cache holds, the oldest is replaced (never the first, a dreidel's,
// which game_state keeps), so it cannot grow without bound.
static b3HullData *hull_for(float size, bool handle) {
    enum { SIZES = 16 };
    static float sizes[2][SIZES];
    static b3HullData *hulls[2][SIZES];
    static int next_out[2] = {1, 1};
    b3HullData *(*make)(float) = handle ? make_handle : make_hull;
    for (int k = 0; k < SIZES; ++k) {
        if (hulls[handle][k] != nullptr && sizes[handle][k] == size) {
            return hulls[handle][k];
        }
        if (hulls[handle][k] == nullptr) {
            sizes[handle][k] = size;
            hulls[handle][k] = make(size);
            return hulls[handle][k];
        }
    }
    int k = next_out[handle];
    next_out[handle] = k + 1 < SIZES ? k + 1 : 1;
    b3DestroyHull(hulls[handle][k]);
    sizes[handle][k] = size;
    hulls[handle][k] = make(size);
    return hulls[handle][k];
}

b3HullData *dreidels_hull(float size) {
    return hull_for(size, false);
}

b3HullData *dreidels_handle_hull(float size) {
    return hull_for(size, true);
}

// A Charger's ram, and a Prism's. A boss's is set when it is dressed.
static void set_charger(dreidel *d) {
    bool prism = d->type == TYPE_PRISM;
    d->charger = d->type == TYPE_CHARGER || prism;
    d->ram_windup = prism ? PRISM_WINDUP : CHARGER_WINDUP;
    d->ram_range = CHARGER_RANGE;
    d->ram_speed = prism ? PRISM_DASH_SPEED : CHARGER_DASH_SPEED;
    d->ram_time = prism ? PRISM_DASH_TIME : CHARGER_DASH_TIME;
    d->ram_power = prism ? PRISM_POWER : CHARGER_POWER;
    d->ram_dizzy = CHARGER_DIZZY;
    d->ram_recover = CHARGER_RECOVER;
}

static void make_shape(dreidel *d, int i, float size) {
    b3ShapeDef shape_def = b3DefaultShapeDef();
    // A giant weighs what a dreidel does: the rules give it its heft (bosses.c).
    // Several times the weight on one tip sinks it into the seams between the
    // Derby board's pieces, where it catches and stops dead.
    shape_def.density = 1.0f / (size * size * size);
    shape_def.baseMaterial.friction = 0.0f; // steering is the only grip
    shape_def.baseMaterial.restitution = 0.0f;
    shape_def.userData = (void *)(ROLE_DREIDEL + (uintptr_t)i);
    shape_def.filter.categoryBits = CATEGORY_DREIDEL;
    shape_def.filter.maskBits = CATEGORY_WORLD | CATEGORY_DREIDEL;
    d->shape = b3CreateHullShape(d->body, &shape_def, dreidels_hull(size));
    d->handle = b3CreateHullShape(d->body, &shape_def, dreidels_handle_hull(size));
    d->mass = b3Body_GetMass(d->body);
    d->size = size;
}

void dreidels_resize(game_state *game, int who, float size) {
    dreidel *d = &game->dreidels[who];
    if (d->size == size) {
        return;
    }
    b3DestroyShape(d->shape, false);
    b3DestroyShape(d->handle, true);
    make_shape(d, who, size);
}

// On the board a dreidel meets the furniture and every other dreidel, spawn
// protection or not: protection is from hits (find_hits), never a licence to
// be drawn inside another body. (A fall into the Pot changes this.)
static void set_on_board_filter(dreidel *d) {
    b3Filter filter = b3DefaultFilter();
    filter.categoryBits = CATEGORY_DREIDEL;
    filter.maskBits = CATEGORY_WORLD | CATEGORY_DREIDEL;
    b3Shape_SetFilter(d->shape, filter, true);
    b3Shape_SetFilter(d->handle, filter, true);
}

// Upright: it cannot tip, but it turns about +y (its spin, driven each step).
static void lock_upright(dreidel *d, bool upright) {
    if (!upright) {
        d->spin_at_release = upright_yaw(b3Body_GetRotation(d->body));
    }
    b3Body_SetFixedRotation(d->body, false); // (drive_spin's, while held off)
    b3MotionLockJoint_EnableAngularLock(d->upright, upright);
}

// The joint lock_upright switches: it lets the body turn about the z-axis of
// its frames only, so both frames have their z along +y. It holds the body to
// `anchor`, a static body without shapes (a joint turns off the collision
// between its two bodies, so not to a board).
static b3JointId make_upright(b3WorldId world, b3BodyId anchor, b3BodyId body) {
    const b3Quat z_up = b3MakeQuatFromAxisAngle(b3Vec3_axisX, -0.5f * MATH3D_PI);
    b3MotionLockJointDef def = b3DefaultMotionLockJointDef();
    def.base.bodyIdA = anchor;
    def.base.bodyIdB = body;
    def.base.localFrameA.q = z_up;
    def.base.localFrameB.q = z_up;
    def.lockAngularXY = true;
    return b3CreateMotionLockJoint(world, &def);
}

void dreidels_build_world(runtime_state *runtime, game_state *game) {
    // Stiff contacts (game.h); the rest of Box3D's contact tuning as it comes.
    b3World_SetContactTuning(runtime_world(runtime), GAME_CONTACT_HERTZ, 10.0f, 3.0f);
    arena_build(runtime, game);

    b3BodyDef anchor_def = b3DefaultBodyDef(); // static
    game->anchor = b3CreateBody(runtime_world(runtime), &anchor_def);

    for (int i = 0; i < DREIDEL_COUNT; ++i) {
        dreidel *d = &game->dreidels[i];
        b3BodyDef body_def = b3DefaultBodyDef();
        body_def.type = b3_dynamicBody;
        body_def.position = to_b3(dreidels_start(i));
        body_def.enableSleep = false;
        body_def.isBullet = i == PLAYER;
        body_def.angularDamping = 0.8f;
        // Continuous collision (a sweep against the static board) keeps to
        // what it did before the handle was a shape of its own. In the
        // vendored Box3D a body is swept when it moves further in a step than
        // safetyFactor x its smallest shape's inner radius (solver.c,
        // b3FinalizeBodiesTask: `maxMotion > safetyFactor * sim->minExtent`;
        // minExtent is the least of the shapes' extents, body.c
        // b3UpdateBodyMassData; a hull's is its innerRadius, hull.c
        // b3ComputeHullExtent). The factor is used for that test and, in a
        // body being swept, the same test per shape (solver.c b3IsShapeFast),
        // and nowhere else; it is only asserted to be >= 0 (body.c), so a
        // value above the documented 0.01..0.5 is safe. The smallest shape is now the handle (inner
        // radius 0.073 at size 1, against the body's 0.297): at the default
        // 0.5 every full ram and every flung mini would be swept, and go over
        // the lip differently. This factor puts the threshold back where the
        // body alone put it before (0.5 x the old hull's 0.287 = 0.144 m a
        // step; now 2.0 x 0.073 = 0.146 m: about 35 m/s, which nothing here
        // reaches). Verified in the source and in the headless runs.
        body_def.safetyFactor = 2.0f;
        d->body = b3CreateBody(runtime_world(runtime), &body_def);
        d->upright = make_upright(runtime_world(runtime), game->anchor, d->body);
        make_shape(d, i, 1.0f);
        d->type = type_of(i);
        set_charger(d);
        d->look = nullptr;
        d->look_size = 1.0f;
        d->mode = DREIDEL_ON_BOARD;
        d->heading = heading_of(vec3_scale(dreidels_start(i), -1.0f));
        d->credit_time = -1e9f;
        d->shadow_shown = true;
        d->swirl_shown = true;
        d->shown = true;
        d->rng = 0x1234567u * (uint32_t)(i + 1);
        if (i >= 4) {
            d->benched = true;
            d->mode = DREIDEL_OUT;
            b3Body_Disable(d->body);
        }
    }
}

void dreidels_destroy(game_state *game) {
    for (int i = 0; i < DREIDEL_COUNT; ++i) {
        b3BodyId body = game->dreidels[i].body;
        if (B3_IS_NON_NULL(body) && b3Body_IsValid(body)) {
            b3DestroyBody(body); // and its joint
        }
    }
    if (B3_IS_NON_NULL(game->anchor) && b3Body_IsValid(game->anchor)) {
        b3DestroyBody(game->anchor);
    }
    game->anchor = b3_nullBodyId;
    arena_destroy(game);
}

// ── Respawn and the bench ──────────────────────────────────────────────────

static void cancel_charge(runtime_state *runtime, game_state *game, dreidel *d) {
    if (d->charging) {
        d->charging = false;
        d->charge = 0.0f;
        d->overcharge = 0.0f;
        runtime_send_cue(runtime, GAME_CUE_CHARGE, 0.0f, vec3_make(0.0f, 0.0f, 0.0f));
        round_changed(game);
    }
}

static vec3 on_the_board(const game_state *game, vec3 p);
static float collider_gap(float size_a, vec3 at_a, b3Quat turn_a, float size_b, vec3 at_b,
                          b3Quat turn_b);
static float body_contact(const game_state *game, int a, int b, vec3 *normal);
static bool touching(const game_state *game, int a, int b, float dt);

// Where to put a dreidel down, at `where` or the nearest spot to it that its
// collider is clear of every other dreidel's (on the board, or still falling
// off it: those collide too): set down inside one, it would be drawn inside it
// until Box3D had pushed them apart (a respawn where the farthest spot from
// everyone is not far enough, a mini hatching onto another). A spot it is
// moved to must be one the table allows too (arena_spot_free: off the Pot,
// the bumpers, the ramps and the walls, by its size).
static vec3 clear_spot(const game_state *game, int who, vec3 where, b3Quat turn) {
    const dreidel *d = &game->dreidels[who];
    const float margin = fmaxf(0.0f, dreidel_radius(d) - DREIDEL_RADIUS);
    for (int ring = 0; ring <= 12; ++ring) {
        int around = ring == 0 ? 1 : 12;
        for (int k = 0; k < around; ++k) {
            float angle = (float)k * MATH3D_PI / 6.0f + 0.37f * (float)ring;
            vec3 at = where;
            if (ring > 0) {
                float out = 0.1f * (float)ring;
                at = on_the_board(
                    game, vec3_add(where, vec3_make(out * cosf(angle), 0.0f, out * sinf(angle))));
                at.y = where.y;
                if (!arena_spot_free(game, at, margin)) {
                    continue;
                }
            }
            bool clear = true;
            for (int o = 0; o < DREIDEL_COUNT && clear; ++o) {
                const dreidel *other = &game->dreidels[o];
                if (o == who || other->benched || other->mode == DREIDEL_OUT) {
                    continue;
                }
                clear = collider_gap(d->size, at, turn, other->size, dreidel_position(game, o),
                                     b3Body_GetRotation(other->body)) >= 0.01f;
            }
            if (clear) {
                return at;
            }
        }
    }
    return where; // (a board too full to say: Box3D will sort it out)
}

static void place(runtime_state *runtime, game_state *game, int i, vec3 where, float protect) {
    dreidel *d = &game->dreidels[i];
    if (d->resting) {
        b3Body_Enable(d->body);
        d->resting = false;
    }
    lock_upright(d, true);
    where = clear_spot(game, i, where, upright_rotation(d->spin));
    b3Body_SetTransform(d->body, to_b3(where), upright_rotation(d->spin));
    b3Body_SetLinearVelocity(d->body, b3Vec3_zero);
    b3Body_SetAngularVelocity(d->body, b3Vec3_zero);
    if (i < BOSS) {
        d->type = type_of(i); // the Twin a Splitter became is a Splitter again
    }
    d->mode = DREIDEL_ON_BOARD;
    d->timer = 0.0f;
    d->in_pot = false;
    d->dropping = false;
    d->reel = 0.0f;
    d->chain = 0;
    d->chain_time = -1e9f;
    d->hits = 0;
    d->phase = 0;
    d->trick = 0.0f;
    d->spin_up = 0.0f;
    d->hatch = 0.0f;
    d->angry = false;
    d->teeter = 0.0f;
    d->haul = 0.0f;
    d->haul_saves = false;
    d->haul_misses = 0;
    d->saves = i >= BOSS && i < MINI_0 ? (d->boss_kind == BOSS_GRAND ? 2 : 1) : 0;
    d->wish = vec3_make(0.0f, 0.0f, 0.0f);
    d->dash_buffer = 0.0f;
    d->dash_cooldown = 0.0f;
    d->dash_left = 0.0f;
    d->dash_level = 0.0f;
    d->dash_perfect = false;
    d->dash_power = 0.0f;
    d->stagger = 0.0f;
    d->rammed = false;
    d->kicked = false;
    d->dodge_left = 0.0f;
    d->dodge_cooldown = 0.0f;
    d->shove_gap = 0.0f;
    d->shoving = 0.0f;
    d->boost = 0.0f;
    d->ramp_boosted = false;
    d->lift = 0.0f;
    d->charging = false;
    d->charge = 0.0f;
    d->overcharge = 0.0f;
    d->credit_time = -1e9f;
    d->credit_miracle = false;
    d->credit_flags = 0;
    d->windup = 0.0f;
    d->dizzy = 0.0f;
    d->recover = is_charger(d) ? 1.0f : 0.0f;
    d->think = 0.0f;
    d->waypoint_age = 1e9f;
    d->heading = heading_of(vec3_scale(where, -1.0f));
    d->lean = vec3_make(0.0f, 0.0f, 0.0f);
    d->invulnerable = protect;
    d->shielded = 0.0f;
    set_on_board_filter(d);
    view_snap_dreidel(runtime, game, i);
}

void dreidels_bench(runtime_state *runtime, game_state *game, int who) {
    dreidel *d = &game->dreidels[who];
    if (who == PLAYER) {
        return;
    }
    d->benched = true;
    d->mode = DREIDEL_OUT;
    d->windup = 0.0f;
    d->dash_left = 0.0f;
    d->dropping = false;
    d->spin_up = 0.0f;
    d->hatch = 0.0f;
    if (!d->resting && b3Body_IsEnabled(d->body)) {
        b3Body_Disable(d->body);
    }
    d->resting = false;
    view_show_dreidel(runtime, game, who, false);
}

void dreidels_enter(runtime_state *runtime, game_state *game, int who, vec3 where, float protect) {
    dreidel *d = &game->dreidels[who];
    if (!b3Body_IsEnabled(d->body)) {
        b3Body_Enable(d->body);
    }
    d->resting = false;
    d->benched = false;
    place(runtime, game, who, where, protect);
    view_show_dreidel(runtime, game, who, true);
}

void dreidels_place_for_round(runtime_state *runtime, game_state *game) {
    for (int i = 0; i < DREIDEL_COUNT; ++i) {
        for (int j = 0; j < DREIDEL_COUNT; ++j) {
            game->pair_gap[i][j] = 0.0f;
        }
    }
    dreidels_enter(runtime, game, PLAYER, dreidels_start(PLAYER), 0.0f);
}

// The spot farthest from everyone, well in from the edge, clear of the table's
// pieces.
vec3 dreidels_free_spot(const game_state *game, int who) {
    static const vec3 spots[] = {
        {0.0f, 0.0f, 1.5f},   {0.0f, 0.0f, 0.0f},  {0.0f, 0.0f, -1.6f},  {-1.6f, 0.0f, 0.0f},
        {1.6f, 0.0f, 0.0f},   {-1.4f, 0.0f, 1.3f}, {1.4f, 0.0f, 1.3f},   {-1.4f, 0.0f, -1.4f},
        {1.4f, 0.0f, -1.4f},  {-1.5f, 0.0f, 1.8f}, {1.5f, 0.0f, -1.8f},  {-2.0f, 0.0f, 1.95f},
        {2.0f, 0.0f, -1.95f}, {1.9f, 0.0f, 0.9f},  {-1.9f, 0.0f, -0.9f}, {0.8f, 0.0f, 1.9f},
        {-0.8f, 0.0f, -1.9f}, {0.0f, 0.0f, 2.0f},  {-0.9f, 0.0f, 0.9f},  {0.9f, 0.0f, -0.9f},
    };
    int best = 0;
    float best_score = -1e9f;
    for (int s = 0; s < (int)(sizeof spots / sizeof spots[0]); ++s) {
        float nearest = 4.0f;
        for (int o = 0; o < DREIDEL_COUNT; ++o) {
            const dreidel *other = &game->dreidels[o];
            if (o != who && !other->benched && other->mode == DREIDEL_ON_BOARD) {
                nearest = fminf(nearest, planar_distance(spots[s], dreidel_position(game, o)));
            }
        }
        // The player comes back where the eye already is: front and middle.
        float score = nearest + (who == PLAYER ? 0.3f * spots[s].z : 0.0f);
        if (!arena_spot_free(game, spots[s], 0.1f)) {
            score -= 10.0f;
        }
        if (who == PLAYER && edge_distance(spots[s]) < 1.3f) {
            score -= 3.0f; // the player comes back with room to move
        }
        for (int k = 0; k < LETTER_COUNT; ++k) {
            if (game->letters[k].live &&
                planar_distance(spots[s], game->letters[k].position) < 0.7f) {
                score -= 1.0f;
            }
        }
        if (score > best_score) {
            best_score = score;
            best = s;
        }
    }
    return spots[best];
}

// ── The ram ────────────────────────────────────────────────────────────────

float dreidels_ram_level(const dreidel *d) {
    return d->charging ? d->charge : 0.0f;
}

static float lerp(float a, float b, float t) {
    return a + (b - a) * t;
}

static int rival_near_line(const game_state *game, int who, vec3 dir, float range,
                           float max_angle) {
    vec3 p = dreidel_position(game, who);
    int best = -1;
    float best_cost = 1e9f;
    for (int o = 0; o < DREIDEL_COUNT; ++o) {
        const dreidel *other = &game->dreidels[o];
        if (o == who || other->benched || other->mode != DREIDEL_ON_BOARD ||
            other->invulnerable > 0.0f) {
            continue;
        }
        vec3 q = dreidel_position(game, o);
        float distance = planar_distance(p, q);
        if (distance > range) {
            continue;
        }
        float angle = 0.0f;
        if (planar_length(dir) > 0.1f) {
            angle = acosf(clampf(vec3_dot(dir, direction_to(p, q)), -1.0f, 1.0f));
            if (angle > max_angle) {
                continue;
            }
        }
        float cost = angle * 2.0f + distance * 0.4f;
        if (cost < best_cost) {
            best_cost = cost;
            best = o;
        }
    }
    return best;
}

// Held keys aim it. A rival close to that line pulls the aim onto itself; with
// no keys it goes where the dreidel last travelled, else the way it faces. It
// never picks a target by itself: a ram nobody aimed is a ram that can miss.
// `point`: a ram from the mouse goes toward it instead of the keys.
// `assisted` (may be null): whether a rival pulled the aim.
static vec3 ram_direction_at(const game_state *game, int who, float speed, const vec3 *point,
                             bool *assisted) {
    const dreidel *d = &game->dreidels[who];
    if (assisted != nullptr) {
        *assisted = false;
    }
    vec3 dir = vec3_make(0.0f, 0.0f, 0.0f);
    bool aimed = planar_length(d->wish) > 0.1f;
    if (aimed) {
        dir = vec3_normalize(vec3_make(d->wish.x, 0.0f, d->wish.z));
    }
    if (who == PLAYER && point != nullptr) {
        vec3 to = vec3_sub(*point, dreidel_position(game, who));
        to.y = 0.0f;
        if (planar_length(to) > 0.05f) {
            dir = vec3_normalize(to);
            aimed = true;
        }
    }
    if (who == PLAYER && aimed) {
        int rival = rival_near_line(game, who, dir, DASH_ASSIST_RANGE, DASH_ASSIST_ANGLE);
        if (rival >= 0) {
            vec3 p = dreidel_position(game, who);
            vec3 q = dreidel_position(game, rival);
            float travel = planar_distance(p, q) / speed;
            vec3 lead = vec3_add(q, vec3_scale(dreidel_velocity(game, rival), travel));
            vec3 to = direction_to(p, lead);
            if (planar_length(to) > 0.5f) {
                if (assisted != nullptr) {
                    *assisted = true;
                }
                return to;
            }
        }
    }
    if (aimed) {
        return dir;
    }
    // No keys: on the way it is going, else the way it faces.
    vec3 v = dreidel_velocity(game, who);
    if (planar_length(v) > 0.6f) {
        return direction_to(vec3_make(0.0f, 0.0f, 0.0f), v);
    }
    return vec3_make(-sinf(d->heading), 0.0f, -cosf(d->heading));
}

// The ram as dashes take it: a mouse ram toward the pointer where it was let go.
static vec3 ram_direction(const game_state *game, int who, float speed) {
    bool mouse = who == PLAYER && game->aim_set;
    return ram_direction_at(game, who, speed, mouse ? &game->aim_point : nullptr, nullptr);
}

vec3 dreidels_ram_preview(const game_state *game, const vec3 *point, float level, float *reach,
                          bool *assisted) {
    level = clampf(level, 0.0f, 1.0f);
    float speed = lerp(DASH_SPEED_TAP, DASH_SPEED_FULL, level);
    *reach = speed * lerp(DASH_TIME_TAP, DASH_TIME_FULL, level);
    return ram_direction_at(game, PLAYER, speed, point, assisted);
}

static void try_dash(runtime_state *runtime, game_state *game, int i, float dt) {
    dreidel *d = &game->dreidels[i];
    if (d->dash_buffer <= 0.0f) {
        return;
    }
    if (d->stagger > 0.0f || (i == PLAYER && view_closeup_holds_player(game))) {
        return; // kept: it goes the moment control (or the camera) is back
    }
    if (d->dash_cooldown > 0.0f || d->dash_left > 0.0f) {
        d->dash_buffer -= dt;
        if (d->dash_buffer <= 0.0f && i == PLAYER) {
            view_cue(runtime, game, GAME_CUE_NOT_READY, 0.0f, dreidel_position(game, i), 0.0f);
        }
        return;
    }
    d->dash_buffer = 0.0f;
    if (is_charger(d)) {
        d->dash_dir = d->aim;
        d->dash_speed = d->ram_speed * (d->angry ? 1.15f : 1.0f);
        d->dash_left = d->ram_time;
        d->dash_power = d->ram_power;
        d->dash_level = 0.5f;
        d->dash_perfect = false;
        // Going for the player: if this throws it off, the player drew it.
        if (game->phase == PHASE_PLAYING) {
            d->credit_time = game->time;
            d->credit_flags = KO_BAITED;
            d->credit_miracle = false;
        }
    } else {
        float level = clampf(d->dash_level, 0.0f, 1.0f);
        d->dash_speed = lerp(DASH_SPEED_TAP, DASH_SPEED_FULL, level);
        d->dash_left = lerp(DASH_TIME_TAP, DASH_TIME_FULL, level);
        d->dash_power = lerp(RAM_POWER_TAP, RAM_POWER_FULL, level);
        d->dash_dir = ram_direction(game, i, d->dash_speed);
        if (i == PLAYER) {
            game->aim_set = false;
        }
    }
    d->dash_cooldown = DASH_COOLDOWN;
    d->heading = heading_of(d->dash_dir);
    b3Vec3 v = b3Body_GetLinearVelocity(d->body);
    b3Body_SetLinearVelocity(
        d->body, (b3Vec3){d->dash_dir.x * d->dash_speed, v.y, d->dash_dir.z * d->dash_speed});
    float sent = i != PLAYER ? 0.0f : d->dash_perfect ? 2.0f : d->dash_level;
    view_cue(runtime, game, GAME_CUE_DASH, (float)i, dreidel_position(game, i), sent);
    if (i == PLAYER) {
        round_changed(game);
    }
}

// ── Steering ───────────────────────────────────────────────────────────────

// Outward speed runs out at the lip, for a rival that is not being thrown.
static float grip_axis(float position, float wanted, float gain) {
    float side = position >= 0.0f ? 1.0f : -1.0f;
    float room = EDGE_GRIP - side * position;
    float allowed = room >= 0.0f ? room * gain : room * 4.0f; // past it: back in
    return side * wanted > allowed ? side * allowed : wanted;
}

// Whether another dreidel on the board is pressing this one upward (a giant's
// cone come down over a little one, a boss dropping in on it): a contact that
// is touching, not one of Box3D's speculative points, with a dreidel that is
// standing (not one tumbling off the lip), pushing it up.
static bool leaned_on(const game_state *game, const dreidel *d) {
    enum { MOST = 16 };
    b3ContactData contacts[MOST];
    int count = b3Body_GetContactData(d->body, contacts, MOST);
    for (int k = 0; k < count; ++k) {
        bool mine_a = B3_ID_EQUALS(contacts[k].shapeIdA, d->shape) ||
                      B3_ID_EQUALS(contacts[k].shapeIdA, d->handle);
        b3ShapeId other = mine_a ? contacts[k].shapeIdB : contacts[k].shapeIdA;
        uintptr_t role = (uintptr_t)b3Shape_GetUserData(other);
        if (role < ROLE_DREIDEL || role >= ROLE_DREIDEL + DREIDEL_COUNT ||
            game->dreidels[role - ROLE_DREIDEL].mode != DREIDEL_ON_BOARD) {
            continue;
        }
        for (int m = 0; m < contacts[k].manifoldCount; ++m) {
            const b3Manifold *manifold = &contacts[k].manifolds[m];
            // The normal points from A to B: the push on this one is along it
            // if this one is B.
            float up = mine_a ? -manifold->normal.y : manifold->normal.y;
            for (int q = 0; q < manifold->pointCount; ++q) {
                if (manifold->points[q].separation < B3_LINEAR_SLOP && up > 0.25f) {
                    return true;
                }
            }
        }
    }
    return false;
}

// The grip must not drag the cone back up over the lip's corner.
static void stay_down(dreidel *d) {
    b3Vec3 v = b3Body_GetLinearVelocity(d->body);
    if (v.y > 0.0f) {
        b3Body_SetLinearVelocity(d->body, (b3Vec3){v.x, 0.0f, v.z});
    }
}

// How far outside the Pot's lip a dreidel keeps its tip: a giant keeps most of
// its body clear too, or a player ramming it from the Pot's side has nowhere to
// land but the Pot.
static float pot_clearance(const dreidel *d) {
    return bosses_is_boss(d) ? 0.75f * (dreidel_radius(d) - DREIDEL_RADIUS) + 0.4f : 0.0f;
}

// The lip, the Pot's included, for a rival that is not steering: a bump.
static void hold_at_lip(const game_state *game, dreidel *d) {
    b3Vec3 p = b3Body_GetPosition(d->body);
    b3Vec3 v = b3Body_GetLinearVelocity(d->body);
    vec3 held =
        vec3_make(grip_axis(p.x, v.x, LIP_GRIP_GAIN), v.y, grip_axis(p.z, v.z, LIP_GRIP_GAIN));
    held = arena_pot_grip(game, from_b3(p), held, pot_clearance(d));
    if (held.x != v.x || held.z != v.z) {
        b3Body_SetLinearVelocity(d->body, to_b3(held));
    }
}

// Spawn protection, and a giant being hauled back from the lip: solid, but
// out of the shoving. A dreidel touching one neither pushes into it nor is
// pushed into it by its own steering, its ram or its throw; pressed together,
// both just stop (Box3D still keeps them apart). Without this a respawned
// player, protected and solid, could be bulldozed off the board by a rival
// leaning on it, or bulldoze one (hits, the usual way out of that, are off
// for them). The ways into such neighbours, for the dreidel being steered:
static vec3 hands_off_ways[DREIDEL_COUNT];
static float hands_off_gaps[DREIDEL_COUNT]; // ... and how far off each is
static int hands_off_who[DREIDEL_COUNT];    // ... and which neighbour it is
static int hands_off_count;

bool dreidels_protected(const game_state *game, int who) {
    return game->dreidels[who].invulnerable > 0.0f ||
           (who == PLAYER && view_closeup_holds_player(game));
}

static bool hands_off(const game_state *game, int who) {
    return dreidels_protected(game, who) || game->dreidels[who].haul > 0.0f;
}

static void find_hands_off(game_state *game, int i, float dt) {
    hands_off_count = 0;
    dreidel *d = &game->dreidels[i];
    vec3 p = dreidel_position(game, i);
    for (int j = 0; j < DREIDEL_COUNT; ++j) {
        const dreidel *o = &game->dreidels[j];
        if (j == i || o->benched || o->mode != DREIDEL_ON_BOARD || o->dropping || d->dropping ||
            (!hands_off(game, i) && !hands_off(game, j)) ||
            planar_distance(p, dreidel_position(game, j)) >
                dreidel_radius(d) + dreidel_radius(o) + 0.3f) {
            continue;
        }
        // Near enough that Box3D could make them meet this step, whichever
        // way they are moving (a corner sliding past a face pushes too).
        vec3 n;
        float gap = body_contact(game, i, j, &n);
        float speed = vec3_length(vec3_sub(dreidel_velocity(game, i), dreidel_velocity(game, j)));
        n.y = 0.0f;
        // Turning, a corner reaches out past the faces by a tenth of a body:
        // that near, its spin is held still (drive_spin), or it would push.
        if (gap < 0.1f * fmaxf(d->size, o->size)) {
            d->held_off = true;
        }
        if (gap > 0.02f + speed * dt || planar_length(n) < 1e-3f) {
            continue;
        }
        hands_off_ways[hands_off_count] = vec3_normalize(n);
        hands_off_gaps[hands_off_count] = fmaxf(0.0f, gap);
        hands_off_who[hands_off_count] = j;
        hands_off_count += 1;
    }
}

// An acceleration with nothing left in it toward a hands-off neighbour it is
// up against.
static vec3 off_hands(vec3 a) {
    for (int k = 0; k < hands_off_count; ++k) {
        float into = vec3_dot(a, hands_off_ways[k]);
        if (into > 0.0f && hands_off_gaps[k] < 0.01f) {
            a = vec3_sub(a, vec3_scale(hands_off_ways[k], into));
        }
    }
    return a;
}

// A ram turned away by protection says so (2026-12-04: it stopped and was
// refunded, but with nothing seen or heard it felt like a dud): the protected
// one glows (view.c update_flash) and the page shows and sounds it
// (GAME_CUE_SHIELD), with why (SHIELD_*): spawn protection and a haul read
// differently. The rammer `against` a neighbour; whichever of the two is
// protected is the one it names, and when both are, the player's own
// protection (it is what stops the player's rams, and what stops a rival's).
static void shield_ram(runtime_state *runtime, game_state *game, int rammer, int against) {
    int protected_one = against;
    if (rammer == PLAYER ? hands_off(game, rammer) : !hands_off(game, against)) {
        protected_one = rammer;
    }
    dreidel *p = &game->dreidels[protected_one];
    if (protected_one == PLAYER && p->invulnerable <= 0.0f) {
        return; // held by a close-up (view_closeup_holds_player): off screen, nothing to say
    }
    p->shielded = SHIELD_SECONDS;
    bool mine = rammer == PLAYER || protected_one == PLAYER;
    int flags = (mine ? SOUND_MINE : 0) | (bosses_is_boss(p) ? SOUND_BOSS : 0) |
                (protected_one << SOUND_SLOT_SHIFT);
    int why = p->invulnerable > 0.0f ? SHIELD_LANDED : SHIELD_HAULED;
    // Its middle: the page's word goes on the body that turned the ram away.
    vec3 at = dreidel_position(game, protected_one);
    at.y += 0.5f * DREIDEL_SCALE * DREIDEL_DRAWN * p->size;
    view_cue_sound(runtime, game, GAME_CUE_SHIELD, (float)rammer, at, (float)protected_one, flags,
                   p->size, (float)why);
}

// After steering: no more velocity into a hands-off neighbour than closes the
// gap to it this step. A ram that gets there ends there, and is not spent: its
// lockout goes too.
static void hold_off(runtime_state *runtime, game_state *game, int i, float dt) {
    dreidel *d = &game->dreidels[i];
    b3Vec3 v = b3Body_GetLinearVelocity(d->body);
    vec3 held = vec3_make(v.x, 0.0f, v.z);
    bool arrived = false;
    int against = -1; // the neighbour it arrived at
    for (int round = 0; round < 2; ++round) {
        for (int k = 0; k < hands_off_count; ++k) {
            float into = vec3_dot(held, hands_off_ways[k]);
            float allowed = fmaxf(0.0f, hands_off_gaps[k] - 0.003f) / dt;
            if (into > allowed) {
                held = vec3_sub(held, vec3_scale(hands_off_ways[k], into - allowed));
                if (hands_off_gaps[k] < 0.01f) {
                    arrived = true;
                    against = hands_off_who[k];
                }
            }
        }
    }
    if (held.x == v.x && held.z == v.z) {
        return;
    }
    b3Body_SetLinearVelocity(d->body, (b3Vec3){held.x, v.y, held.z});
    if (arrived && d->dash_left > 0.0f) {
        d->dash_left = 0.0f;
        d->dash_cooldown = 0.0f;
        // Whichever of the two is protected (a protected one's own ram ends
        // the same way against anyone): shield_ram.
        if (against >= 0) {
            shield_ram(runtime, game, i, against);
        }
    }
}

static void push_velocity(dreidel *d, float ax, float az, float limit) {
    vec3 a = off_hands(vec3_make(ax, 0.0f, az));
    ax = a.x;
    az = a.z;
    float length = hypotf(ax, az);
    if (length > limit) {
        ax *= limit / length;
        az *= limit / length;
    }
    b3Body_ApplyForceToCenter(d->body, (b3Vec3){ax * d->mass, 0.0f, az * d->mass}, true);
}

static float top_speed(const game_state *game, int i) {
    const dreidel *d = &game->dreidels[i];
    float speed = i == PLAYER ? MOVE_SPEED : bots_speed(game, i);
    if (i == PLAYER && game->miracle > 0.0f) {
        speed *= MIRACLE_SPEED_SCALE;
    }
    if (d->charging) {
        speed *= CHARGE_MOVE_SCALE;
    }
    if (i == PLAYER && d->dizzy > 0.0f) {
        speed *= 0.4f; // a fizzled charge
    }
    if (d->boost > 0.0f) {
        speed *= 1.7f;
    }
    return speed;
}

// The player's feet go where the keys say, edge or not; but a bump from a
// passing rival does not slide a player who is not walking that way off the
// lip. Only a throw (a ram, a shove, a bumper) does that.
static void player_footing(const game_state *game, dreidel *d, vec3 p) {
    vec3 out = vec3_make(0.0f, 0.0f, 0.0f);
    if (edge_distance(p) < 0.6f) {
        out = fabsf(p.x) > fabsf(p.z) ? vec3_make(p.x > 0.0f ? 1.0f : -1.0f, 0.0f, 0.0f)
                                      : vec3_make(0.0f, 0.0f, p.z > 0.0f ? 1.0f : -1.0f);
    } else if (arena_has_pot(game) && planar_length(p) < POT_LIP + 0.6f &&
               planar_length(p) > 1e-3f) {
        out = vec3_normalize(vec3_make(-p.x, 0.0f, -p.z));
    } else {
        return;
    }
    if (vec3_dot(d->wish, out) > 0.2f) {
        return; // walking off: the keys win
    }
    hold_at_lip(game, d);
}

static bool thrown(const dreidel *d) {
    return d->rammed || d->kicked || d->dodge_left > 0.0f;
}

static void steer(game_state *game, int i, float dt) {
    dreidel *d = &game->dreidels[i];
    b3Vec3 v = b3Body_GetLinearVelocity(d->body);
    bool rival = i != PLAYER;

    if (d->dash_left > 0.0f) {
        d->dash_left -= dt;
        if (d->dash_left > 0.0f && bosses_is_boss(d) && arena_has_pot(game)) {
            // A giant does not fit the Pot: its ram skids to a stop at the rim.
            vec3 p = dreidel_position(game, i);
            float r = planar_length(p);
            if (r < POT_LIP + dreidel_radius(d) * 0.5f && vec3_dot(d->dash_dir, p) < 0.0f) {
                d->dash_left = 0.0f;
            }
        }
        if (d->dash_left > 0.0f) {
            b3Body_SetLinearVelocity(d->body, (b3Vec3){d->dash_dir.x * d->dash_speed, v.y,
                                                       d->dash_dir.z * d->dash_speed});
        } else {
            // The burst covers a known distance: it does not slide on after it.
            float keep = top_speed(game, i);
            b3Body_SetLinearVelocity(d->body,
                                     (b3Vec3){d->dash_dir.x * keep, v.y, d->dash_dir.z * keep});
            d->dash_left = 0.0f;
            if (is_charger(d)) {
                d->dizzy = d->ram_dizzy;
                d->recover = d->ram_recover;
            }
        }
        return; // a ram does not stop at the lip, whoever's it is
    }

    if (d->dodge_left > 0.0f) {
        d->dodge_left -= dt;
        b3Body_SetLinearVelocity(
            d->body, (b3Vec3){d->dodge_dir.x * DODGE_SPEED, v.y, d->dodge_dir.z * DODGE_SPEED});
        return;
    }

    if (d->stagger > 0.0f) {
        if (rival && !thrown(d)) {
            hold_at_lip(game, d);
        }
        float ax = -v.x * STAGGER_DRAG;
        float az = -v.z * STAGGER_DRAG;
        if (i == PLAYER) {
            ax += d->wish.x * STAGGER_INFLUENCE;
            az += d->wish.z * STAGGER_INFLUENCE;
        }
        push_velocity(d, ax, az, 1e6f);
        return;
    }

    d->rammed = false;
    d->kicked = false;
    vec3 p = dreidel_position(game, i);
    float speed = top_speed(game, i);
    vec3 want = vec3_scale(d->wish, speed);
    float gain = BOT_STEER_GAIN;
    float limit = BOT_STEER_ACCEL_MAX;
    if (rival) {
        want.x = grip_axis(p.x, want.x, EDGE_GRIP_GAIN);
        want.z = grip_axis(p.z, want.z, EDGE_GRIP_GAIN);
        want = arena_pot_grip(game, p, want, pot_clearance(d));
        if (d->type == TYPE_DODGER) {
            gain = DODGER_STEER_GAIN;
        }
    } else {
        gain = planar_length(d->wish) > 0.01f ? STEER_GAIN : COAST_GAIN;
        limit = STEER_ACCEL_MAX;
        player_footing(game, d, p);
    }
    push_velocity(d, (want.x - v.x) * gain, (want.z - v.z) * gain, limit);
}

// ── Hits ───────────────────────────────────────────────────────────────────

static bool unstoppable(const game_state *game, int i) {
    return i == PLAYER && game->miracle > 0.0f;
}

static float power_of(const game_state *game, int i) {
    if (unstoppable(game, i)) {
        return 99.0f;
    }
    const dreidel *d = &game->dreidels[i];
    return d->dash_left > 0.0f ? d->dash_power : 0.0f;
}

static void throw_dreidel(dreidel *d, vec3 direction, float speed, float stagger) {
    b3Vec3 v = b3Body_GetLinearVelocity(d->body);
    b3Body_SetLinearVelocity(d->body, (b3Vec3){direction.x * speed, v.y, direction.z * speed});
    d->dash_left = 0.0f;
    d->dodge_left = 0.0f;
    d->windup = 0.0f;
    d->stagger = fmaxf(d->stagger, stagger);
}

void dreidels_throw(game_state *game, int who, vec3 direction, float speed, float stagger) {
    dreidel *d = &game->dreidels[who];
    throw_dreidel(d, direction, speed, stagger);
    if (who != PLAYER) {
        d->rammed = true; // the lip does not hold a throw
        d->reel = 0.0f;
    }
}

// The player is credited for a rival they touched, and for whoever that rival
// is then driven into (a carom).
static void credit(game_state *game, int victim, int by) {
    if (victim == PLAYER) {
        return;
    }
    dreidel *v = &game->dreidels[victim];
    if (by == PLAYER) {
        const dreidel *you = &game->dreidels[PLAYER];
        v->credit_time = game->time;
        v->credit_miracle = game->miracle > 0.0f;
        v->credit_flags = you->dash_left > 0.0f && you->dash_perfect ? KO_PERFECT : 0;
        return;
    }
    const dreidel *b = &game->dreidels[by];
    // A charger that went for the player and took someone else instead: the
    // player drew that ram.
    if (b->dash_left > 0.0f && (b->credit_flags & KO_BAITED) != 0 &&
        game->time - b->credit_time <= KO_CREDIT_SECONDS) {
        v->credit_time = game->time;
        v->credit_miracle = false;
        v->credit_flags = KO_BAITED;
        return;
    }
    if (b->stagger > 0.0f && game->time - b->credit_time <= KO_CREDIT_SECONDS &&
        (b->credit_flags & KO_BAITED) == 0) {
        v->credit_time = b->credit_time;
        v->credit_miracle = b->credit_miracle;
        v->credit_flags = KO_CAROM;
    } else {
        v->credit_time = -1e9f; // someone else's knockout now
        v->credit_flags = 0;
    }
}

// A spot a dreidel can stand on: in from the edge, out of the Pot.
static vec3 on_the_board(const game_state *game, vec3 p) {
    const float limit = BOARD_HALF - 0.45f;
    p.x = clampf(p.x, -limit, limit);
    p.z = clampf(p.z, -limit, limit);
    float r = planar_length(p);
    float keep = POT_LIP + 0.4f;
    if (arena_has_pot(game) && r < keep) {
        p = r > 1e-3f ? vec3_scale(p, keep / r) : vec3_make(0.0f, 0.0f, keep);
    }
    p.y = 0.0f;
    return p;
}

// How far apart two dreidels' colliders would be, put down at these spots
// turned so (less than 0: how deep one would be in the other), and the way
// across from the first to the second (`normal`, may be null).
static float collider_contact(float size_a, vec3 at_a, b3Quat turn_a, float size_b, vec3 at_b,
                              b3Quat turn_b, vec3 *normal) {
    const b3HullData *ha = dreidels_hull(size_a);
    const b3HullData *hb = dreidels_hull(size_b);
    b3Transform ta = {to_b3(at_a), turn_a};
    b3Transform tb = {to_b3(at_b), turn_b};
    b3DistanceInput input = {
        .proxyA = {b3GetHullPoints(ha), ha->vertexCount, 0.0f},
        .proxyB = {b3GetHullPoints(hb), hb->vertexCount, 0.0f},
        .transform = b3InvMulTransforms(ta, tb),
        .useRadii = false,
    };
    b3SimplexCache cache = {0};
    b3DistanceOutput out = b3ShapeDistance(&input, &cache, nullptr, 0);
    if (out.distance > 0.0f) {
        if (normal != nullptr) {
            b3Vec3 w = b3RotateVector(turn_a, out.normal);
            *normal = vec3_make(w.x, w.y, w.z);
        }
        return out.distance;
    }
    b3LocalManifoldPoint points[8];
    b3LocalManifold manifold = {.points = points};
    b3SATCache sat = {0};
    b3CollideHulls(&manifold, 8, ha, hb, input.transform, &sat);
    float deepest = 0.0f;
    for (int k = 0; k < manifold.pointCount; ++k) {
        deepest = fminf(deepest, points[k].separation);
    }
    if (normal != nullptr) {
        b3Vec3 w = b3RotateVector(turn_a, manifold.normal);
        *normal = manifold.pointCount > 0 ? vec3_make(w.x, w.y, w.z) : direction_to(at_a, at_b);
    }
    return deepest;
}

static float collider_gap(float size_a, vec3 at_a, b3Quat turn_a, float size_b, vec3 at_b,
                          b3Quat turn_b) {
    return collider_contact(size_a, at_a, turn_a, size_b, at_b, turn_b, nullptr);
}

// The gap between two dreidels' colliders where they are now, and the way
// across it from the first.
static float body_contact(const game_state *game, int a, int b, vec3 *normal) {
    const dreidel *da = &game->dreidels[a];
    const dreidel *db = &game->dreidels[b];
    return collider_contact(da->size, dreidel_position(game, a), b3Body_GetRotation(da->body),
                            db->size, dreidel_position(game, b), b3Body_GetRotation(db->body),
                            normal);
}

// Whether two dreidels' colliders touch now, or will within this step at the
// speed they are closing: contact, not the rules' wider hit circle.
static bool touching(const game_state *game, int a, int b, float dt) {
    vec3 n;
    float gap = body_contact(game, a, b, &n);
    vec3 relative = vec3_sub(dreidel_velocity(game, a), dreidel_velocity(game, b));
    return gap <= 0.005f + fmaxf(0.0f, vec3_dot(relative, n)) * dt;
}

// A charged ram on the Splitter: two of it, flung apart across the hit.
static bool split(runtime_state *runtime, game_state *game, int who, vec3 away) {
    dreidel *d = &game->dreidels[who];
    dreidel *twin = &game->dreidels[TWIN];
    if (d->type != TYPE_SPLITTER || !twin->benched || game->phase != PHASE_PLAYING) {
        return false;
    }
    vec3 p = dreidel_position(game, who);
    // The halves are put down clear of each other and of everyone near (the
    // rammer above all): across the hit if there is room for that there, else
    // (at the edge, in a corner, with others about) whichever way leaves the
    // most, the half that was hit staying put if that is better.
    vec3 ahead = vec3_add(p, vec3_scale(away, 0.12f));
    float apart = DREIDEL_RADIUS + 0.01f;
    vec3 side = vec3_make(-away.z, 0.0f, away.x);
    b3Quat turn_a = b3Body_GetRotation(d->body);
    b3Quat turn_b = upright_rotation(twin->spin); // as place() puts it down
    vec3 a = p, b = p, split_axis = side;
    float best = -1e9f;
    for (int c = 0; c < 16; ++c) {
        float turn = (float)(c % 8) * 0.25f * MATH3D_PI;
        vec3 axis = vec3_make(side.x * cosf(turn) - side.z * sinf(turn), 0.0f,
                              side.x * sinf(turn) + side.z * cosf(turn));
        // (In a corner the board cuts one short: the other goes the whole way.)
        vec3 ca = c < 8 ? on_the_board(game, vec3_add(ahead, vec3_scale(axis, apart))) : p;
        vec3 cb = on_the_board(game, vec3_sub(ca, vec3_scale(axis, 2.0f * apart)));
        ca.y = p.y;
        cb.y = p.y;
        float room = collider_gap(d->size, ca, turn_a, twin->size, cb, turn_b);
        for (int o = 0; o < DREIDEL_COUNT; ++o) {
            const dreidel *other = &game->dreidels[o];
            if (o == who || o == TWIN || other->benched || other->mode != DREIDEL_ON_BOARD) {
                continue;
            }
            vec3 q = dreidel_position(game, o);
            b3Quat turn_o = b3Body_GetRotation(other->body);
            room = fminf(room, collider_gap(d->size, ca, turn_a, other->size, q, turn_o));
            room = fminf(room, collider_gap(twin->size, cb, turn_b, other->size, q, turn_o));
        }
        if (room > best + 0.005f) {
            best = room;
            a = ca;
            b = cb;
            split_axis = axis;
        }
        if (c == 0 && room >= 0.02f) {
            break; // across the hit, as it should be
        }
    }
    b3Body_SetTransform(d->body, to_b3(a), b3Body_GetRotation(d->body));
    dreidels_enter(runtime, game, TWIN, b, 0.0f);
    d->type = TYPE_TWIN;
    vec3 fling_a = vec3_normalize(vec3_add(split_axis, vec3_scale(away, 0.6f)));
    vec3 fling_b = vec3_normalize(vec3_sub(vec3_scale(away, 0.6f), split_axis));
    throw_dreidel(d, fling_a, SPLIT_SPEED, 0.35f);
    throw_dreidel(twin, fling_b, SPLIT_SPEED, 0.35f);
    twin->heading = d->heading;
    twin->spin = d->spin + 1.0f;
    twin->spin_rate = 4.0f;
    d->spin_rate = 4.0f;
    // Both halves are the player's to knock off.
    credit(game, who, PLAYER);
    credit(game, TWIN, PLAYER);
    game->night_left += 1;
    game->night_total += 1;
    game->pair_gap[who < TWIN ? who : TWIN][who < TWIN ? TWIN : who] = 0.5f;
    view_cue(runtime, game, GAME_CUE_SPLIT, 1.0f, vec3_make(p.x, 0.5f, p.z), 0.0f);
    round_changed(game);
    return true;
}

static void resolve_hit(runtime_state *runtime, game_state *game, int ia, int ib, vec3 n,
                        float drive_a, float drive_b) {
    dreidel *a = &game->dreidels[ia];
    dreidel *b = &game->dreidels[ib];
    float power_a = power_of(game, ia);
    float power_b = power_of(game, ib);

    bool a_wins = drive_a >= drive_b;
    if (power_a != power_b) {
        a_wins = power_a > power_b;
    }
    int winner = a_wins ? ia : ib;
    int loser = a_wins ? ib : ia;
    dreidel *w = a_wins ? a : b;
    dreidel *l = a_wins ? b : a;
    vec3 away = a_wins ? n : vec3_scale(n, -1.0f);
    bool ram = power_a > 0.0f || power_b > 0.0f;

    vec3 middle =
        vec3_scale(vec3_add(dreidel_position(game, ia), dreidel_position(game, ib)), 0.5f);
    middle.y = 0.5f;
    bool unmoved = false; // armour shrugged the ram off (for the sound)

    if (ram) {
        float level = w->dash_level;
        float launch = lerp(RAM_LAUNCH_TAP, RAM_LAUNCH_FULL, level);
        float stagger = lerp(RAM_STAGGER_TAP, RAM_STAGGER_FULL, level);
        bool full = unstoppable(game, winner);
        if (full) {
            launch = MIRACLE_LAUNCH;
            stagger = RAM_STAGGER_FULL;
            level = 1.0f;
        } else if (loser == PLAYER) {
            launch = RAMMED_LAUNCH * (w->type == TYPE_PRISM ? 1.15f : 1.0f);
            stagger = RAMMED_STAGGER;
        } else if (winner != PLAYER) {
            launch = BOT_RAM_LAUNCH;
        }
        bool armored = l->type == TYPE_HEAVY && !full && level < HEAVY_CHARGE;
        if (l->type == TYPE_HEAVY) {
            launch *= armored ? HEAVY_LAUNCH_SCALE : 0.85f;
            stagger *= armored ? 0.4f : 1.0f;
        } else if (l->type == TYPE_TWIN) {
            launch *= TWIN_LAUNCH_SCALE;
        } else if (l->type == TYPE_MINI) {
            launch *= MINI_LAUNCH_SCALE;
        } else if (bosses_is_boss(l)) {
            // A giant: shoved, not thrown (bosses.c).
            float take = bosses_take(runtime, game, loser, winner);
            launch *= take;
            stagger *= BOSS_STAGGER_SCALE;
            armored = take <= GOLDEN_TAKE; // a clang: the lip still holds it
        }
        if (loser == PLAYER && bosses_is_boss(w)) {
            launch *= 1.3f;
        }
        unmoved = armored;
        bool splits = winner == PLAYER && (full || level >= SPLIT_CHARGE) &&
                      split(runtime, game, loser, away);
        if (!splits) {
            bool attacking = is_charger(l) && (l->windup > 0.0f || l->dash_left > 0.0f);
            throw_dreidel(l, away, launch, stagger);
            l->rammed = !armored;
            if (!bosses_is_boss(l)) {
                l->dizzy = 0.0f; // (a boss's is its own: a broken spin-up leaves it dizzy)
            }
            if (attacking) {
                l->recover = l->ram_recover; // countering it buys room
            }
            if (loser == PLAYER) {
                cancel_charge(runtime, game, l);
            }
        }
        if (!splits) {
            credit(game, loser, winner); // before the winner's ram is ended below
        }
        if (!unstoppable(game, winner)) {
            // A ram ends where it lands, so it does not follow its victim off.
            bool was_charging = is_charger(w) && w->dash_left > 0.0f;
            b3Vec3 v = b3Body_GetLinearVelocity(w->body);
            b3Body_SetLinearVelocity(w->body, (b3Vec3){away.x * 0.6f, v.y, away.z * 0.6f});
            w->dash_left = 0.0f;
            if (was_charging) {
                w->dizzy = w->ram_dizzy;
                w->recover = w->ram_recover;
                if (loser == PLAYER) {
                    w->credit_time = -1e9f; // it got its hit: no bait
                }
            }
        }
        view_flash(game, loser, 1.0f);
        view_impact(runtime, game, middle, loser == PLAYER || winner == PLAYER ? 0.55f : 0.2f);
    } else if (loser == PLAYER &&
               (w->type == TYPE_BULLY || w->type == TYPE_HEAVY || bosses_is_boss(w))) {
        // A shove: no ram, but it takes the player's feet away for a moment,
        // and the player's feet do not stop at the edge.
        float speed = SHOVE_SPEED * (w->type == TYPE_HEAVY ? 1.15f : 1.0f);
        if (bosses_is_boss(w)) {
            speed = BOSS_SHOVE_SPEED;
            if (w->type == TYPE_BOSS + BOSS_GOLDEN) {
                speed *= 1.15f;
            } else if (w->type == TYPE_BOSS + BOSS_TOP) {
                speed *= 0.8f; // the first night's: learning
            }
            w->reel = 1.0f; // and it stands a moment: one shove, not a string of them
        }
        throw_dreidel(l, away, speed, SHOVE_STAGGER);
        cancel_charge(runtime, game, l);
        b3Vec3 v = b3Body_GetLinearVelocity(w->body);
        b3Body_SetLinearVelocity(w->body, (b3Vec3){v.x * 0.3f, v.y, v.z * 0.3f});
        w->shoving = 0.6f;
        view_flash(game, PLAYER, 0.6f);
        view_impact(runtime, game, middle, 0.3f);
        view_cue_sound(
            runtime, game, GAME_CUE_SHOVE, clampf(speed / 4.0f, 0.3f, 1.0f), middle, 1.0f,
            SOUND_MINE | (bosses_is_boss(w) ? SOUND_BOSS : 0) | (winner << SOUND_SLOT_SHIFT),
            w->size, l->size);
    } else {
        // Along the line between them only, and it never takes the player's
        // controls away: that reads as lag.
        float push = BUMP_BASE + BUMP_GAIN * fmaxf(drive_a, drive_b);
        if (l->type == TYPE_HEAVY) {
            push *= 0.3f;
        } else if (bosses_is_boss(l)) {
            push *= BOSS_PUSH_SCALE;
        } else if (w->type == TYPE_HEAVY) {
            push *= 1.5f;
        } else if (bosses_is_boss(w)) {
            push *= 1.6f;
        }
        vec3 lv = dreidel_velocity(game, loser);
        lv = vec3_add(lv, vec3_scale(away, fmaxf(0.0f, push - vec3_dot(lv, away))));
        b3Body_SetLinearVelocity(l->body, to_b3(lv));
        if (loser != PLAYER) {
            l->dash_left = 0.0f;
            l->stagger = fmaxf(l->stagger, BUMP_STAGGER);
        }
        if (winner != PLAYER) {
            b3Vec3 v = b3Body_GetLinearVelocity(w->body);
            b3Body_SetLinearVelocity(w->body, (b3Vec3){v.x * 0.3f, v.y, v.z * 0.3f});
        } else {
            // Keep steering; just stop pressing into it for this step.
            vec3 v = dreidel_velocity(game, winner);
            float into = fmaxf(0.0f, vec3_dot(v, away) - BUMP_BASE);
            vec3 eased = vec3_sub(v, vec3_scale(away, into));
            b3Body_SetLinearVelocity(w->body, to_b3(eased));
        }
    }

    int kind = HIT_BUMP;
    if (ram) {
        kind = loser == PLAYER ? HIT_TAKEN : (winner == PLAYER ? HIT_LANDED : HIT_RIVALS);
    }
    // How hard, for the sound: a ram by its charge and how fast they met, a
    // bump by how fast they met.
    float closing = drive_a + drive_b;
    float strength = clampf(closing / 6.0f, 0.08f, 0.7f);
    int flags = (ia == PLAYER || ib == PLAYER) ? SOUND_MINE : 0;
    flags |= (bosses_is_boss(a) || bosses_is_boss(b)) ? SOUND_BOSS : 0;
    if (ram) {
        bool full = unstoppable(game, winner);
        float level = full ? 1.0f : clampf(w->dash_level, 0.0f, 1.0f);
        strength =
            clampf(0.25f + 0.45f * level + 0.3f * clampf(closing / 10.0f, 0.0f, 1.0f), 0.0f, 1.0f);
        if (winner != PLAYER) {
            strength = fmaxf(strength, bosses_is_boss(w) ? 0.95f : 0.6f);
        }
        bool perfect = winner == PLAYER && w->dash_perfect;
        flags |= perfect ? SOUND_PERFECT : 0;
        flags |= full && winner == PLAYER && game->miracle > 0.0f ? SOUND_MIRACLE : 0;
        flags |= unmoved ? SOUND_ARMORED : 0; // a Heavy or a giant that did not budge
        if (perfect || (flags & SOUND_MIRACLE) != 0) {
            strength = fmaxf(strength, 0.95f);
        }
    }
    // For the bodies' sound: the physics, not only a strength (game.h).
    vec3 ndc = view_ndc(game, middle);
    const float more[9] = {middle.x, middle.y, middle.z,      (float)flags, w->size,
                           l->size,  closing,  (float)winner, (float)loser};
    runtime_send_cue_more(runtime, GAME_CUE_CLASH, strength, vec3_make(ndc.x, ndc.y, (float)kind),
                          more, 9);
}

// A ram ends against the one it already threw: what was going into it goes,
// the rest of it (sideways) stays.
static void ram_stopped(game_state *game, int who, vec3 toward) {
    dreidel *d = &game->dreidels[who];
    if (d->dash_left <= 0.0f) {
        return;
    }
    vec3 v = dreidel_velocity(game, who);
    float into = vec3_dot(v, toward);
    if (into > 0.0f) {
        b3Body_SetLinearVelocity(d->body, to_b3(vec3_sub(v, vec3_scale(toward, into))));
    }
    d->dash_left = 0.0f;
    if (is_charger(d)) {
        d->dizzy = d->ram_dizzy;
        d->recover = d->ram_recover;
    }
}

static void find_hits(runtime_state *runtime, game_state *game, float dt) {
    for (int i = 0; i < DREIDEL_COUNT; ++i) {
        game->dreidels[i].press_raw = 0.0f;
    }
    for (int ia = 0; ia < DREIDEL_COUNT; ++ia) {
        for (int ib = ia + 1; ib < DREIDEL_COUNT; ++ib) {
            float *gap = &game->pair_gap[ia][ib];
            *gap = fmaxf(0.0f, *gap - dt);
            const dreidel *a = &game->dreidels[ia];
            const dreidel *b = &game->dreidels[ib];
            if (a->benched || b->benched || a->mode != DREIDEL_ON_BOARD ||
                b->mode != DREIDEL_ON_BOARD || a->haul > 0.0f || b->haul > 0.0f) {
                continue; // (one brought back only shoves: Box3D's)
            }
            vec3 pa = dreidel_position(game, ia);
            vec3 pb = dreidel_position(game, ib);
            vec3 n = direction_to(pa, pb);
            float distance = planar_distance(pa, pb);
            float drive_a = fmaxf(0.0f, vec3_dot(dreidel_velocity(game, ia), n));
            float drive_b = fmaxf(0.0f, -vec3_dot(dreidel_velocity(game, ib), n));
            // A ram or Miracle Spin always lands, even from touching.
            bool power = a->dash_left > 0.0f || b->dash_left > 0.0f || unstoppable(game, ia);
            float closing = drive_a + drive_b;
            if (distance > dreidel_radius(a) + dreidel_radius(b) + HIT_REACH + closing * dt ||
                closing < HIT_MIN_CLOSING || planar_length(n) < 0.5f) {
                continue;
            }
            if (dreidels_protected(game, ia) || dreidels_protected(game, ib)) {
                continue; // spawn protection, a close-up: no hits (and no shoving: hold_off)
            }
            vec3 relative = vec3_sub(dreidel_velocity(game, ia), dreidel_velocity(game, ib));
            if (!power && vec3_dot(relative, n) < HIT_MIN_CLOSING) {
                continue; // following something is not running into it
            }
            // One hit per approach; but a bump never swallows the ram after it.
            if (*gap > 0.0f && (!power || a->rammed || b->rammed)) {
                // Still pressed together: for the sound, a rub, not more knocks.
                // A ram that runs on into one already thrown stops against it
                // when it gets there (as a ram ends where it lands), rather
                // than driving into it at full speed step after step. Not
                // Miracle Spin's: that carries on through a line of them.
                if ((drive_a > 0.0f || drive_b > 0.0f) && touching(game, ia, ib, dt)) {
                    if (drive_a > 0.0f && !unstoppable(game, ia)) {
                        ram_stopped(game, ia, n);
                    }
                    if (drive_b > 0.0f && !unstoppable(game, ib)) {
                        ram_stopped(game, ib, vec3_scale(n, -1.0f));
                    }
                }
                float press = clampf(closing / 1.5f, 0.0f, 1.0f);
                game->dreidels[ia].press_raw = fmaxf(game->dreidels[ia].press_raw, press);
                game->dreidels[ib].press_raw = fmaxf(game->dreidels[ib].press_raw, press);
                continue;
            }
            *gap = HIT_PAIR_GAP;
            resolve_hit(runtime, game, ia, ib, n, drive_a, drive_b);
        }
    }
}

// ── Falling ────────────────────────────────────────────────────────────────

// The tip is the only support: past the edge, or over the Pot, the locks come
// off.
static void start_falling(runtime_state *runtime, game_state *game, int i) {
    dreidel *d = &game->dreidels[i];
    vec3 p = dreidel_position(game, i);
    vec3 v = dreidel_velocity(game, i);
    bool pot = arena_has_pot(game) && planar_length(p) < POT_LIP;
    if (i == PLAYER) {
        game->player_thrown = d->stagger > 0.0f || d->rammed;
    }
    d->mode = DREIDEL_FALLING;
    d->in_pot = pot;
    d->timer = 0.0f;
    d->dash_left = 0.0f;
    d->dodge_left = 0.0f;
    d->windup = 0.0f;
    d->dizzy = 0.0f;
    d->lift = 0.0f;
    cancel_charge(runtime, game, d);
    lock_upright(d, false);
    vec3 out;
    float clear;
    if (pot) {
        // Into the Pot: toward its middle, and through the rim it would hang
        // on (a wide body over a narrow hole), down to the Pot's floor.
        float r = planar_length(p);
        out = r > 1e-3f ? vec3_scale(vec3_make(-p.x, 0.0f, -p.z), 1.0f / r)
                        : vec3_make(0.0f, 0.0f, -1.0f);
        clear = 1.6f;
        b3Filter filter = b3DefaultFilter();
        filter.categoryBits = CATEGORY_DREIDEL;
        filter.maskBits = CATEGORY_POT | CATEGORY_DREIDEL;
        b3Shape_SetFilter(d->shape, filter, true);
        b3Shape_SetFilter(d->handle, filter, true);
    } else {
        out = fabsf(p.x) > fabsf(p.z) ? vec3_make(p.x > 0.0f ? 1.0f : -1.0f, 0.0f, 0.0f)
                                      : vec3_make(0.0f, 0.0f, p.z > 0.0f ? 1.0f : -1.0f);
        clear = 1.4f; // enough to clear the lip
    }
    float outward = fmaxf(clear, vec3_dot(v, out));
    vec3 planar = vec3_make(v.x, 0.0f, v.z);
    planar = vec3_add(planar, vec3_scale(out, outward - vec3_dot(planar, out)));
    if (pot) {
        // Just enough to reach the middle as it drops.
        planar = vec3_scale(out, clampf(planar_length(p) * 3.0f, 0.6f, clear));
    }
    b3Body_SetLinearVelocity(d->body, (b3Vec3){planar.x, fminf(v.y, 0.0f), planar.z});
    // Roll over the edge, about the axis along it, still spinning: the body
    // keeps its turn about +y, and the view draws the body as it is.
    float roll = pot ? 3.0f : 5.0f;
    b3Vec3 w = b3Body_GetAngularVelocity(d->body);
    b3Body_SetAngularVelocity(d->body, (b3Vec3){out.z * roll, w.y, -out.x * roll});
    view_fell(runtime, game, i);
    view_cue_sound(runtime, game, GAME_CUE_EDGE, (float)i, p, pot ? 1.0f : 0.0f,
                   (i == PLAYER ? SOUND_MINE : 0) | (bosses_is_boss(d) ? SOUND_BOSS : 0), d->size,
                   clampf(planar_length(v) / 6.0f, 0.0f, 1.0f));
    if (i == PLAYER && game->miracle > 0.0f) {
        miracle_end(runtime, game); // falling cancels the power-up
    }
    if (i != PLAYER && round_knockout_is_big(game, i)) {
        view_cutin(runtime, game, CUTIN_KO, p, out);
    }
}

// Whether a rival off the board is gone for tonight or comes straight back.
static bool rivals_return(const game_state *game) {
    return game->phase == PHASE_TITLE || game->phase == PHASE_OVER;
}

// A giant that caught itself on the lip, or stepped onto the Pot, goes back
// to where it may stand: not in one jump, which would put it inside whoever is
// standing there (drawn inside it, until Box3D pushed them apart), but at a
// quick walk it cannot steer, which shoves whoever is in the way aside.
static constexpr float HAUL_SPEED = 6.0f;
static constexpr float HAUL_SECONDS = 0.3f; // the most it takes

// A catch at the lip is spent only once the giant is back on the board: a
// haul held up (by a bumper, say) for its whole time leaves the save unspent,
// and the next step catches it again; only after HAUL_MISSES of those in a row
// does it go over.
static constexpr int HAUL_MISSES = 4;

static void haul(dreidel *d, vec3 p, float dt) {
    d->haul = fmaxf(0.0f, d->haul - dt);
    vec3 to = vec3_sub(d->haul_to, p);
    to.y = 0.0f;
    float left = planar_length(to);
    // The last bit in one step, never past it.
    float step = 1.0f / (float)APP_STEP_HZ;
    bool there = left < 0.002f;
    float speed = there || d->haul <= 0.0f ? 0.0f : fminf(HAUL_SPEED, left / step);
    if (speed <= 0.0f) {
        d->haul = 0.0f;
        if (d->haul_saves) {
            d->haul_saves = false;
            if (there) {
                d->saves -= 1;
                d->haul_misses = 0;
            } else {
                d->haul_misses += 1;
            }
        }
    }
    vec3 v = left > 1e-6f ? vec3_scale(to, speed / left) : vec3_make(0.0f, 0.0f, 0.0f);
    // Level: past the lip, or over the hole, it has nothing under its tip.
    b3Body_SetLinearVelocity(d->body, (b3Vec3){v.x, 0.0f, v.z});
}

static void start_haul(dreidel *d, vec3 p, vec3 to) {
    d->haul = HAUL_SECONDS;
    d->haul_to = vec3_make(to.x, 0.0f, to.z);
    haul(d, p, 0.0f);
}

static void update_one(runtime_state *runtime, game_state *game, int i, float dt) {
    dreidel *d = &game->dreidels[i];
    if (d->benched) {
        return;
    }
    d->dash_cooldown = fmaxf(0.0f, d->dash_cooldown - dt);
    d->stagger = fmaxf(0.0f, d->stagger - dt);
    d->dodge_cooldown = fmaxf(0.0f, d->dodge_cooldown - dt);
    d->boost = fmaxf(0.0f, d->boost - dt);
    d->teeter = fmaxf(0.0f, d->teeter - dt);
    d->shoving = fmaxf(0.0f, d->shoving - dt);
    if (d->invulnerable > 0.0f) {
        d->invulnerable -= dt;
        if (d->invulnerable <= 0.0f) {
            d->invulnerable = 0.0f;
        }
    }
    vec3 p = dreidel_position(game, i);
    d->held_off = false;

    switch (d->mode) {
    case DREIDEL_ON_BOARD:
        if (d->haul > 0.0f) {
            haul(d, p, dt);
            break; // it does not fall, or steer, while it is brought back
        }
        if (bosses_is_boss(d) && !thrown(d) && d->stagger <= 0.0f && arena_over_pot(game, p)) {
            // Only a throw puts a giant in the Pot: stepping in, it is set on the rim.
            float r = planar_length(p);
            vec3 out = r > 1e-3f ? vec3_scale(p, 1.0f / r) : vec3_make(0.0f, 0.0f, 1.0f);
            start_haul(d, p, vec3_scale(out, POT_RADIUS + 0.05f + pot_clearance(d)));
            break;
        }
        if (d->saves > 0 && d->haul_misses < HAUL_MISSES && edge_distance(p) < -0.02f &&
            p.y > -0.05f) {
            // A boss catches itself on the lip, once: the next ram finishes it.
            // (The save is spent when it is back: haul.)
            bool again = d->haul_misses > 0;
            const float keep = BOARD_HALF - 0.1f;
            vec3 back = vec3_make(clampf(p.x, -keep, keep), 0.0f, clampf(p.z, -keep, keep));
            start_haul(d, p, back);
            d->haul_saves = true;
            if (again) {
                break; // the same catch, still being made: no second cue
            }
            d->stagger = 0.0f;
            d->rammed = false;
            d->dash_left = 0.0f;
            d->dodge_left = 0.0f;
            d->windup = 0.0f;
            d->spin_up = 0.0f;
            d->hatch = 0.0f;
            d->reel = 0.0f;
            d->teeter = TEETER_SECONDS;
            d->dizzy = TEETER_SECONDS;
            view_flash(game, i, 1.0f);
            view_cue_sound(runtime, game, GAME_CUE_BOSS, (float)BOSS_CUE_TEETER, back,
                           (float)d->type, SOUND_BOSS, d->size, 0.0f);
            break;
        }
        if (edge_distance(p) < -0.02f || p.y < -0.05f || arena_over_pot(game, p)) {
            start_falling(runtime, game, i);
            break;
        }
        try_dash(runtime, game, i, dt);
        find_hands_off(game, i, dt);
        steer(game, i, dt);
        hold_off(runtime, game, i, dt);
        hands_off_count = 0;
        if (i == PLAYER && view_closeup_holds_player(game)) {
            // Out of sight in a close-up: neither a throw (a boss's landing
            // thump) nor the keys take the player over the lip or into the Pot.
            hold_at_lip(game, d);
        }
        // But not against another dreidel's push (a giant's cone coming down
        // over a little one, a boss dropping in on the player): taken away
        // each step, it would sink one into the other.
        if (!d->dropping && !leaned_on(game, d)) {
            stay_down(d);
        }
        break;
    case DREIDEL_FALLING: {
        d->timer += dt;
        // The tip swings up as it tumbles: the body's middle says it is down.
        float middle = b3Body_GetWorldCenter(d->body).y;
        if (p.y < KO_HEIGHT || middle < KO_HEIGHT + 0.2f || d->timer > 1.2f) {
            d->mode = DREIDEL_OUT;
            d->timer = 0.0f;
            round_knocked_out(runtime, game, i);
        }
        break;
    }
    case DREIDEL_OUT:
        d->timer += dt;
        if (i == PLAYER) {
            // The player's last fall is the end of the run.
            if (game->phase == PHASE_OVER && game->lives <= 0) {
                if (!d->resting && d->timer > 3.0f) {
                    b3Body_Disable(d->body); // or it falls for as long as the results are up
                    d->resting = true;
                }
                break;
            }
            if (d->timer > PLAYER_RESPAWN_SECONDS) {
                place(runtime, game, i, dreidels_free_spot(game, i), INVULNERABLE_SECONDS);
                view_cue(runtime, game, GAME_CUE_RESPAWN, (float)i, dreidel_position(game, i),
                         0.0f);
            }
            break;
        }
        if (d->timer > BOT_RESPAWN_SECONDS) {
            // (A rival lost in a countdown did not count: it comes back.)
            bool back =
                (rivals_return(game) && i < 4) || (game->phase == PHASE_COUNTDOWN && i < TWIN);
            if (back) {
                place(runtime, game, i, dreidels_free_spot(game, i), INVULNERABLE_SECONDS);
                view_cue(runtime, game, GAME_CUE_RESPAWN, (float)i, dreidel_position(game, i),
                         0.0f);
            } else {
                dreidels_bench(runtime, game, i); // tonight's queue decides who comes next
            }
        }
        break;
    }
}

// The spin is the body's own turn about +y: set here before each step, at
// the rate the view works out (charge, windup, ...), so the box the physics
// collides is the one drawn (the view reads the angle back from the body).
static void drive_spin(game_state *game) {
    for (int i = 0; i < DREIDEL_COUNT; ++i) {
        dreidel *d = &game->dreidels[i];
        if (d->benched || d->resting || d->mode != DREIDEL_ON_BOARD) {
            continue;
        }
        // Against one out of the shoving it holds still, its turn locked too: a
        // box turning against another (by its spin, or by a corner slipping on
        // a corner) pushes it away as surely as a shove would. (Box3D does
        // nothing when the flag is as it was.)
        b3Body_SetFixedRotation(d->body, d->held_off);
        float rate = d->held_off ? 0.0f : d->spin_rate;
        b3Body_SetAngularVelocity(d->body, (b3Vec3){0.0f, rate, 0.0f});
    }
}

void dreidels_update(runtime_state *runtime, game_state *game, float dt) {
    for (int i = 0; i < DREIDEL_COUNT; ++i) {
        update_one(runtime, game, i, dt);
    }
    drive_spin(game);
    arena_touch(runtime, game, dt);
    // In the countdown too: without hits the solver lets a held key
    // bulldoze a rival off the board before GO. (Where there are no hits on
    // purpose, spawn protection and a giant being hauled, hold_off keeps the
    // two from shoving each other instead.)
    find_hits(runtime, game, dt);
}
