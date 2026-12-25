// YOUR GAME: start here
//
// test_game.c — tests for Dreidel Derby, with no browser: the runtime's
// headless.c plays the page and the renderer by writing the records they
// would write into the bridge rings, the runtime steps, and the tests read
// back what was published and sent.

#include <box3d/box3d.h>
#include <math.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>

#include "game/game.h"
#include "game/internal.h"
#include "runtime/bridge.h"
#include "runtime/camera.h"
#include "runtime/check.h"
#include "runtime/headless.h"
#include "runtime/math3d.h"
#include "runtime/runtime.h"

constexpr float DT = 1.0f / (float)APP_STEP_HZ;

typedef struct fixture {
    bridge_header *bridge;
    runtime_state runtime;
    headless_outbox outbox;
} fixture;

static fixture *fixture_new(void) {
    fixture *f = calloc(1, sizeof *f);
    f->bridge = bridge_create((float)APP_STEP_HZ);
    runtime_init(&f->runtime, f->bridge, 1);
    headless_set_canvas(f->bridge, 1600, 900);
    return f;
}

static void fixture_free(fixture *f) {
    runtime_destroy(&f->runtime);
    bridge_destroy(f->bridge);
    free(f);
}

static void run(fixture *f, float seconds) {
    int steps = (int)(seconds * (float)APP_STEP_HZ + 0.5f);
    for (int i = 0; i < steps; ++i) {
        runtime_step(&f->runtime, DT);
        headless_drain(f->bridge, &f->outbox);
    }
}

// The newest published snapshot.
static bridge_snapshot_header *latest(fixture *f) {
    uint32_t step = atomic_load(&f->bridge->latest_step);
    unsigned char *base = (unsigned char *)f->bridge + f->bridge->snapshot_offset;
    return (bridge_snapshot_header *)(void *)(base + (step & (f->bridge->snapshot_count - 1u)) *
                                                         f->bridge->snapshot_stride);
}

static vec3 body_position(fixture *f, int i) {
    b3Vec3 p = b3Body_GetPosition(f->runtime.game.dreidels[i].body);
    return vec3_make(p.x, p.y, p.z);
}

static void press(fixture *f, uint32_t key) {
    headless_key(f->bridge, key, true);
    headless_key(f->bridge, key, false);
}

// Puts the bots in the back corners and stops them thinking, so a test of
// the player is not bumped by a bot.
static void park_bots(fixture *f) {
    static const b3Vec3 corners[DREIDEL_COUNT] = {
        {0},
        {-1.85f, 0.0f, -1.85f},
        {1.85f, 0.0f, -1.85f},
        {0.0f, 0.0f, -1.85f},
        {-2.0f, 0.0f, 1.9f},
        {2.0f, 0.0f, 1.9f},
        {-1.9f, 0.0f, 0.0f},
        {1.9f, 0.0f, 0.0f},
        {0.0f, 0.0f, -1.2f},
        {-1.0f, 0.0f, -2.0f},
    };
    for (int i = 1; i < DREIDEL_COUNT; ++i) {
        dreidel *d = &f->runtime.game.dreidels[i];
        if (d->benched) {
            continue;
        }
        b3Body_SetTransform(d->body, corners[i], b3Quat_identity);
        b3Body_SetLinearVelocity(d->body, b3Vec3_zero);
        d->think = 1e9f;
        d->windup = 0.0f;
        d->recover = 1e9f; // the Charger wanders to where it already is
        d->waypoint = vec3_make(corners[i].x, 0.0f, corners[i].z);
        d->waypoint_age = -1e9f;
        d->wish = vec3_make(0.0f, 0.0f, 0.0f);
    }
}

// A fixture with the scene described and a round under way, bots parked.
static fixture *playing(void) {
    fixture *f = fixture_new();
    game_headless_scene(f->bridge, false);
    run(f, 0.2f);
    press(f, BRIDGE_KEY_ENTER);
    run(f, COUNTDOWN_SECONDS + 0.1f);
    park_bots(f);
    return f;
}

static void test_publishes_before_scene(void) {
    fixture *f = fixture_new();
    run(f, 0.1f);
    CHECK(!f->runtime.scene_ready);
    bridge_snapshot_header *snap = latest(f);
    CHECK(snap->pose_count == 0);
    CHECK(snap->camera.fov_y > 0.0f);
    CHECK(snap->camera.eye[1] > 0.5f);
    fixture_free(f);
}

static void test_scene_ready_builds_the_world(void) {
    fixture *f = fixture_new();
    game_headless_scene(f->bridge, false);
    run(f, DT);
    CHECK(f->runtime.scene_ready);
    // Every slot but the Twin's lean (a spawned copy is one piece), and the
    // bosses' and minis', which are dressed when a night begins.
    CHECK(f->outbox.binds + f->outbox.spawns == GAME_SLOT_COUNT - 1 - 2 * (DREIDEL_COUNT - BOSS));
    CHECK(f->runtime.static_count == 2); // the board and the table
    CHECK(latest(f)->pose_count == GAME_SLOT_COUNT);
    CHECK(f->runtime.game.phase == PHASE_TITLE);
    CHECK(f->runtime.game.dreidels[PLAYER].mass > 0.0f);
    CHECK(f->outbox.node_commands > 10); // effects hidden, letters hidden, uniforms reset
    fixture_free(f);
}

static void test_dreidels_stand_on_their_tips(void) {
    fixture *f = fixture_new();
    game_headless_scene(f->bridge, false);
    run(f, 2.0f);
    for (int i = 0; i < DREIDEL_COUNT; ++i) {
        if (f->runtime.game.dreidels[i].benched) {
            continue;
        }
        CHECK(f->runtime.game.dreidels[i].mode == DREIDEL_ON_BOARD);
        vec3 p = body_position(f, i);
        CHECK_NEAR(p.y, 0.0f, 0.02);
        // Upright (no tilt), turned about +y by its spin: the collider is the
        // drawn box, at the drawn angle.
        b3Quat q = b3Body_GetRotation(f->runtime.game.dreidels[i].body);
        CHECK_NEAR(q.v.x, 0.0f, 1e-4);
        CHECK_NEAR(q.v.z, 0.0f, 1e-4);
        float yaw = upright_yaw(q);
        float drawn = f->runtime.game.dreidels[i].spin;
        CHECK_NEAR(cosf(yaw - drawn), 1.0f, 1e-3);
    }
    fixture_free(f);
}

static void test_enter_counts_down_then_plays(void) {
    fixture *f = fixture_new();
    game_headless_scene(f->bridge, false);
    run(f, 0.2f);
    press(f, BRIDGE_KEY_ENTER);
    run(f, 0.1f);
    CHECK(f->runtime.game.phase == PHASE_COUNTDOWN);
    CHECK(f->runtime.game.lives == START_LIVES);
    run(f, COUNTDOWN_SECONDS);
    CHECK(f->runtime.game.phase == PHASE_PLAYING);
    CHECK(f->runtime.game.night == 1);
    CHECK(f->outbox.cues_by_id[GAME_CUE_NIGHT] == 1); // the intro
    run(f, 1.0f);
    CHECK(f->runtime.game.night_time > 0.9f);
    fixture_free(f);
}

static void test_controls_answer_at_once(void) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    headless_key(f->bridge, BRIDGE_KEY_D, true); // the play camera looks along -Z: D is +X
    run(f, DT);
    CHECK(b3Body_GetLinearVelocity(game->dreidels[PLAYER].body).x > 0.0f); // the very step
    run(f, 0.11f);
    CHECK(b3Body_GetLinearVelocity(game->dreidels[PLAYER].body).x > 0.85f * MOVE_SPEED);
    run(f, 0.2f);
    CHECK(b3Body_GetLinearVelocity(game->dreidels[PLAYER].body).x < 1.03f * MOVE_SPEED);
    headless_key(f->bridge, BRIDGE_KEY_D, false);
    vec3 released = body_position(f, PLAYER);
    run(f, 0.5f);
    CHECK(fabsf(body_position(f, PLAYER).x - released.x) < 0.3f); // no ice
    CHECK(fabsf(b3Body_GetLinearVelocity(game->dreidels[PLAYER].body).x) < 0.05f);
    fixture_free(f);
}

static void test_reversal_is_quick(void) {
    fixture *f = playing();
    headless_key(f->bridge, BRIDGE_KEY_D, true);
    run(f, 0.4f);
    headless_key(f->bridge, BRIDGE_KEY_D, false);
    headless_key(f->bridge, BRIDGE_KEY_A, true);
    run(f, 0.16f);
    CHECK(b3Body_GetLinearVelocity(f->runtime.game.dreidels[PLAYER].body).x < -0.6f * MOVE_SPEED);
    fixture_free(f);
}

// A ram right after a ram is never lost: it waits out the short lockout.
static void test_a_ram_has_a_short_lockout(void) {
    fixture *f = playing();
    headless_key(f->bridge, BRIDGE_KEY_A, true);
    run(f, 0.1f);
    press(f, BRIDGE_KEY_SPACE);
    run(f, 0.05f);
    b3Vec3 v = b3Body_GetLinearVelocity(f->runtime.game.dreidels[PLAYER].body);
    CHECK(v.x < -0.9f * DASH_SPEED_TAP);
    CHECK(f->outbox.cues_by_id[GAME_CUE_DASH] == 1);
    press(f, BRIDGE_KEY_SPACE); // too soon: kept
    run(f, 0.1f);
    CHECK(f->outbox.cues_by_id[GAME_CUE_DASH] == 1);
    run(f, DASH_COOLDOWN);
    CHECK(f->outbox.cues_by_id[GAME_CUE_DASH] == 2);
    CHECK(f->outbox.cues_by_id[GAME_CUE_NOT_READY] == 0);
    headless_key(f->bridge, BRIDGE_KEY_A, false);
    fixture_free(f);
}

// Held at full too long, a charge fizzles: no ram, and a moment's wobble.
static void test_a_charge_held_too_long_fizzles(void) {
    fixture *f = playing();
    dreidel *player = &f->runtime.game.dreidels[PLAYER];
    headless_key(f->bridge, BRIDGE_KEY_SPACE, true);
    run(f, CHARGE_SECONDS + OVERCHARGE_SECONDS + 0.1f);
    CHECK(!player->charging);
    CHECK(player->dizzy > 0.0f);
    CHECK(f->outbox.cues_by_id[GAME_CUE_NOT_READY] == 1);
    headless_key(f->bridge, BRIDGE_KEY_SPACE, false);
    run(f, 0.1f);
    CHECK(f->outbox.cues_by_id[GAME_CUE_DASH] == 0);
    run(f, FIZZLE_SECONDS);
    headless_key(f->bridge, BRIDGE_KEY_SPACE, true); // and then it charges again
    run(f, 0.1f);
    CHECK(player->charging);
    headless_key(f->bridge, BRIDGE_KEY_SPACE, false);
    fixture_free(f);
}

// In the chase camera, up is the way the camera faces.
static void test_keys_follow_a_turned_camera(void) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    press(f, BRIDGE_KEY_CAMERA);
    press(f, BRIDGE_KEY_CAMERA); // overview → close → chase
    run(f, 0.1f);
    CHECK(game->camera_mode == CAMERA_CHASE);
    game->chase_yaw = 1.5707963f; // facing -X
    game->mode_blend = 1.0f;
    headless_key(f->bridge, BRIDGE_KEY_W, true);
    run(f, 0.2f);
    headless_key(f->bridge, BRIDGE_KEY_W, false);
    b3Vec3 v = b3Body_GetLinearVelocity(game->dreidels[PLAYER].body);
    CHECK(v.x < -1.5f);
    CHECK(fabsf(v.z) < 0.6f);
    fixture_free(f);
}

// On the overview, a right-drag turns the camera and the keys with it (a
// left-drag is a ram); the chase camera steers itself, so a drag leaves it
// be; C clears the turn.
static void test_a_drag_turns_the_overview(void) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    CHECK(game->camera_mode == CAMERA_OVERVIEW);
    runtime_pointer left = {.kind = RUNTIME_POINTER_MOVE, .buttons = 1, .dx = -100.0f, .dy = 40.0f};
    game_pointer(&f->runtime, game, &left);
    CHECK(game->look_yaw == 0.0f);
    runtime_pointer drag = {.kind = RUNTIME_POINTER_MOVE, .buttons = 2, .dx = -100.0f, .dy = 40.0f};
    game_pointer(&f->runtime, game, &drag);
    CHECK(game->look_yaw > 0.5f);
    CHECK(game->look_pitch > 0.1f);
    runtime_pointer wheel = {.kind = RUNTIME_POINTER_WHEEL, .dy = -200.0f};
    game_pointer(&f->runtime, game, &wheel);
    CHECK(game->look_zoom < 0.0f);
    run(f, 0.1f);
    CHECK(fabsf(wrap_angle(game->control_yaw - game->look_yaw)) < 1e-3f);
    runtime_pointer hover = {.kind = RUNTIME_POINTER_MOVE, .buttons = 0, .dx = 300.0f};
    float yaw = game->look_yaw;
    game_pointer(&f->runtime, game, &hover);
    CHECK(game->look_yaw == yaw); // no button, no turn

    press(f, BRIDGE_KEY_CAMERA);
    press(f, BRIDGE_KEY_CAMERA); // → close → chase
    run(f, 0.05f);
    CHECK(game->camera_mode == CAMERA_CHASE);
    CHECK(game->look_yaw == 0.0f && game->look_pitch == 0.0f && game->look_zoom == 0.0f);
    game_pointer(&f->runtime, game, &drag);
    CHECK(game->look_yaw == 0.0f);
    fixture_free(f);
}

// A click rams toward the pointer, whatever the keys say.
static void test_a_click_rams_toward_the_pointer(void) {
    fixture *f = playing();
    park_bots(f);
    game_state *game = &f->runtime.game;
    run(f, 0.05f);
    vec3 at = vec3_add(dreidel_position(game, PLAYER), vec3_make(-1.5f, 0.0f, 0.0f));
    vec3 ndc = mat4_transform_point(game->view_projection, at);
    runtime_pointer down = {
        .kind = RUNTIME_POINTER_DOWN, .button = 0, .ndc_x = ndc.x, .ndc_y = ndc.y};
    game_pointer(&f->runtime, game, &down);
    run(f, 0.2f);
    CHECK(game->dreidels[PLAYER].charging);
    runtime_pointer up = {.kind = RUNTIME_POINTER_UP, .button = 0, .ndc_x = ndc.x, .ndc_y = ndc.y};
    game_pointer(&f->runtime, game, &up);
    run(f, 0.06f);
    CHECK(f->outbox.cues_by_id[GAME_CUE_DASH] == 1);
    b3Vec3 v = b3Body_GetLinearVelocity(game->dreidels[PLAYER].body);
    CHECK(v.x < -2.0f);
    CHECK(fabsf(v.z) < 0.5f * fabsf(v.x));
    fixture_free(f);
}

// A touch screen's stick moves you, and harder pushes faster.
static void test_the_stick_moves_you(void) {
    fixture *f = playing();
    park_bots(f);
    game_state *game = &f->runtime.game;
    headless_stick(f->bridge, 1.0f, 0.0f); // right
    run(f, 0.3f);
    b3Vec3 full = b3Body_GetLinearVelocity(game->dreidels[PLAYER].body);
    CHECK(full.x > 1.0f);
    headless_stick(f->bridge, 0.0f, 0.0f);
    run(f, 0.6f);
    headless_stick(f->bridge, 0.0f, -0.4f); // a light push, down the screen
    run(f, 0.3f);
    b3Vec3 light = b3Body_GetLinearVelocity(game->dreidels[PLAYER].body);
    CHECK(light.z > 0.3f);
    CHECK(light.z < full.x * 0.75f);
    headless_stick(f->bridge, 0.0f, 0.0f);
    fixture_free(f);
}

// While you charge, the aim goes to the page: where the ram would go (the
// keys here), growing with the charge; let go and it is hidden.
static void test_the_aim_shows_while_charging(void) {
    fixture *f = playing();
    park_bots(f);
    game_state *game = &f->runtime.game;
    headless_key(f->bridge, BRIDGE_KEY_D, true);
    headless_key(f->bridge, BRIDGE_KEY_SPACE, true);
    run(f, 0.15f);
    CHECK(f->outbox.cues_by_id[GAME_CUE_AIM] > 0);
    CHECK(f->outbox.last_cue_value[GAME_CUE_AIM] == 2.0f); // the pair's second record
    float tap_reach = 0.0f;
    float full_reach = 0.0f;
    bool assisted = true;
    vec3 dir = dreidels_ram_preview(game, nullptr, 0.0f, &tap_reach, &assisted);
    dreidels_ram_preview(game, nullptr, 1.0f, &full_reach, &assisted);
    CHECK(dir.x > 0.9f);
    CHECK(!assisted);
    CHECK(full_reach > tap_reach * 2.0f);
    headless_key(f->bridge, BRIDGE_KEY_SPACE, false);
    headless_key(f->bridge, BRIDGE_KEY_D, false);
    run(f, 0.1f);
    CHECK(f->outbox.last_cue_value[GAME_CUE_AIM] == 0.0f);
    fixture_free(f);
}

static void test_an_early_press_still_rams(void) {
    fixture *f = playing();
    f->runtime.game.dreidels[PLAYER].dash_cooldown = 0.1f;
    press(f, BRIDGE_KEY_SPACE);
    run(f, 0.15f);
    CHECK(f->outbox.cues_by_id[GAME_CUE_DASH] == 1);
    fixture_free(f);
}

// The edge is a cliff for the player: walking off it costs a life.
static void test_you_can_walk_off_the_edge(void) {
    fixture *f = playing();
    for (int i = 1; i < DREIDEL_COUNT; ++i) {
        f->runtime.game.dreidels[i].invulnerable = 1e9f; // nobody to bump
    }
    headless_key(f->bridge, BRIDGE_KEY_S, true);
    run(f, 1.5f);
    headless_key(f->bridge, BRIDGE_KEY_S, false);
    CHECK(f->runtime.game.lives == START_LIVES - 1);
    CHECK(f->outbox.cues_by_id[GAME_CUE_LIFE] == 1);
    fixture_free(f);
}

// A rival's own feet still stop at the lip.
static void test_rivals_keep_their_footing(void) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    dreidel *w = &game->dreidels[WANDERER];
    w->think = 1e9f;
    b3Body_SetTransform(w->body, (b3Vec3){-2.4f, 0.0f, 0.0f}, b3Quat_identity);
    for (int k = 0; k < 40; ++k) {
        w->wish = vec3_make(-1.0f, 0.0f, 0.0f);
        run(f, 0.05f);
    }
    CHECK(w->mode == DREIDEL_ON_BOARD);
    fixture_free(f);
}

static void test_your_own_ram_can_carry_you_off(void) {
    fixture *f = playing();
    dreidel *player = &f->runtime.game.dreidels[PLAYER];
    b3Body_SetTransform(player->body, (b3Vec3){0.0f, 0.0f, 2.3f}, b3Quat_identity);
    headless_key(f->bridge, BRIDGE_KEY_S, true);
    run(f, 0.05f);
    press(f, BRIDGE_KEY_SPACE);
    headless_key(f->bridge, BRIDGE_KEY_S, false);
    run(f, 1.5f);
    CHECK(f->runtime.game.lives == START_LIVES - 1);
    fixture_free(f);
}

static void test_being_rammed_off_costs_a_life(void) {
    fixture *f = playing();
    dreidel *victim = &f->runtime.game.dreidels[PLAYER];
    dreidel *charger = &f->runtime.game.dreidels[CHARGER];
    b3Body_SetTransform(victim->body, (b3Vec3){0.0f, 0.0f, 2.5f}, b3Quat_identity);
    b3Body_SetTransform(charger->body, (b3Vec3){0.0f, 0.0f, 1.7f}, b3Quat_identity);
    charger->aim = vec3_make(0.0f, 0.0f, 1.0f);
    charger->dash_buffer = DASH_BUFFER;
    run(f, 0.8f);
    CHECK(f->runtime.game.lives == START_LIVES - 1);
    CHECK(f->outbox.cues_by_id[GAME_CUE_EDGE] >= 1);
    CHECK(f->outbox.cues_by_id[GAME_CUE_LIFE] == 1);
    run(f, PLAYER_RESPAWN_SECONDS + 0.4f);
    // Back on the board, protected for a moment.
    const dreidel *player = &f->runtime.game.dreidels[PLAYER];
    CHECK(player->mode == DREIDEL_ON_BOARD);
    CHECK(player->invulnerable > 0.0f);
    vec3 p = body_position(f, PLAYER);
    CHECK(fabsf(p.x) < BOARD_HALF && fabsf(p.z) < BOARD_HALF);
    fixture_free(f);
}

static void test_falling_dreidels_tumble(void) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    // Push the Wanderer off the left edge.
    b3Body_SetTransform(game->dreidels[WANDERER].body, (b3Vec3){-2.9f, 0.0f, 0.0f},
                        b3Quat_identity);
    b3Body_SetLinearVelocity(game->dreidels[WANDERER].body, (b3Vec3){-2.5f, 0.0f, 0.0f});
    bool tilted = false;
    for (int k = 0; k < 120; ++k) {
        run(f, 1.0f / 120.0f);
        b3Quat q = b3Body_GetRotation(game->dreidels[WANDERER].body);
        tilted = tilted || q.s < 0.98f;
    }
    CHECK(tilted);
    CHECK(game->dreidels[WANDERER].mode != DREIDEL_ON_BOARD);
    fixture_free(f);
}

static void test_ram_credit_scores_a_knockout(void) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    // The player rams the Charger at the right edge.
    dreidel *charger = &game->dreidels[CHARGER];
    dreidel *player = &game->dreidels[PLAYER];
    b3Body_SetTransform(charger->body, (b3Vec3){2.5f, 0.0f, 0.0f}, b3Quat_identity);
    b3Body_SetLinearVelocity(charger->body, b3Vec3_zero);
    b3Body_SetTransform(player->body, (b3Vec3){1.3f, 0.0f, 0.0f}, b3Quat_identity);
    player->invulnerable = 0.0f;
    charger->invulnerable = 0.0f;
    headless_key(f->bridge, BRIDGE_KEY_D, true);
    run(f, 0.1f);
    press(f, BRIDGE_KEY_SPACE);
    run(f, 0.5f);
    headless_key(f->bridge, BRIDGE_KEY_D, false);
    CHECK(f->outbox.cues_by_id[GAME_CUE_CLASH] >= 1);
    run(f, 2.0f);
    CHECK(game->score >= 150); // a Charger
    CHECK(f->outbox.cues_by_id[GAME_CUE_KO] == 1);
    CHECK(f->outbox.cues_by_id[GAME_CUE_KO_INFO] == 1);
    fixture_free(f);
}

static void test_a_ram_throws_the_loser_only(void) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    b3Body_SetTransform(game->dreidels[WANDERER].body, (b3Vec3){0.0f, 0.0f, 0.6f}, b3Quat_identity);
    vec3 victim = body_position(f, WANDERER);
    headless_key(f->bridge, BRIDGE_KEY_W, true);
    press(f, BRIDGE_KEY_SPACE);
    run(f, 0.25f);
    CHECK(game->dreidels[PLAYER].stagger == 0.0f); // the winner keeps control
    CHECK(game->dreidels[WANDERER].stagger > 0.0f);
    headless_key(f->bridge, BRIDGE_KEY_W, false);
    run(f, 0.7f);
    CHECK(body_position(f, WANDERER).z < victim.z - 0.9f);
    CHECK(body_position(f, PLAYER).z > victim.z - 0.3f);
    fixture_free(f);
}

static void test_a_bump_is_only_a_nudge(void) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    b3Body_SetTransform(game->dreidels[WANDERER].body, (b3Vec3){0.0f, 0.0f, 0.9f}, b3Quat_identity);
    headless_key(f->bridge, BRIDGE_KEY_W, true);
    run(f, 0.25f);
    headless_key(f->bridge, BRIDGE_KEY_W, false);
    run(f, 0.8f);
    float moved = 0.9f - body_position(f, WANDERER).z;
    CHECK(moved > 0.1f);
    CHECK(moved < 1.4f);
    fixture_free(f);
}

// Ram from (0, 1.2) up the board, with the Wanderer `x` to the side 1 m on.
static float aimed_ram_x(float x) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    b3Body_SetTransform(game->dreidels[PLAYER].body, (b3Vec3){0.0f, 0.0f, 1.2f}, b3Quat_identity);
    b3Body_SetTransform(game->dreidels[WANDERER].body, (b3Vec3){x, 0.0f, 0.2f}, b3Quat_identity);
    headless_key(f->bridge, BRIDGE_KEY_W, true);
    press(f, BRIDGE_KEY_SPACE);
    run(f, 2.0f * DT);
    float dir_x = game->dreidels[PLAYER].dash_dir.x;
    headless_key(f->bridge, BRIDGE_KEY_W, false);
    fixture_free(f);
    return dir_x;
}

// A rival close to the line pulls the ram onto itself; one well off it does not.
static void test_a_ram_bends_to_a_rival_near_the_line(void) {
    CHECK(aimed_ram_x(0.12f) > 0.08f);
    CHECK(fabsf(aimed_ram_x(0.35f)) < 0.05f);
}

// With nothing held, the ram goes the way the dreidel faces: it never picks
// the nearest rival by itself.
static void test_an_unaimed_ram_seeks_nobody(void) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    dreidel *player = &game->dreidels[PLAYER];
    b3Body_SetTransform(player->body, (b3Vec3){0.0f, 0.0f, 0.5f}, b3Quat_identity);
    b3Body_SetLinearVelocity(player->body, b3Vec3_zero);
    player->heading = 0.0f; // facing -Z, up the board
    b3Body_SetTransform(game->dreidels[WANDERER].body, (b3Vec3){0.9f, 0.0f, 0.5f}, b3Quat_identity);
    run(f, 0.1f);
    press(f, BRIDGE_KEY_SPACE);
    run(f, 2.0f * DT);
    CHECK(fabsf(player->dash_dir.x) < 0.2f);
    CHECK(player->dash_dir.z < -0.9f);
    fixture_free(f);
}

// The ram a charge held for `hold` seconds lets go.
static void released_ram(float hold, float *level, bool *perfect) {
    fixture *f = playing();
    dreidel *player = &f->runtime.game.dreidels[PLAYER];
    headless_key(f->bridge, BRIDGE_KEY_SPACE, true);
    run(f, hold);
    headless_key(f->bridge, BRIDGE_KEY_SPACE, false);
    run(f, 2.0f * DT);
    *level = player->dash_level;
    *perfect = player->dash_perfect;
    fixture_free(f);
}

// Let go just as it fills: PERFECT. Held on past that, it goes weaker.
static void test_a_perfect_release(void) {
    float level = 0.0f;
    bool perfect = false;
    released_ram(CHARGE_SECONDS * 0.5f, &level, &perfect);
    CHECK(!perfect && level > 0.3f && level < 0.7f);
    released_ram(CHARGE_SECONDS + 0.1f, &level, &perfect);
    CHECK(perfect && level >= 1.0f);
    released_ram(CHARGE_SECONDS + PERFECT_SECONDS + 0.15f, &level, &perfect);
    CHECK(!perfect && fabsf(level - STRAINED_LEVEL) < 1e-4f);
}

static void test_protection_means_no_contact(void) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    game->dreidels[WANDERER].invulnerable = 5.0f;
    b3Body_SetTransform(game->dreidels[WANDERER].body, (b3Vec3){0.0f, 0.0f, 0.8f}, b3Quat_identity);
    headless_key(f->bridge, BRIDGE_KEY_W, true);
    press(f, BRIDGE_KEY_SPACE);
    run(f, 0.3f);
    CHECK(game->dreidels[WANDERER].stagger == 0.0f);
    // The ram stopped against it and said so (a glow on it, a cue for the
    // page), and was refunded.
    CHECK(f->outbox.cues_by_id[GAME_CUE_SHIELD] == 1);
    CHECK(f->outbox.last_cue_value[GAME_CUE_SHIELD] == (float)PLAYER);
    // ... naming the one protected, and why: it had just landed.
    CHECK(f->outbox.last_cue_extra[GAME_CUE_SHIELD] == (float)WANDERER);
    CHECK(f->outbox.last_cue_other[GAME_CUE_SHIELD] == (float)SHIELD_LANDED);
    CHECK(game->dreidels[PLAYER].dash_cooldown == 0.0f);
    fixture_free(f);
}

// Both protected: what stopped the player's ram is the player's own
// protection, and that is the one the page is told about.
static void test_your_own_protection_is_the_reason(void) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    game->dreidels[WANDERER].invulnerable = 5.0f;
    game->dreidels[PLAYER].invulnerable = 5.0f;
    b3Body_SetTransform(game->dreidels[WANDERER].body, (b3Vec3){0.0f, 0.0f, 0.8f}, b3Quat_identity);
    headless_key(f->bridge, BRIDGE_KEY_W, true);
    press(f, BRIDGE_KEY_SPACE);
    run(f, 0.3f);
    CHECK(game->dreidels[WANDERER].stagger == 0.0f);
    CHECK(f->outbox.cues_by_id[GAME_CUE_SHIELD] == 1);
    CHECK(f->outbox.last_cue_value[GAME_CUE_SHIELD] == (float)PLAYER);
    CHECK(f->outbox.last_cue_extra[GAME_CUE_SHIELD] == (float)PLAYER);
    CHECK(f->outbox.last_cue_other[GAME_CUE_SHIELD] == (float)SHIELD_LANDED);
    fixture_free(f);
}

// A rival that forages takes a letter it reaches: it is gone, not scored.
static void test_a_hound_snatches_a_letter(void) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    game->letter_spawn = 1e9f;
    pickup *l = &game->letters[1];
    l->live = true;
    l->timer = 0.0f;
    l->position = body_position(f, HOUND);
    run(f, 2.0f * DT);
    CHECK(!l->live);
    CHECK(game->letter_bits == 0);
    CHECK(f->outbox.cues_by_id[GAME_CUE_STEAL] == 1);
    fixture_free(f);
}

static void test_four_letters_start_the_miracle(void) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    game->dreidels[PLAYER].invulnerable = 0.0f;
    game->letter_bits = 0x7; // nun, gimel, heh held
    vec3 p = body_position(f, PLAYER);
    game->letters[3] = (pickup){.live = true, .position = vec3_make(p.x, 0.0f, p.z + 0.1f)};
    run(f, DT * 2);
    CHECK(game->score == SCORE_LETTER_NEW);
    CHECK(game->miracle > MIRACLE_SECONDS - 0.1f);
    CHECK(game->letter_bits == 0); // the slots clear
    CHECK(f->outbox.cues_by_id[GAME_CUE_MIRACLE] == 1);
    // Faster while it lasts.
    headless_key(f->bridge, BRIDGE_KEY_W, true);
    run(f, 0.4f);
    headless_key(f->bridge, BRIDGE_KEY_W, false);
    b3Vec3 v = b3Body_GetLinearVelocity(game->dreidels[PLAYER].body);
    CHECK(-v.z > MOVE_SPEED * 1.1f);
    run(f, MIRACLE_SECONDS + 1.0f); // its cut-in slowed the clock
    CHECK(game->miracle == 0.0f);
    fixture_free(f);
}

static void test_duplicate_letter_scores_less(void) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    game->dreidels[PLAYER].invulnerable = 0.0f;
    game->letter_bits = 0x2;
    vec3 p = body_position(f, PLAYER);
    game->letters[1] = (pickup){.live = true, .position = p};
    run(f, DT * 2);
    CHECK(game->score == SCORE_LETTER_DUPLICATE);
    CHECK(game->letter_bits == 0x2);
    fixture_free(f);
}

static void test_the_run_ends(void) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    game->score = 42;
    game->lives = 1;
    dreidel *player = &game->dreidels[PLAYER];
    b3Body_SetTransform(player->body, (b3Vec3){3.15f, 0.0f, 0.0f}, b3Quat_identity);
    run(f, 1.0f);
    CHECK(game->phase == PHASE_OVER);
    CHECK(!game->victory);
    press(f, BRIDGE_KEY_SPACE); // a mashed ram key
    run(f, 0.1f);
    CHECK(game->phase == PHASE_OVER);
    run(f, RESULTS_LOCK_SECONDS);
    press(f, BRIDGE_KEY_ENTER);
    run(f, 0.1f);
    CHECK(game->phase == PHASE_COUNTDOWN);
    CHECK(game->score == 0);
    CHECK(game->night == 1);
    fixture_free(f);
}

static void test_pause_freezes_the_round(void) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    press(f, BRIDGE_KEY_ESCAPE);
    run(f, 0.1f);
    float into = game->night_time;
    vec3 p = body_position(f, CHARGER);
    press(f, BRIDGE_KEY_AWAY); // losing focus while paused stays paused
    run(f, 1.0f);
    CHECK(game->night_time == into);
    vec3 q = body_position(f, CHARGER);
    CHECK(vec3_length(vec3_sub(p, q)) < 1e-5f);
    press(f, BRIDGE_KEY_ESCAPE);
    run(f, 0.5f);
    CHECK(game->night_time > into);
    fixture_free(f);
}

static void test_pause_stops_the_scene_clock(void) {
    // A paused frame is a still picture: the renderer's own clock (flames,
    // glowing rings, everything a material animates) stops with the game.
    fixture *f = playing();
    run(f, 0.2f);
    CHECK(f->outbox.clocks > 0);
    CHECK(f->outbox.last_clock == 1.0f);
    press(f, BRIDGE_KEY_ESCAPE);
    run(f, 0.2f);
    CHECK(f->outbox.last_clock == 0.0f);
    press(f, BRIDGE_KEY_ESCAPE);
    run(f, 0.2f);
    CHECK(f->outbox.last_clock == 1.0f);
    fixture_free(f);
}

static void test_bots_keep_playing(void) {
    // A long attract-mode run: bots move, nothing explodes, everything stays finite.
    fixture *f = fixture_new();
    game_headless_scene(f->bridge, false);
    run(f, 20.0f);
    for (int i = 1; i < DREIDEL_COUNT; ++i) {
        if (f->runtime.game.dreidels[i].benched) {
            continue;
        }
        vec3 p = body_position(f, i);
        CHECK(isfinite(p.x) && isfinite(p.y) && isfinite(p.z));
        CHECK(p.y > -5.0f);
    }
    CHECK(f->outbox.cues_by_id[GAME_CUE_HUD] > 300);
    fixture_free(f);
}

static void test_a_scene_reload_starts_over(void) {
    fixture *f = playing();
    runtime_reload_scene(&f->runtime);
    run(f, 0.1f);
    CHECK(f->outbox.reloads == 1);
    CHECK(!f->runtime.scene_ready);
    CHECK(runtime_active_bodies(&f->runtime) == 0);
    game_headless_scene(f->bridge, false);
    run(f, 0.5f);
    CHECK(f->runtime.scene_ready);
    CHECK(f->runtime.game.phase == PHASE_TITLE);
    CHECK(f->runtime.static_count == 2);
    CHECK(runtime_active_bodies(&f->runtime) == GAME_SLOT_COUNT - 1 - 2 * (DREIDEL_COUNT - BOSS));
    fixture_free(f);
}

static void test_losing_focus_pauses(void) {
    fixture *f = playing();
    press(f, BRIDGE_KEY_AWAY);
    run(f, 2.0f * DT);
    CHECK(f->runtime.game.paused);
    press(f, BRIDGE_KEY_AWAY); // and only pauses
    run(f, 2.0f * DT);
    CHECK(f->runtime.game.paused);
    fixture_free(f);
}

static void test_restart_and_quit_from_pause(void) {
    fixture *f = playing();
    f->runtime.game.score = 99;
    press(f, BRIDGE_KEY_ESCAPE);
    press(f, BRIDGE_KEY_R);
    run(f, 2.0f * DT);
    CHECK(f->runtime.game.phase == PHASE_COUNTDOWN);
    CHECK(!f->runtime.game.paused);
    CHECK(f->runtime.game.score == 0);
    press(f, BRIDGE_KEY_ESCAPE);
    press(f, BRIDGE_KEY_QUIT);
    run(f, 2.0f * DT);
    CHECK(f->runtime.game.phase == PHASE_TITLE);
    fixture_free(f);
}

static void test_hot_swap(void) {
    fixture *f = fixture_new();
    game_headless_scene(f->bridge, true);
    run(f, 0.1f);
#if GAME_RELOAD_SCENE_ON_HOT_SWAP
    CHECK(!f->runtime.scene_ready);
    CHECK(f->outbox.reloads == 1);
    game_headless_scene(f->bridge, false);
    run(f, 0.1f);
#endif
    CHECK(f->runtime.scene_ready);
    CHECK(f->outbox.binds + f->outbox.spawns == GAME_SLOT_COUNT - 1 - 2 * (DREIDEL_COUNT - BOSS));
    fixture_free(f);
}

// ── The second game: charge, combos, nights, the table ────────────────────

// Throws `who` off the right edge with the player's credit, as a ram would.
static void knock_off(fixture *f, int who, float x) {
    game_state *game = &f->runtime.game;
    dreidel *d = &game->dreidels[who];
    d->credit_time = game->time;
    d->credit_flags = 0;
    d->credit_miracle = false;
    d->invulnerable = 0.0f;
    b3Body_SetTransform(d->body, (b3Vec3){x, 0.0f, 0.0f}, b3Quat_identity);
    b3Body_SetLinearVelocity(d->body, (b3Vec3){3.0f, 0.0f, 0.0f});
    d->rammed = true;
    d->stagger = 0.5f;
}

// How far a ram held for `hold` seconds throws the Wanderer.
static float throw_distance(float hold) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    dreidel *w = &game->dreidels[WANDERER];
    w->think = 1e9f;
    b3Body_SetTransform(w->body, (b3Vec3){0.0f, 0.0f, 0.1f}, b3Quat_identity);
    b3Body_SetTransform(game->dreidels[HOUND].body, (b3Vec3){1.85f, 0.0f, 1.0f}, b3Quat_identity);
    headless_key(f->bridge, BRIDGE_KEY_SPACE, true);
    run(f, hold);
    headless_key(f->bridge, BRIDGE_KEY_SPACE, false);
    run(f, 0.9f);
    float moved = 0.1f - body_position(f, WANDERER).z;
    fixture_free(f);
    return moved;
}

static void test_a_charged_ram_throws_further(void) {
    float tap = throw_distance(DT);
    float full = throw_distance(CHARGE_SECONDS + 0.05f);
    CHECK(tap > 0.8f);
    CHECK(full > tap + 0.8f);
}

static void test_charging_slows_you(void) {
    fixture *f = playing();
    headless_key(f->bridge, BRIDGE_KEY_D, true);
    headless_key(f->bridge, BRIDGE_KEY_SPACE, true);
    run(f, 0.4f);
    CHECK(f->runtime.game.dreidels[PLAYER].charging);
    b3Vec3 v = b3Body_GetLinearVelocity(f->runtime.game.dreidels[PLAYER].body);
    CHECK(v.x < MOVE_SPEED * CHARGE_MOVE_SCALE * 1.05f);
    CHECK(v.x > MOVE_SPEED * CHARGE_MOVE_SCALE * 0.8f);
    CHECK(f->outbox.cues_by_id[GAME_CUE_DASH] == 0); // nothing until you let go
    headless_key(f->bridge, BRIDGE_KEY_SPACE, false);
    run(f, 0.05f);
    CHECK(f->outbox.cues_by_id[GAME_CUE_DASH] == 1);
    CHECK(f->runtime.game.dreidels[PLAYER].dash_level > 0.6f);
    headless_key(f->bridge, BRIDGE_KEY_D, false);
    fixture_free(f);
}

// Head-on: a Charger's ram beats a tap, loses to a charged ram.
static bool clash_won(float hold) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    dreidel *player = &game->dreidels[PLAYER];
    dreidel *charger = &game->dreidels[CHARGER];
    b3Body_SetTransform(player->body, (b3Vec3){0.0f, 0.0f, 0.4f}, b3Quat_identity);
    b3Body_SetTransform(charger->body, (b3Vec3){0.0f, 0.0f, -1.1f}, b3Quat_identity);
    headless_key(f->bridge, BRIDGE_KEY_SPACE, true);
    run(f, hold);
    headless_key(f->bridge, BRIDGE_KEY_W, true);
    charger->recover = 1e9f;
    charger->aim = vec3_make(0.0f, 0.0f, 1.0f);
    charger->dash_cooldown = 0.0f;
    charger->dash_buffer = DASH_BUFFER;
    headless_key(f->bridge, BRIDGE_KEY_SPACE, false);
    run(f, 0.12f);
    bool won = player->stagger <= 0.0f && charger->stagger > 0.0f;
    headless_key(f->bridge, BRIDGE_KEY_W, false);
    fixture_free(f);
    return won;
}

static void test_a_charged_ram_wins_head_on(void) {
    CHECK(!clash_won(DT));
    CHECK(clash_won(CHARGE_SECONDS));
}

static void test_knockouts_combo(void) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    knock_off(f, WANDERER, 3.1f);
    run(f, 0.8f);
    CHECK(game->score == 100);
    knock_off(f, HOUND, 3.1f);
    run(f, 0.8f);
    CHECK(game->score == 100 + 2 * 100);
    CHECK(game->best_combo == 2);
    CHECK(f->outbox.cues_by_id[GAME_CUE_COMBO] == 1);
    run(f, COMBO_SECONDS + 0.1f);
    CHECK(game->combo == 0);
    fixture_free(f);
}

static void test_an_uncredited_fall_counts_but_scores_nothing(void) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    int left = game->night_left;
    knock_off(f, WANDERER, 3.1f);
    game->dreidels[WANDERER].credit_time = -1e9f;
    run(f, 0.8f);
    CHECK(game->score == 0);
    CHECK(game->night_left == left - 1);
    fixture_free(f);
}

// Clears tonight by knocking everyone off as they come.
static void clear_night(fixture *f) {
    game_state *game = &f->runtime.game;
    for (int guard = 0; guard < 60 && game->phase == PHASE_PLAYING; ++guard) {
        for (int i = 1; i < DREIDEL_COUNT; ++i) {
            dreidel *d = &game->dreidels[i];
            if (!d->benched && d->mode == DREIDEL_ON_BOARD) {
                knock_off(f, i, 3.1f);
                break;
            }
        }
        run(f, 0.9f);
    }
}

static void test_clearing_a_night_lights_a_candle(void) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    int total = game->night_left;
    CHECK(total == 5); // four rivals and the Big Top
    clear_night(f);
    CHECK(game->phase == PHASE_CLEARED);
    CHECK(game->lives == START_LIVES); // no life back
    CHECK(game->score >= SCORE_NIGHT);
    run(f, CLEARED_SECONDS + 0.8f); // the last knockout's cut-in slowed the clock
    CHECK(game->candles == 1);
    CHECK(game->night == 2);
    CHECK(game->phase == PHASE_COUNTDOWN);
    run(f, NIGHT_COUNTDOWN_SECONDS + 0.1f);
    CHECK(game->phase == PHASE_PLAYING);
    CHECK(game->dreidels[BULLY].benched == false); // the Bully's first night
    fixture_free(f);
}

static void test_the_eighth_night_wins(void) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    nights_begin(&f->runtime, game, NIGHT_COUNT);
    run(f, 0.2f);
    clear_night(f);
    CHECK(game->phase == PHASE_CLEARED);
    run(f, CLEARED_SECONDS + 0.8f);
    CHECK(game->phase == PHASE_OVER);
    CHECK(game->victory);
    CHECK(game->candles == NIGHT_COUNT);
    run(f, RESULTS_LOCK_SECONDS + 0.1f);
    press(f, BRIDGE_KEY_ENTER); // keep spinning
    run(f, 0.1f);
    CHECK(game->phase == PHASE_COUNTDOWN);
    CHECK(game->night == NIGHT_COUNT + 1);
    CHECK(game->score > 0);
    fixture_free(f);
}

static void test_into_the_pot(void) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    arena_set(&f->runtime, game, FEATURE_POT, true);
    dreidel *w = &game->dreidels[WANDERER];
    w->credit_time = game->time;
    w->credit_flags = 0;
    b3Body_SetTransform(w->body, (b3Vec3){0.7f, 0.0f, 0.0f}, b3Quat_identity);
    b3Body_SetLinearVelocity(w->body, (b3Vec3){-3.0f, 0.0f, 0.0f});
    w->rammed = true;
    w->stagger = 0.5f;
    run(f, 1.0f);
    CHECK(w->mode != DREIDEL_ON_BOARD);
    CHECK(game->score == 100 + SCORE_POT);
    // And the player falls in as easily.
    dreidel *player = &game->dreidels[PLAYER];
    b3Body_SetTransform(player->body, (b3Vec3){0.0f, 0.0f, 1.0f}, b3Quat_identity);
    headless_key(f->bridge, BRIDGE_KEY_W, true);
    run(f, 0.8f);
    headless_key(f->bridge, BRIDGE_KEY_W, false);
    CHECK(game->lives == START_LIVES - 1);
    fixture_free(f);
}

static void test_bots_keep_out_of_the_pot(void) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    arena_set(&f->runtime, game, FEATURE_POT, true);
    for (int i = 0; i < DREIDEL_COUNT; ++i) {
        game->dreidels[i].recover = 0.0f;
        game->dreidels[i].think = 0.0f;
        game->dreidels[i].waypoint_age = 1e9f;
    }
    game->dreidels[PLAYER].invulnerable = 1e9f; // nobody to chase
    int left = game->night_left;
    run(f, 15.0f);
    CHECK(game->night_left == left);
    fixture_free(f);
}

static void test_a_charged_ram_splits_the_splitter(void) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    dreidels_enter(&f->runtime, game, SPLITTER, vec3_make(0.0f, 0.0f, 0.3f), 0.0f);
    game->dreidels[SPLITTER].think = 1e9f;
    int left = game->night_left;
    headless_key(f->bridge, BRIDGE_KEY_W, true);
    headless_key(f->bridge, BRIDGE_KEY_SPACE, true);
    run(f, CHARGE_SECONDS);
    headless_key(f->bridge, BRIDGE_KEY_SPACE, false);
    run(f, 0.3f);
    headless_key(f->bridge, BRIDGE_KEY_W, false);
    CHECK(!game->dreidels[TWIN].benched);
    CHECK(game->dreidels[SPLITTER].type == TYPE_TWIN);
    CHECK(game->night_left == left + 1);
    CHECK(f->outbox.cues_by_id[GAME_CUE_SPLIT] == 1);
    fixture_free(f);
}

static void test_the_heavy_shrugs_off_a_tap(void) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    dreidels_enter(&f->runtime, game, HEAVY, vec3_make(0.0f, 0.0f, 0.3f), 0.0f);
    dreidel *heavy = &game->dreidels[HEAVY];
    heavy->think = 1e9f;
    headless_key(f->bridge, BRIDGE_KEY_W, true);
    press(f, BRIDGE_KEY_SPACE);
    run(f, 0.1f);
    headless_key(f->bridge, BRIDGE_KEY_W, false);
    CHECK(!heavy->rammed); // armour: it keeps its footing
    CHECK(f->outbox.cues_by_id[GAME_CUE_CLASH] >= 1);
    fixture_free(f);
}

static void test_bumpers_kick(void) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    arena_set(&f->runtime, game, FEATURE_POT | FEATURE_BUMPERS, true);
    dreidel *w = &game->dreidels[WANDERER];
    w->think = 1e9f;
    w->wish = vec3_make(0.0f, 0.0f, 0.0f);
    // At the south post, wherever the carousel has it now, from outside it.
    run(f, 0.1f);
    vec3 post = game->arena.bumper_at[1];
    vec3 out = vec3_normalize(vec3_make(post.x, 0.0f, post.z));
    vec3 start = vec3_add(post, vec3_scale(out, 0.75f));
    b3Body_SetTransform(w->body, (b3Vec3){start.x, 0.0f, start.z}, b3Quat_identity);
    b3Body_SetLinearVelocity(w->body, (b3Vec3){-out.x * 2.0f, 0.0f, -out.z * 2.0f});
    // Rammed by the player a moment ago: a bank shot, thrown hard.
    w->rammed = true;
    w->stagger = 0.6f; // as a ram leaves it
    w->credit_time = game->time;
    run(f, 0.4f);
    CHECK(f->outbox.cues_by_id[GAME_CUE_BUMPER] >= 1);
    b3Vec3 v = b3Body_GetLinearVelocity(w->body);
    CHECK(v.x * out.x + v.z * out.z > 0.5f); // sent back the way it came
    CHECK((w->credit_flags & KO_BANK) != 0);
    fixture_free(f);
}

// A rival that only wanders into a post is nudged, never toward the edge,
// and keeps its footing: the bumpers give no free knockouts.
static void test_bumpers_only_nudge_wanderers(void) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    arena_set(&f->runtime, game, FEATURE_POT | FEATURE_BUMPERS, true);
    dreidel *w = &game->dreidels[WANDERER];
    w->think = 1e9f;
    w->wish = vec3_make(0.0f, 0.0f, 0.0f);
    int kicks = 0;
    for (int trial = 0; trial < 8; ++trial) {
        run(f, 0.1f);
        vec3 post = game->arena.bumper_at[trial % BUMPER_COUNT];
        vec3 out = vec3_normalize(vec3_make(post.x, 0.0f, post.z));
        vec3 start = vec3_add(post, vec3_scale(out, 0.75f));
        b3Body_SetTransform(w->body, (b3Vec3){start.x, 0.0f, start.z}, b3Quat_identity);
        b3Body_SetLinearVelocity(w->body, (b3Vec3){-out.x * 2.5f, 0.0f, -out.z * 2.5f});
        w->rammed = false;
        uint32_t before = f->outbox.cues_by_id[GAME_CUE_BUMPER];
        run(f, 0.3f);
        kicks += f->outbox.cues_by_id[GAME_CUE_BUMPER] > before ? 1 : 0;
        CHECK(!w->kicked);
        run(f, 1.5f);
        CHECK(w->mode == DREIDEL_ON_BOARD && !w->benched); // still on the table
    }
    CHECK(kicks >= 4);
    fixture_free(f);
}

// The carousel turns, and a post coming at a resting dreidel kicks it.
static void test_bumpers_move(void) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    arena_set(&f->runtime, game, FEATURE_POT | FEATURE_BUMPERS, true);
    run(f, 0.1f);
    vec3 was = game->arena.bumper_at[0];
    run(f, 1.0f);
    vec3 now = game->arena.bumper_at[0];
    CHECK(planar_distance(was, now) > 0.1f);
    // Every post stays clear of the Pot's lip and a dreidel's width from the edge.
    for (int k = 0; k < 600; ++k) {
        run(f, 0.05f);
        for (int i = 0; i < BUMPER_COUNT; ++i) {
            vec3 p = game->arena.bumper_at[i];
            CHECK(planar_length(p) - BUMPER_RADIUS > POT_LIP + 0.5f);
            CHECK(edge_distance(p) - BUMPER_RADIUS > 2.0f * DREIDEL_RADIUS);
        }
    }
    fixture_free(f);
}

static void test_the_bully_shoves(void) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    dreidels_enter(&f->runtime, game, BULLY, vec3_make(0.0f, 0.0f, 0.2f), 0.0f);
    dreidel *bully = &game->dreidels[BULLY];
    game->dreidels[PLAYER].invulnerable = 0.0f;
    b3Body_SetTransform(game->dreidels[PLAYER].body, (b3Vec3){0.0f, 0.0f, 1.2f}, b3Quat_identity);
    for (int k = 0; k < 30 && f->outbox.cues_by_id[GAME_CUE_SHOVE] == 0; ++k) {
        bully->wish = vec3_make(0.0f, 0.0f, 1.0f);
        bully->stagger = 0.0f;
        run(f, 0.03f);
    }
    CHECK(f->outbox.cues_by_id[GAME_CUE_SHOVE] >= 1);
    fixture_free(f);
}

static void test_every_night_sets_up(void) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    for (int night = 1; night <= NIGHT_COUNT + 3; ++night) {
        nights_begin(&f->runtime, game, night);
        CHECK(game->night_total > 0);
        CHECK(game->night_left == game->night_total);
        int on = 0;
        for (int i = 1; i < DREIDEL_COUNT; ++i) {
            on += game->dreidels[i].benched ? 0 : 1;
        }
        CHECK(on >= 1 && on <= game->onboard_max);
        game->phase = PHASE_PLAYING;
        run(f, 3.0f); // the table rises, the rivals play, nothing breaks
        for (int i = 0; i < DREIDEL_COUNT; ++i) {
            vec3 p = body_position(f, i);
            CHECK(isfinite(p.x) && isfinite(p.y) && isfinite(p.z));
        }
        game->lives = START_LIVES;
    }
    fixture_free(f);
}

// ── Bosses ─────────────────────────────────────────────────────────────────

// Night `night` with its rivals gone: its boss drops in and lands.
static fixture *boss_fight(int night) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    nights_begin(&f->runtime, game, night);
    game->phase = PHASE_PLAYING;
    game->night_time = 60.0f;
    for (int i = 1; i < BOSS; ++i) {
        dreidels_bench(&f->runtime, game, i);
    }
    int q = 0;
    for (int k = 0; k < game->queue_len; ++k) {
        if (game->queue[k] >= BOSS) {
            game->queue[q++] = game->queue[k];
        }
    }
    game->queue_len = q;
    game->night_left = q;
    game->letter_spawn = 1e9f;
    for (int guard = 0; guard < 40; ++guard) {
        run(f, 0.1f);
        const dreidel *b = &game->dreidels[BOSS];
        if (!b->benched && !b->dropping && b->invulnerable <= 0.0f) {
            break;
        }
    }
    return f;
}

static void test_a_boss_drops_in_once_the_rivals_are_gone(void) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    CHECK(game->queue[game->queue_len - 1] == BOSS); // last in line
    for (int i = 1; i < BOSS; ++i) {
        dreidels_bench(&f->runtime, game, i);
    }
    game->queue_len = 1;
    game->queue[0] = BOSS;
    game->night_left = 1;
    run(f, 0.5f);
    CHECK(game->dreidels[BOSS].benched); // a beat first
    const dreidel *b = &game->dreidels[BOSS];
    for (int guard = 0; guard < 600 && b->benched; ++guard) {
        run(f, DT);
    }
    CHECK(!b->benched);
    CHECK(b->type == TYPE_BOSS + BOSS_TOP);
    CHECK(b->size == BOSS_SIZE);
    CHECK(b->dropping);
    CHECK(body_position(f, BOSS).y > 0.5f);
    run(f, 1.5f);
    CHECK(!b->dropping);
    CHECK(b->mode == DREIDEL_ON_BOARD);
    CHECK(f->outbox.cues_by_id[GAME_CUE_BOSS] >= 2); // the intro, the landing
    fixture_free(f);
}

// How fast a full ram from the player sends `who`, standing in front of it.
static float shoved(fixture *f, int who) {
    game_state *game = &f->runtime.game;
    dreidel *d = &game->dreidels[who];
    dreidel *player = &game->dreidels[PLAYER];
    b3Body_SetTransform(player->body, (b3Vec3){0.0f, 0.0f, 1.0f}, b3Quat_identity);
    b3Body_SetLinearVelocity(player->body, b3Vec3_zero);
    float gap = dreidel_radius(d) + DREIDEL_RADIUS + 0.25f;
    b3Body_SetTransform(d->body, (b3Vec3){0.0f, 0.0f, 1.0f - gap}, b3Quat_identity);
    b3Body_SetLinearVelocity(d->body, b3Vec3_zero);
    d->think = 1e9f;
    d->trick = 1e9f;
    d->recover = 1e9f;
    d->reel = 5.0f; // it stands still while the ram charges
    player->heading = 0.0f;
    headless_key(f->bridge, BRIDGE_KEY_SPACE, true);
    run(f, CHARGE_SECONDS + 0.05f);
    headless_key(f->bridge, BRIDGE_KEY_SPACE, false);
    run(f, 0.1f);
    return -dreidel_velocity(game, who).z;
}

static void test_a_ram_only_shoves_a_boss(void) {
    fixture *f = boss_fight(1);
    float boss = shoved(f, BOSS);
    fixture_free(f);
    f = playing();
    f->runtime.game.dreidels[WANDERER].think = 1e9f;
    float rival = shoved(f, WANDERER);
    fixture_free(f);
    CHECK(boss > 1.0f);
    CHECK(boss < 0.5f * rival);
}

// A giant being hauled back from the lip cannot be hit either, and the page
// is told that is why (it has not "just landed").
static void test_a_hauled_boss_turns_a_ram_away(void) {
    fixture *f = boss_fight(1);
    game_state *game = &f->runtime.game;
    dreidel *boss = &game->dreidels[BOSS];
    dreidel *player = &game->dreidels[PLAYER];
    b3Body_SetTransform(player->body, (b3Vec3){0.0f, 0.0f, 1.0f}, b3Quat_identity);
    b3Body_SetLinearVelocity(player->body, b3Vec3_zero);
    player->heading = 0.0f; // facing -Z, at the boss
    player->invulnerable = 0.0f;
    float gap = dreidel_radius(boss) + DREIDEL_RADIUS + 0.25f;
    b3Body_SetTransform(boss->body, (b3Vec3){0.0f, 0.0f, 1.0f - gap}, b3Quat_identity);
    b3Body_SetLinearVelocity(boss->body, b3Vec3_zero);
    boss->invulnerable = 0.0f;
    boss->think = 1e9f;
    boss->trick = 1e9f;
    boss->recover = 1e9f;
    headless_key(f->bridge, BRIDGE_KEY_W, true);
    press(f, BRIDGE_KEY_SPACE);
    // Kept being hauled the whole time, a little sideways each step.
    for (int k = 0; k < (int)(0.4f * (float)APP_STEP_HZ); ++k) {
        vec3 p = dreidel_position(game, BOSS);
        boss->haul = 1.0f;
        boss->haul_to = vec3_make(p.x + 0.004f, 0.0f, p.z);
        run(f, DT);
    }
    CHECK(boss->stagger == 0.0f);
    CHECK(f->outbox.cues_by_id[GAME_CUE_SHIELD] >= 1);
    CHECK(f->outbox.last_cue_value[GAME_CUE_SHIELD] == (float)PLAYER);
    CHECK(f->outbox.last_cue_extra[GAME_CUE_SHIELD] == (float)BOSS);
    CHECK(f->outbox.last_cue_other[GAME_CUE_SHIELD] == (float)SHIELD_HAULED);
    CHECK(player->dash_cooldown == 0.0f);
    fixture_free(f);
}

static void test_rams_in_a_row_shove_a_boss_further(void) {
    fixture *f = boss_fight(1);
    game_state *game = &f->runtime.game;
    float first = bosses_take(&f->runtime, game, BOSS, PLAYER);
    run(f, 0.5f);
    float second = bosses_take(&f->runtime, game, BOSS, PLAYER);
    run(f, BOSS_CHAIN_SECONDS + 0.1f);
    float later = bosses_take(&f->runtime, game, BOSS, PLAYER);
    CHECK(second > first * 1.1f);
    CHECK(fabsf(later - first) < 1e-4f);
    CHECK(game->dreidels[BOSS].reel > 0.0f);
    fixture_free(f);
}

static void test_the_golden_giant_wants_a_perfect_ram(void) {
    fixture *f = boss_fight(5);
    game_state *game = &f->runtime.game;
    CHECK(game->dreidels[BOSS].type == TYPE_BOSS + BOSS_GOLDEN);
    game->dreidels[PLAYER].dash_perfect = false;
    CHECK(bosses_take(&f->runtime, game, BOSS, PLAYER) <= GOLDEN_TAKE);
    game->dreidels[PLAYER].dash_perfect = true;
    CHECK(bosses_take(&f->runtime, game, BOSS, PLAYER) > 0.3f);
    fixture_free(f);
}

// Thrown over the edge, a boss catches itself on the lip once; the next ram
// sends it over, and the night is won.
static void test_a_boss_teeters_then_falls(void) {
    fixture *f = boss_fight(1);
    game_state *game = &f->runtime.game;
    dreidel *b = &game->dreidels[BOSS];
    b3Body_SetTransform(b->body, (b3Vec3){2.7f, 0.0f, 0.0f}, b3Quat_identity);
    b3Body_SetLinearVelocity(b->body, (b3Vec3){3.0f, 0.0f, 0.0f});
    b->rammed = true;
    b->stagger = 0.4f;
    run(f, 0.5f);
    CHECK(b->mode == DREIDEL_ON_BOARD);
    CHECK(b->teeter > 0.0f);
    CHECK(b->saves == 0);
    CHECK(bosses_take(&f->runtime, game, BOSS, PLAYER) >= 1.0f); // the full ram, now
    b3Body_SetLinearVelocity(b->body, (b3Vec3){3.0f, 0.0f, 0.0f});
    b->rammed = true;
    b->stagger = 0.4f;
    run(f,
        2.5f); // a giant's wide hull slides along the lip before it is out (the fall's 1.2 s cap)
    CHECK(b->mode != DREIDEL_ON_BOARD || b->benched);
    CHECK(game->bosses_beaten == 1);
    CHECK(game->phase == PHASE_CLEARED);
    CHECK(game->score >= bosses_points(BOSS_TOP));
    fixture_free(f);
}

// The Whirlwind's blast throws you; a ram while it spins up stops it.
static void test_the_whirlwind(void) {
    fixture *f = boss_fight(6);
    game_state *game = &f->runtime.game;
    dreidel *b = &game->dreidels[BOSS];
    CHECK(b->type == TYPE_BOSS + BOSS_WHIRL);
    vec3 at = body_position(f, BOSS);
    dreidel *player = &game->dreidels[PLAYER];
    b3Body_SetTransform(player->body, (b3Vec3){at.x + 1.3f, 0.0f, at.z}, b3Quat_identity);
    player->invulnerable = 0.0f;
    b->trick = 0.0f;
    b->stagger = 0.0f; // free to act (it may have met a moving bumper coming in)
    run(f, 2.0f * DT);
    CHECK(b->spin_up > 0.0f);
    run(f, WHIRL_SPIN_UP + 0.05f);
    CHECK(player->stagger > 0.0f);
    CHECK(dreidel_velocity(game, PLAYER).x > 1.5f);
    fixture_free(f);
    // Again, and this time a ram breaks it.
    f = boss_fight(6);
    game = &f->runtime.game;
    b = &game->dreidels[BOSS];
    player = &game->dreidels[PLAYER];
    at = body_position(f, BOSS);
    b3Body_SetTransform(player->body, (b3Vec3){at.x + 1.3f, 0.0f, at.z}, b3Quat_identity);
    player->invulnerable = 0.0f;
    b->trick = 0.0f;
    b->stagger = 0.0f;
    run(f, 2.0f * DT);
    CHECK(b->spin_up > 0.0f);
    bosses_take(&f->runtime, game, BOSS, PLAYER);
    CHECK(b->spin_up == 0.0f);
    CHECK(b->dizzy >= WHIRL_STOPPED_DIZZY - 0.01f);
    fixture_free(f);
}

// Mother Star hatches little ones; they are extra, not on tonight's list.
static void test_mother_star_hatches(void) {
    fixture *f = boss_fight(3);
    game_state *game = &f->runtime.game;
    dreidel *b = &game->dreidels[BOSS];
    CHECK(b->type == TYPE_BOSS + BOSS_MOTHER);
    game->dreidels[PLAYER].invulnerable = 0.0f;
    b->trick = 0.0f;
    b->reel = 0.0f;
    run(f, HATCH_SECONDS + 0.1f);
    int mini = -1;
    for (int i = MINI_0; i < DREIDEL_COUNT; ++i) {
        if (!game->dreidels[i].benched) {
            mini = i;
        }
    }
    CHECK(mini >= 0);
    if (mini < 0) {
        fixture_free(f);
        return;
    }
    CHECK(game->dreidels[mini].type == TYPE_MINI);
    CHECK(game->dreidels[mini].size == MINI_SIZE);
    int left = game->night_left;
    knock_off(f, mini, 3.1f);
    run(f, 1.0f);
    CHECK(game->night_left == left);
    CHECK(game->score >= SCORE_MINI);
    fixture_free(f);
}

// Only a throw puts a giant in the Pot: walking, it stops at the rim.
static void test_a_boss_does_not_walk_into_the_pot(void) {
    fixture *f = boss_fight(3);
    game_state *game = &f->runtime.game;
    dreidel *b = &game->dreidels[BOSS];
    b->trick = 1e9f;
    b3Body_SetTransform(b->body, (b3Vec3){0.3f, 0.0f, 0.0f}, b3Quat_identity);
    run(f, 0.5f);
    CHECK(b->mode == DREIDEL_ON_BOARD);
    CHECK(planar_length(body_position(f, BOSS)) >= POT_RADIUS);
    fixture_free(f);
}

// The Ice Skater sees a charge aimed at it and steps aside; then it wobbles.
static void test_the_ice_skater_sidesteps_a_charge(void) {
    fixture *f = boss_fight(2);
    game_state *game = &f->runtime.game;
    dreidel *b = &game->dreidels[BOSS];
    CHECK(b->type == TYPE_BOSS + BOSS_SKATER);
    dreidel *player = &game->dreidels[PLAYER];
    b3Body_SetTransform(b->body, (b3Vec3){0.0f, 0.0f, -0.6f}, b3Quat_identity);
    b3Body_SetTransform(player->body, (b3Vec3){0.0f, 0.0f, 1.2f}, b3Quat_identity);
    player->invulnerable = 0.0f;
    b->reel = 0.0f;
    b->dizzy = 0.0f;
    b->dodge_cooldown = 0.0f;
    headless_key(f->bridge, BRIDGE_KEY_W, true);
    headless_key(f->bridge, BRIDGE_KEY_SPACE, true);
    run(f, 0.35f);
    CHECK(b->dodge_left > 0.0f || b->dizzy > 0.0f);
    headless_key(f->bridge, BRIDGE_KEY_SPACE, false);
    headless_key(f->bridge, BRIDGE_KEY_W, false);
    fixture_free(f);
}

// A boss's landing close-up: slow motion with the camera on the boss.
static void boss_close_up(fixture *f) {
    game_state *game = &f->runtime.game;
    view_cutin(&f->runtime, game, CUTIN_BOSS, vec3_make(-1.5f, 0.0f, -1.5f),
               vec3_make(1.0f, 0.0f, 0.0f));
    CHECK(view_closeup_holds_player(game));
}

// Run until the camera is back from the close-up (real time: about a second).
static void until_close_up_ends(fixture *f) {
    for (int guard = 0; guard < 4 * APP_STEP_HZ && view_closeup_holds_player(&f->runtime.game);
         ++guard) {
        run(f, DT);
    }
    CHECK(!view_closeup_holds_player(&f->runtime.game));
}

// While a close-up looks away (a boss's landing, Miracle Spin's start), the
// player is not hit, not thrown off, and a ram let go waits for the camera.
static void test_a_close_up_holds_the_player(void) {
    // A rival's ram arriving during it: stopped, no hit.
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    dreidel *player = &game->dreidels[PLAYER];
    dreidel *charger = &game->dreidels[CHARGER];
    b3Body_SetTransform(player->body, (b3Vec3){0.0f, 0.0f, 2.5f}, b3Quat_identity);
    b3Body_SetTransform(charger->body, (b3Vec3){0.0f, 0.0f, 1.7f}, b3Quat_identity);
    boss_close_up(f);
    charger->aim = vec3_make(0.0f, 0.0f, 1.0f);
    charger->dash_buffer = DASH_BUFFER;
    run(f, 0.8f);
    CHECK(player->stagger == 0.0f);
    CHECK(player->mode == DREIDEL_ON_BOARD);
    CHECK(game->lives == START_LIVES);
    CHECK(f->outbox.cues_by_id[GAME_CUE_SHIELD] == 0); // nothing said off screen
    until_close_up_ends(f);
    CHECK(player->mode == DREIDEL_ON_BOARD);
    fixture_free(f);

    // Thrown toward the lip as it starts (a landing's thump): the lip holds,
    // and so it does for the keys.
    f = playing();
    game = &f->runtime.game;
    player = &game->dreidels[PLAYER];
    b3Body_SetTransform(player->body, (b3Vec3){2.5f, 0.0f, 0.0f}, b3Quat_identity);
    boss_close_up(f);
    dreidels_throw(game, PLAYER, vec3_make(1.0f, 0.0f, 0.0f), BOSS_LANDING_PUSH + 0.6f, 0.2f);
    headless_key(f->bridge, BRIDGE_KEY_D, true);
    until_close_up_ends(f);
    headless_key(f->bridge, BRIDGE_KEY_D, false);
    run(f, DT);
    CHECK(player->mode == DREIDEL_ON_BOARD);
    CHECK(game->lives == START_LIVES);
    fixture_free(f);

    // A ram let go in it waits, then goes as the camera comes back. A charge
    // held through it neither grows nor fizzles.
    f = playing();
    game = &f->runtime.game;
    player = &game->dreidels[PLAYER];
    boss_close_up(f);
    press(f, BRIDGE_KEY_SPACE);
    run(f, 0.5f);
    CHECK(f->outbox.cues_by_id[GAME_CUE_DASH] == 0);
    CHECK(player->dash_buffer > 0.0f);
    until_close_up_ends(f);
    run(f, 2.0f * DT);
    CHECK(f->outbox.cues_by_id[GAME_CUE_DASH] == 1);
    run(f, 1.0f);
    headless_key(f->bridge, BRIDGE_KEY_SPACE, true);
    run(f, 0.2f);
    float charge = player->charge;
    boss_close_up(f);
    run(f, 0.6f);
    CHECK(player->charging);
    CHECK(player->charge == charge);
    until_close_up_ends(f);
    headless_key(f->bridge, BRIDGE_KEY_SPACE, false);
    fixture_free(f);
}

// Mashing during a close-up does not throw away the ram already let go: a
// PERFECT one goes, PERFECT, once the camera is back.
static void test_a_close_up_keeps_the_ram_let_go(void) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    headless_key(f->bridge, BRIDGE_KEY_SPACE, true);
    run(f, CHARGE_SECONDS + 0.05f); // full, in the PERFECT window
    boss_close_up(f);
    headless_key(f->bridge, BRIDGE_KEY_SPACE, false);
    run(f, 0.1f);
    for (int k = 0; k < 4; ++k) {
        press(f, BRIDGE_KEY_SPACE);
        run(f, 0.1f);
    }
    CHECK(f->outbox.cues_by_id[GAME_CUE_DASH] == 0);
    CHECK(!game->dreidels[PLAYER].charging);
    until_close_up_ends(f);
    run(f, 2.0f * DT);
    CHECK(f->outbox.cues_by_id[GAME_CUE_DASH] == 1);
    CHECK(f->outbox.last_cue_extra[GAME_CUE_DASH] == 2.0f); // PERFECT
    fixture_free(f);
}

// A click in a close-up, then the pointer moved (button up: the page sends no
// event, only the position) before the camera is back: the ram goes where the
// pointer is then, not where it was clicked.
static void test_a_close_up_mouse_ram_goes_where_the_pointer_ends_up(void) {
    fixture *f = playing();
    park_bots(f);
    game_state *game = &f->runtime.game;
    run(f, 0.05f);
    vec3 me = dreidel_position(game, PLAYER);
    vec3 left =
        mat4_transform_point(game->view_projection, vec3_add(me, vec3_make(-1.5f, 0.0f, 0.0f)));
    vec3 right =
        mat4_transform_point(game->view_projection, vec3_add(me, vec3_make(1.5f, 0.0f, 0.0f)));
    boss_close_up(f);
    run(f, 0.1f);
    headless_click(f->bridge, right.x, right.y);
    run(f, 0.1f);
    CHECK(f->outbox.cues_by_id[GAME_CUE_DASH] == 0);
    headless_hover(f->bridge, left.x, left.y);
    until_close_up_ends(f);
    run(f, 2.0f * DT);
    CHECK(f->outbox.cues_by_id[GAME_CUE_DASH] == 1);
    b3Vec3 v = b3Body_GetLinearVelocity(game->dreidels[PLAYER].body);
    CHECK(v.x < -1.0f);
    CHECK(fabsf(v.z) < 0.5f * fabsf(v.x));
    fixture_free(f);
}

// Miracle Spin's close-up is on the player, who neither hits nor is hit in
// it: its eight seconds start once the camera is back.
static void test_miracle_spin_starts_after_its_close_up(void) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    miracle_start(&f->runtime, game);
    CHECK(view_closeup_holds_player(game));
    run(f, 0.5f);
    CHECK(game->miracle == MIRACLE_SECONDS);
    until_close_up_ends(f);
    CHECK(game->miracle > MIRACLE_SECONDS - 0.01f);
    run(f, 1.0f);
    CHECK(fabsf(game->miracle - (MIRACLE_SECONDS - 1.0f)) < 0.05f);
    fixture_free(f);
}

// A boss landing during a knockout's close-up is not shown, but the camera is
// away all the same: the player is held to the end of that close-up.
static void test_a_boss_landing_in_a_knockout_close_up_holds(void) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    dreidel *player = &game->dreidels[PLAYER];
    b3Body_SetTransform(player->body, (b3Vec3){2.5f, 0.0f, 0.0f}, b3Quat_identity);
    view_cutin(&f->runtime, game, CUTIN_KO, vec3_make(-2.5f, 0.0f, 0.0f),
               vec3_make(-1.0f, 0.0f, 0.0f));
    CHECK(game->cutin_kind == CUTIN_KO);
    CHECK(!view_closeup_holds_player(game));
    run(f, 0.2f);
    view_cutin(&f->runtime, game, CUTIN_BOSS, vec3_make(-1.5f, 0.0f, -1.5f),
               vec3_make(1.0f, 0.0f, 0.0f));
    CHECK(game->cutin_kind == CUTIN_KO); // not shown
    CHECK(view_closeup_holds_player(game));
    dreidels_throw(game, PLAYER, vec3_make(1.0f, 0.0f, 0.0f), BOSS_LANDING_PUSH + 0.6f, 0.2f);
    until_close_up_ends(f);
    run(f, DT);
    CHECK(player->mode == DREIDEL_ON_BOARD);
    CHECK(game->lives == START_LIVES);
    CHECK(!game->closeup_pending);
    fixture_free(f);
}

// The second Hound Brother landing during the first one's close-up: its thump
// does not throw the held player.
static void test_a_second_landing_does_not_throw_the_held_player(void) {
    fixture *f = boss_fight(7);
    game_state *game = &f->runtime.game;
    dreidel *player = &game->dreidels[PLAYER];
    dreidel *b2 = &game->dreidels[BOSS_2];
    CHECK(!b2->benched || game->queue_len > 0);
    for (int guard = 0; guard < 8 * APP_STEP_HZ && b2->benched; ++guard) {
        run(f, DT);
    }
    CHECK(!b2->benched);
    run(f, 1.5f);                            // both down, any close-up over
    dreidels_bench(&f->runtime, game, BOSS); // the other brother out of the way
    for (int guard = 0; guard < 4 * APP_STEP_HZ && player->mode != DREIDEL_ON_BOARD; ++guard) {
        run(f, DT);
    }
    CHECK(player->mode == DREIDEL_ON_BOARD);
    // The spot below is on this bumper's track: wherever the fight left it, it
    // must not be there, or the brother comes down inside it.
    b3Body_Disable(game->arena.bumpers[1]);
    b3Body_SetTransform(player->body, (b3Vec3){-1.6f, 0.0f, 1.6f}, b3Quat_identity);
    b3Body_SetLinearVelocity(player->body, b3Vec3_zero);
    player->invulnerable = 0.0f;
    player->stagger = 0.0f;
    b3Body_SetTransform(b2->body, (b3Vec3){-0.6f, 0.12f, 1.6f}, b3Body_GetRotation(b2->body));
    b3Body_SetLinearVelocity(b2->body, (b3Vec3){0.0f, -2.0f, 0.0f});
    b2->dropping = true;
    b2->timer = 0.0f;
    boss_close_up(f);
    for (int guard = 0; guard < 2 * APP_STEP_HZ && b2->dropping; ++guard) {
        run(f, DT);
    }
    CHECK(!b2->dropping);
    CHECK(view_closeup_holds_player(game));
    CHECK(player->mode == DREIDEL_ON_BOARD);
    CHECK(player->stagger == 0.0f);
    fixture_free(f);
}

// The hold at the Pot's rim: thrown toward the hole in a close-up, the player
// stays on the board.
static void test_a_close_up_holds_the_player_at_the_pot(void) {
    fixture *f = playing();
    game_state *game = &f->runtime.game;
    nights_begin(&f->runtime, game, 3);
    game->phase = PHASE_PLAYING;
    for (int i = 1; i < DREIDEL_COUNT; ++i) {
        dreidels_bench(&f->runtime, game, i);
    }
    game->queue_len = 0;
    game->letter_spawn = 1e9f;
    CHECK(arena_has_pot(game));
    dreidel *player = &game->dreidels[PLAYER];
    b3Body_SetTransform(player->body, (b3Vec3){0.0f, 0.0f, POT_LIP + 0.5f}, b3Quat_identity);
    b3Body_SetLinearVelocity(player->body, b3Vec3_zero);
    player->invulnerable = 0.0f;
    boss_close_up(f);
    dreidels_throw(game, PLAYER, vec3_make(0.0f, 0.0f, -1.0f), BOSS_LANDING_PUSH + 0.6f, 0.2f);
    headless_key(f->bridge, BRIDGE_KEY_W, true);
    until_close_up_ends(f);
    headless_key(f->bridge, BRIDGE_KEY_W, false);
    run(f, DT);
    CHECK(player->mode == DREIDEL_ON_BOARD);
    CHECK(!player->in_pot);
    CHECK(game->lives == START_LIVES);
    fixture_free(f);
}

// Every boss, every night, round again: it comes on, lands and plays.
static void test_every_boss_plays(void) {
    for (int night = 1; night <= NIGHT_COUNT + 1; ++night) {
        fixture *f = boss_fight(night);
        game_state *game = &f->runtime.game;
        CHECK(!game->dreidels[BOSS].benched);
        CHECK(bosses_is_boss(&game->dreidels[BOSS]));
        game->dreidels[PLAYER].invulnerable = 0.0f;
        run(f, 6.0f);
        for (int i = 0; i < DREIDEL_COUNT; ++i) {
            vec3 p = body_position(f, i);
            CHECK(isfinite(p.x) && isfinite(p.y) && isfinite(p.z));
        }
        fixture_free(f);
    }
}

// A real ram (not just bosses_take) during the spin-up leaves it dizzy.
static void test_a_ram_breaks_the_whirlwind(void) {
    fixture *f = boss_fight(6);
    game_state *game = &f->runtime.game;
    dreidel *b = &game->dreidels[BOSS];
    dreidel *player = &game->dreidels[PLAYER];
    // Off to the side, clear of the Pot and the table's pieces.
    b3Body_SetTransform(player->body, (b3Vec3){1.9f, 0.0f, 0.4f}, b3Quat_identity);
    float gap = dreidel_radius(b) + DREIDEL_RADIUS + 0.25f;
    b3Body_SetTransform(b->body, (b3Vec3){1.9f, 0.0f, 0.4f - gap}, b3Quat_identity);
    player->heading = 0.0f;
    player->invulnerable = 0.0f;
    b->spin_up = 10.0f; // spinning up, and not about to go
    b->trick = 1e9f;
    headless_key(f->bridge, BRIDGE_KEY_SPACE, true);
    run(f, CHARGE_SECONDS * 0.5f);
    int hits = b->hits;
    headless_key(f->bridge, BRIDGE_KEY_SPACE, false);
    run(f, 0.2f);
    CHECK(b->hits == hits + 1);
    CHECK(b->spin_up == 0.0f);
    CHECK(b->dizzy > 1.0f);
    fixture_free(f);
}

// On the Derby board a boss lands well clear of the Pot.
static void test_a_boss_lands_clear_of_the_pot(void) {
    for (int night = 3; night <= NIGHT_COUNT; ++night) {
        fixture *f = playing();
        game_state *game = &f->runtime.game;
        nights_begin(&f->runtime, game, night);
        game->phase = PHASE_PLAYING;
        for (int i = 1; i < BOSS; ++i) {
            dreidels_bench(&f->runtime, game, i);
        }
        game->queue_len = 1;
        game->queue[0] = BOSS;
        game->night_left = 1;
        const dreidel *b = &game->dreidels[BOSS];
        for (int guard = 0; guard < 2400 && (b->benched || b->dropping); ++guard) {
            run(f, DT);
        }
        CHECK(!b->benched && !b->dropping);
        CHECK(planar_length(body_position(f, BOSS)) > POT_LIP + dreidel_radius(b));
        fixture_free(f);
    }
}

// ?dev&night=N: a run starts on night N, with that night's table, rivals and
// boss, and the score, candles and bosses of the nights before it. Asked for
// before the scene is in (as the page does, as the app starts), and again on
// the title.
static void test_a_dev_start_on_a_late_night(void) {
    static const int first_rivals[2][2] = {{SPLITTER, HEAVY}, {CHARGER, PRISM}};
    for (int night = 7; night <= 8; ++night) {
        fixture *f = fixture_new();
        headless_dev_start(f->bridge, (uint32_t)night);
        game_headless_scene(f->bridge, false);
        run(f, 0.2f);
        game_state *game = &f->runtime.game;
        CHECK(game->night == night);
        CHECK(game->phase == PHASE_COUNTDOWN);
        CHECK(game->lives == START_LIVES);
        CHECK(game->candles == night - 1);
        CHECK(game->bosses_beaten == night - 1);
        int score = 0;
        for (int k = 1; k < night; ++k) {
            score += SCORE_NIGHT * k;
        }
        CHECK(game->score == score);
        CHECK((game->arena.features & nights_features(night)) == nights_features(night));
        // Tonight's line-up: its first rivals on the board, its boss waiting.
        const int *rivals = first_rivals[night - 7];
        CHECK(!game->dreidels[rivals[0]].benched);
        CHECK(!game->dreidels[rivals[1]].benched);
        int boss = night == 7 ? BOSS_HOUNDS : BOSS_GRAND;
        CHECK(game->dreidels[BOSS].type == TYPE_BOSS + boss);
        bool queued = false;
        for (int k = 0; k < game->queue_len; ++k) {
            queued = queued || game->queue[k] == BOSS;
        }
        CHECK(queued);
        run(f, COUNTDOWN_SECONDS + 0.1f);
        CHECK(game->phase == PHASE_PLAYING);
        // On to the boss: it drops in.
        nights_skip(&f->runtime, game);
        run(f, 2.5f);
        CHECK(!game->dreidels[BOSS].benched);
        // A restart from the title starts on that night again.
        press(f, BRIDGE_KEY_ESCAPE);
        press(f, BRIDGE_KEY_QUIT);
        run(f, 0.1f);
        CHECK(game->phase == PHASE_TITLE);
        press(f, BRIDGE_KEY_ENTER);
        run(f, 0.1f);
        CHECK(game->night == night);
        fixture_free(f);
    }
    // Out of range: ignored.
    fixture *f = fixture_new();
    headless_dev_start(f->bridge, 9);
    game_headless_scene(f->bridge, false);
    run(f, 0.2f);
    CHECK(f->runtime.game.phase == PHASE_TITLE);
    fixture_free(f);
}

int main(void) {
    test_publishes_before_scene();
    test_scene_ready_builds_the_world();
    test_dreidels_stand_on_their_tips();
    test_enter_counts_down_then_plays();
    test_controls_answer_at_once();
    test_reversal_is_quick();
    test_a_ram_has_a_short_lockout();
    test_a_charge_held_too_long_fizzles();
    test_keys_follow_a_turned_camera();
    test_a_drag_turns_the_overview();
    test_a_click_rams_toward_the_pointer();
    test_the_stick_moves_you();
    test_the_aim_shows_while_charging();
    test_an_early_press_still_rams();
    test_you_can_walk_off_the_edge();
    test_rivals_keep_their_footing();
    test_your_own_ram_can_carry_you_off();
    test_being_rammed_off_costs_a_life();
    test_a_ram_throws_the_loser_only();
    test_a_bump_is_only_a_nudge();
    test_a_ram_bends_to_a_rival_near_the_line();
    test_an_unaimed_ram_seeks_nobody();
    test_a_perfect_release();
    test_protection_means_no_contact();
    test_your_own_protection_is_the_reason();
    test_a_hound_snatches_a_letter();
    test_losing_focus_pauses();
    test_restart_and_quit_from_pause();
    test_falling_dreidels_tumble();
    test_ram_credit_scores_a_knockout();
    test_four_letters_start_the_miracle();
    test_duplicate_letter_scores_less();
    test_the_run_ends();
    test_pause_freezes_the_round();
    test_pause_stops_the_scene_clock();
    test_bots_keep_playing();
    test_a_scene_reload_starts_over();
    test_hot_swap();
    test_a_charged_ram_throws_further();
    test_charging_slows_you();
    test_a_charged_ram_wins_head_on();
    test_knockouts_combo();
    test_an_uncredited_fall_counts_but_scores_nothing();
    test_clearing_a_night_lights_a_candle();
    test_the_eighth_night_wins();
    test_into_the_pot();
    test_bots_keep_out_of_the_pot();
    test_a_charged_ram_splits_the_splitter();
    test_the_heavy_shrugs_off_a_tap();
    test_bumpers_kick();
    test_bumpers_only_nudge_wanderers();
    test_bumpers_move();
    test_the_bully_shoves();
    test_every_night_sets_up();
    test_a_boss_drops_in_once_the_rivals_are_gone();
    test_a_ram_only_shoves_a_boss();
    test_a_hauled_boss_turns_a_ram_away();
    test_rams_in_a_row_shove_a_boss_further();
    test_the_golden_giant_wants_a_perfect_ram();
    test_a_boss_teeters_then_falls();
    test_the_whirlwind();
    test_mother_star_hatches();
    test_a_boss_does_not_walk_into_the_pot();
    test_the_ice_skater_sidesteps_a_charge();
    test_a_close_up_holds_the_player();
    test_a_close_up_keeps_the_ram_let_go();
    test_a_close_up_mouse_ram_goes_where_the_pointer_ends_up();
    test_miracle_spin_starts_after_its_close_up();
    test_a_boss_landing_in_a_knockout_close_up_holds();
    test_a_second_landing_does_not_throw_the_held_player();
    test_a_close_up_holds_the_player_at_the_pot();
    test_every_boss_plays();
    test_a_ram_breaks_the_whirlwind();
    test_a_boss_lands_clear_of_the_pot();
    test_a_dev_start_on_a_late_night();
    return check_report();
}
