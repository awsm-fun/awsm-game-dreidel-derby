// YOUR GAME: start here
//
// game.c — the run of nights, the score, and the hooks the runtime calls.
// game.h has the rules, the tuning and the map of the game's other files.

#include "game/internal.h"

#include <stdio.h>

#include "runtime/bridge.h"
#include "runtime/camera.h"

void round_changed(game_state *game) {
    game->hud_timer = 0.0f;
}

// ── The run ────────────────────────────────────────────────────────────────

static void set_paused(game_state *game, bool paused) {
    if (game->paused == paused) {
        return;
    }
    game->paused = paused;
    round_changed(game);
    for (int i = 0; i < DREIDEL_COUNT; ++i) {
        dreidel *d = &game->dreidels[i];
        if (d->benched || d->resting) {
            continue; // already disabled, and must stay so
        }
        // Disabling drops a body's velocities, so they are kept here.
        if (paused) {
            game->paused_velocity[i] = b3Body_GetLinearVelocity(d->body);
            game->paused_spin[i] = b3Body_GetAngularVelocity(d->body);
            b3Body_Disable(d->body);
        } else {
            b3Body_Enable(d->body);
            b3Body_SetLinearVelocity(d->body, game->paused_velocity[i]);
            b3Body_SetAngularVelocity(d->body, game->paused_spin[i]);
        }
    }
}

static void start_run(runtime_state *runtime, game_state *game, float countdown) {
    set_paused(game, false);
    // Started on a later night (?dev&night=N): as if the ones before had been
    // cleared, each for its bonus and no more (no time bonus, no knockouts).
    int night = game->start_night > 1 ? game->start_night : 1;
    game->score = 0;
    for (int k = 1; k < night; ++k) {
        game->score += SCORE_NIGHT * k;
    }
    game->knockouts = 0;
    game->miracles = 0;
    game->bosses_beaten = night - 1;
    game->best_combo = 0;
    game->lives = START_LIVES;
    game->letter_bits = 0;
    game->rng ^= runtime_current_step(runtime) * 2654435761u; // no two runs alike
    if (game->miracle > 0.0f) {
        miracle_end(runtime, game);
    }
    dreidels_place_for_round(runtime, game);
    nights_set_candles(runtime, game, night - 1);
    nights_begin(runtime, game, night);
    pickups_reset(runtime, game);
    game->phase = PHASE_COUNTDOWN;
    game->countdown = countdown;
    game->phase_timer = countdown;
    game->trauma = 0.0f;
    round_changed(game);
}

static void end_run(runtime_state *runtime, game_state *game) {
    game->phase = PHASE_OVER;
    game->phase_timer = 0.0f;
    game->victory = false;
    if (game->miracle > 0.0f) {
        miracle_end(runtime, game);
    }
    runtime_send_cue(runtime, GAME_CUE_NIGHT, (float)game->night,
                     vec3_make((float)NIGHT_CUE_OVER, 0.0f, 0.0f));
    round_changed(game);
}

static void to_title(runtime_state *runtime, game_state *game) {
    set_paused(game, false);
    if (game->miracle > 0.0f) {
        miracle_end(runtime, game);
    }
    dreidels_place_for_round(runtime, game);
    nights_title(runtime, game);
    pickups_reset(runtime, game);
    game->letter_bits = 0;
    game->phase = PHASE_TITLE;
    game->phase_timer = 0.0f;
    round_changed(game);
}

// On from the victory screen: the ninth night, and on.
static void keep_going(runtime_state *runtime, game_state *game) {
    nights_begin(runtime, game, game->night + 1);
    game->phase = PHASE_COUNTDOWN;
    game->countdown = RETRY_COUNTDOWN_SECONDS;
    game->phase_timer = RETRY_COUNTDOWN_SECONDS;
    round_changed(game);
}

// ── Knockouts ──────────────────────────────────────────────────────────────

static int base_points(int type) {
    if (type >= TYPE_BOSS) {
        return bosses_points(type - TYPE_BOSS);
    }
    if (type == TYPE_MINI) {
        return SCORE_MINI;
    }
    static const int points[TYPE_MINI] = {
        [TYPE_YOU] = 0,      [TYPE_CHARGER] = 150, [TYPE_WANDERER] = 100, [TYPE_HOUND] = 100,
        [TYPE_BULLY] = 150,  [TYPE_HEAVY] = 250,   [TYPE_SPLITTER] = 150, [TYPE_TWIN] = 100,
        [TYPE_DODGER] = 200, [TYPE_PRISM] = 200,
    };
    return points[type];
}

// A boss is always the player's: whatever sent it over, they beat it.
static bool credited(const game_state *game, const dreidel *d) {
    return game->time - d->credit_time <= KO_CREDIT_SECONDS || bosses_is_boss(d);
}

bool round_knockout_is_big(const game_state *game, int who) {
    const dreidel *d = &game->dreidels[who];
    if (game->phase != PHASE_PLAYING || !credited(game, d)) {
        return false;
    }
    // A mini is not on tonight's list: it is never the last.
    bool last = game->night_left <= 1 && game->queue_len == 0 && who < MINI_0;
    bool chain = game->combo_timer > 0.0f && game->combo + 1 >= 3;
    return last || chain || d->in_pot || d->type == TYPE_HEAVY || bosses_is_boss(d);
}

void round_knocked_out(runtime_state *runtime, game_state *game, int who) {
    if (game->phase != PHASE_PLAYING) {
        return; // nothing scores behind the title, the results or the interlude
    }
    vec3 at = dreidel_position(game, who);
    at.y = 0.4f; // over the edge it went off, where it can still be seen
    if (who == PLAYER) {
        game->lives = game->lives > 0 ? game->lives - 1 : 0;
        game->combo = 0;
        game->combo_timer = 0.0f;
        view_cue(runtime, game, GAME_CUE_LIFE, (float)game->lives, at,
                 game->player_thrown ? 1.0f : 0.0f);
        if (game->lives == 0) {
            end_run(runtime, game);
        }
        round_changed(game);
        return;
    }

    const dreidel *d = &game->dreidels[who];
    if (d->in_pot) {
        at = vec3_make(0.0f, 0.3f, 0.0f);
    }
    if (credited(game, d)) {
        bool miracle = d->credit_miracle || game->miracle > 0.0f;
        uint32_t flags = d->credit_flags & (KO_CAROM | KO_BAITED | KO_BANK | KO_PERFECT);
        int bonus = 0;
        if (flags & KO_PERFECT) {
            bonus += SCORE_PERFECT;
        }
        if (flags & KO_CAROM) {
            bonus += SCORE_CAROM;
        }
        if (flags & KO_BANK) {
            bonus += SCORE_BANK;
        }
        if (flags & KO_BAITED) {
            bonus += SCORE_BAITED;
        }
        if (d->in_pot) {
            flags |= KO_POT;
            bonus += SCORE_POT;
        }
        if (miracle) {
            flags |= KO_MIRACLE;
        }
        if (game->night_left <= 1 && game->queue_len == 0 && who < MINI_0) {
            flags |= KO_LAST;
        }
        game->combo = game->combo_timer > 0.0f ? game->combo + 1 : 1;
        game->combo_timer = COMBO_SECONDS;
        int multiplier = game->combo < COMBO_MAX ? game->combo : COMBO_MAX;
        if (multiplier > game->best_combo) {
            game->best_combo = multiplier;
        }
        int base = base_points(d->type) * (miracle ? SCORE_KO_MIRACLE_FACTOR : 1);
        int points = (base + bonus) * multiplier;
        game->score += points;
        game->knockouts += 1;
        game->trauma = fmaxf(game->trauma, 0.5f);
        runtime_send_cue(runtime, GAME_CUE_KO_INFO, (float)flags,
                         vec3_make((float)multiplier, (float)d->type, (float)bonus));
        view_cue(runtime, game, GAME_CUE_KO, (float)points, at, (float)who);
        if (multiplier >= 2) {
            view_cue(runtime, game, GAME_CUE_COMBO, (float)multiplier, at, 0.0f);
        }
    }
    if (bosses_is_boss(d) && game->phase == PHASE_PLAYING) {
        bosses_gone(runtime, game, who);
    }
    nights_rival_gone(runtime, game, who);
    round_changed(game);
}

static void update_round(runtime_state *runtime, game_state *game, float dt) {
    switch (game->phase) {
    case PHASE_COUNTDOWN:
        game->phase_timer -= dt;
        if (game->phase_timer <= 0.0f) {
            game->phase = PHASE_PLAYING;
            game->phase_timer = 0.0f;
            round_changed(game);
        }
        break;
    case PHASE_PLAYING:
        // Miracle Spin's seconds start once its close-up is over: in it the
        // player neither hits nor is hit (dreidels_protected).
        if (game->miracle > 0.0f && !view_closeup_holds_player(game)) {
            game->miracle -= dt;
            if (game->miracle <= 0.0f) {
                miracle_end(runtime, game);
            }
        }
        if (game->combo_timer > 0.0f) {
            game->combo_timer -= dt;
            if (game->combo_timer <= 0.0f) {
                game->combo_timer = 0.0f;
                game->combo = 0;
                round_changed(game);
            }
        }
        break;
    case PHASE_OVER:
    case PHASE_CLEARED:
        game->phase_timer += dt;
        break;
    default:
        break;
    }
}

// ── The player's hands ─────────────────────────────────────────────────────

static bool either_held(const runtime_state *runtime, uint32_t a, uint32_t b) {
    return runtime_key_held(runtime, a) || runtime_key_held(runtime, b);
}

// Hold to charge, let go to ram. Space always starts a charge, whatever the
// ram is doing: a release during the lockout after a ram, or while thrown,
// goes the moment it can. Let go just as it fills: PERFECT. Held on, it goes
// weaker, then fizzles and leaves the player wobbling: the skill is when to
// let go.
static void stop_charging(runtime_state *runtime, game_state *game, dreidel *d) {
    d->charging = false;
    d->charge = 0.0f;
    d->overcharge = 0.0f;
    runtime_send_cue(runtime, GAME_CUE_CHARGE, 0.0f, vec3_make(0.0f, 0.0f, 0.0f));
    round_changed(game);
}

// The board under the pointer, at the player's height: where a mouse ram goes.
bool game_pointer_on_board(const runtime_state *runtime, const game_state *game, vec3 *out) {
    ray r = runtime_pointer_ray(runtime, game->pointer_x, game->pointer_y);
    if (r.direction.y > -1e-3f) {
        return false; // at or above the horizon
    }
    float height = dreidel_position(game, PLAYER).y;
    float t = (height - r.origin.y) / r.direction.y;
    *out = vec3_add(r.origin, vec3_scale(r.direction, t));
    return true;
}

static bool aim_at_pointer(const runtime_state *runtime, game_state *game) {
    return game_pointer_on_board(runtime, game, &game->aim_point);
}

static void read_ram(runtime_state *runtime, game_state *game, float dt) {
    dreidel *d = &game->dreidels[PLAYER];
    bool keys = either_held(runtime, BRIDGE_KEY_SPACE, BRIDGE_KEY_SHIFT);
    bool mouse = game->mouse_ram || game->mouse_tapped;
    game->mouse_tapped = false;
    bool held = keys || mouse;
    bool able = game->phase == PHASE_PLAYING && d->mode == DREIDEL_ON_BOARD;
    if (d->dizzy > 0.0f) {
        d->dizzy = fmaxf(0.0f, d->dizzy - dt); // a fizzle: no charging until it passes
    }
    if (!able) {
        if (d->charging) {
            stop_charging(runtime, game, d);
        }
        return;
    }
    // In a close-up (view_closeup_holds_player) a charge holds where it is
    // (no PERFECT moment passes, nothing fizzles unseen), and a ram let go
    // waits for the camera (dreidels.c try_dash).
    bool unseen = view_closeup_holds_player(game);
    if (d->dash_buffer <= 0.0f) {
        game->ram_waits_for_camera = false; // it went (dreidels.c try_dash), or lapsed
    } else if (unseen && !d->charging) {
        game->ram_waits_for_camera = true; // let go before the close-up, still waiting
    }
    if (game->ram_waits_for_camera) {
        // A ram let go in a close-up waits for the camera, and nothing
        // pressed meanwhile takes its place (a mashed key would have thrown a
        // charged or PERFECT one away). A mouse ram goes where the pointer is
        // once the camera is back: where it is now, moved with the button up
        // or not (game_pointer hears only of presses and drags).
        if (!unseen && game->ram_by_mouse) {
            runtime_pointer_now(runtime, &game->pointer_x, &game->pointer_y);
            game->aim_set = aim_at_pointer(runtime, game);
        }
        return;
    }
    if (d->charging) {
        if (held && unseen) {
            return;
        }
        if (held) {
            if (d->charge < 1.0f) {
                d->charge = fminf(1.0f, d->charge + dt / CHARGE_SECONDS);
            } else {
                d->overcharge += dt;
                if (d->overcharge > OVERCHARGE_SECONDS) {
                    stop_charging(runtime, game, d);
                    d->dizzy = FIZZLE_SECONDS;
                    view_glow(game, PLAYER, 0.8f);
                    view_cue(runtime, game, GAME_CUE_NOT_READY, 1.0f,
                             dreidel_position(game, PLAYER), 0.0f);
                }
            }
        } else {
            float level = d->charge;
            bool full = level >= 1.0f;
            bool perfect = full && d->overcharge <= PERFECT_SECONDS;
            if (full && !perfect) {
                level = STRAINED_LEVEL; // held past its moment
            }
            stop_charging(runtime, game, d);
            d->dash_level = level;
            d->dash_perfect = perfect;
            d->dash_buffer = RAM_RELEASE_BUFFER;
            game->aim_set = game->ram_by_mouse && aim_at_pointer(runtime, game);
            game->ram_waits_for_camera = unseen;
        }
        round_changed(game);
        return;
    }
    if (held && d->dizzy <= 0.0f) {
        d->charging = true;
        game->ram_by_mouse = mouse && !keys;
        d->charge = 0.0f;
        d->overcharge = 0.0f;
        d->dash_buffer = 0.0f; // a release still waiting becomes this charge
        view_cue(runtime, game, GAME_CUE_CHARGE, 1.0f, dreidel_position(game, PLAYER), 0.0f);
        round_changed(game);
    }
}

// Screen directions, turned by the camera's yaw (0 for the board views, which
// look along -Z): up is always away from the camera. The countdown takes
// steering too, so the first thing a player learns is safe.
static void read_player(runtime_state *runtime, game_state *game, float dt) {
    if (game->phase != PHASE_PLAYING && game->phase != PHASE_COUNTDOWN) {
        if (game->phase == PHASE_CLEARED) {
            game->dreidels[PLAYER].wish = vec3_make(0.0f, 0.0f, 0.0f);
        }
        return;
    }
    vec3 wish = vec3_make(0.0f, 0.0f, 0.0f);
    wish.x += either_held(runtime, BRIDGE_KEY_D, BRIDGE_KEY_RIGHT) ? 1.0f : 0.0f;
    wish.x -= either_held(runtime, BRIDGE_KEY_A, BRIDGE_KEY_LEFT) ? 1.0f : 0.0f;
    wish.z += either_held(runtime, BRIDGE_KEY_S, BRIDGE_KEY_DOWN) ? 1.0f : 0.0f;
    wish.z -= either_held(runtime, BRIDGE_KEY_W, BRIDGE_KEY_UP) ? 1.0f : 0.0f;
    // A touch screen's stick: analog, so a light push is a slow walk.
    float stick_x;
    float stick_y;
    runtime_stick(runtime, &stick_x, &stick_y);
    wish.x += stick_x;
    wish.z -= stick_y;
    wish = clamp_unit(wish);
    float c = cosf(game->control_yaw);
    float sn = sinf(game->control_yaw);
    // Right is (cos, 0, -sin); toward the camera is (sin, 0, cos).
    game->dreidels[PLAYER].wish =
        vec3_make(wish.x * c + wish.z * sn, 0.0f, -wish.x * sn + wish.z * c);
    read_ram(runtime, game, dt);
}

// ═══ Hooks ═════════════════════════════════════════════════════════════════

void game_init(runtime_state *runtime, game_state *game) {
    *game = (game_state){0};
    game->dreidel_hull = dreidels_hull(1.0f); // one for the process (dreidels.c)
    game->rng = 0xC0FFEEu;
    game->candles_shown = -1;
    view_camera(runtime, game, 0.0f);
}

void game_scene_begin(runtime_state *runtime, game_state *game) {
    // The runtime destroyed every slot and its statics; these bodies are ours.
    dreidels_destroy(game);
    b3HullData *hull = game->dreidel_hull;
    int start_night = game->start_night;
    uint32_t rng = game->rng;
    bool calm = game->calm;
    int camera_mode = game->camera_mode;
    float look_yaw = game->look_yaw;
    float look_pitch = game->look_pitch;
    float look_zoom = game->look_zoom;
    *game = (game_state){0};
    game->dreidel_hull = hull;
    game->start_night = start_night;
    game->rng = rng;
    game->calm = calm;
    game->camera_mode = camera_mode;
    game->look_yaw = look_yaw;
    game->look_pitch = look_pitch;
    game->look_zoom = look_zoom;
    game->candles_shown = -1;
    runtime_set_time_scale(runtime, 1.0f);
    view_camera(runtime, game, 0.0f);
}

void game_scene_ready(runtime_state *runtime, game_state *game) {
    dreidels_build_world(runtime, game);
    game->phase = PHASE_TITLE;
    game->lives = START_LIVES;
    game->lens_sent = 0.0f; // a fresh scene has its own lens
    view_bind(runtime, game);
    arena_bind(runtime, game);
    pickups_bind(runtime, game);
    nights_title(runtime, game);
    printf("app: Dreidel Derby ready\n");
    if (game->start_night > 1) {
        start_run(runtime, game, COUNTDOWN_SECONDS); // asked for before the scene was in
    }
}

// ?dev&night=N (dom/runtime/main.js): every run starts on night N (1..8), so
// a late night can be checked without playing up to it. Straight away if the
// title is up; else when the scene is (game_scene_ready). The page keeps no
// records from such a page (dom/game.js).
void game_dev_start(runtime_state *runtime, game_state *game, uint32_t level) {
    if (level < 1 || level > NIGHT_COUNT) {
        return;
    }
    game->start_night = (int)level;
    if (runtime_scene_ready(runtime) && game->phase == PHASE_TITLE) {
        start_run(runtime, game, COUNTDOWN_SECONDS);
    }
}

// The mouse. The left button rams as Space does (hold to charge, let go),
// aimed at the board under the pointer. A right- (or middle-) drag turns the
// cameras that do not steer themselves (the overview and the close camera),
// and the wheel zooms them; the keys follow the turn. A touch screen has its
// own controls (dom/game/touch.js), so touches on the board do nothing.
void game_pointer(runtime_state *runtime, game_state *game, const runtime_pointer *pointer) {
    (void)runtime;
    if (pointer->kind != RUNTIME_POINTER_WHEEL) {
        if (pointer->device == BRIDGE_POINTER_TOUCH) {
            return;
        }
        game->pointer_x = pointer->ndc_x;
        game->pointer_y = pointer->ndc_y;
    }
    if (pointer->kind == RUNTIME_POINTER_UP) {
        game->mouse_ram = false; // whichever button: the press is over
        return;
    }
    if (pointer->kind == RUNTIME_POINTER_DOWN) {
        if (pointer->button == 0 && game->phase != PHASE_TITLE && !game->paused) {
            game->mouse_ram = true;
            game->mouse_tapped = true;
        }
        return;
    }
    bool free_camera = game->camera_mode == CAMERA_OVERVIEW || game->camera_mode == CAMERA_CLOSE;
    if (!free_camera || game->phase == PHASE_TITLE) {
        return;
    }
    const uint32_t turn_buttons = 2u | 4u; // right, middle
    if (pointer->kind == RUNTIME_POINTER_MOVE && (pointer->buttons & turn_buttons) != 0) {
        game->look_yaw = wrap_angle(game->look_yaw - pointer->dx * LOOK_YAW_PER_PIXEL);
        game->look_pitch = clampf(game->look_pitch + pointer->dy * LOOK_PITCH_PER_PIXEL,
                                  LOOK_PITCH_LOW, LOOK_PITCH_HIGH);
    } else if (pointer->kind == RUNTIME_POINTER_WHEEL) {
        game->look_zoom = clampf(game->look_zoom + pointer->dy * LOOK_ZOOM_PER_PIXEL, LOOK_ZOOM_IN,
                                 LOOK_ZOOM_OUT);
    }
}

void game_key(runtime_state *runtime, game_state *game, uint32_t key, bool down) {
    if (!down) {
        return; // the ram's release is read from the held keys
    }
    bool live = game->phase == PHASE_PLAYING || game->phase == PHASE_COUNTDOWN ||
                game->phase == PHASE_CLEARED;

    if (key == BRIDGE_KEY_SKIP) {
        nights_skip(runtime, game);
        return;
    }
    if (key == BRIDGE_KEY_CAMERA) {
        game->camera_mode = (game->camera_mode + 1) % CAMERA_MODES;
        game->look_yaw = 0.0f; // each camera starts from its own view
        game->look_pitch = 0.0f;
        game->look_zoom = 0.0f;
        round_changed(game);
        return;
    }
    if (key == BRIDGE_KEY_AWAY) { // the page lost focus
        game->mouse_ram = false;
        if (live) {
            set_paused(game, true);
        }
        return;
    }
    if (game->paused) {
        if (key == BRIDGE_KEY_ESCAPE || key == BRIDGE_KEY_ENTER || key == BRIDGE_KEY_SPACE) {
            set_paused(game, false);
        } else if (key == BRIDGE_KEY_R) {
            start_run(runtime, game, RETRY_COUNTDOWN_SECONDS);
        } else if (key == BRIDGE_KEY_QUIT) {
            to_title(runtime, game);
        }
        return;
    }
    if (live) {
        if (key == BRIDGE_KEY_ESCAPE) {
            set_paused(game, true);
        }
        return;
    }
    if (game->phase == PHASE_TITLE) {
        if (key == BRIDGE_KEY_ENTER || key == BRIDGE_KEY_SPACE) {
            start_run(runtime, game, COUNTDOWN_SECONDS);
        }
    } else if (game->phase_timer > RESULTS_LOCK_SECONDS) {
        if (game->victory && (key == BRIDGE_KEY_ENTER || key == BRIDGE_KEY_SPACE)) {
            keep_going(runtime, game);
        } else if (key == BRIDGE_KEY_ENTER || key == BRIDGE_KEY_SPACE || key == BRIDGE_KEY_R) {
            start_run(runtime, game, RETRY_COUNTDOWN_SECONDS);
        } else if (key == BRIDGE_KEY_QUIT || key == BRIDGE_KEY_ESCAPE) {
            to_title(runtime, game);
        }
    }
}

void game_update(runtime_state *runtime, game_state *game, float dt) {
    const float real_dt = 1.0f / (float)APP_STEP_HZ; // the camera keeps real time
    if (game->paused) {
        view_camera(runtime, game, 0.0f); // still follows the window's shape
        return;
    }
    game->time += dt;
    game->calm = runtime_key_held(runtime, BRIDGE_KEY_CALM);
    view_camera(runtime, game, real_dt);
    update_round(runtime, game, dt);
    read_player(runtime, game, dt);
    bots_update(runtime, game, dt);
    dreidels_update(runtime, game, dt);
    pickups_update(runtime, game, dt);
    nights_update(runtime, game, dt);
}

void game_contact(runtime_state *runtime, game_state *game, b3ShapeId a, b3ShapeId b,
                  bool touching) {
    (void)runtime;
    (void)game;
    (void)a;
    (void)b;
    (void)touching;
}

// Hits between dreidels are found before the step (dreidels.c).
void game_hit(runtime_state *runtime, game_state *game, b3ShapeId a, b3ShapeId b, float speed,
              vec3 where) {
    (void)runtime;
    (void)game;
    (void)a;
    (void)b;
    (void)speed;
    (void)where;
}

void game_after_physics(runtime_state *runtime, game_state *game) {
    float dt = 1.0f / (float)APP_STEP_HZ;
    if (!game->paused) {
        view_update(runtime, game, dt * runtime->time_scale);
    }
    view_publish(runtime, game, dt);
}
