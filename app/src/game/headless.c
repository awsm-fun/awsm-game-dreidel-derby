// YOUR GAME: start here
//
// headless.c — the game without a browser: the scene as the renderer would
// describe it, the native run's script of input, and what that run reports
// (see "Your game provides" in app/src/runtime/headless.h). Used by
// `task app:run` and the tests; the browser build never calls it.

#include <box3d/box3d.h>
#include <stdint.h>
#include <stdio.h>

#include "game/game.h"
#include "runtime/bridge.h"
#include "runtime/headless.h"
#include "runtime/runtime.h"

void game_headless_scene(bridge_header *bridge, bool used) {
    // The Dreidel Derby scene has no collider nodes: the game builds the
    // board and the table itself.
    headless_scene_begin(bridge, used);
    headless_scene_ready(bridge, 0);
}

// Start a run, wait out the countdown, steer right and ram (a short charge).
void game_headless_input(bridge_header *bridge, double now_ms) {
    static int stage = 0;
    if (stage == 0 && now_ms >= 500.0) {
        headless_key(bridge, BRIDGE_KEY_ENTER, true);
        headless_key(bridge, BRIDGE_KEY_ENTER, false);
        stage = 1;
    }
    if (stage == 1 && now_ms >= 4000.0) {
        headless_key(bridge, BRIDGE_KEY_D, true);
        stage = 2;
    }
    if (stage == 2 && now_ms >= 4600.0) {
        headless_key(bridge, BRIDGE_KEY_SPACE, true);
        stage = 3;
    }
    if (stage == 3 && now_ms >= 4900.0) {
        headless_key(bridge, BRIDGE_KEY_SPACE, false);
        stage = 4;
    }
    if (stage == 4 && now_ms >= 5200.0) {
        headless_key(bridge, BRIDGE_KEY_D, false);
        stage = 5;
    }
}

void game_headless_report(const runtime_state *runtime) {
    const game_state *game = &runtime->game;
    printf("  scene ready: %s, phase %d, night %d (%d of %d left), score %d, lives %d\n",
           runtime_scene_ready(runtime) ? "yes" : "no", game->phase, game->night, game->night_left,
           game->night_total, game->score, game->lives);
    if (!runtime_scene_ready(runtime)) {
        return;
    }
    static const char *const names[DREIDEL_COUNT] = {
        "player", "charger",  "wanderer", "hound", "bully",
        "heavy",  "splitter", "dodger",   "prism", "twin",
    };
    for (int i = 0; i < DREIDEL_COUNT; ++i) {
        const dreidel *d = &game->dreidels[i];
        if (d->benched) {
            continue;
        }
        b3Vec3 p = b3Body_GetPosition(d->body);
        b3Vec3 v = b3Body_GetLinearVelocity(d->body);
        printf("  %-8s mode %d at (%.2f, %.2f, %.2f), speed %.2f m/s\n", names[i], d->mode,
               (double)p.x, (double)p.y, (double)p.z, (double)b3Length(v));
    }
}
