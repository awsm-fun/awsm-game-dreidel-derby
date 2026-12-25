// YOUR GAME: start here
//
// pickups.c — the four letters and Miracle Spin. (The scene's gelt is kept
// off the table: the letters are the one thing to pick up, and the rivals
// that forage race you for them.)

#include "game/internal.h"

static const char *const GELT_NODE[GELT_COUNT] = {
    "pickups/gelt_0", "pickups/gelt_1", "pickups/gelt_2",
    "pickups/gelt_3", "pickups/gelt_4", "pickups/gelt_5",
};

// נ ג ה פ. The scene's pickups group has gimel, heh and peh with a halo, a
// ring and a float clip; nun is a bare tile in the hidden all-letters row, so
// it is dressed with copies of gimel's halo and ring and floated here.
static const char *const LETTER_NODE[LETTER_COUNT] = {
    "pickups_all_letters/tile_nun",
    "pickups/letter_gimel",
    "pickups/letter_heh",
    "pickups/letter_peh",
};
enum { NUN = 0 };
static constexpr float NUN_HEIGHT = 0.36f;
static constexpr float TILE_TILT = 0.435f; // the scene's tiles lean this far toward the camera
static constexpr float PARKED_Y = -30.0f;  // a spawned copy is hidden by moving it away

static const char *const MIRACLE_NODE = "actors/dreidel_player/fx_miracle_spin";
static const char *const MIRACLE_LIGHT = "actors/dreidel_player/fx_miracle_spin/L_miracle";
static const char *const PLAYER_BODY = "actors/dreidel_player/wobble";

// ── Placing ────────────────────────────────────────────────────────────────

// Inset from the edge, clear of the dreidels and the other pickups; failing
// that, the roomiest spot tried.
static vec3 free_spot(game_state *game, float from_player) {
    float limit = BOARD_HALF - PICKUP_INSET;
    vec3 best = vec3_make(0.0f, 0.0f, 0.0f);
    float best_room = -1e9f;
    for (int attempt = 0; attempt < 32; ++attempt) {
        vec3 p = vec3_make(random_range(&game->rng, -limit, limit), 0.0f,
                           random_range(&game->rng, -limit, limit));
        float room = arena_spot_free(game, p, 0.0f) ? 1e9f : -5.0f;
        for (int i = 0; i < DREIDEL_COUNT; ++i) {
            if (game->dreidels[i].benched) {
                continue;
            }
            float keep = i == PLAYER ? from_player : 0.9f;
            room = fminf(room, planar_distance(p, dreidel_position(game, i)) - keep);
        }
        for (int k = 0; k < LETTER_COUNT; ++k) {
            if (game->letters[k].live) {
                room = fminf(room, planar_distance(p, game->letters[k].position) - 1.2f);
            }
        }
        if (room >= 0.0f) {
            return p;
        }
        if (room > best_room) {
            best_room = room;
            best = p;
        }
    }
    return best;
}

static void pose_letter(runtime_state *runtime, const game_state *game, int k, bool teleport) {
    const pickup *l = &game->letters[k];
    vec3 p = l->position;
    quat r = quat_identity();
    if (k == NUN) {
        p.y = NUN_HEIGHT + 0.05f * sinf(game->time * 2.2f);
        r = quat_mul(yaw_rotation(0.25f * sinf(game->time * 0.9f)),
                     quat_from_axis_angle(vec3_make(1.0f, 0.0f, 0.0f), TILE_TILT));
        float ground = l->live ? 0.0f : PARKED_Y;
        runtime_set_pose(runtime, SLOT_NUN_HALO,
                         vec3_make(l->position.x, ground + 0.012f, l->position.z), quat_identity(),
                         teleport);
        runtime_set_pose(runtime, SLOT_NUN_RING,
                         vec3_make(l->position.x, ground + 0.014f, l->position.z), quat_identity(),
                         teleport);
    }
    runtime_set_pose(runtime, SLOT_LETTER + (uint32_t)k, p, r, teleport);
}

static void spawn_letter(runtime_state *runtime, game_state *game, int k) {
    pickup *l = &game->letters[k];
    l->position = free_spot(game, 2.0f);
    l->live = true;
    l->timer = 0.0f;
    pose_letter(runtime, game, k, true);
    runtime_set_visible(runtime, LETTER_NODE[k], true);
}

static void remove_letter(runtime_state *runtime, game_state *game, int k) {
    if (!game->letters[k].live) {
        return;
    }
    game->letters[k].live = false;
    runtime_set_visible(runtime, LETTER_NODE[k], false);
    if (k == NUN) {
        pose_letter(runtime, game, k, true); // parks the halo and the ring
    }
}

// ── Miracle Spin ───────────────────────────────────────────────────────────

void miracle_start(runtime_state *runtime, game_state *game) {
    game->miracle = MIRACLE_SECONDS;
    game->miracles += 1;
    game->letter_bits = 0;
    game->dreidels[PLAYER].dash_cooldown = 0.0f;
    game->dreidels[PLAYER].stagger = 0.0f;
    for (int k = 0; k < LETTER_COUNT; ++k) {
        remove_letter(runtime, game, k); // one power-up at a time
    }
    game->trauma = fmaxf(game->trauma, 0.4f);
    vec3 at = dreidel_position(game, PLAYER);
    view_cutin(runtime, game, CUTIN_MIRACLE, at, vec3_make(0.0f, 0.0f, 1.0f));
    runtime_set_visible(runtime, MIRACLE_NODE, true);
    game->miracle_shown = true;
    runtime_set_light(runtime, MIRACLE_LIGHT, 2.0f);
    view_cue(runtime, game, GAME_CUE_MIRACLE, 1.0f, dreidel_position(game, PLAYER), 0.0f);
    round_changed(game);
}

void miracle_end(runtime_state *runtime, game_state *game) {
    game->miracle = 0.0f;
    if (game->miracle_shown) {
        runtime_set_visible(runtime, MIRACLE_NODE, false);
        game->miracle_shown = false;
        view_cue(runtime, game, GAME_CUE_MIRACLE_END, 0.0f, dreidel_position(game, PLAYER), 0.0f);
    }
    runtime_set_uniform(runtime, PLAYER_BODY, "power", 0.0f);
    game->miracle_power_sent = 0.0f;
    game->letter_spawn = LETTER_AFTER_MIRACLE;
    round_changed(game);
}

// ── Taking ─────────────────────────────────────────────────────────────────

// A rival that forages got there first: the letter is gone.
static void snatch_letter(runtime_state *runtime, game_state *game, int k, int taker) {
    vec3 where = game->letters[k].position;
    remove_letter(runtime, game, k);
    view_glint(runtime, game, where);
    view_cue(runtime, game, GAME_CUE_STEAL, (float)taker, vec3_make(where.x, 0.4f, where.z),
             (float)k);
}

static bool forager(int type) {
    return type == TYPE_WANDERER || type == TYPE_HOUND || type == TYPE_DODGER ||
           type == TYPE_SPLITTER;
}

static void take_letter(runtime_state *runtime, game_state *game, int k) {
    vec3 where = game->letters[k].position;
    remove_letter(runtime, game, k);
    view_burst(runtime, game, where);
    uint32_t bit = 1u << k;
    int points = (game->letter_bits & bit) != 0 ? SCORE_LETTER_DUPLICATE : SCORE_LETTER_NEW;
    game->score += points;
    game->letter_bits |= bit;
    view_cue(runtime, game, GAME_CUE_LETTER, (float)k, vec3_make(where.x, 0.4f, where.z),
             (float)points);
    round_changed(game);
    if (game->letter_bits == (1u << LETTER_COUNT) - 1u) {
        miracle_start(runtime, game);
    }
}

// ── The letter director ────────────────────────────────────────────────────

// At most three up, mostly ones the player is missing, and always at least
// one of those: the set must never wait on luck.
static void direct_letters(runtime_state *runtime, game_state *game, float dt) {
    int live = 0;
    int live_missing = 0;
    int oldest_held = -1;
    for (int k = 0; k < LETTER_COUNT; ++k) {
        pickup *l = &game->letters[k];
        if (!l->live) {
            continue;
        }
        l->timer += dt;
        if (l->timer > LETTER_LIFETIME) {
            remove_letter(runtime, game, k);
            continue;
        }
        live += 1;
        if ((game->letter_bits & (1u << k)) == 0) {
            live_missing += 1;
        } else if (oldest_held < 0 || l->timer > game->letters[oldest_held].timer) {
            oldest_held = k;
        }
        pose_letter(runtime, game, k, false);
    }
    if (game->miracle > 0.0f || game->phase != PHASE_PLAYING || nights_past_par(game)) {
        return;
    }
    game->letter_spawn -= dt;
    if (game->letter_spawn > 0.0f) {
        return;
    }
    if (live >= LETTERS_LIVE_MAX) {
        if (live_missing > 0 || oldest_held < 0) {
            return;
        }
        remove_letter(runtime, game, oldest_held);
        live -= 1;
    }
    int missing[LETTER_COUNT];
    int held[LETTER_COUNT];
    int missing_count = 0;
    int held_count = 0;
    for (int k = 0; k < LETTER_COUNT; ++k) {
        if (game->letters[k].live) {
            continue;
        }
        if ((game->letter_bits & (1u << k)) != 0) {
            held[held_count++] = k;
        } else {
            missing[missing_count++] = k;
        }
    }
    if (missing_count + held_count == 0) {
        return;
    }
    bool pick_missing = missing_count > 0 && (held_count == 0 || live_missing == 0 ||
                                              random_unit(&game->rng) < LETTER_MISSING_BIAS);
    if (!pick_missing && held_count == 0) {
        return;
    }
    const int *from = pick_missing ? missing : held;
    int count = pick_missing ? missing_count : held_count;
    spawn_letter(runtime, game, from[random_next(&game->rng) % (uint32_t)count]);
    // The opening fills quickly, then one at a time.
    bool opening = game->letter_bits == 0 && live + 1 < LETTERS_OPENING;
    game->letter_spawn = opening ? LETTER_FIRST_SECONDS
                                 : random_range(&game->rng, LETTER_SPAWN_MIN, LETTER_SPAWN_MAX);
}

void pickups_update(runtime_state *runtime, game_state *game, float dt) {
    direct_letters(runtime, game, dt);
    if (game->phase == PHASE_COUNTDOWN) {
        return;
    }

    // A protected player still collects: respawning must never feel like lag.
    for (int d = 0; d < DREIDEL_COUNT; ++d) {
        if (game->dreidels[d].benched || game->dreidels[d].mode != DREIDEL_ON_BOARD) {
            continue;
        }
        vec3 p = dreidel_position(game, d);
        if (game->phase != PHASE_PLAYING) {
            continue;
        }
        bool yours = d == PLAYER;
        if (!yours && !forager(game->dreidels[d].type)) {
            continue;
        }
        // The player's reach is the generous one: a near miss reads as a bug.
        float reach = yours ? PICKUP_RADIUS : PICKUP_RADIUS - 0.15f;
        for (int k = 0; k < LETTER_COUNT; ++k) {
            if (game->letters[k].live && planar_distance(p, game->letters[k].position) < reach) {
                if (yours) {
                    take_letter(runtime, game, k);
                } else {
                    snatch_letter(runtime, game, k, d);
                }
            }
        }
    }
}

void pickups_bind(runtime_state *runtime, game_state *game) {
    (void)game;
    const vec3 parked = vec3_make(0.0f, PARKED_Y, 0.0f);
    for (int i = 0; i < GELT_COUNT; ++i) {
        runtime_bind_node(runtime, SLOT_GELT + (uint32_t)i, GELT_NODE[i], parked, quat_identity());
        runtime_set_visible(runtime, GELT_NODE[i], false);
    }
    for (int k = 0; k < LETTER_COUNT; ++k) {
        runtime_bind_node(runtime, SLOT_LETTER + (uint32_t)k, LETTER_NODE[k], parked,
                          quat_identity());
        runtime_set_visible(runtime, LETTER_NODE[k], false);
    }
    runtime_spawn_node(runtime, SLOT_NUN_HALO, "pickups/letter_gimel/halo", parked,
                       quat_identity());
    runtime_spawn_node(runtime, SLOT_NUN_RING, "pickups/letter_gimel/ring", parked,
                       quat_identity());
    runtime_set_visible(runtime, MIRACLE_NODE, false);
    runtime_set_uniform(runtime, PLAYER_BODY, "power", 0.0f);
}

void pickups_clear_of_arena(runtime_state *runtime, game_state *game) {
    for (int k = 0; k < LETTER_COUNT; ++k) {
        pickup *l = &game->letters[k];
        if (l->live && !arena_spot_free(game, l->position, 0.0f)) {
            l->position = free_spot(game, 1.0f);
            pose_letter(runtime, game, k, true);
        }
    }
}

void pickups_reset(runtime_state *runtime, game_state *game) {
    if (game->miracle > 0.0f) {
        miracle_end(runtime, game);
    }
    for (int k = 0; k < LETTER_COUNT; ++k) {
        remove_letter(runtime, game, k);
    }
    game->letter_spawn = LETTER_FIRST_SECONDS;
}
