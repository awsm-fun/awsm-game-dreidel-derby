// YOUR GAME: start here
//
// nights.c — the run. Eight nights, each a line of rivals (at most a few on
// the board at once), then its boss (bosses.c), on a table: the first two
// flat, then the Pot opens, then bumpers, walls and ramps rise out of the
// board. Clear a night and the game
// cuts to the chanukiah, lights that night's candle, changes the table, and
// the next night begins. After the eighth it goes on, endless, if you want.

#include "game/internal.h"

#include <stddef.h>

typedef struct night_plan {
    uint32_t features;
    int onboard;
    int rivals[QUEUE_MAX]; // dreidel indices, in order; ends at the first 0
} night_plan;

// Who comes, in what order. Each look is one body: a second Charger tonight
// waits for the first to be knocked off. No night raises the walls
// (2026-12-04): the fun is moving freely round the table, and they made it
// fiddly, not harder. The kit still has them (arena.c FEATURE_WALLS).
static const night_plan PLANS[NIGHT_COUNT] = {
    {0, 3, {WANDERER, HOUND, CHARGER, WANDERER}},
    {0, 3, {CHARGER, BULLY, HOUND, WANDERER, CHARGER, HOUND}},
    {FEATURE_POT, 3, {CHARGER, SPLITTER, HOUND, WANDERER, BULLY, CHARGER}},
    {FEATURE_POT | FEATURE_BUMPERS, 3, {DODGER, CHARGER, BULLY, HOUND, DODGER, CHARGER, SPLITTER}},
    {FEATURE_POT | FEATURE_BUMPERS | FEATURE_RAMPS,
     3,
     {HEAVY, CHARGER, BULLY, WANDERER, SPLITTER, DODGER, CHARGER}},
    {FEATURE_POT | FEATURE_RAMPS,
     4,
     {PRISM, HEAVY, CHARGER, DODGER, BULLY, PRISM, SPLITTER, HOUND}},
    {FEATURE_POT | FEATURE_BUMPERS | FEATURE_RAMPS,
     4,
     {SPLITTER, HEAVY, PRISM, BULLY, DODGER, CHARGER, HEAVY, SPLITTER, BULLY}},
    {FEATURE_POT | FEATURE_BUMPERS | FEATURE_RAMPS,
     4,
     {CHARGER, PRISM, HEAVY, SPLITTER, BULLY, DODGER, CHARGER, PRISM, HEAVY, SPLITTER, BULLY,
      DODGER}},
};

// Endless nights draw from the hard ones.
static const int ENDLESS_POOL[] = {CHARGER, PRISM, HEAVY, SPLITTER, BULLY, DODGER, HOUND};
static const uint32_t ENDLESS_TABLES[] = {
    FEATURE_POT | FEATURE_BUMPERS | FEATURE_RAMPS,
    FEATURE_POT | FEATURE_BUMPERS,
    FEATURE_POT | FEATURE_RAMPS,
};

uint32_t nights_features(int night) {
    if (night <= 0) {
        return 0;
    }
    if (night <= NIGHT_COUNT) {
        return PLANS[night - 1].features;
    }
    return ENDLESS_TABLES[(uint32_t)night % (sizeof ENDLESS_TABLES / sizeof ENDLESS_TABLES[0])];
}

float nights_par(const game_state *game) {
    return NIGHT_PAR_BASE + NIGHT_PAR_PER_RIVAL * (float)game->night_total + BOSS_PAR_SECONDS;
}

bool nights_past_par(const game_state *game) {
    return game->phase == PHASE_PLAYING && game->night > 0 && game->night_time > nights_par(game);
}

int nights_actor_of(int type) {
    static const int actors[TYPE_COUNT] = {
        [TYPE_YOU] = PLAYER,        [TYPE_CHARGER] = CHARGER, [TYPE_WANDERER] = WANDERER,
        [TYPE_HOUND] = HOUND,       [TYPE_BULLY] = BULLY,     [TYPE_HEAVY] = HEAVY,
        [TYPE_SPLITTER] = SPLITTER, [TYPE_TWIN] = TWIN,       [TYPE_DODGER] = DODGER,
        [TYPE_PRISM] = PRISM,
    };
    return actors[type];
}

// ── The chanukiah ──────────────────────────────────────────────────────────

// The shamash (4) is always lit. Candles are lit newest first, from the right
// as you face it.
static const int CANDLE_ORDER[NIGHT_COUNT] = {8, 7, 6, 5, 3, 2, 1, 0};
static const char *const FLAME_NODE[9] = {
    "table_props/chanukiah/prop_chanukiah/flame_0", "table_props/chanukiah/prop_chanukiah/flame_1",
    "table_props/chanukiah/prop_chanukiah/flame_2", "table_props/chanukiah/prop_chanukiah/flame_3",
    "table_props/chanukiah/prop_chanukiah/flame_4", "table_props/chanukiah/prop_chanukiah/flame_5",
    "table_props/chanukiah/prop_chanukiah/flame_6", "table_props/chanukiah/prop_chanukiah/flame_7",
    "table_props/chanukiah/prop_chanukiah/flame_8",
};
static const char *const GLOW_NODE[9] = {
    "fx/candle_glows/glow_chanukiah_0", "fx/candle_glows/glow_chanukiah_1",
    "fx/candle_glows/glow_chanukiah_2", "fx/candle_glows/glow_chanukiah_3",
    "fx/candle_glows/glow_chanukiah_4", "fx/candle_glows/glow_chanukiah_5",
    "fx/candle_glows/glow_chanukiah_6", "fx/candle_glows/glow_chanukiah_7",
    "fx/candle_glows/glow_chanukiah_8",
};

void nights_set_candles(runtime_state *runtime, game_state *game, int lit) {
    lit = lit < 0 ? 0 : (lit > NIGHT_COUNT ? NIGHT_COUNT : lit);
    game->candles = lit;
    if (game->candles_shown == lit) {
        return;
    }
    game->candles_shown = lit;
    for (int k = 0; k < NIGHT_COUNT; ++k) {
        int candle = CANDLE_ORDER[k];
        bool on = k < lit;
        runtime_set_visible(runtime, FLAME_NODE[candle], on);
        runtime_set_visible(runtime, GLOW_NODE[candle], on);
    }
}

// ── A night ────────────────────────────────────────────────────────────────

static int rivals_on_board(const game_state *game) {
    int n = 0;
    for (int i = 1; i < MINI_0; ++i) {
        n += game->dreidels[i].benched ? 0 : 1;
    }
    return n;
}

static void bench_rivals(runtime_state *runtime, game_state *game) {
    for (int i = 1; i < DREIDEL_COUNT; ++i) {
        dreidels_bench(runtime, game, i);
    }
}

// Tonight's rivals, then its boss (or bosses), last.
static void fill_queue(runtime_state *runtime, game_state *game, int night) {
    game->queue_len = 0;
    if (night <= NIGHT_COUNT) {
        const night_plan *plan = &PLANS[night - 1];
        for (int k = 0; k < QUEUE_MAX - 2 && plan->rivals[k] != 0; ++k) {
            game->queue[game->queue_len++] = plan->rivals[k];
        }
        game->onboard_max = plan->onboard;
    } else {
        int count = 12 + (night - NIGHT_COUNT) / 2;
        count = count > QUEUE_MAX - 2 ? QUEUE_MAX - 2 : count;
        int pool = (int)(sizeof ENDLESS_POOL / sizeof ENDLESS_POOL[0]);
        for (int k = 0; k < count; ++k) {
            game->queue[game->queue_len++] = ENDLESS_POOL[random_next(&game->rng) % (uint32_t)pool];
        }
        game->onboard_max = night >= NIGHT_COUNT + 4 ? 5 : 4;
    }
    int bosses[2];
    int count = bosses_night(runtime, game, night, bosses);
    for (int k = 0; k < count; ++k) {
        game->queue[game->queue_len++] = bosses[k];
    }
}

// The first in line whose body is free comes on. A boss waits for the board
// to clear of rivals (bosses_may_enter), and drops in.
static bool admit_next(runtime_state *runtime, game_state *game, float protect, float dt) {
    for (int k = 0; k < game->queue_len; ++k) {
        int who = game->queue[k];
        if (!game->dreidels[who].benched) {
            continue;
        }
        bool boss = who == BOSS || who == BOSS_2;
        if (boss && !bosses_may_enter(game, dt)) {
            return false;
        }
        for (int j = k; j + 1 < game->queue_len; ++j) {
            game->queue[j] = game->queue[j + 1];
        }
        game->queue_len -= 1;
        if (boss) {
            bosses_enter(runtime, game, who);
            return true;
        }
        dreidels_enter(runtime, game, who, dreidels_free_spot(game, who), protect);
        view_cue(runtime, game, GAME_CUE_RESPAWN, (float)who, dreidel_position(game, who), 0.0f);
        return true;
    }
    return false;
}

static void send_night(runtime_state *runtime, game_state *game, int kind, int bonus) {
    runtime_send_cue(runtime, GAME_CUE_NIGHT, (float)game->night,
                     vec3_make((float)kind, (float)bonus, (float)nights_features(game->night)));
}

void nights_begin(runtime_state *runtime, game_state *game, int night) {
    game->night = night;
    game->victory = false;
    arena_set(runtime, game, nights_features(night), night == 1);
    bench_rivals(runtime, game);
    fill_queue(runtime, game, night);
    game->night_total = game->queue_len;
    game->night_left = game->queue_len;
    game->night_time = 0.0f;
    game->combo = 0;
    game->combo_timer = 0.0f;
    for (int k = 0; k < 4; ++k) {
        game->interlude_done[k] = false;
    }
    // The opening line-up stands on the board through the countdown.
    for (int k = 0; k < game->onboard_max; ++k) {
        if (!admit_next(runtime, game, 0.0f, 0.0f)) {
            break;
        }
    }
    game->entry_timer = RIVAL_ENTRY_GAP;
    send_night(runtime, game, NIGHT_CUE_INTRO, 0);
    round_changed(game);
}

void nights_title(runtime_state *runtime, game_state *game) {
    game->night = 0;
    game->victory = false;
    arena_set(runtime, game, 0, true);
    bench_rivals(runtime, game);
    for (int i = 1; i < 4; ++i) {
        dreidels_enter(runtime, game, i, dreidels_start(i), 0.0f);
    }
    nights_set_candles(runtime, game, NIGHT_COUNT);
}

void nights_rival_gone(runtime_state *runtime, game_state *game, int who) {
    if (game->night <= 0 || game->phase != PHASE_PLAYING || who >= MINI_0) {
        return; // a mini is extra: it is not on tonight's list
    }
    game->night_left = game->night_left > 0 ? game->night_left - 1 : 0;
    if (game->night_left > 0) {
        return;
    }
    // Cleared: the bonus and the interlude. No life back (2026-12-04): the
    // lives a run starts with are all it gets, for all eight nights.
    float under = nights_par(game) - game->night_time;
    int bonus = SCORE_NIGHT * game->night + (under > 0.0f ? (int)under * SCORE_NIGHT_SECOND : 0);
    game->score += bonus;
    game->phase = PHASE_CLEARED;
    game->phase_timer = 0.0f;
    bosses_clear(runtime, game);
    if (game->miracle > 0.0f) {
        miracle_end(runtime, game);
    }
    dreidel *player = &game->dreidels[PLAYER];
    player->wish = vec3_make(0.0f, 0.0f, 0.0f);
    player->dash_buffer = 0.0f;
    send_night(runtime, game, NIGHT_CUE_CLEARED, bonus);
    round_changed(game);
}

// Testing (?dev, N): straight to tonight's boss; with the boss on its way or
// on the board, the night is cleared at once.
void nights_skip(runtime_state *runtime, game_state *game) {
    if (game->phase != PHASE_PLAYING || game->night <= 0) {
        return;
    }
    if (!game->boss_called) {
        int q = 0;
        for (int k = 0; k < game->queue_len; ++k) {
            if (game->queue[k] >= BOSS) {
                game->queue[q++] = game->queue[k];
            }
        }
        if (q > 0) {
            game->queue_len = q;
            game->night_left = q;
            for (int i = 1; i < BOSS; ++i) {
                dreidels_bench(runtime, game, i);
            }
            round_changed(game);
            return;
        }
    }
    game->queue_len = 0;
    bench_rivals(runtime, game);
    game->night_left = 1;
    nights_rival_gone(runtime, game, 1);
}

// ── Every step ─────────────────────────────────────────────────────────────

static void interlude(runtime_state *runtime, game_state *game) {
    float t = game->phase_timer;
    bool last = game->night >= NIGHT_COUNT && !game->victory && game->night == NIGHT_COUNT;
    if (t >= 1.7f && !game->interlude_done[0]) {
        game->interlude_done[0] = true;
        nights_set_candles(runtime, game, game->night);
        runtime_send_cue(runtime, GAME_CUE_CANDLE, (float)game->candles,
                         vec3_make(0.0f, 0.0f, 0.0f));
    }
    if (t >= 2.3f && !game->interlude_done[1]) {
        game->interlude_done[1] = true;
        // Off camera: the player back to the start, the table changed.
        if (!last) {
            arena_set(runtime, game, nights_features(game->night + 1), false);
            pickups_clear_of_arena(runtime, game);
        }
        // Clear of whatever is rising (the start is beside the south bumper).
        dreidel *player = &game->dreidels[PLAYER];
        if (player->mode == DREIDEL_ON_BOARD) {
            vec3 start = dreidels_start(PLAYER);
            if (!arena_spot_free(game, start, 0.15f)) {
                start = dreidels_free_spot(game, PLAYER);
            }
            dreidels_enter(runtime, game, PLAYER, start, 0.0f);
        }
    }
    if (t >= CLEARED_SECONDS) {
        if (last) {
            game->victory = true;
            game->phase = PHASE_OVER;
            game->phase_timer = 0.0f;
            send_night(runtime, game, NIGHT_CUE_VICTORY, 0);
            round_changed(game);
            return;
        }
        nights_begin(runtime, game, game->night + 1);
        game->phase = PHASE_COUNTDOWN;
        game->countdown = NIGHT_COUNTDOWN_SECONDS;
        game->phase_timer = NIGHT_COUNTDOWN_SECONDS;
        round_changed(game);
    }
}

void nights_update(runtime_state *runtime, game_state *game, float dt) {
    arena_update(runtime, game, dt);
    if (game->phase == PHASE_CLEARED) {
        interlude(runtime, game);
        return;
    }
    if (game->phase != PHASE_PLAYING || game->night <= 0) {
        return;
    }
    game->night_time += dt;
    game->entry_timer -= dt;
    if (game->entry_timer <= 0.0f && rivals_on_board(game) < game->onboard_max &&
        game->queue_len > 0) {
        if (admit_next(runtime, game, ENTRY_PROTECTION, dt)) {
            game->entry_timer = RIVAL_ENTRY_GAP;
            round_changed(game);
        }
    }
}
