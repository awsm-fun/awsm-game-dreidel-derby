// YOUR GAME: start here
//
// bosses.c — every night ends with a boss: a giant, dropped onto the table
// once its rivals are gone, with a trick of its own.
//
//   1 Big Top        a plain giant: learn that a ram only shoves a boss
//   2 Ice Skater     sidesteps a charge it sees coming, then wobbles: feint
//   3 Mother Star    hatches little ones that get in the way
//   4 The Bull       a giant Charger: a long ram that does not stop at the
//                    edge. Stand at the lip, step aside, and it goes over.
//   5 Golden Giant   only a PERFECT ram moves it
//   6 The Whirlwind  spins up and blasts everything outward; ram it while it
//                    spins up and it stops, dizzy
//   7 Hound Brothers two of them, taking turns to ram; the one left is angry
//   8 Grand Dreidel  hatches, then (rammed enough) rams, then whirls too
//
// After the eighth they come round again, quicker each time.
//
// A ram shoves a boss rather than throwing it: BOSS_TAKE of the launch, more
// for each ram that follows quickly on the last (the chain), and it reels a
// moment after each. In the middle that buys room; at the edge it is a fall.
//
// Every boss and mini is a spawned copy of a dreidel the scene already has,
// drawn bigger or smaller (view_dress). Each copy has its own instance of the
// body's material, so it glows and flashes on its own (view.c update_flash).

#include "game/internal.h"

typedef struct boss_def {
    const char *name;      // for the native run's report
    const char *look;      // the scene node copied
    const char *mini_look; // its minis, if it hatches
    float size;
    float speed;
    float take; // BOSS_TAKE, or its own
    int points;
} boss_def;

static const char *const STARRY = "skins_gallery/skin_starry";
static const char *const HOLO = "skins_gallery/skin_holo";

static const boss_def BOSSES[BOSS_KINDS] = {
    [BOSS_TOP] = {"Big Top", "actors/dreidel_wanderer/wobble/lean/spin/body", nullptr, BOSS_SIZE,
                  1.15f, BOSS_TAKE, 500},
    [BOSS_SKATER] = {"Ice Skater", "skins_gallery/skin_ice", nullptr, BOSS_SIZE, 2.0f, 0.5f, 750},
    [BOSS_MOTHER] = {"Mother Star", STARRY, STARRY, BOSS_SIZE, 1.1f, BOSS_TAKE, 750},
    [BOSS_BULL] = {"The Bull", "actors/dreidel_charger/wobble/lean/spin/body", nullptr, BOSS_SIZE,
                   1.6f, BOSS_TAKE, 1000},
    [BOSS_GOLDEN] = {"Golden Giant", "skins_gallery/skin_gold", nullptr, BOSS_SIZE, 1.25f, 0.42f,
                     1000},
    [BOSS_WHIRL] = {"The Whirlwind", "skins_gallery/skin_olive", nullptr, BOSS_SIZE, 1.5f,
                    BOSS_TAKE, 1250},
    [BOSS_HOUNDS] = {"Hound Brothers", "actors/dreidel_hound/wobble/lean/spin/body", nullptr,
                     BOSS_PAIR_SIZE, 2.3f, 0.45f, 750},
    [BOSS_GRAND] = {"Grand Dreidel", HOLO, HOLO, BOSS_GRAND_SIZE, 1.4f, 0.22f, 2500},
};

// The Grand Dreidel's three tricks, by how often it has been rammed.
enum { GRAND_HATCHING = 0, GRAND_RAMMING = 1, GRAND_WHIRLING = 2 };

static int night_kind(int night) {
    return (night > 0 ? night - 1 : 0) % BOSS_KINDS;
}

// Round again after the eighth: a little quicker each time round.
static float lap_scale(const game_state *game) {
    int lap = game->night > NIGHT_COUNT ? (game->night - 1) / NIGHT_COUNT : 0;
    return 1.0f + 0.1f * (float)(lap < 3 ? lap : 3);
}

bool bosses_is_boss(const dreidel *d) {
    return d->type >= TYPE_BOSS;
}

static bool on_board(const game_state *game, int i) {
    const dreidel *d = &game->dreidels[i];
    return !d->benched && d->mode == DREIDEL_ON_BOARD;
}

const char *bosses_name(int kind) {
    return BOSSES[kind].name;
}

int bosses_points(int kind) {
    return BOSSES[kind].points;
}

float bosses_speed(const game_state *game, int who) {
    const dreidel *d = &game->dreidels[who];
    float speed = d->type == TYPE_MINI ? MINI_SPEED : BOSSES[d->boss_kind].speed;
    if (d->angry) {
        speed *= 1.3f;
    }
    return speed * lap_scale(game);
}

// ── Dressing ───────────────────────────────────────────────────────────────

static void set_ram(dreidel *d, float windup, float range, float speed, float time, float power,
                    float dizzy, float recover) {
    d->charger = true;
    d->ram_windup = windup;
    d->ram_range = range;
    d->ram_speed = speed;
    d->ram_time = time;
    d->ram_power = power;
    d->ram_dizzy = dizzy;
    d->ram_recover = recover;
}

static void dress_boss(runtime_state *runtime, game_state *game, int who, int kind) {
    dreidel *d = &game->dreidels[who];
    const boss_def *def = &BOSSES[kind];
    d->boss_kind = kind;
    d->type = TYPE_BOSS + kind;
    d->look = def->look;
    d->charger = false;
    float quick = 1.0f / lap_scale(game);
    if (kind == BOSS_BULL) {
        set_ram(d, 1.0f * quick, 2.6f, 6.6f, 0.5f, 1.3f, 1.8f, 1.4f * quick);
    } else if (kind == BOSS_HOUNDS) {
        set_ram(d, 0.62f * quick, 2.2f, 7.0f, 0.3f, 1.1f, 1.0f, 1.6f * quick);
    } else if (kind == BOSS_GRAND) {
        set_ram(d, 0.85f * quick, 2.8f, 6.4f, 0.48f, 1.4f, 1.6f, 1.6f * quick);
        d->charger = false; // not until its second trick
    }
    dreidels_resize(game, who, def->size);
    view_dress(runtime, game, who);
}

static void dress_mini(runtime_state *runtime, game_state *game, int who, const boss_def *def) {
    dreidel *d = &game->dreidels[who];
    d->boss_kind = 0;
    d->type = TYPE_MINI;
    d->look = def->mini_look;
    d->charger = false;
    dreidels_resize(game, who, MINI_SIZE);
    view_dress(runtime, game, who);
}

int bosses_night(runtime_state *runtime, game_state *game, int night, int *queue) {
    int kind = night_kind(night);
    const boss_def *def = &BOSSES[kind];
    game->boss_kind = kind;
    game->boss_called = false;
    game->boss_wait = 0.0f;
    dress_boss(runtime, game, BOSS, kind);
    int count = 0;
    queue[count++] = BOSS;
    if (kind == BOSS_HOUNDS) {
        dress_boss(runtime, game, BOSS_2, kind);
        queue[count++] = BOSS_2;
    }
    if (def->mini_look != nullptr) {
        for (int m = 0; m < MINI_COUNT; ++m) {
            dress_mini(runtime, game, MINI_0 + m, def);
        }
    }
    return count;
}

// ── Coming on ──────────────────────────────────────────────────────────────

// Far from the player, clear of the table's pieces: it drops in from above.
void bosses_enter(runtime_state *runtime, game_state *game, int who) {
    // In the middle of a plain board; on the Derby board, round the Pot,
    // which a giant must not land on the rim of.
    static const vec3 open_spots[] = {
        {0.0f, 0.0f, -0.6f}, {-1.1f, 0.0f, -0.6f}, {1.1f, 0.0f, -0.6f},
        {0.0f, 0.0f, 0.8f},  {-1.1f, 0.0f, 0.5f},  {1.1f, 0.0f, 0.5f},
    };
    static const vec3 pot_spots[] = {
        {0.0f, 0.0f, -1.7f}, {-1.55f, 0.0f, -0.8f}, {1.55f, 0.0f, -0.8f},
        {-1.6f, 0.0f, 0.7f}, {1.6f, 0.0f, 0.7f},    {0.0f, 0.0f, 1.7f},
    };
    bool pot = arena_has_pot(game);
    const vec3 *spots = pot ? pot_spots : open_spots;
    const int spot_count = 6;
    vec3 you = dreidel_position(game, PLAYER);
    vec3 spot = spots[0];
    float best = -1e9f;
    for (int s = 0; s < spot_count; ++s) {
        float score = fminf(planar_distance(spots[s], you), 2.2f); // far enough is enough
        for (int o = BOSS; o <= BOSS_2; ++o) {
            if (o != who && on_board(game, o)) {
                score = fminf(score, planar_distance(spots[s], dreidel_position(game, o)) - 0.5f);
            }
        }
        // Clear of the bumpers and walls by its own size (the Pot is kept off above).
        float margin = pot ? 0.25f : 0.5f;
        if (!arena_spot_free(game, spots[s], margin)) {
            score -= 10.0f;
        }
        if (score > best) {
            best = score;
            spot = spots[s];
        }
    }
    dreidels_enter(runtime, game, who, spot, 1.7f);
    dreidel *d = &game->dreidels[who];
    d->dropping = true;
    d->trick = 2.2f;                    // a moment before its first trick
    spot = dreidel_position(game, who); // (moved, if someone stood right there)
    b3Body_SetTransform(d->body, (b3Vec3){spot.x, BOSS_DROP_HEIGHT, spot.z},
                        upright_rotation(d->spin));
    view_snap_dreidel(runtime, game, who);
    d->spin_rate = 3.0f;
    if (who == BOSS) {
        view_cue(runtime, game, GAME_CUE_BOSS, (float)BOSS_CUE_INTRO,
                 vec3_make(spot.x, BOSS_DROP_HEIGHT, spot.z), (float)d->type);
    }
}

// A boss waits for the board to clear of rivals, then a beat more.
bool bosses_may_enter(game_state *game, float dt) {
    for (int i = 1; i < BOSS; ++i) {
        if (!game->dreidels[i].benched) {
            game->boss_wait = 0.0f;
            return false;
        }
    }
    if (game->boss_called) {
        return true; // the second of a pair follows at the usual gap
    }
    game->boss_wait += dt;
    if (game->boss_wait < 1.0f) {
        return false;
    }
    game->boss_called = true;
    return true;
}

static void land(runtime_state *runtime, game_state *game, int who) {
    dreidel *d = &game->dreidels[who];
    d->dropping = false;
    vec3 p = dreidel_position(game, who);
    game->trauma = fmaxf(game->trauma, 0.7f);
    view_impact(runtime, game, vec3_make(p.x, 0.2f, p.z), 0.8f);
    view_cue_sound(runtime, game, GAME_CUE_BOSS, (float)BOSS_CUE_LAND, p, (float)d->type,
                   SOUND_BOSS | (who << SOUND_SLOT_SHIFT), d->size, 0.0f);
    // The thump: whoever is near is pushed back.
    for (int i = 0; i < BOSS; ++i) {
        if (!on_board(game, i) || (i == PLAYER && view_closeup_holds_player(game))) {
            continue; // (held by a close-up: the second Hound Brother's thump, say)
        }
        vec3 q = dreidel_position(game, i);
        float distance = planar_distance(p, q);
        float reach = 2.0f;
        if (distance < reach) {
            vec3 away = direction_to(p, q);
            if (planar_length(away) < 0.5f) {
                away = vec3_make(0.0f, 0.0f, 1.0f);
            }
            dreidels_throw(game, i, away, BOSS_LANDING_PUSH * (1.0f - distance / reach) + 0.6f,
                           0.2f);
        }
    }
    if (who == BOSS) {
        vec3 to_you = direction_to(p, dreidel_position(game, PLAYER));
        view_cutin(runtime, game, CUTIN_BOSS, p, to_you);
    }
}

// ── Tricks ─────────────────────────────────────────────────────────────────

static bool player_fair(const game_state *game) {
    const dreidel *player = &game->dreidels[PLAYER];
    return game->phase == PHASE_PLAYING && player->mode == DREIDEL_ON_BOARD &&
           !dreidels_protected(game, PLAYER);
}

static int minis_alive(const game_state *game) {
    int n = 0;
    for (int m = 0; m < MINI_COUNT; ++m) {
        n += game->dreidels[MINI_0 + m].benched ? 0 : 1;
    }
    return n;
}

static void hatch_one(runtime_state *runtime, game_state *game, int who) {
    int slot = -1;
    for (int m = 0; m < MINI_COUNT; ++m) {
        if (game->dreidels[MINI_0 + m].benched) {
            slot = MINI_0 + m;
            break;
        }
    }
    if (slot < 0) {
        return;
    }
    dreidel *d = &game->dreidels[who];
    vec3 p = dreidel_position(game, who);
    vec3 dir = direction_to(p, dreidel_position(game, PLAYER));
    if (planar_length(dir) < 0.5f) {
        dir = vec3_make(0.0f, 0.0f, 1.0f);
    }
    // To one side of the line to you, by turns.
    float side = (d->hits + slot) % 2 == 0 ? 0.8f : -0.8f;
    vec3 out = vec3_normalize(vec3_add(dir, vec3_scale(vec3_make(-dir.z, 0.0f, dir.x), side)));
    float gap = DREIDEL_RADIUS * (d->size + MINI_SIZE) + 0.08f;
    vec3 at = vec3_add(p, vec3_scale(out, gap));
    const float limit = BOARD_HALF - 0.5f;
    at.x = clampf(at.x, -limit, limit);
    at.z = clampf(at.z, -limit, limit);
    at.y = 0.0f;
    dreidels_enter(runtime, game, slot, at, 0.35f);
    dreidel *mini = &game->dreidels[slot];
    mini->parent = who;
    dreidels_throw(game, slot, out, 2.6f, 0.2f);
    mini->spin_rate = 4.0f;
    view_cue(runtime, game, GAME_CUE_BOSS, (float)BOSS_CUE_HATCH, at, (float)mini->type);
}

// Returns whether hatching kept it busy this step.
static bool hatching(runtime_state *runtime, game_state *game, int who, float dt, int cap) {
    dreidel *d = &game->dreidels[who];
    if (d->hatch > 0.0f) {
        d->hatch -= dt;
        d->wish = vec3_make(0.0f, 0.0f, 0.0f);
        if (d->hatch <= 0.0f) {
            d->hatch = 0.0f;
            hatch_one(runtime, game, who);
        }
        return true;
    }
    d->trick -= dt;
    if (d->trick <= 0.0f && minis_alive(game) < cap && player_fair(game)) {
        d->hatch = HATCH_SECONDS;
        d->trick = HATCH_EVERY / lap_scale(game);
        view_glow(game, who, 1.0f);
        return true;
    }
    return false;
}

static void blast(runtime_state *runtime, game_state *game, int who) {
    vec3 p = dreidel_position(game, who);
    for (int i = 0; i < DREIDEL_COUNT; ++i) {
        const dreidel *o = &game->dreidels[i];
        if (i == who || !on_board(game, i) || dreidels_protected(game, i) || o->dropping) {
            continue;
        }
        vec3 q = dreidel_position(game, i);
        float distance = planar_distance(p, q);
        if (distance > WHIRL_RADIUS) {
            continue;
        }
        vec3 away = direction_to(p, q);
        if (planar_length(away) < 0.5f) {
            away = vec3_make(0.0f, 0.0f, 1.0f);
        }
        float speed = (WHIRL_PUSH - 1.0f) * (1.0f - distance / WHIRL_RADIUS) + 1.0f;
        if (bosses_is_boss(o)) {
            speed *= 0.3f; // a brother is a boss too
        }
        dreidels_throw(game, i, away, speed, 0.35f);
    }
    game->trauma = fmaxf(game->trauma, 0.55f);
    view_impact(runtime, game, vec3_make(p.x, 0.3f, p.z), 0.6f);
    view_cue(runtime, game, GAME_CUE_BOSS, (float)BOSS_CUE_BLAST, p,
             (float)game->dreidels[who].type);
}

// Returns whether whirling kept it busy this step.
static bool whirling(runtime_state *runtime, game_state *game, int who, float dt) {
    dreidel *d = &game->dreidels[who];
    if (d->spin_up > 0.0f) {
        d->spin_up -= dt;
        d->wish = vec3_make(0.0f, 0.0f, 0.0f);
        if (d->spin_up <= 0.0f) {
            d->spin_up = 0.0f;
            blast(runtime, game, who);
        }
        return true;
    }
    d->trick -= dt;
    if (d->trick > 0.0f || !player_fair(game)) {
        return false;
    }
    float near = planar_distance(dreidel_position(game, who), dreidel_position(game, PLAYER));
    if (near > WHIRL_RADIUS + 0.4f) {
        return false; // it waits until you are in reach
    }
    d->spin_up = WHIRL_SPIN_UP / lap_scale(game);
    d->trick = WHIRL_EVERY / lap_scale(game);
    view_cue(runtime, game, GAME_CUE_BOSS, (float)BOSS_CUE_SPIN_UP, dreidel_position(game, who),
             (float)d->type);
    return true;
}

// The Ice Skater sees a charge (or a ram) aimed at it, and steps aside; then
// it wobbles, open, for a moment. Charge to make it jump, then ram it.
static bool sidestepping(runtime_state *runtime, game_state *game, int who) {
    dreidel *d = &game->dreidels[who];
    const dreidel *player = &game->dreidels[PLAYER];
    if (d->dodge_cooldown > 0.0f || !player_fair(game)) {
        return false;
    }
    bool threat =
        (player->charging && player->charge >= SKATER_SEE_CHARGE) || player->dash_left > 0.0f;
    if (!threat) {
        return false;
    }
    vec3 p = dreidel_position(game, who);
    vec3 q = dreidel_position(game, PLAYER);
    float distance = planar_distance(p, q);
    if (distance > SKATER_SEE_RANGE) {
        return false;
    }
    vec3 aim = player->dash_left > 0.0f ? player->dash_dir : player->wish;
    if (planar_length(aim) < 0.3f) {
        aim = vec3_make(-sinf(player->heading), 0.0f, -cosf(player->heading));
    }
    aim = vec3_normalize(aim);
    vec3 to = direction_to(q, p);
    // A giant is a wide target: the cone widens as it nears.
    float cone = 0.45f + atanf(DREIDEL_RADIUS * d->size / fmaxf(distance, 0.3f));
    if (vec3_dot(aim, to) < cosf(cone)) {
        return false;
    }
    // A side with room: never off the edge or into the Pot. Cornered, it
    // cannot step aside at all.
    vec3 side = vec3_make(-to.z, 0.0f, to.x);
    bool inward = vec3_dot(side, vec3_scale(p, -1.0f)) > 0.0f;
    if (random_unit(&d->rng) < 0.2f) {
        inward = !inward;
    }
    vec3 first = inward ? side : vec3_scale(side, -1.0f);
    vec3 options[2] = {first, vec3_scale(first, -1.0f)};
    int pick = -1;
    for (int k = 0; k < 2 && pick < 0; ++k) {
        vec3 end = vec3_add(p, vec3_scale(options[k], 1.4f));
        bool clear = edge_distance(end) > 0.8f &&
                     (!arena_has_pot(game) || planar_length(end) > POT_LIP + 0.5f);
        pick = clear ? k : -1;
    }
    if (pick < 0) {
        return false;
    }
    side = options[pick];
    inward = true;
    d->dodge_dir = inward ? side : vec3_scale(side, -1.0f);
    d->dodge_left = 0.26f;
    d->dizzy = SKATER_WOBBLE + 0.3f; // counts down once the sidestep is over
    d->dodge_cooldown = SKATER_WOBBLE + 1.0f;
    d->heading = heading_of(d->dodge_dir);
    d->credit_time = game->time;
    d->credit_flags = KO_BAITED;
    d->credit_miracle = false;
    view_cue(runtime, game, GAME_CUE_BOSS, (float)BOSS_CUE_DODGE, p, (float)d->type);
    return true;
}

static vec3 chase(const game_state *game, int who) {
    vec3 p = dreidel_position(game, who);
    if (!player_fair(game)) {
        // Back to the middle, and wait.
        vec3 home = direction_to(p, vec3_make(0.0f, 0.0f, -0.5f));
        return planar_distance(p, vec3_make(0.0f, 0.0f, -0.5f)) > 0.4f ? vec3_scale(home, 0.5f)
                                                                       : vec3_make(0, 0, 0);
    }
    return direction_to(p, dreidel_position(game, PLAYER));
}

// Round the player at a distance, while its brother has a go.
static vec3 circle(const game_state *game, int who) {
    vec3 p = dreidel_position(game, who);
    vec3 q = dreidel_position(game, PLAYER);
    vec3 out = direction_to(q, p);
    if (planar_length(out) < 0.5f) {
        out = vec3_make(1.0f, 0.0f, 0.0f);
    }
    float distance = planar_distance(p, q);
    vec3 round_dir = vec3_make(-out.z, 0.0f, out.x);
    if (who == BOSS_2) {
        round_dir = vec3_scale(round_dir, -1.0f);
    }
    vec3 wish = vec3_add(round_dir, vec3_scale(out, clampf((2.0f - distance) * 1.5f, -1.0f, 1.0f)));
    return clamp_unit(wish);
}

static bool brother_busy(const game_state *game, int who) {
    int other = who == BOSS ? BOSS_2 : BOSS;
    const dreidel *b = &game->dreidels[other];
    return on_board(game, other) && (b->windup > 0.0f || b->dash_left > 0.0f);
}

// Dropping in, over a dreidel on the board.
static constexpr float DROP_ONTO_SPEED = 4.0f;
// A drop takes under 0.9 s. Come to rest on top of someone (its tip on a
// handle's flat top, say) it is nudged off after DROP_PERCHED, and lands where
// it is after DROP_LONGEST whatever happens, so its tricks cannot stall.
static constexpr float DROP_PERCHED = 1.2f;
static constexpr float DROP_LONGEST = 2.5f;
static constexpr float DROP_NUDGE = 2.5f;

// The dreidel it is coming down on, or -1.
static int dropping_onto(const game_state *game, int who) {
    const dreidel *d = &game->dreidels[who];
    vec3 p = dreidel_position(game, who);
    for (int i = 0; i < DREIDEL_COUNT; ++i) {
        const dreidel *o = &game->dreidels[i];
        if (i == who || o->benched || o->mode != DREIDEL_ON_BOARD) {
            continue;
        }
        float tall = DREIDEL_SCALE * DREIDEL_DRAWN * o->size; // its handle's top is 0.85 of this
        if (planar_distance(p, dreidel_position(game, i)) < dreidel_radius(d) + dreidel_radius(o) &&
            p.y < tall + 0.5f) {
            return i;
        }
    }
    return -1;
}

void bosses_think(runtime_state *runtime, game_state *game, int who, float dt) {
    dreidel *d = &game->dreidels[who];
    const vec3 still = vec3_make(0.0f, 0.0f, 0.0f);
    if (d->dropping) {
        d->wish = still;
        d->timer += dt; // (place() set it going)
        vec3 p = dreidel_position(game, who);
        int under = dropping_onto(game, who);
        if ((p.y <= 0.02f && dreidel_velocity(game, who).y > -0.5f) || d->timer > DROP_LONGEST) {
            land(runtime, game, who);
        } else if (under >= 0) {
            // No faster than Box3D can catch in one step (it makes a contact
            // when the gap is under 2 cm): it lands on them and slides off,
            // rather than a step or two through them.
            b3Vec3 v = b3Body_GetLinearVelocity(d->body);
            if (v.y < -DROP_ONTO_SPEED) {
                b3Body_SetLinearVelocity(d->body, (b3Vec3){v.x, -DROP_ONTO_SPEED, v.z});
            } else if (d->timer > DROP_PERCHED) {
                // Resting on top of it: off the side away from its middle, and
                // on, clear of it, before it comes down.
                vec3 off = direction_to(dreidel_position(game, under), p);
                if (planar_length(off) < 0.5f) {
                    off = vec3_make(0.0f, 0.0f, 1.0f);
                }
                b3Body_SetLinearVelocity(d->body,
                                         (b3Vec3){off.x * DROP_NUDGE, v.y, off.z * DROP_NUDGE});
            }
        }
        if (!d->dropping) {
            d->timer = 0.0f;
        }
        return;
    }
    if (d->dash_left > 0.0f || d->stagger > 0.0f || d->dodge_left > 0.0f) {
        return;
    }
    if (d->reel > 0.0f) {
        d->reel = fmaxf(0.0f, d->reel - dt);
        d->wish = still;
        return;
    }
    if (d->dizzy > 0.0f) {
        d->dizzy = fmaxf(0.0f, d->dizzy - dt);
        d->wish = still;
        return;
    }
    d->recover = fmaxf(0.0f, d->recover - dt);
    vec3 p = dreidel_position(game, who);
    vec3 wish = chase(game, who);

    switch (d->boss_kind) {
    case BOSS_SKATER:
        if (sidestepping(runtime, game, who)) {
            return;
        }
        break;
    case BOSS_MOTHER:
        if (hatching(runtime, game, who, dt, 3)) {
            return;
        }
        wish = vec3_scale(wish, 0.8f);
        break;
    case BOSS_BULL:
        if (bots_charger_step(runtime, game, who, dt)) {
            return;
        }
        break;
    case BOSS_WHIRL:
        if (whirling(runtime, game, who, dt)) {
            return;
        }
        break;
    case BOSS_HOUNDS:
        if (d->windup <= 0.0f && brother_busy(game, who)) {
            wish = circle(game, who);
            break;
        }
        if (bots_charger_step(runtime, game, who, dt)) {
            return;
        }
        break;
    case BOSS_GRAND:
        if (d->phase == GRAND_HATCHING) {
            if (hatching(runtime, game, who, dt, 3)) {
                return;
            }
        } else if (d->phase == GRAND_RAMMING) {
            if (hatching(runtime, game, who, dt, 1) || bots_charger_step(runtime, game, who, dt)) {
                return;
            }
        } else {
            if (whirling(runtime, game, who, dt) || bots_charger_step(runtime, game, who, dt)) {
                return;
            }
        }
        break;
    default:
        break;
    }
    if (d->charger && d->recover > 0.0f) {
        wish = vec3_scale(wish, 0.5f); // getting its breath back
    }
    d->wish = bots_edge_safe(game, p, wish);
}

// A mini weaves straight at you.
void bosses_mini_think(game_state *game, int who, float dt) {
    (void)dt;
    dreidel *d = &game->dreidels[who];
    vec3 p = dreidel_position(game, who);
    if (!player_fair(game)) {
        d->wish = vec3_make(0.0f, 0.0f, 0.0f);
        return;
    }
    vec3 to = direction_to(p, dreidel_position(game, PLAYER));
    vec3 side = vec3_make(-to.z, 0.0f, to.x);
    float weave = sinf(game->time * 5.0f + (float)who * 2.1f);
    d->wish = bots_edge_safe(game, p, clamp_unit(vec3_add(to, vec3_scale(side, 0.6f * weave))));
}

// ── Taking a ram ───────────────────────────────────────────────────────────

float bosses_take(runtime_state *runtime, game_state *game, int who, int by) {
    dreidel *d = &game->dreidels[who];
    const dreidel *w = &game->dreidels[by];
    bool yours = by == PLAYER;
    bool perfect = yours && w->dash_perfect;
    bool miracle = yours && game->miracle > 0.0f;
    if (d->boss_kind == BOSS_GOLDEN && !perfect && !miracle) {
        d->chain = 0;
        d->reel = 0.3f;
        view_cue_sound(runtime, game, GAME_CUE_BOSS, (float)BOSS_CUE_CLANG,
                       dreidel_position(game, who), (float)d->type,
                       SOUND_BOSS | SOUND_ARMORED | (yours ? SOUND_MINE : 0), d->size,
                       clampf(w->dash_level, 0.0f, 1.0f));
        return GOLDEN_TAKE;
    }
    if (d->teeter > 0.0f) {
        d->teeter = 0.0f; // over it goes
        d->dizzy = 0.0f;
        return 1.0f;
    }
    bool chained = game->time - d->chain_time < BOSS_CHAIN_SECONDS;
    d->chain = chained ? d->chain + 1 : 0;
    d->chain_time = game->time;
    float take =
        BOSSES[d->boss_kind].take * fminf(1.0f + BOSS_CHAIN_STEP * (float)d->chain, BOSS_CHAIN_MAX);
    if (perfect) {
        take *= 1.25f;
    }
    d->reel = BOSS_REEL_SECONDS;
    d->hatch = 0.0f; // knocked out of it
    if (d->spin_up > 0.0f) {
        d->spin_up = 0.0f;
        d->dizzy = WHIRL_STOPPED_DIZZY;
        view_cue(runtime, game, GAME_CUE_BOSS, (float)BOSS_CUE_STOPPED, dreidel_position(game, who),
                 (float)d->type);
    }
    if (yours) {
        d->hits += 1;
        if (d->boss_kind == BOSS_GRAND) {
            int phase = d->hits / GRAND_PHASE_HITS;
            phase = phase > GRAND_WHIRLING ? GRAND_WHIRLING : phase;
            if (phase != d->phase) {
                d->phase = phase;
                d->charger = phase >= GRAND_RAMMING;
                d->trick = 1.5f;
                view_cue(runtime, game, GAME_CUE_BOSS, (float)BOSS_CUE_PHASE,
                         dreidel_position(game, who), (float)phase);
            }
        }
    }
    return take;
}

// ── Going ──────────────────────────────────────────────────────────────────

void bosses_gone(runtime_state *runtime, game_state *game, int who) {
    dreidel *d = &game->dreidels[who];
    // Once a night: a pair counts when the second of it falls.
    int other = who == BOSS ? BOSS_2 : (who == BOSS_2 ? BOSS : -1);
    bool pair_left = other >= 0 && !game->dreidels[other].benched &&
                     game->dreidels[other].mode == DREIDEL_ON_BOARD;
    bool pair_queued = false;
    for (int k = 0; k < game->queue_len; ++k) {
        pair_queued = pair_queued || game->queue[k] == other;
    }
    if (!pair_left && !pair_queued) {
        game->bosses_beaten += 1;
    }
    vec3 p = dreidel_position(game, who);
    view_cue(runtime, game, GAME_CUE_BOSS, (float)BOSS_CUE_DOWN, vec3_make(p.x, 0.4f, p.z),
             (float)d->type);
    // Its minis pop.
    int popped = 0;
    for (int m = 0; m < MINI_COUNT; ++m) {
        int i = MINI_0 + m;
        dreidel *mini = &game->dreidels[i];
        if (mini->benched || mini->parent != who) {
            continue;
        }
        if (mini->mode == DREIDEL_ON_BOARD) {
            view_burst(runtime, game, dreidel_position(game, i));
            popped += 1;
        }
        dreidels_bench(runtime, game, i);
    }
    game->score += popped * SCORE_MINI_POP;
    // The one left of a pair is angry now.
    if (pair_left) {
        dreidel *b = &game->dreidels[other];
        b->angry = true;
        b->ram_windup *= 0.7f;
        b->ram_recover *= 0.6f;
        view_glow(game, other, 1.0f);
        view_cue(runtime, game, GAME_CUE_BOSS, (float)BOSS_CUE_ANGRY, dreidel_position(game, other),
                 (float)b->type);
    }
    round_changed(game);
}

// Between nights, and at the end of a run: none of them stay.
void bosses_clear(runtime_state *runtime, game_state *game) {
    for (int i = BOSS; i < DREIDEL_COUNT; ++i) {
        dreidels_bench(runtime, game, i);
    }
}

int bosses_on_board(const game_state *game) {
    for (int i = BOSS; i <= BOSS_2; ++i) {
        if (on_board(game, i)) {
            return game->dreidels[i].type;
        }
    }
    return -1;
}
