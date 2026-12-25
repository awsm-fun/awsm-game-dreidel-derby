// YOUR GAME: start here
//
// arena.c — the table. Two boards share the footprint: Classic, flat, and
// Derby, with the Pot, a hole in the middle. On Derby the scene's obstacle kit
// can rise out of the board between nights:
//
//   the Pot      a rival rammed into it is out, and pays what the rivals have
//                stolen. You fall in as easily as off an edge.
//   bumpers      four posts that kick whatever touches them. A rival YOU rammed
//                into one is thrown like a rammed one, so bank shots work; a
//                rival that only wanders into one (or that one sweeps) is
//                nudged, away from the nearest edge, and keeps its footing
//                (2026-12-04: free knockouts made the bumper nights easier). They move
//                (2026-12-04: fixed posts were dull): with no ramps up they
//                ride a carousel round the Pot that surges and eases, its
//                ring breathing in and out; with the ramps up, the two
//                corner posts stay put (they are the ramps' hubs) and the
//                other two shuttle side to side. A moving post kicks with
//                its own speed added.
//   walls        toy blocks guarding the middle of the left and right edges.
//   ramps        banked curves round two corners: a slingshot.
//
// The bumpers and the walls are Box3D statics; the bumpers' kick and the
// ramps' bank are rules applied here, before the step (as dreidels.c does
// hits).

#include "game/internal.h"

#include "runtime/bridge.h"

static const char *const CLASSIC_NODE = "arena_classic";
static const char *const DERBY_NODE = "arena_derby";
static const char *const POT_GELT_NODE = "arena_derby/pot/pot_gelt";

static const char *const BUMPER_NODE[BUMPER_COUNT] = {
    "arena_derby/bumper_n",
    "arena_derby/bumper_s",
    "arena_derby/bumper_nw",
    "arena_derby/bumper_se",
};
static const vec3 BUMPER_AT[BUMPER_COUNT] = {
    {0.0f, 0.0f, -1.6f},
    {0.0f, 0.0f, 1.6f},
    {-1.25f, 0.0f, -1.25f},
    {1.25f, 0.0f, 1.25f},
};
static const float BUMPER_YAW[BUMPER_COUNT] = {0.0f, 180.0f, 0.0f, 180.0f};

static const char *const WALL_NODE[WALL_COUNT] = {"arena_derby/wall_w", "arena_derby/wall_e"};
static const vec3 WALL_AT[WALL_COUNT] = {{-2.2f, 0.0f, 0.0f}, {2.2f, 0.0f, 0.0f}};
static const float WALL_YAW[WALL_COUNT] = {90.0f, 270.0f};
static constexpr float WALL_HALF_X = 0.21f; // three blocks of 0.40, 1.27 long
static constexpr float WALL_HALF_Z = 0.64f;
static constexpr float WALL_HEIGHT = 0.40f;

// The bumpers' motion (see the top). The carousel: a ring about the Pot,
// spaced a quarter turn apart, turning at ORBIT_SPIN ± ORBIT_SURGE rad/s over
// ORBIT_SURGE_SECONDS (never quite backwards), its radius breathing by
// ORBIT_BREATHE, the two pairs out of step. Kept clear of the Pot's lip and a
// dreidel's width from the edge. The shuttle: the north and south posts slide
// along x by SHUTTLE_REACH, clear of the corner posts.
static constexpr float ORBIT_RADIUS = 1.62f;
static constexpr float ORBIT_BREATHE = 0.13f;
static constexpr float ORBIT_BREATHE_RATE = 0.7f; // rad/s
static constexpr float ORBIT_SPIN = 0.32f;
static constexpr float ORBIT_SURGE = 0.3f;
static constexpr float ORBIT_SURGE_SECONDS = 11.0f;
static const float ORBIT_SLOT[BUMPER_COUNT] = {-0.5f * MATH3D_PI, 0.5f * MATH3D_PI, MATH3D_PI,
                                               0.0f};
static constexpr float SHUTTLE_REACH = 0.72f;
static constexpr float SHUTTLE_RATE = 1.05f; // rad/s
// However the plan changes (a night's kit rising), a post never moves faster
// than this getting to its new path.
static constexpr float BUMPER_MAX_SPEED = 2.2f;
// A rival that wanders into a post (or is swept by one) is pushed off it at
// this speed, keeping its footing: the bumpers are for bank shots, not free
// knockouts.
static constexpr float BUMPER_NUDGE = 1.6f;

// A ramp's corner is its bumper's; it banks round the quadrant toward the
// board's corner (+1 / -1: which way x and z run from the centre).
static const char *const RAMP_NODE[RAMP_COUNT] = {"arena_derby/ramp_nw", "arena_derby/ramp_se"};
static const vec3 RAMP_AT[RAMP_COUNT] = {{-1.25f, 0.0f, -1.25f}, {1.25f, 0.0f, 1.25f}};
static const float RAMP_YAW[RAMP_COUNT] = {180.0f, 0.0f};
static const float RAMP_SIDE[RAMP_COUNT] = {-1.0f, 1.0f};

// Where a sunk piece waits, under the board.
static const float SUNK_Y[4] = {0.0f, -0.45f, -0.45f, -0.32f};

enum { RISE_POT = 0, RISE_BUMPERS = 1, RISE_WALLS = 2, RISE_RAMPS = 3 };

static float degrees(float d) {
    return d * MATH3D_PI / 180.0f;
}

vec3 arena_pot_center(void) {
    return vec3_make(0.0f, 0.0f, 0.0f);
}

bool arena_has_pot(const game_state *game) {
    return (game->arena.features & FEATURE_POT) != 0;
}

// ── Building ───────────────────────────────────────────────────────────────

static b3ShapeDef world_shape(uintptr_t role, float friction) {
    b3ShapeDef def = b3DefaultShapeDef();
    def.baseMaterial.friction = friction;
    def.baseMaterial.restitution = 0.0f;
    def.userData = (void *)role;
    def.filter.categoryBits = CATEGORY_WORLD;
    def.filter.maskBits = CATEGORY_WORLD | CATEGORY_DREIDEL;
    return def;
}

static b3BodyId static_body(runtime_state *runtime, vec3 at, float yaw) {
    b3BodyDef def = b3DefaultBodyDef();
    def.type = b3_staticBody;
    def.position = to_b3(at);
    quat q = yaw_rotation(yaw);
    def.rotation = (b3Quat){{q.x, q.y, q.z}, q.w};
    return b3CreateBody(runtime_world(runtime), &def);
}

// A post that moves: it pushes dreidels as it goes (arena_update sets its
// velocity each step).
static b3BodyId kinematic_body(runtime_state *runtime, vec3 at) {
    b3BodyDef def = b3DefaultBodyDef();
    def.type = b3_kinematicBody;
    def.position = to_b3(at);
    return b3CreateBody(runtime_world(runtime), &def);
}

static b3HullData *box_hull(vec3 lo, vec3 hi) {
    b3Vec3 p[8];
    for (int i = 0; i < 8; ++i) {
        p[i] = (b3Vec3){(i & 1) ? hi.x : lo.x, (i & 2) ? hi.y : lo.y, (i & 4) ? hi.z : lo.z};
    }
    return b3CreateHull(p, 8, 8);
}

// The Derby board's top: a frame of four slabs round a square, and wedges
// filling the square down to the Pot's hole. Built once for the process.
enum { WEDGES = 16, DERBY_PIECES = 4 + WEDGES + 1 };
static b3HullData *derby_hulls[DERBY_PIECES];

static void make_derby_hulls(void) {
    if (derby_hulls[0] != nullptr) {
        return;
    }
    const float h = 0.9f; // the square the wedges fill
    const float top = 0.0f;
    const float bottom = TABLE_TOP;
    int n = 0;
    derby_hulls[n++] =
        box_hull(vec3_make(-BOARD_HALF, bottom, -BOARD_HALF), vec3_make(BOARD_HALF, top, -h));
    derby_hulls[n++] =
        box_hull(vec3_make(-BOARD_HALF, bottom, h), vec3_make(BOARD_HALF, top, BOARD_HALF));
    derby_hulls[n++] = box_hull(vec3_make(-BOARD_HALF, bottom, -h), vec3_make(-h, top, h));
    derby_hulls[n++] = box_hull(vec3_make(h, bottom, -h), vec3_make(BOARD_HALF, top, h));
    for (int w = 0; w < WEDGES; ++w) {
        b3Vec3 p[8];
        int k = 0;
        for (int e = 0; e < 2; ++e) {
            float a = (float)(w + e) * 2.0f * MATH3D_PI / (float)WEDGES;
            float c = cosf(a);
            float s = sinf(a);
            // Out along the ray to the square's side.
            float reach = h / fmaxf(fabsf(c), fabsf(s));
            for (int y = 0; y < 2; ++y) {
                float yy = y ? top : bottom;
                p[k++] = (b3Vec3){POT_RADIUS * c, yy, POT_RADIUS * s};
                p[k++] = (b3Vec3){reach * c, yy, reach * s};
            }
        }
        derby_hulls[n++] = b3CreateHull(p, 8, 8);
    }
    // The Pot's floor, under the hole.
    derby_hulls[n++] =
        box_hull(vec3_make(-0.7f, POT_FLOOR - 0.2f, -0.7f), vec3_make(0.7f, POT_FLOOR, 0.7f));
}

static b3HullData *bumper_hull;
static b3HullData *wall_hull;

void arena_build(runtime_state *runtime, game_state *game) {
    arena_state *a = &game->arena;

    // The classic board and the dining table are the runtime's statics.
    runtime_collider board = {
        .shape = BRIDGE_SHAPE_BOX,
        .dims = {BOARD_HALF, 0.4f, BOARD_HALF},
        .position = vec3_make(0.0f, -0.4f, 0.0f),
        .rotation = quat_identity(),
    };
    b3ShapeDef board_def = world_shape(ROLE_BOARD, 0.0f);
    a->classic = runtime_create_collider_body(runtime, &board, &board_def);
    runtime_collider table = {
        .shape = BRIDGE_SHAPE_BOX,
        .dims = {14.0f, 0.2f, 9.0f},
        .position = vec3_make(0.0f, TABLE_TOP - 0.2f, 0.0f),
        .rotation = quat_identity(),
    };
    b3ShapeDef table_def = world_shape(ROLE_TABLE, 0.6f);
    (void)runtime_create_collider_body(runtime, &table, &table_def);

    make_derby_hulls();
    a->derby = static_body(runtime, vec3_make(0.0f, 0.0f, 0.0f), 0.0f);
    b3ShapeDef derby_def = world_shape(ROLE_BOARD, 0.0f);
    for (int i = 0; i + 1 < DERBY_PIECES; ++i) {
        b3CreateHullShape(a->derby, &derby_def, derby_hulls[i]);
    }
    b3ShapeDef floor_def = world_shape(ROLE_BOARD, 0.6f);
    floor_def.filter.categoryBits = CATEGORY_POT;
    floor_def.filter.maskBits = CATEGORY_DREIDEL;
    b3CreateHullShape(a->derby, &floor_def, derby_hulls[DERBY_PIECES - 1]);
    b3Body_Disable(a->derby);

    if (bumper_hull == nullptr) {
        enum { SIDES = 12 };
        b3Vec3 p[2 * SIDES];
        for (int s = 0; s < SIDES; ++s) {
            float t = (float)s * 2.0f * MATH3D_PI / (float)SIDES;
            for (int y = 0; y < 2; ++y) {
                p[2 * s + y] = (b3Vec3){BUMPER_RADIUS * cosf(t), y ? BUMPER_HEIGHT : -0.2f,
                                        BUMPER_RADIUS * sinf(t)};
            }
        }
        bumper_hull = b3CreateHull(p, 2 * SIDES, 2 * SIDES);
        wall_hull = box_hull(vec3_make(-WALL_HALF_X, -0.2f, -WALL_HALF_Z),
                             vec3_make(WALL_HALF_X, WALL_HEIGHT, WALL_HALF_Z));
    }
    b3ShapeDef post_def = world_shape(ROLE_FEATURE, 0.0f);
    for (int i = 0; i < BUMPER_COUNT; ++i) {
        a->bumpers[i] = kinematic_body(runtime, BUMPER_AT[i]);
        a->bumper_at[i] = BUMPER_AT[i];
        a->bumper_vel[i] = vec3_make(0.0f, 0.0f, 0.0f);
        b3CreateHullShape(a->bumpers[i], &post_def, bumper_hull);
        b3Body_Disable(a->bumpers[i]);
    }
    for (int i = 0; i < WALL_COUNT; ++i) {
        // The hull is built along z already: no turn.
        a->walls[i] = static_body(runtime, WALL_AT[i], 0.0f);
        b3CreateHullShape(a->walls[i], &post_def, wall_hull);
        b3Body_Disable(a->walls[i]);
    }
    a->features = 0;
    a->board_shown = 0;
    a->pieces_shown = 0;
    a->bumper_clock = 0.0f;
    a->orbit_angle = 0.0f;
    for (int k = 0; k < 4; ++k) {
        a->rise[k] = 0.0f;
    }
}

void arena_destroy(game_state *game) {
    arena_state *a = &game->arena;
    b3BodyId *mine[] = {&a->derby,      &a->bumpers[0], &a->bumpers[1], &a->bumpers[2],
                        &a->bumpers[3], &a->walls[0],   &a->walls[1]};
    for (size_t i = 0; i < sizeof mine / sizeof mine[0]; ++i) {
        if (B3_IS_NON_NULL(*mine[i]) && b3Body_IsValid(*mine[i])) {
            b3DestroyBody(*mine[i]);
        }
        *mine[i] = b3_nullBodyId;
    }
    a->classic = b3_nullBodyId; // the runtime's
}

// A piece sunk all the way waits under the board, where nothing sees it: it is
// not drawn at all then (2026-12-04: on night 3 the sunk walls, bumpers and
// ramps were 32 of the meshes drawn, and in the key light's shadow map too;
// the walls never rise). Shown again the step it starts to rise. Only on the
// Derby board: showing a piece while its board is hidden would draw it.
static const uint32_t PIECES = (1u << RISE_BUMPERS) | (1u << RISE_WALLS) | (1u << RISE_RAMPS);

static void show_pieces(runtime_state *runtime, arena_state *a) {
    if (a->board_shown == 0) {
        return;
    }
    uint32_t want = 0;
    for (int k = RISE_BUMPERS; k <= RISE_RAMPS; ++k) {
        want |= a->rise[k] > 0.0f ? 1u << k : 0u;
    }
    uint32_t changed = (want ^ a->pieces_shown) & PIECES;
    if (changed & (1u << RISE_BUMPERS)) {
        for (int i = 0; i < BUMPER_COUNT; ++i) {
            runtime_set_visible(runtime, BUMPER_NODE[i], (want & (1u << RISE_BUMPERS)) != 0);
        }
    }
    if (changed & (1u << RISE_WALLS)) {
        for (int i = 0; i < WALL_COUNT; ++i) {
            runtime_set_visible(runtime, WALL_NODE[i], (want & (1u << RISE_WALLS)) != 0);
        }
    }
    if (changed & (1u << RISE_RAMPS)) {
        for (int i = 0; i < RAMP_COUNT; ++i) {
            runtime_set_visible(runtime, RAMP_NODE[i], (want & (1u << RISE_RAMPS)) != 0);
        }
    }
    a->pieces_shown = want;
}

static void pose_features(runtime_state *runtime, game_state *game, bool teleport) {
    arena_state *a = &game->arena;
    show_pieces(runtime, a);
    for (int i = 0; i < BUMPER_COUNT; ++i) {
        float t = a->rise[RISE_BUMPERS];
        float pop = a->bumper_pop[i];
        vec3 p = a->bumper_at[i];
        p.y = SUNK_Y[RISE_BUMPERS] * (1.0f - t) + 0.05f * pop * (1.0f - pop) * 4.0f;
        runtime_set_pose(runtime, SLOT_BUMPER + (uint32_t)i, p,
                         yaw_rotation(degrees(BUMPER_YAW[i])), teleport);
    }
    for (int i = 0; i < WALL_COUNT; ++i) {
        vec3 p = WALL_AT[i];
        p.y = SUNK_Y[RISE_WALLS] * (1.0f - a->rise[RISE_WALLS]);
        runtime_set_pose(runtime, SLOT_WALL + (uint32_t)i, p, yaw_rotation(degrees(WALL_YAW[i])),
                         teleport);
    }
    for (int i = 0; i < RAMP_COUNT; ++i) {
        vec3 p = RAMP_AT[i];
        p.y = SUNK_Y[RISE_RAMPS] * (1.0f - a->rise[RISE_RAMPS]);
        runtime_set_pose(runtime, SLOT_RAMP + (uint32_t)i, p, yaw_rotation(degrees(RAMP_YAW[i])),
                         teleport);
    }
}

void arena_bind(runtime_state *runtime, game_state *game) {
    for (int i = 0; i < BUMPER_COUNT; ++i) {
        runtime_bind_node(runtime, SLOT_BUMPER + (uint32_t)i, BUMPER_NODE[i], BUMPER_AT[i],
                          yaw_rotation(degrees(BUMPER_YAW[i])));
    }
    for (int i = 0; i < WALL_COUNT; ++i) {
        runtime_bind_node(runtime, SLOT_WALL + (uint32_t)i, WALL_NODE[i], WALL_AT[i],
                          yaw_rotation(degrees(WALL_YAW[i])));
    }
    for (int i = 0; i < RAMP_COUNT; ++i) {
        runtime_bind_node(runtime, SLOT_RAMP + (uint32_t)i, RAMP_NODE[i], RAMP_AT[i],
                          yaw_rotation(degrees(RAMP_YAW[i])));
    }
    runtime_set_visible(runtime, DERBY_NODE, false);
    runtime_set_visible(runtime, CLASSIC_NODE, true);
    runtime_set_visible(runtime, POT_GELT_NODE, false);
    game->arena.board_shown = 0;
    game->arena.pieces_shown = 0;
    game->pot_sent = -2.0f;
    pose_features(runtime, game, true);
}

// ── Changing the table ─────────────────────────────────────────────────────

static void enable(b3BodyId body, bool on) {
    if (B3_IS_NULL(body) || !b3Body_IsValid(body)) {
        return;
    }
    if (on && !b3Body_IsEnabled(body)) {
        b3Body_Enable(body);
    } else if (!on && b3Body_IsEnabled(body)) {
        b3Body_Disable(body);
    }
}

void arena_set(runtime_state *runtime, game_state *game, uint32_t features, bool instant) {
    arena_state *a = &game->arena;
    if (features != 0) {
        features |= FEATURE_POT; // the kit only stands on the Derby board
    }
    a->features = features;
    bool derby = (features & FEATURE_POT) != 0;
    enable(a->classic, !derby);
    enable(a->derby, derby);
    if (a->board_shown != (derby ? FEATURE_POT : 0u)) {
        a->board_shown = derby ? FEATURE_POT : 0u;
        runtime_set_visible(runtime, CLASSIC_NODE, !derby);
        runtime_set_visible(runtime, DERBY_NODE, derby);
        runtime_set_visible(runtime, POT_GELT_NODE, false); // gelt is gone
        // Showing the board showed every piece on it, sunk or not.
        a->pieces_shown = derby ? PIECES : 0u;
        show_pieces(runtime, a);
    }
    // Solid from the moment they start up; gone from the moment they go down.
    for (int i = 0; i < BUMPER_COUNT; ++i) {
        enable(a->bumpers[i], (features & FEATURE_BUMPERS) != 0);
    }
    for (int i = 0; i < WALL_COUNT; ++i) {
        enable(a->walls[i], (features & FEATURE_WALLS) != 0);
    }
    if (instant) {
        for (int k = 0; k < 4; ++k) {
            a->rise[k] = (features & (1u << k)) != 0 ? 1.0f : 0.0f;
        }
        pose_features(runtime, game, true);
    }
}

// Where post `i` belongs now (see the top).
static vec3 bumper_path(const arena_state *a, int i) {
    if ((a->features & (FEATURE_RAMPS | FEATURE_WALLS)) != 0) {
        if (i == 0 || i == 1) {
            float phase = i == 0 ? 0.0f : MATH3D_PI;
            float x = SHUTTLE_REACH * sinf(a->bumper_clock * SHUTTLE_RATE + phase);
            return vec3_make(x, 0.0f, BUMPER_AT[i].z);
        }
        return BUMPER_AT[i];
    }
    float pair = i < 2 ? 0.0f : MATH3D_PI;
    float r = ORBIT_RADIUS + ORBIT_BREATHE * sinf(a->bumper_clock * ORBIT_BREATHE_RATE + pair);
    float t = a->orbit_angle + ORBIT_SLOT[i];
    return vec3_make(r * cosf(t), 0.0f, r * sinf(t));
}

// Moves the posts along their paths: kinematic bodies, so they push what
// they meet. Sunk ones are simply put where they belong.
static void move_bumpers(arena_state *a, float dt) {
    if (dt <= 0.0f) {
        return;
    }
    a->bumper_clock += dt;
    float surge = sinf(a->bumper_clock * 2.0f * MATH3D_PI / ORBIT_SURGE_SECONDS);
    a->orbit_angle =
        fmodf(a->orbit_angle + (ORBIT_SPIN + ORBIT_SURGE * surge) * dt, 2.0f * MATH3D_PI);
    bool up = a->rise[RISE_BUMPERS] > 0.0f;
    for (int i = 0; i < BUMPER_COUNT; ++i) {
        vec3 goal = bumper_path(a, i);
        vec3 from = a->bumper_at[i];
        vec3 next = goal;
        if (up) {
            vec3 step = vec3_sub(goal, from);
            float length = planar_length(step);
            float most = BUMPER_MAX_SPEED * dt;
            if (length > most) {
                next = vec3_add(from, vec3_scale(step, most / length));
            }
        }
        a->bumper_vel[i] = up ? vec3_scale(vec3_sub(next, from), 1.0f / dt) : vec3_make(0, 0, 0);
        a->bumper_at[i] = next;
        b3BodyId body = a->bumpers[i];
        if (B3_IS_NULL(body) || !b3Body_IsValid(body)) {
            continue;
        }
        if (b3Body_IsEnabled(body) && up) {
            // Driven by velocity toward where it should be after the step,
            // from where the body really is (so it never drifts).
            vec3 at = from_b3(b3Body_GetPosition(body));
            vec3 v = vec3_scale(vec3_sub(next, at), 1.0f / dt);
            v.y = 0.0f;
            b3Body_SetLinearVelocity(body, to_b3(v));
        } else {
            b3Body_SetLinearVelocity(body, (b3Vec3){0.0f, 0.0f, 0.0f});
            b3Body_SetTransform(body, to_b3(next), b3Quat_identity);
        }
    }
}

void arena_update(runtime_state *runtime, game_state *game, float dt) {
    arena_state *a = &game->arena;
    for (int k = 1; k < 4; ++k) {
        float goal = (a->features & (1u << k)) != 0 ? 1.0f : 0.0f;
        float step = dt / FEATURE_RISE_SECONDS;
        a->rise[k] = clampf(goal, a->rise[k] - step, a->rise[k] + step);
    }
    for (int i = 0; i < BUMPER_COUNT; ++i) {
        a->bumper_pop[i] = fmaxf(0.0f, a->bumper_pop[i] - dt * 5.0f);
    }
    move_bumpers(a, dt);
    if (a->board_shown != 0) {
        pose_features(runtime, game, false);
    }

    // The Pot: where it is on screen, for its label.
    float pot = arena_has_pot(game) ? 0.0f : -1.0f;
    // Said again now and then (a cue can be lost while the page stalls), and
    // often in the close camera, where the Pot moves on screen.
    uint32_t every = game->camera_mode == 1 ? 4u : 48u;
    bool moved = runtime_current_step(runtime) % every == 0u;
    if (pot != game->pot_sent || moved) {
        game->pot_sent = pot;
        view_cue(runtime, game, GAME_CUE_POT, pot, vec3_make(0.0f, 0.05f, 0.0f), 0.0f);
    }
}

// ── Questions ──────────────────────────────────────────────────────────────

bool arena_over_pot(const game_state *game, vec3 p) {
    return arena_has_pot(game) && planar_length(p) < POT_RADIUS - 0.02f;
}

float arena_danger_distance(const game_state *game, vec3 p) {
    float d = edge_distance(p);
    if (arena_has_pot(game)) {
        d = fminf(d, planar_length(p) - POT_LIP);
    }
    return d;
}

bool arena_spot_free(const game_state *game, vec3 p, float margin) {
    uint32_t f = game->arena.features;
    if ((f & FEATURE_POT) && planar_length(p) < 0.97f + margin) {
        return false;
    }
    if (f & FEATURE_BUMPERS) {
        for (int i = 0; i < BUMPER_COUNT; ++i) {
            if (planar_distance(p, game->arena.bumper_at[i]) < 0.55f + margin) {
                return false;
            }
        }
    }
    if (f & FEATURE_RAMPS) {
        for (int i = 0; i < RAMP_COUNT; ++i) {
            float dx = (p.x - RAMP_AT[i].x) * RAMP_SIDE[i];
            float dz = (p.z - RAMP_AT[i].z) * RAMP_SIDE[i];
            float r = hypotf(dx, dz);
            if (dx > -0.15f - margin && dz > -0.15f - margin && r > 0.78f - margin &&
                r < 1.75f + margin) {
                return false;
            }
        }
    }
    if (f & FEATURE_WALLS) {
        for (int i = 0; i < WALL_COUNT; ++i) {
            float cx = WALL_AT[i].x * 1.02f;
            if (fabsf(p.x - cx) < 0.52f + margin && fabsf(p.z + 0.12f) < 1.02f + margin) {
                return false;
            }
        }
    }
    return true;
}

vec3 arena_steer_clear(const game_state *game, vec3 p, vec3 wish) {
    uint32_t f = game->arena.features;
    vec3 out = wish;
    if (f & FEATURE_POT) {
        float r = planar_length(p);
        if (r < BOT_POT_SHY) {
            float w = clampf((BOT_POT_SHY - r) / (BOT_POT_SHY - POT_LIP), 0.0f, 1.0f);
            vec3 away = r > 1e-3f ? vec3_scale(vec3_make(p.x, 0.0f, p.z), 1.0f / r)
                                  : vec3_make(0.0f, 0.0f, 1.0f);
            // Only the part of the wish that heads in is turned.
            float in = -vec3_dot(out, away);
            if (in > 0.0f) {
                out = vec3_add(out, vec3_scale(away, in * w));
            }
            out = vec3_add(out, vec3_scale(away, 0.6f * w));
        }
    }
    if (f & FEATURE_BUMPERS) {
        for (int i = 0; i < BUMPER_COUNT; ++i) {
            float d = planar_distance(p, game->arena.bumper_at[i]);
            if (d < 0.85f) {
                vec3 away = direction_to(game->arena.bumper_at[i], p);
                float in = -vec3_dot(out, away);
                if (in > 0.0f) {
                    out = vec3_add(out, vec3_scale(away, in * 1.1f));
                }
            }
        }
    }
    return clamp_unit(out);
}

vec3 arena_pot_grip(const game_state *game, vec3 p, vec3 v, float clear) {
    if (!arena_has_pot(game)) {
        return v;
    }
    float r = planar_length(p);
    if (r < 1e-3f || r > POT_LIP + clear + 0.6f) {
        return v;
    }
    vec3 out = vec3_scale(vec3_make(p.x, 0.0f, p.z), 1.0f / r);
    float inward = -vec3_dot(v, out);
    float room = r - (POT_LIP + clear + 0.02f);
    float allowed = room >= 0.0f ? room * EDGE_GRIP_GAIN : room * 4.0f;
    if (inward > allowed) {
        v = vec3_add(v, vec3_scale(out, inward - allowed));
    }
    return v;
}

static float bank_height(float r) {
    if (r < RAMP_INNER || r > RAMP_OUTER) {
        return 0.0f;
    }
    if (r > RAMP_RAIL) {
        return 0.25f;
    }
    return 0.215f * powf((r - RAMP_INNER) / (RAMP_RAIL - RAMP_INNER), 1.7f);
}

// Which ramp's quadrant `p` is in, and its radius about that ramp's corner.
static int ramp_at(const game_state *game, vec3 p, float *radius) {
    if ((game->arena.features & FEATURE_RAMPS) == 0 || game->arena.rise[RISE_RAMPS] < 0.5f) {
        return -1;
    }
    for (int i = 0; i < RAMP_COUNT; ++i) {
        float dx = (p.x - RAMP_AT[i].x) * RAMP_SIDE[i];
        float dz = (p.z - RAMP_AT[i].z) * RAMP_SIDE[i];
        if (dx >= 0.0f && dz >= 0.0f) {
            *radius = hypotf(dx, dz);
            return i;
        }
    }
    return -1;
}

float arena_ramp_lift(const game_state *game, vec3 p) {
    float r = 0.0f;
    int i = ramp_at(game, p, &r);
    return i < 0 ? 0.0f : bank_height(r) * game->arena.rise[RISE_RAMPS];
}

// ── Bumpers and ramps ──────────────────────────────────────────────────────

static void kick(runtime_state *runtime, game_state *game, int who, int bumper) {
    dreidel *d = &game->dreidels[who];
    vec3 p = dreidel_position(game, who);
    vec3 post = game->arena.bumper_at[bumper];
    vec3 n = direction_to(post, p);
    if (planar_length(n) < 0.5f) {
        n = vec3_make(0.0f, 0.0f, 1.0f);
    }
    // In the post's frame: a moving post hits what it meets, and throws it
    // with its own speed on top.
    vec3 carry = game->arena.bumper_vel[bumper];
    vec3 v = vec3_sub(dreidel_velocity(game, who), carry);
    float into = vec3_dot(v, n);
    bool player = who == PLAYER;
    float strength = player ? BUMPER_KICK_PLAYER : BUMPER_KICK;
    if (d->type == TYPE_HEAVY) {
        strength *= 0.5f;
    }
    bool giant = bosses_is_boss(d);
    if (giant) {
        strength = 2.2f; // a giant is nudged off it, not flung: the lip still holds it
    }
    // A bank shot: a rival the player rammed, still on its way.
    bool banked = !player && d->rammed && game->time - d->credit_time <= KO_CREDIT_SECONDS;
    bool nudged = !player && !giant && !banked;
    if (nudged) {
        strength = BUMPER_NUDGE;
        // Never toward the nearest edge: that part of the push is turned aside.
        vec3 edge = fabsf(p.x) > fabsf(p.z) ? vec3_make(p.x > 0.0f ? 1.0f : -1.0f, 0.0f, 0.0f)
                                            : vec3_make(0.0f, 0.0f, p.z > 0.0f ? 1.0f : -1.0f);
        float outward = vec3_dot(n, edge);
        if (outward > 0.0f) {
            n = vec3_sub(n, vec3_scale(edge, outward));
            if (planar_length(n) < 0.2f) {
                n = vec3_make(-edge.z, 0.0f, edge.x); // straight at the edge: slide along it
            }
            n = vec3_scale(n, 1.0f / planar_length(n));
        }
        // The post's own sweep is not passed on whole either.
        carry = vec3_scale(carry, 0.3f);
        into = fminf(into, 0.0f) * 0.5f;
    }
    float speed = fmaxf(strength, fabsf(into) * 1.1f);
    vec3 tangent = vec3_sub(v, vec3_scale(n, into));
    vec3 out = vec3_add(vec3_scale(tangent, 0.6f), vec3_scale(n, speed));
    out = vec3_add(out, carry);
    b3Body_SetLinearVelocity(d->body, (b3Vec3){out.x, fminf(0.0f, v.y), out.z});
    d->dash_left = 0.0f;
    d->windup = 0.0f;
    if (!nudged) {
        d->stagger = fmaxf(d->stagger, player ? 0.18f : (giant ? 0.12f : BUMPER_STAGGER));
    }
    if (banked) {
        d->kicked = true;
        d->credit_flags |= KO_BANK; // a rival the player launched, banked off a post
    }
    game->arena.bumper_pop[bumper] = 1.0f;
    float intensity = clampf(speed / 7.0f, 0.3f, 1.0f);
    vec3 at = vec3_add(post, vec3_scale(n, BUMPER_RADIUS));
    at.y = 0.3f;
    view_cue_sound(runtime, game, GAME_CUE_BUMPER, intensity, at, player ? 1.0f : 0.0f,
                   (player ? SOUND_MINE : 0) | (who << SOUND_SLOT_SHIFT), d->size,
                   planar_length(carry));
    view_impact(runtime, game, at, player ? 0.35f : 0.15f);
}

void arena_touch(runtime_state *runtime, game_state *game, float dt) {
    uint32_t f = game->arena.features;
    for (int i = 0; i < DREIDEL_COUNT; ++i) {
        dreidel *d = &game->dreidels[i];
        if (d->benched || d->mode != DREIDEL_ON_BOARD) {
            continue;
        }
        d->shove_gap = fmaxf(0.0f, d->shove_gap - dt);
        vec3 p = dreidel_position(game, i);
        if ((f & FEATURE_BUMPERS) && game->arena.rise[RISE_BUMPERS] > 0.6f) {
            for (int b = 0; b < BUMPER_COUNT; ++b) {
                float reach = BUMPER_RADIUS + dreidel_radius(d) + 0.03f;
                vec3 post = game->arena.bumper_at[b];
                if (planar_distance(p, post) > reach) {
                    continue;
                }
                vec3 n = direction_to(post, p);
                // Only what is heading in (or the post coming at it), or
                // resting against it.
                vec3 closing = vec3_sub(dreidel_velocity(game, i), game->arena.bumper_vel[b]);
                if (vec3_dot(closing, n) < 0.3f && d->shove_gap <= 0.0f) {
                    d->shove_gap = 0.15f;
                    kick(runtime, game, i, b);
                }
            }
        }

        float r = 0.0f;
        int ramp = ramp_at(game, p, &r);
        if (ramp < 0 || r < RAMP_INNER) {
            d->ramp_boosted = false;
            continue;
        }
        // The rail: turns back what would cross it, from either side.
        vec3 c = RAMP_AT[ramp];
        vec3 out = direction_to(c, p);
        vec3 v = dreidel_velocity(game, i);
        float radial = vec3_dot(v, out);
        bool inside = r < RAMP_RAIL + 0.04f;
        if ((inside && r > RAMP_RAIL - 0.16f && radial > 0.0f) ||
            (!inside && r < RAMP_OUTER + 0.16f && radial < 0.0f)) {
            v = vec3_sub(v, vec3_scale(out, 1.5f * radial));
            b3Body_SetLinearVelocity(d->body, to_b3(v));
        }
        // The bank: whatever runs along it comes out faster.
        if (inside && r > RAMP_INNER + 0.05f) {
            vec3 along = vec3_make(-out.z, 0.0f, out.x);
            float tangential = vec3_dot(v, along);
            float speed = planar_length(v);
            if (fabsf(tangential) > 1.4f && speed < RAMP_BOOST_MAX && !d->kicked &&
                !d->ramp_boosted) {
                float boosted = fminf(RAMP_BOOST_MAX, speed * RAMP_BOOST);
                vec3 dir = vec3_scale(along, tangential > 0.0f ? 1.0f : -1.0f);
                b3Body_SetLinearVelocity(d->body, (b3Vec3){dir.x * boosted, 0.0f, dir.z * boosted});
                d->ramp_boosted = true; // once per pass: cleared when it leaves the bank
                d->boost = 0.7f;        // and steering lets it keep the speed a while
                if (i == PLAYER) {
                    view_cue(runtime, game, GAME_CUE_SLINGSHOT, boosted, p, 0.0f);
                }
            }
        }
    }
}
