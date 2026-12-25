// YOUR GAME: start here
//
// bots.c — rivals that can be told apart by what they do.
//
//   Charger (red)      hunts you: closes in, shows where it will ram, rams,
//                      then stands dizzy. Side-step, then punish. Its ram
//                      does not stop at the edge: stand at the lip, step
//                      aside, and it throws itself off.
//   Prism (iridescent) a Charger with a shorter fuse and a harder ram.
//   Wanderer (teal)    ambles about, snatching a letter it passes. The easy
//                      target.
//   Hound (orange)     races you for the letters, and slips round you toward
//                      the middle when you line it up against the edge.
//   Bully (marble)     gets between you and the middle, then shoves you out.
//   Heavy (gold)       plods after you. Only a well-charged ram moves it.
//   Splitter (starry)  restless; a charged ram makes two of it. The Twins it
//                      leaves come straight for you.
//   Dodger (ice)       skates after letters and sidesteps a ram it sees
//                      coming, with no thought for the edge.
//
// The bosses and their minis think in bosses.c.
//
// They only choose a direction (and the chargers their ram); dreidels.c moves
// them by the player's rules, with a lazier grip.

#include "game/internal.h"

float bots_speed(const game_state *game, int who) {
    if (game->dreidels[who].type >= TYPE_MINI) {
        return bosses_speed(game, who);
    }
    static const float speed[TYPE_MINI] = {
        [TYPE_YOU] = MOVE_SPEED,          [TYPE_CHARGER] = CHARGER_SPEED,
        [TYPE_WANDERER] = WANDERER_SPEED, [TYPE_HOUND] = HOUND_SPEED,
        [TYPE_BULLY] = BULLY_SPEED,       [TYPE_HEAVY] = HEAVY_SPEED,
        [TYPE_SPLITTER] = SPLITTER_SPEED, [TYPE_TWIN] = TWIN_SPEED,
        [TYPE_DODGER] = DODGER_SPEED,     [TYPE_PRISM] = PRISM_SPEED,
    };
    int night = game->night > 0 ? game->night : 1;
    float scale = 1.0f + NIGHT_SPEED_STEP * (float)(night - 1);
    return speed[game->dreidels[who].type] * fminf(scale, 1.25f);
}

// Turns back from the edge (and the Pot, and the bumpers) before the grip has
// to catch it. A ram can still send it over.
vec3 bots_edge_safe(const game_state *game, vec3 p, vec3 wish) {
    float edge = edge_distance(p);
    if (edge < BOT_INSET) {
        float w = clampf((BOT_INSET - edge) / BOT_INSET, 0.0f, 1.0f);
        vec3 home = direction_to(p, vec3_make(0.0f, 0.0f, 0.0f));
        if (arena_has_pot(game)) {
            // Home is round the Pot, not into it.
            vec3 side = vec3_make(-home.z, 0.0f, home.x);
            home = vec3_normalize(vec3_add(home, vec3_scale(side, 0.6f)));
        }
        wish = clamp_unit(vec3_add(vec3_scale(wish, 1.0f - w), vec3_scale(home, w * 1.2f)));
    }
    return arena_steer_clear(game, p, wish);
}

static int nearest_letter(const game_state *game, vec3 p, float range) {
    int best = -1;
    float best_distance = range;
    for (int i = 0; i < LETTER_COUNT; ++i) {
        if (!game->letters[i].live) {
            continue;
        }
        float distance = planar_distance(p, game->letters[i].position);
        if (distance < best_distance) {
            best_distance = distance;
            best = i;
        }
    }
    return best;
}

static vec3 wander(const game_state *game, dreidel *d, vec3 p, float pace) {
    if (d->waypoint_age > 4.0f || planar_distance(p, d->waypoint) < 0.4f) {
        for (int attempt = 0; attempt < 8; ++attempt) {
            d->waypoint = vec3_make(random_range(&d->rng, -1.7f, 1.7f), 0.0f,
                                    random_range(&d->rng, -1.7f, 1.7f));
            if (arena_spot_free(game, d->waypoint, 0.0f)) {
                break;
            }
        }
        d->waypoint_age = 0.0f;
    }
    return vec3_scale(direction_to(p, d->waypoint), pace);
}

// Whether the player is there to be gone for.
static bool player_fair(const game_state *game) {
    const dreidel *player = &game->dreidels[PLAYER];
    return game->phase == PHASE_PLAYING && player->mode == DREIDEL_ON_BOARD &&
           !dreidels_protected(game, PLAYER);
}

// Whom a charger is after: the player in a night, anyone in attract mode.
static int charger_target(const game_state *game, int self) {
    if (game->phase == PHASE_PLAYING) {
        return player_fair(game) && game->night_time >= CHARGER_GRACE ? PLAYER : -1;
    }
    if (game->phase != PHASE_TITLE) {
        return -1;
    }
    vec3 p = dreidel_position(game, self);
    int best = -1;
    float best_distance = 1e9f;
    for (int i = 0; i < DREIDEL_COUNT; ++i) {
        const dreidel *other = &game->dreidels[i];
        if (i == self || other->benched || other->mode != DREIDEL_ON_BOARD ||
            other->invulnerable > 0.0f) {
            continue;
        }
        float distance = planar_distance(p, dreidel_position(game, i));
        if (distance < best_distance) {
            best_distance = distance;
            best = i;
        }
    }
    return best;
}

static float windup_of(const game_state *game, const dreidel *d) {
    if (d->type == TYPE_PRISM) {
        return PRISM_WINDUP;
    }
    if (d->type != TYPE_CHARGER) {
        return d->ram_windup; // a boss's
    }
    int night = game->night > 0 ? game->night : 1;
    return fmaxf(0.5f, CHARGER_WINDUP * (1.0f - 0.03f * (float)(night - 1)));
}

// WINDUP (it rears back, then commits) → RAM; and SEEK's last step, the start
// of a windup once in range. DIZZY and RECOVER are the caller's.
bool bots_charger_step(runtime_state *runtime, game_state *game, int self, float dt) {
    dreidel *d = &game->dreidels[self];
    vec3 p = dreidel_position(game, self);
    const vec3 still = vec3_make(0.0f, 0.0f, 0.0f);
    int target = charger_target(game, self);

    if (d->windup > 0.0f) {
        d->wish = still;
        d->windup -= dt;
        if (target < 0) {
            d->windup = 0.0f; // nothing fair left to hit
            return true;
        }
        if (d->windup > CHARGER_LOCK) {
            vec3 q = dreidel_position(game, target);
            vec3 lead = vec3_add(q, vec3_scale(dreidel_velocity(game, target), 0.15f));
            vec3 to = direction_to(p, lead);
            if (planar_length(to) > 0.5f) {
                d->aim = to;
            }
        }
        if (d->windup <= 0.0f) {
            d->windup = 0.0f;
            d->dash_cooldown = 0.0f;
            d->dash_buffer = DASH_BUFFER;
        }
        return true;
    }
    if (target < 0 || d->recover > 0.0f) {
        return false;
    }
    vec3 q = dreidel_position(game, target);
    if (planar_distance(p, q) <= d->ram_range) {
        d->windup = windup_of(game, d);
        d->windup_full = d->windup;
        d->aim = direction_to(p, q);
        if (planar_length(d->aim) < 0.5f) {
            d->aim = vec3_make(0.0f, 0.0f, 1.0f);
        }
        d->wish = still;
        view_glow(game, self, 1.0f);
        view_cue(runtime, game, GAME_CUE_TELEGRAPH, 1.0f, p, 0.0f);
        return true;
    }
    return false;
}

// SEEK → WINDUP → RAM → DIZZY → RECOVER → SEEK.
static void think_charger(runtime_state *runtime, game_state *game, int self, float dt) {
    dreidel *d = &game->dreidels[self];
    vec3 p = dreidel_position(game, self);
    if (d->dash_left > 0.0f || d->stagger > 0.0f) {
        return;
    }
    if (d->dizzy > 0.0f) {
        d->dizzy = fmaxf(0.0f, d->dizzy - dt);
        d->wish = vec3_make(0.0f, 0.0f, 0.0f);
        return;
    }
    d->recover = fmaxf(0.0f, d->recover - dt);
    if (bots_charger_step(runtime, game, self, dt)) {
        return;
    }
    int target = charger_target(game, self);
    if (target < 0 || d->recover > 0.0f) {
        d->waypoint_age += dt;
        d->wish = bots_edge_safe(game, p, wander(game, d, p, 0.6f));
        return;
    }
    d->wish = bots_edge_safe(game, p, direction_to(p, dreidel_position(game, target)));
}

// The Wanderer, the Hound, the Splitter, the Dodger's feet, and the player's
// dreidel while nobody plays it.
static void think_forager(game_state *game, int who, float dt) {
    dreidel *d = &game->dreidels[who];
    vec3 p = dreidel_position(game, who);
    d->waypoint_age += dt;
    d->think -= dt;
    if (d->think > 0.0f) {
        d->wish = bots_edge_safe(game, p, d->wish);
        return;
    }
    d->think = random_range(&d->rng, 0.15f, 0.25f); // about five decisions a second

    bool lazy = d->type == TYPE_WANDERER;
    vec3 wish;
    int letter = game->phase == PHASE_PLAYING ? nearest_letter(game, p, lazy ? 1.2f : 99.0f) : -1;
    if (letter >= 0) {
        wish = direction_to(p, game->letters[letter].position);
    } else {
        wish = wander(game, d, p, lazy ? 0.8f : 1.0f);
    }
    if (d->type == TYPE_SPLITTER) {
        // Restless: a zig-zag over whatever it is after.
        vec3 side = vec3_make(-wish.z, 0.0f, wish.x);
        wish = clamp_unit(vec3_add(wish, vec3_scale(side, 0.8f * sinf(game->time * 3.1f))));
    }
    if (d->type == TYPE_HOUND || d->type == TYPE_DODGER) {
        const dreidel *player = &game->dreidels[PLAYER];
        vec3 pp = dreidel_position(game, PLAYER);
        if (game->phase == PHASE_PLAYING && player->mode == DREIDEL_ON_BOARD &&
            planar_distance(p, pp) < BOT_SHY) {
            // Round the player, on whichever side leads back to the middle.
            vec3 away = direction_to(pp, p);
            vec3 side = vec3_make(-away.z, 0.0f, away.x);
            if (vec3_dot(side, p) > 0.0f) {
                side = vec3_scale(side, -1.0f);
            }
            wish = clamp_unit(vec3_add(wish, vec3_scale(side, 1.3f)));
        }
    }
    d->wish = bots_edge_safe(game, p, wish);
}

// The way the player would go over, from where the player stands: out to the
// nearest edge, or into the Pot.
static vec3 danger_direction(const game_state *game, vec3 q) {
    float edge = edge_distance(q);
    float pot = arena_has_pot(game) ? planar_length(q) - POT_LIP : 1e9f;
    if (pot < edge && planar_length(q) > 1e-3f) {
        return vec3_normalize(vec3_make(-q.x, 0.0f, -q.z));
    }
    return fabsf(q.x) > fabsf(q.z) ? vec3_make(q.x > 0.0f ? 1.0f : -1.0f, 0.0f, 0.0f)
                                   : vec3_make(0.0f, 0.0f, q.z > 0.0f ? 1.0f : -1.0f);
}

// The Bully and the Heavy: round to the player's safe side, then push.
static void think_pusher(game_state *game, int who, float dt) {
    dreidel *d = &game->dreidels[who];
    vec3 p = dreidel_position(game, who);
    d->waypoint_age += dt;
    if (d->stagger > 0.0f) {
        return;
    }
    if (!player_fair(game)) {
        d->wish = bots_edge_safe(game, p, wander(game, d, p, 0.6f));
        return;
    }
    vec3 q = dreidel_position(game, PLAYER);
    if (d->type == TYPE_HEAVY) {
        d->wish = bots_edge_safe(game, p, direction_to(p, q)); // it simply comes
        return;
    }
    vec3 out = danger_direction(game, q);
    vec3 behind = vec3_sub(q, vec3_scale(out, 0.75f));
    vec3 to_player = direction_to(p, q);
    float distance = planar_distance(p, q);
    if (vec3_dot(to_player, out) > 0.55f && distance < 1.6f) {
        d->wish = bots_edge_safe(game, p, to_player); // lined up: shove
        return;
    }
    vec3 wish = direction_to(p, behind);
    if (distance < 0.95f) {
        // Too close to go round straight: sidle.
        vec3 side = vec3_make(-to_player.z, 0.0f, to_player.x);
        if (vec3_dot(side, vec3_sub(behind, p)) < 0.0f) {
            side = vec3_scale(side, -1.0f);
        }
        wish = clamp_unit(vec3_add(vec3_scale(wish, 0.5f), side));
    }
    d->wish = bots_edge_safe(game, p, wish);
}

// A Twin comes straight at you, weaving.
static void think_twin(game_state *game, int who, float dt) {
    dreidel *d = &game->dreidels[who];
    vec3 p = dreidel_position(game, who);
    d->waypoint_age += dt;
    if (!player_fair(game)) {
        d->wish = bots_edge_safe(game, p, wander(game, d, p, 0.8f));
        return;
    }
    vec3 to = direction_to(p, dreidel_position(game, PLAYER));
    vec3 side = vec3_make(-to.z, 0.0f, to.x);
    float weave = sinf(game->time * 4.0f + (float)who * 1.7f);
    d->wish = bots_edge_safe(game, p, clamp_unit(vec3_add(to, vec3_scale(side, 0.7f * weave))));
}

// The Dodger sees a charged ram (or a ram) pointed at it, and steps aside.
static void maybe_dodge(runtime_state *runtime, game_state *game, int who) {
    dreidel *d = &game->dreidels[who];
    const dreidel *player = &game->dreidels[PLAYER];
    if (d->dodge_cooldown > 0.0f || d->stagger > 0.0f || game->phase != PHASE_PLAYING ||
        player->mode != DREIDEL_ON_BOARD) {
        return;
    }
    // A real ram, or a full charge: holding a little is no bait.
    bool threat = (player->charging && player->charge >= 0.95f) || player->dash_left > 0.0f;
    if (!threat) {
        return;
    }
    vec3 p = dreidel_position(game, who);
    vec3 q = dreidel_position(game, PLAYER);
    if (planar_distance(p, q) > DODGE_RANGE) {
        return;
    }
    vec3 aim = player->dash_left > 0.0f ? player->dash_dir : player->wish;
    if (planar_length(aim) < 0.3f) {
        aim = vec3_make(-sinf(player->heading), 0.0f, -cosf(player->heading));
    }
    aim = vec3_normalize(aim);
    vec3 to = direction_to(q, p);
    if (vec3_dot(aim, to) < cosf(0.55f)) {
        return;
    }
    vec3 side = vec3_make(-to.z, 0.0f, to.x);
    // Mostly toward the middle, but not always: that is the opening.
    bool inward = vec3_dot(side, vec3_scale(p, -1.0f)) > 0.0f;
    if (random_unit(&d->rng) < 0.15f) {
        inward = !inward;
    }
    d->dodge_dir = inward ? side : vec3_scale(side, -1.0f);
    d->dodge_left = DODGE_TIME;
    d->dodge_cooldown = DODGE_COOLDOWN;
    d->heading = heading_of(d->dodge_dir);
    // It reacted to the player: an edge it skates off is the player's.
    d->credit_time = game->time;
    d->credit_flags = KO_BAITED;
    d->credit_miracle = false;
    view_cue(runtime, game, GAME_CUE_DODGE, 1.0f, p, 0.0f);
}

void bots_update(runtime_state *runtime, game_state *game, float dt) {
    // Outside a night the player's dreidel plays itself (the title's diorama).
    bool play_for_player = game->phase == PHASE_TITLE || game->phase == PHASE_OVER;
    bool quiet = game->phase == PHASE_COUNTDOWN || game->phase == PHASE_CLEARED;
    for (int i = play_for_player ? 0 : 1; i < DREIDEL_COUNT; ++i) {
        dreidel *d = &game->dreidels[i];
        if (d->benched) {
            continue;
        }
        if (d->mode != DREIDEL_ON_BOARD || quiet) {
            d->wish = vec3_make(0.0f, 0.0f, 0.0f);
            continue;
        }
        if (i >= MINI_0) {
            bosses_mini_think(game, i, dt);
            continue;
        }
        if (i >= BOSS) {
            bosses_think(runtime, game, i, dt);
            continue;
        }
        switch (d->type) {
        case TYPE_CHARGER:
        case TYPE_PRISM:
            think_charger(runtime, game, i, dt);
            break;
        case TYPE_BULLY:
        case TYPE_HEAVY:
            think_pusher(game, i, dt);
            break;
        case TYPE_TWIN:
            think_twin(game, i, dt);
            break;
        case TYPE_DODGER:
            maybe_dodge(runtime, game, i);
            think_forager(game, i, dt);
            break;
        default:
            think_forager(game, i, dt);
            break;
        }
    }
}
