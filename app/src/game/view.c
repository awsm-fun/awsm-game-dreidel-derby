// YOUR GAME: start here
//
// view.c — what the player sees: the camera, how each dreidel is posed, the
// scene's effect prefabs, and what the page is told (always as places on the
// screen, so dom/game.js needs no camera).
//
// Spin is the readout of a charge. A dreidel turns slowly (its faces and
// letters stay readable), a little faster with speed, and fast only while a
// ram is being charged: the player's charge winds it up, a rival's windup and
// the Whirlwind's storm are fast, and letting go runs it back down. It leans into
// where it is steered on the very step the key arrives.

#include "game/internal.h"

#include <string.h>

#include "runtime/bridge.h"
#include "runtime/camera.h"

// The four actors are the scene's rigs; the next five are its bonus skins,
// which stand in a hidden gallery until they are bound here. The Twin is a
// spawned copy of the Splitter's skin: one rigid piece, so its spin and lean
// go on its root (and it has no name to show or hide). The bosses and minis
// are spawned copies too, of whatever they are dressed as (d->look), drawn at
// their size (view_dress).
static const char *const ROOT_NODE[DREIDEL_COUNT] = {
    "actors/dreidel_player",     "actors/dreidel_charger",    "actors/dreidel_wanderer",
    "actors/dreidel_hound",      "skins_gallery/skin_marble", "skins_gallery/skin_gold",
    "skins_gallery/skin_starry", "skins_gallery/skin_ice",    "skins_gallery/skin_holo",
    "skins_gallery/skin_starry",
};
// The group the body's meshes hang from, bound to SLOT_BODY: the body itself,
// below the clip-driven wobble (or the gallery's turntable) and below the rig's
// lean and spin, whose authored turns and tilts would come between the pose and
// the box. Bound, it is drawn at exactly the pose it is given, which is the
// collider's (pose()): only its authored scale (DREIDEL_SCALE) stays, times
// DREIDEL_DRAWN (view_bind).
static const char *const BODY_MESH_NODE[DREIDEL_COUNT] = {
    "actors/dreidel_player/wobble/lean/spin/body",
    "actors/dreidel_charger/wobble/lean/spin/body",
    "actors/dreidel_wanderer/wobble/lean/spin/body",
    "actors/dreidel_hound/wobble/lean/spin/body",
    "skins_gallery/skin_marble/turn/lean/body",
    "skins_gallery/skin_gold/turn/lean/body",
    "skins_gallery/skin_starry/turn/lean/body",
    "skins_gallery/skin_ice/turn/lean/body",
    "skins_gallery/skin_holo/turn/lean/body",
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
};
// Where the body's custom material is, for `flash`, `tint` and `power`. A
// boss's or a mini's is its spawned copy's own (runtime_set_slot_uniform).
static const char *const BODY_NODE[DREIDEL_COUNT] = {
    "actors/dreidel_player/wobble",
    "actors/dreidel_charger/wobble",
    "actors/dreidel_wanderer/wobble",
    "actors/dreidel_hound/wobble",
    "skins_gallery/skin_marble/turn",
    "skins_gallery/skin_gold/turn",
    "skins_gallery/skin_starry/turn",
    "skins_gallery/skin_ice/turn",
    "skins_gallery/skin_holo/turn",
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
};
static const char *const SHADOW_NODE[DREIDEL_COUNT] = {
    "actors/dreidel_player/contact_shadow",
    "actors/dreidel_charger/contact_shadow",
    "actors/dreidel_wanderer/contact_shadow",
    "actors/dreidel_hound/contact_shadow",
    "skins_gallery/skin_marble/contact_shadow",
    "skins_gallery/skin_gold/contact_shadow",
    "skins_gallery/skin_starry/contact_shadow",
    "skins_gallery/skin_ice/contact_shadow",
    "skins_gallery/skin_holo/contact_shadow",
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
};
static const char *const SWIRL_NODE[DREIDEL_COUNT] = {
    "actors/dreidel_player/fx_swirl",
    "actors/dreidel_charger/fx_swirl",
    "actors/dreidel_wanderer/fx_swirl",
    "actors/dreidel_hound/fx_swirl",
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
};
static const vec3 PARKED = {0.0f, -30.0f, 0.0f};

static const char *const FX_SPARKS = "fx/fx_impact_sparks";
static const char *const FX_GLINT = "fx/fx_coin_glint";
static const char *const FX_BURST = "fx/fx_letter_burst";
static const char *const FX_KO = "fx/fx_ko_trail";
static const char *const FX_SHIELD = "fx/fx_spawn_shield"; // hides the body it protects: unused
static const char *const FX_DASH = "actors/dreidel_player/fx_dash_trail";
static const char *const FX_RING = "actors/dreidel_player/fx_player_ring";
static const char *const FX_EDGE = "actors/dreidel_player/fx_edge_danger";
static const char *const FX_FLASH = "fx/fx_impact_sparks/flash";
static const char *const KEY_LIGHT = "lights/L_key";
static const char *const MIRACLE_NODE = "actors/dreidel_player/fx_miracle_spin";
static const char *const FX_MIRACLE_RING = "actors/dreidel_player/fx_miracle_spin/timer_ring";

// ── The key light ──────────────────────────────────────────────────────────

// The scene's key mirrors in the lacquer toward a camera as steep as the play
// one and burns out the near left of the board. From here the mirror point
// is off the board; distance and cone are unchanged, so is the exposure.
static const vec3 KEY_POSITION = {-10.8f, 10.8f, -6.0f};

// ── Camera ─────────────────────────────────────────────────────────────────

static constexpr float PLAY_PITCH = 0.84f; // 48°: depth on the board reads, faces still show
static constexpr float PLAY_FOV = 0.62f;
static constexpr float PLAY_LENS = 64.0f; // f-stop: everything sharp
static constexpr float TITLE_PITCH = 0.30f;
static constexpr float TITLE_FOV = 0.56f;
static constexpr float TITLE_RADIUS = 8.6f;
static constexpr float TITLE_LENS = 1.4f; // shallow
static constexpr float CAMERA_EASE_SECONDS = 1.5f;

// The part of the screen the board is fitted into, in NDC: the HUD has the
// band above it and the ram meter the one below.
static constexpr float FIT_LEFT_RIGHT = 0.94f;
static constexpr float FIT_TOP = 0.76f;
static constexpr float FIT_BOTTOM = -0.80f;

static orbit_camera play_camera(vec3 target, float radius) {
    return (orbit_camera){
        .target = target,
        .yaw = 0.0f,
        .pitch = PLAY_PITCH,
        .radius = radius,
        .fov_y = PLAY_FOV,
        .near = 0.3f,
        .far = 300.0f,
    };
}

// All four edges and a dreidel standing on the far one, at any aspect.
static void fit_board(game_state *game, float aspect) {
    static const vec3 keep[] = {
        {-3.0f, 0.0f, 3.0f},  {3.0f, 0.0f, 3.0f},  {-3.0f, 0.0f, -3.0f}, {3.0f, 0.0f, -3.0f},
        {-2.6f, 1.2f, -2.8f}, {2.6f, 1.2f, -2.8f}, {-3.0f, -0.5f, 3.0f}, {3.0f, -0.5f, 3.0f},
    };
    vec3 target = vec3_make(0.0f, 0.0f, 0.0f);
    float radius = 12.0f;
    const vec3 up = vec3_make(0.0f, cosf(PLAY_PITCH), -sinf(PLAY_PITCH));
    for (int round = 0; round < 10; ++round) {
        orbit_camera camera = play_camera(target, radius);
        mat4 vp = camera_view_projection(&camera, aspect);
        float low = 1e9f;
        float high = -1e9f;
        float side = 0.0f;
        for (int i = 0; i < (int)(sizeof keep / sizeof keep[0]); ++i) {
            vec3 ndc = mat4_transform_point(vp, keep[i]);
            low = fminf(low, ndc.y);
            high = fmaxf(high, ndc.y);
            side = fmaxf(side, fabsf(ndc.x));
        }
        float shift = 0.5f * (low + high) - 0.5f * (FIT_TOP + FIT_BOTTOM);
        target = vec3_add(target, vec3_scale(up, shift * radius * tanf(PLAY_FOV * 0.5f)));
        radius *= fmaxf((high - low) / (FIT_TOP - FIT_BOTTOM), side / FIT_LEFT_RIGHT);
    }
    game->camera_fit_target = target;
    game->camera_fit_radius = radius;
    game->camera_fit_aspect = aspect;
}

static float mix(float a, float b, float t) {
    return a + (b - a) * t;
}

static float smooth(float t) {
    t = clampf(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

static orbit_camera mix_camera(orbit_camera a, orbit_camera b, float t) {
    orbit_camera out = a;
    out.target = vec3_add(vec3_scale(a.target, 1.0f - t), vec3_scale(b.target, t));
    out.yaw = a.yaw + wrap_angle(b.yaw - a.yaw) * t; // the short way round
    out.pitch = mix(a.pitch, b.pitch, t);
    out.radius = mix(a.radius, b.radius, t);
    out.fov_y = mix(a.fov_y, b.fov_y, t);
    out.near = mix(a.near, b.near, t);
    return out;
}

static float approach_angle(float from, float to, float rate, float dt) {
    return wrap_angle(from + wrap_angle(to - from) * (1.0f - expf(-rate * dt)));
}

static constexpr float MODE_BLEND_SECONDS = 0.6f;

// The mouse's turn (game_pointer) on a camera that does not steer itself.
static orbit_camera looked(const game_state *game, orbit_camera camera) {
    camera.yaw = wrap_angle(camera.yaw + game->look_yaw);
    camera.pitch = clampf(camera.pitch + game->look_pitch, 0.22f, 1.45f);
    camera.radius *= expf(game->look_zoom);
    return camera;
}

// The play camera C has chosen (game.h, CAMERA_*). The chase and dreidel's-eye
// cameras turn to where the player travels, slowly, so held keys (relative to
// the camera) settle into a straight line rather than a spiral.
static orbit_camera mode_camera(game_state *game, int mode, float dt) {
    orbit_camera overview = play_camera(game->camera_fit_target, game->camera_fit_radius);
    const dreidel *player = &game->dreidels[PLAYER];
    bool standing =
        B3_IS_NON_NULL(player->body) && player->mode == DREIDEL_ON_BOARD && !player->benched;
    if (standing) {
        game->follow_point = dreidel_position(game, PLAYER); // held while it falls
    }
    vec3 p = game->follow_point;
    vec3 clamped = vec3_make(clampf(p.x, -1.6f, 1.6f), 0.0f, clampf(p.z, -1.8f, 1.8f));
    game->close_target.x = approach(game->close_target.x, clamped.x, 5.0f, dt);
    game->close_target.z = approach(game->close_target.z, clamped.z, 5.0f, dt);

    if (mode == CAMERA_CLOSE) {
        orbit_camera near = play_camera(vec3_add(game->close_target, vec3_make(0.0f, 0.1f, 0.25f)),
                                        game->camera_fit_radius * 0.58f);
        near.pitch = PLAY_PITCH - 0.06f;
        return looked(game, near);
    }
    if (mode != CAMERA_CHASE && mode != CAMERA_EYE) {
        // Turned about the board's centre, so the board stays framed.
        float c = cosf(game->look_yaw);
        float s = sinf(game->look_yaw);
        vec3 t = overview.target;
        overview.target = vec3_make(t.x * c + t.z * s, t.y, -t.x * s + t.z * c);
        return looked(game, overview);
    }

    bool eye = mode == CAMERA_EYE;
    if (standing && player->stagger <= 0.0f) {
        vec3 v = dreidel_velocity(game, PLAYER);
        float speed = planar_length(v);
        float want = game->chase_yaw;
        if (player->dash_left > 0.0f) {
            want = heading_of(player->dash_dir);
        } else if (speed > 0.8f) {
            want = heading_of(v);
        }
        float rate = (eye ? 4.0f : 2.4f) * fminf(1.0f, speed / 2.0f);
        game->chase_yaw = approach_angle(game->chase_yaw, want, rate, dt);
    }
    float yaw = game->chase_yaw;
    vec3 forward = vec3_make(-sinf(yaw), 0.0f, -cosf(yaw));
    if (!eye) {
        return (orbit_camera){
            .target = vec3_add(vec3_add(p, vec3_scale(forward, 1.2f)), vec3_make(0.0f, 0.3f, 0.0f)),
            .yaw = yaw,
            .pitch = 0.5f,
            .radius = 4.3f,
            .fov_y = 0.85f,
            .near = 0.1f,
            .far = 300.0f,
        };
    }
    // Over the handle, looking a little down along the way it goes.
    const float radius = 2.5f;
    const float pitch = 0.2f;
    vec3 eye_at = vec3_add(p, vec3_make(0.0f, 1.0f, 0.0f));
    vec3 target = vec3_add(eye_at, vec3_scale(forward, radius * cosf(pitch)));
    target.y -= radius * sinf(pitch);
    return (orbit_camera){
        .target = target,
        .yaw = yaw,
        .pitch = pitch,
        .radius = radius,
        .fov_y = 1.05f,
        .near = 0.05f,
        .far = 300.0f,
    };
}

// Between nights: the chanukiah, from the board's side, its flames sharp and
// the room soft behind them.
static orbit_camera night_camera(void) {
    return (orbit_camera){
        .target = vec3_make(-6.05f, 1.55f, -3.2f),
        .yaw = 0.62f,
        .pitch = 0.2f,
        .radius = 5.4f,
        .fov_y = 0.5f,
        .near = 0.2f,
        .far = 300.0f,
    };
}
static constexpr float SPECIAL_LENS = 2.2f; // the chanukiah and the cut-ins

// The cut-in: a punch-in on what earned it, high enough that nobody stands
// between it and the camera, from the room's open side.
static orbit_camera cutin_camera(const game_state *game) {
    orbit_camera c = {
        .target = game->cutin_target,
        .yaw = game->cutin_yaw,
        .pitch = 0.85f,
        .radius = 5.2f,
        .fov_y = 0.55f,
        .near = 0.2f,
        .far = 300.0f,
    };
    if (game->cutin_kind == CUTIN_MIRACLE) {
        c.pitch = 0.28f;
        c.radius = 3.2f;
    } else if (game->cutin_target.x == 0.0f && game->cutin_target.z == 0.0f) {
        c.pitch = 1.0f; // the Pot: look down into it
        c.radius = 4.2f;
    }
    return c;
}

void view_cutin(runtime_state *runtime, game_state *game, int kind, vec3 at, vec3 facing) {
    if (game->calm) {
        return;
    }
    bool holds = kind == CUTIN_BOSS || kind == CUTIN_MIRACLE;
    if (game->cutin_left > 0.0f) {
        // A knockout's close-up is on: this one is not shown, but the camera
        // is away from the play all the same (a boss landing unseen).
        game->closeup_pending = game->closeup_pending || holds;
        return;
    }
    // (view_fell named who is going: a mini is never the night's last.)
    bool last = game->night_left <= 1 && game->queue_len == 0 && game->ko_target < MINI_0;
    if (kind == CUTIN_KO && !last && game->time - game->cutin_last < CUTIN_GAP &&
        game->cutin_last > 0.0f) {
        return; // a run of them would be a slow game, not a highlight
    }
    if (kind == CUTIN_KO) {
        game->cutin_last = game->time;
    }
    // Turned a little to look along the fall; never from the room's far side.
    float yaw = 0.5f * atan2f(-facing.x, -facing.z);
    if (kind == CUTIN_MIRACLE) {
        yaw = 0.45f;
    } else if (facing.z > 0.6f) {
        yaw = at.x > 0.0f ? -0.3f : 0.3f; // toward the camera: watch it come
    }
    yaw = clampf(yaw, -0.6f, 0.6f);
    bool pot = kind == CUTIN_KO && arena_has_pot(game) && planar_length(at) < POT_LIP + 0.2f;
    game->cutin_kind = kind;
    game->cutin_target = pot ? vec3_make(0.0f, 0.0f, 0.0f)
                             : vec3_make(at.x, kind == CUTIN_MIRACLE ? 0.5f : 0.15f, at.z);
    game->cutin_yaw = pot ? 0.35f : yaw;
    game->cutin_left = kind == CUTIN_MIRACLE ? 1.0f : CUTIN_SECONDS;
    runtime_send_cue(runtime, GAME_CUE_CUTIN, 1.0f, vec3_make(0.0f, 0.0f, (float)kind));
    game->cutin_sent = true;
}

// The camera is all but back from a close-up below this much of it.
static constexpr float CLOSEUP_HOLD_BLEND = 0.15f;

// The boss's landing and Miracle Spin's start look away from the play (the
// boss; the player close up, the board out of frame) for about a second of
// slow motion. Held from the cut-in until the camera is all but back (the ease
// out is a third of a second); a knockout's cut-in is the player's own doing,
// and stays as it was.
// One that came while a knockout's close-up was on is held to the end of that
// one (closeup_pending).
bool view_closeup_holds_player(const game_state *game) {
    bool kind = game->cutin_kind == CUTIN_BOSS || game->cutin_kind == CUTIN_MIRACLE ||
                game->closeup_pending;
    return kind && (game->cutin_left > 0.0f || game->cutin_blend > CLOSEUP_HOLD_BLEND);
}

static void update_cutin(runtime_state *runtime, game_state *game, float dt) {
    if (game->calm && game->cutin_left > 0.0f) {
        game->cutin_left = 0.0f;
    }
    float goal = game->cutin_left > 0.0f ? 1.0f : 0.0f;
    game->cutin_left = fmaxf(0.0f, game->cutin_left - dt);
    float rate = goal > game->cutin_blend ? 9.0f : 3.2f; // snap in, ease out
    game->cutin_blend = clampf(goal, game->cutin_blend - rate * dt, game->cutin_blend + rate * dt);
    if (game->cutin_left <= 0.0f && game->cutin_blend <= CLOSEUP_HOLD_BLEND) {
        game->closeup_pending = false;
    }
    if (game->cutin_sent && game->cutin_left <= 0.0f) {
        game->cutin_sent = false;
        runtime_send_cue(runtime, GAME_CUE_CUTIN, 0.0f,
                         vec3_make(0.0f, 0.0f, (float)game->cutin_kind));
    }
    float scale = game->paused ? 1.0f : mix(1.0f, CUTIN_TIME_SCALE, smooth(game->cutin_blend));
    if (fabsf(scale - game->time_scale) > 1e-3f) {
        game->time_scale = scale;
        runtime_set_time_scale(runtime, scale);
    }
}

void view_camera(runtime_state *runtime, game_state *game, float dt) {
    float aspect = bridge_canvas_aspect(bridge_get_input(runtime->bridge));
    if (fabsf(aspect - game->camera_fit_aspect) > 1e-3f) {
        fit_board(game, aspect);
    }

    float goal = game->phase == PHASE_TITLE ? 0.0f : 1.0f;
    float move = dt / CAMERA_EASE_SECONDS;
    game->camera_blend = clampf(goal, game->camera_blend - move, game->camera_blend + move);
    float t = game->camera_blend * game->camera_blend * (3.0f - 2.0f * game->camera_blend);

    // The play camera C has chosen, eased in from the last one.
    int mode = game->phase == PHASE_TITLE ? CAMERA_OVERVIEW : game->camera_mode;
    if (mode != game->mode_shown) {
        if ((mode == CAMERA_CHASE || mode == CAMERA_EYE) && game->mode_shown != CAMERA_CHASE &&
            game->mode_shown != CAMERA_EYE) {
            game->chase_yaw = 0.0f; // start from the board's own way up
        }
        game->mode_from = game->mode_camera;
        game->mode_blend = 0.0f;
        game->mode_shown = mode;
    }
    // Real time while paused too: C changes the view of a paused frame.
    float blend_dt = game->paused ? 1.0f / (float)APP_STEP_HZ : dt;
    game->mode_blend = fminf(1.0f, game->mode_blend + blend_dt / MODE_BLEND_SECONDS);
    orbit_camera play = mode_camera(game, mode, dt);
    if (game->mode_blend < 1.0f && game->mode_from.fov_y > 0.0f) {
        play = mix_camera(game->mode_from, play, smooth(game->mode_blend));
    }
    game->mode_camera = play;

    float sway = game->calm ? 0.0f : sinf(game->time * 0.13f);
    // Aimed left of the board's middle, so the board sits right of the title.
    vec3 title_target = vec3_make(aspect > 1.25f ? -1.5f : 0.0f, 0.55f, 0.0f);

    orbit_camera *camera = runtime_get_camera(runtime);
    *camera = play;
    camera->target = vec3_add(vec3_scale(title_target, 1.0f - t), vec3_scale(play.target, t));
    float title_yaw = 0.22f + 0.2f * sway;
    camera->yaw = title_yaw + wrap_angle(play.yaw - title_yaw) * t;
    game->control_yaw = play.yaw; // the keys turn with the play camera, not the title's
    camera->pitch = mix(TITLE_PITCH, play.pitch, t);
    camera->radius = mix(aspect > 1.25f ? TITLE_RADIUS : TITLE_RADIUS * 1.4f, play.radius, t);
    camera->fov_y = mix(TITLE_FOV, play.fov_y, t);

    // Between nights, the chanukiah.
    float night_goal = 0.0f;
    if (game->phase == PHASE_CLEARED && !game->calm) {
        night_goal = game->phase_timer > 0.8f && game->phase_timer < 2.7f ? 1.0f : 0.0f;
    }
    float night_rate = dt / 0.75f;
    game->night_view =
        clampf(night_goal, game->night_view - night_rate, game->night_view + night_rate);
    if (game->night_view > 0.0f) {
        *camera = mix_camera(*camera, night_camera(), smooth(game->night_view));
    }

    update_cutin(runtime, game, dt);
    if (game->cutin_blend > 0.0f) {
        *camera = mix_camera(*camera, cutin_camera(game), smooth(game->cutin_blend));
    }

    game->trauma = fmaxf(0.0f, game->trauma - 2.5f * dt);
    if (!game->calm && game->trauma > 0.0f) {
        float shake = 0.06f * game->trauma * game->trauma;
        camera->target.x += shake * sinf(game->time * 73.0f);
        camera->target.y += shake * sinf(game->time * 91.0f + 1.0f);
    }
    game->view_projection = camera_view_projection(camera, aspect);

    // Geometric, so the focus pull is spread over the move.
    float lens = TITLE_LENS * powf(PLAY_LENS / TITLE_LENS, t);
    float special = smooth(fmaxf(game->night_view, game->cutin_blend));
    if (special > 0.0f) {
        lens = lens * powf(SPECIAL_LENS / lens, special);
    }
    bool settled = special <= 0.0f;
    if (fabsf(lens - game->lens_sent) > 0.05f * game->lens_sent ||
        (settled && t >= 1.0f && game->lens_sent < PLAY_LENS) ||
        (settled && t <= 0.0f && game->lens_sent > TITLE_LENS)) {
        game->lens_sent = lens;
        runtime_set_lens(runtime, lens);
    }
}

vec3 view_ndc(const game_state *game, vec3 at) {
    vec3 ndc = mat4_transform_point(game->view_projection, at);
    const float *m = game->view_projection.m;
    float w = m[3] * at.x + m[7] * at.y + m[11] * at.z + m[15];
    if (w < 0.1f) {
        ndc = vec3_make(9.0f, 9.0f, 0.0f); // behind the camera: off screen
    }
    return ndc;
}

static void cue_words(runtime_state *runtime, const game_state *game, uint32_t cue, float value,
                      vec3 at, float extra, const float words[SOUND_WORDS]) {
    vec3 ndc = mat4_transform_point(game->view_projection, at);
    const float *m = game->view_projection.m;
    float w = m[3] * at.x + m[7] * at.y + m[11] * at.z + m[15];
    if (w < 0.1f) {
        ndc = vec3_make(9.0f, 9.0f, 0.0f); // behind the camera (the dreidel's-eye view): off screen
    }
    // The world position too, for the sound (game.h), then the SOUND_* words.
    const float more[3 + SOUND_WORDS] = {at.x, at.y, at.z, words[0], words[1], words[2]};
    runtime_send_cue_more(runtime, cue, value, vec3_make(ndc.x, ndc.y, extra), more,
                          3 + SOUND_WORDS);
}

void view_cue_sound(runtime_state *runtime, const game_state *game, uint32_t cue, float value,
                    vec3 at, float extra, int flags, float size, float other) {
    const float words[SOUND_WORDS] = {(float)flags, size, other};
    cue_words(runtime, game, cue, value, at, extra, words);
}

void view_cue(runtime_state *runtime, const game_state *game, uint32_t cue, float value, vec3 at,
              float extra) {
    view_cue_sound(runtime, game, cue, value, at, extra, 0, 0.0f, 0.0f);
}

// The camera, for the sound's listener (GAME_CUE_LISTENER).
static void send_listener(runtime_state *runtime, const game_state *game) {
    const orbit_camera *camera = runtime_get_camera(runtime);
    vec3 eye = camera_eye(camera);
    bool play = game->phase != PHASE_TITLE && game->cutin_blend <= 0.0f && game->night_view <= 0.0f;
    const float target[3] = {camera->target.x, camera->target.y, camera->target.z};
    runtime_send_cue_more(runtime, GAME_CUE_LISTENER, play ? (float)game->camera_mode : -1.0f, eye,
                          target, 3);
}

// ── Effects ────────────────────────────────────────────────────────────────

static void show(runtime_state *runtime, bool *shown, const char *node, bool on) {
    if (node == nullptr) {
        return;
    }
    if (*shown != on) {
        *shown = on;
        runtime_set_visible(runtime, node, on);
    }
}

// Hiding first restarts a prefab's particle bursts when it was still up.
static void fire(runtime_state *runtime, fx_timer *fx, const char *node, float seconds) {
    if (fx->shown) {
        show(runtime, &fx->shown, node, false);
    }
    show(runtime, &fx->shown, node, true);
    fx->left = seconds;
}

static void expire(runtime_state *runtime, fx_timer *fx, const char *node, float dt) {
    if (fx->left > 0.0f) {
        fx->left -= dt;
        if (fx->left <= 0.0f) {
            fx->left = 0.0f;
            show(runtime, &fx->shown, node, false);
        }
    }
}

void view_impact(runtime_state *runtime, game_state *game, vec3 at, float shake) {
    runtime_set_pose(runtime, SLOT_FX_SPARKS, at, quat_identity(), true);
    fire(runtime, &game->sparks, FX_SPARKS, 0.3f);
    // The prefab's big flash sprite is a small compressed texture: blown up
    // to a metre and a half it is a blob of squares. The sparks say it.
    runtime_set_visible(runtime, FX_FLASH, false);
    game->trauma = fmaxf(game->trauma, shake);
}

void view_glint(runtime_state *runtime, game_state *game, vec3 at) {
    runtime_set_pose(runtime, SLOT_FX_GLINT, vec3_make(at.x, 0.1f, at.z), quat_identity(), true);
    fire(runtime, &game->glint, FX_GLINT, 0.5f);
}

void view_burst(runtime_state *runtime, game_state *game, vec3 at) {
    runtime_set_pose(runtime, SLOT_FX_BURST, vec3_make(at.x, 0.0f, at.z), quat_identity(), true);
    fire(runtime, &game->burst, FX_BURST, 0.45f);
}

void view_fell(runtime_state *runtime, game_state *game, int who) {
    game->ko_target = who;
    runtime_set_pose(runtime, SLOT_FX_KO, dreidel_position(game, who), quat_identity(), true);
    fire(runtime, &game->ko, FX_KO, 0.7f);
}

void view_flash(game_state *game, int who, float value) {
    game->dreidels[who].flash = value;
}

void view_glow(game_state *game, int who, float value) {
    game->dreidels[who].glow = value;
}

void view_show_dreidel(runtime_state *runtime, game_state *game, int who, bool shown) {
    dreidel *d = &game->dreidels[who];
    if (d->shown == shown) {
        return;
    }
    d->shown = shown;
    if (BODY_MESH_NODE[who] == nullptr) {
        // A spawned copy has no name: hidden is parked out of sight.
        if (!shown) {
            runtime_set_pose(runtime, SLOT_DREIDEL + (uint32_t)who, PARKED, quat_identity(), true);
            d->flash = 0.0f;
            d->glow = 0.0f;
        }
        return;
    }
    runtime_set_visible(runtime, ROOT_NODE[who], shown);
    if (shown) {
        // Showing the root showed its effects too: let view_update decide.
        d->shadow_shown = true;
        d->swirl_shown = true;
        d->flash_sent = -1.0f;
        d->tint_sent = -1.0f;
    }
}

// The shortest rotation taking unit vector `from` to unit vector `to`.
static quat rotation_between(vec3 from, vec3 to) {
    float d = vec3_dot(from, to);
    if (d < -0.9999f) {
        return yaw_rotation(MATH3D_PI);
    }
    vec3 c = vec3_cross(from, to);
    return quat_normalize((quat){c.x, c.y, c.z, 1.0f + d});
}

// A dreidel lights up two ways (the body material's uniforms): white
// (`flash`) for a hit, and in its own colour (`tint`: the look's identity
// colour, rim_color) for everything else it shows: charging, protection, a
// ram turned away by it, a windup, a boss's tell. White for all of them
// turned the blue player nearly white whenever it charged or was protected,
// and "you are blue" stopped reading (2026-12-05).
static void send_body_uniform(runtime_state *runtime, int i, const char *uniform, float value) {
    if (BODY_NODE[i] != nullptr) {
        runtime_set_uniform(runtime, BODY_NODE[i], uniform, value);
    } else {
        // A boss or a mini: its spawned copy's own material (bosses.c).
        runtime_set_slot_uniform(runtime, SLOT_DREIDEL + (uint32_t)i, uniform, value);
    }
}

static void update_flash(runtime_state *runtime, game_state *game, int i, float dt) {
    dreidel *d = &game->dreidels[i];
    d->flash = fmaxf(0.0f, d->flash - 5.0f * dt);
    d->glow = fmaxf(0.0f, d->glow - 5.0f * dt);
    float shielded = d->shielded;
    d->shielded = fmaxf(0.0f, d->shielded - dt);
    if (BODY_NODE[i] == nullptr && d->look_shown == nullptr) {
        return; // a copy not yet spawned
    }
    float tint = d->glow;
    if (shielded > 0.0f) {
        // A ram turned away by its protection: one steady glow that fades,
        // over the blink, so "protected" reads at the moment of contact.
        tint = fmaxf(tint, 0.35f + 0.55f * shielded / SHIELD_SECONDS);
    } else if (d->invulnerable > 0.0f) {
        // Protection blinks; with reduced motion it is a steady glow.
        tint = fmaxf(tint,
                     game->calm ? 0.3f : (fmodf(d->invulnerable, 0.25f) < 0.125f ? 0.55f : 0.0f));
    } else if (d->windup > 0.0f) {
        // Winding up: brighter and brighter until it goes.
        float length = d->ram_windup > 0.0f ? d->ram_windup : CHARGER_WINDUP;
        tint = fmaxf(tint, 0.75f * (1.0f - d->windup / length));
    } else if (d->spin_up > 0.0f) {
        tint = fmaxf(tint, 0.85f * (1.0f - d->spin_up / WHIRL_SPIN_UP));
    } else if (d->hatch > 0.0f) {
        // A flicker; with reduced motion, steady.
        tint = fmaxf(tint, game->calm ? 0.7f : 0.6f + 0.3f * sinf(game->time * 40.0f));
    } else if (d->dizzy > 0.0f && d->type >= TYPE_BOSS) {
        // Open: ram it. A pulse; with reduced motion, steady.
        tint = fmaxf(tint, game->calm ? 0.35f : 0.25f + 0.2f * sinf(game->time * 12.0f));
    } else if (d->charging) {
        // Charging: a glow that fills, and throbs once full.
        float full = d->charge >= 1.0f && !game->calm ? 0.15f * sinf(game->time * 30.0f) : 0.0f;
        tint = fmaxf(tint, 0.5f * d->charge + full);
    }
    // Ten levels are plenty, and keep the command ring quiet.
    float flash = roundf(d->flash * 10.0f) / 10.0f;
    tint = roundf(tint * 10.0f) / 10.0f;
    if (flash != d->flash_sent) {
        d->flash_sent = flash;
        send_body_uniform(runtime, i, "flash", flash);
    }
    if (tint != d->tint_sent) {
        d->tint_sent = tint;
        send_body_uniform(runtime, i, "tint", tint);
    }
}

static void update_miracle_look(runtime_state *runtime, game_state *game) {
    if (game->miracle <= 0.0f || runtime_current_step(runtime) % (APP_STEP_HZ / 30) != 0) {
        return;
    }
    runtime_set_uniform(runtime, FX_MIRACLE_RING, "fill", game->miracle / MIRACLE_SECONDS);
    // Pulses in the last two seconds.
    float power = 1.0f;
    if (game->miracle < 2.0f && !game->calm) {
        power = 0.55f + 0.45f * cosf(game->miracle * 12.0f);
    }
    if (fabsf(power - game->miracle_power_sent) > 0.02f) {
        runtime_set_uniform(runtime, BODY_NODE[PLAYER], "power", power);
        game->miracle_power_sent = power;
    }
}

void view_update(runtime_state *runtime, game_state *game, float dt) {
    expire(runtime, &game->sparks, FX_SPARKS, dt);
    expire(runtime, &game->glint, FX_GLINT, dt);
    expire(runtime, &game->burst, FX_BURST, dt);
    expire(runtime, &game->ko, FX_KO, dt);

    if (game->ko.shown) {
        vec3 p = dreidel_position(game, game->ko_target);
        vec3 back = vec3_scale(dreidel_velocity(game, game->ko_target), -1.0f);
        float len = vec3_length(back);
        quat r = len > 0.1f
                     ? rotation_between(vec3_make(0.0f, 0.0f, 1.0f), vec3_scale(back, 1.0f / len))
                     : quat_identity();
        runtime_set_pose(runtime, SLOT_FX_KO, p, r, false);
    }

    for (int i = 0; i < DREIDEL_COUNT; ++i) {
        dreidel *d = &game->dreidels[i];
        if (d->benched) {
            continue;
        }
        bool standing = d->mode == DREIDEL_ON_BOARD && !(i == PLAYER && game->player_hidden);
        show(runtime, &d->shadow_shown, SHADOW_NODE[i], standing);
        // One ring on the board: yours. Swirls mark a ram, whoever's it is.
        bool winding = d->windup > 0.0f || (d->charging && d->charge > 0.3f);
        show(runtime, &d->swirl_shown, SWIRL_NODE[i], standing && (d->dash_left > 0.0f || winding));
        update_flash(runtime, game, i, dt);
    }

    // The dreidel's-eye view looks out from where the player's own dreidel
    // is: it would fill the screen.
    bool hide = game->camera_mode == CAMERA_EYE && game->mode_shown == CAMERA_EYE &&
                game->mode_blend > 0.6f && game->cutin_blend <= 0.0f && game->night_view <= 0.0f;
    if (hide != game->player_hidden) {
        game->player_hidden = hide;
        runtime_set_visible(runtime, ROOT_NODE[PLAYER], !hide);
        if (!hide) {
            // Showing the root showed its effects as authored: let these decide.
            game->dash_trail_shown = true;
            game->edge_danger_shown = true;
            game->ring_hidden = false;
            game->dreidels[PLAYER].shadow_shown = true;
            game->dreidels[PLAYER].swirl_shown = true;
            if (game->miracle_shown) {
                runtime_set_visible(runtime, MIRACLE_NODE, true);
            }
        }
    }

    const dreidel *player = &game->dreidels[PLAYER];
    bool standing = player->mode == DREIDEL_ON_BOARD && !game->player_hidden;
    show(runtime, &game->dash_trail_shown, FX_DASH,
         standing && player->dash_left > 0.0f && game->miracle <= 0.0f);
    show(runtime, &game->edge_danger_shown, FX_EDGE,
         standing && game->phase == PHASE_PLAYING &&
             arena_danger_distance(game, dreidel_position(game, PLAYER)) < EDGE_DANGER);
    bool ring_shown = !game->ring_hidden;
    show(runtime, &ring_shown, FX_RING, standing); // it would tumble with the fall
    game->ring_hidden = !ring_shown;
    update_miracle_look(runtime, game);
}

// ── Poses ──────────────────────────────────────────────────────────────────

// Visual spin, in radians a second: at rest in play (about one turn in five
// seconds; its four faces make it look like a quarter of that), at rest on the
// title (livelier: there is no charge there to
// contrast with, and a nearly still top looks stuck), and the most a full
// charge adds (about seven turns a second).
static constexpr float SPIN_IDLE = 1.2f;
static constexpr float SPIN_IDLE_TITLE = 2.5f;
static constexpr float SPIN_CHARGED = 44.0f;

// What its movement should sound like (audio/worklets/move): not the speed
// alone, which a steered top reaches in a tenth of a second and then holds,
// but the forces: the acceleration along its path (a push-off, a brake) and
// across it (a turn, a reversal), peak-held 70 ms so a 60 Hz reader never
// misses a burst; a skid while it is thrown; a wobble while its lean swings.
// (The sound design, 2026-12-04: the bed follows force and slip, not speed.)
static void motion_for_sound(dreidel *d, vec3 v, float dt) {
    if (dt <= 1e-4f) {
        return;
    }
    vec3 dv = vec3_sub(v, d->snd_v);
    vec3 vm = vec3_scale(vec3_add(v, d->snd_v), 0.5f);
    d->snd_v = v;
    float sm = planar_length(vm);
    float along = sm > 0.2f ? (dv.x * vm.x + dv.z * vm.z) / (sm * dt) : planar_length(dv) / dt;
    float lat = sm > 0.2f ? fabsf(dv.x * vm.z - dv.z * vm.x) / (sm * dt) : 0.0f;
    along = clampf(along, -60.0f, 60.0f);
    lat = fminf(lat, 60.0f);
    float k = expf(-dt / 0.07f);
    d->snd_along = fabsf(along) > fabsf(d->snd_along) * k ? along : d->snd_along * k;
    d->snd_lat = fmaxf(lat, d->snd_lat * k);
    float skid = (d->stagger > 0.0f || d->dodge_left > 0.0f) ? 1.0f : 0.0f;
    d->snd_skid = approach(d->snd_skid, skid, skid > d->snd_skid ? 60.0f : 8.0f, dt);
    float w = fminf(planar_length(vec3_sub(d->lean, d->snd_lean)) / dt / 3.0f, 1.0f);
    d->snd_lean = d->lean;
    d->snd_wobble = approach(d->snd_wobble, w, w > d->snd_wobble ? 40.0f : 10.0f, dt);
    // Pressed against another: up in ~50 ms, down in ~150.
    d->snd_press =
        approach(d->snd_press, d->press_raw, d->press_raw > d->snd_press ? 20.0f : 6.7f, dt);
}

static void motion_for_sound_reset(dreidel *d, vec3 v) {
    d->snd_v = v;
    d->snd_along = 0.0f;
    d->snd_lat = 0.0f;
    d->snd_skid = 0.0f;
    d->snd_wobble = 0.0f;
    d->snd_lean = d->lean;
    d->snd_press = 0.0f;
}

static void animate(game_state *game, int i, float dt) {
    dreidel *d = &game->dreidels[i];
    if (d->mode != DREIDEL_ON_BOARD) {
        motion_for_sound_reset(d, vec3_make(0.0f, 0.0f, 0.0f));
        d->spin += d->spin_rate * dt;
        d->spin_rate = approach(d->spin_rate, SPIN_IDLE, 1.0f, dt);
        d->lift = 0.0f;
        return;
    }
    vec3 v = dreidel_velocity(game, i);
    float speed = planar_length(v);
    if (d->dash_left > 0.0f) {
        d->heading = heading_of(d->dash_dir);
    } else if (speed > 0.35f && d->stagger <= 0.0f) {
        float turn = wrap_angle(heading_of(v) - d->heading);
        d->heading = wrap_angle(d->heading + turn * fminf(1.0f, dt * 20.0f));
    }

    // Slow, so the faces and letters read; fast only while charging (the
    // player's charge, a rival's windup, the Whirlwind's storm), so a fast
    // spin always means "a ram is coming".
    // A charge winds the spin up with its square: slow at first, then a rush
    // as it fills, so it is felt building.
    float idle = game->phase == PHASE_TITLE ? SPIN_IDLE_TITLE : SPIN_IDLE;
    float rate = idle + 0.3f * speed;
    if (d->spin_up > 0.0f) {
        float built = 1.0f - d->spin_up / WHIRL_SPIN_UP; // the storm, building
        rate = idle + SPIN_CHARGED * built * built;
    } else if (d->windup > 0.0f) {
        float built = d->windup_full > 0.0f ? 1.0f - d->windup / d->windup_full : 1.0f;
        rate = idle + SPIN_CHARGED * built * built; // a rival charging
    } else if (d->charging) {
        rate = idle + SPIN_CHARGED * d->charge * d->charge; // the player's charge
    } else if (d->dropping || d->hatch > 0.0f) {
        rate = 3.0f;
    } else if (d->dizzy > 0.0f) {
        rate = 0.3f;
    } else if (i == PLAYER && game->miracle > 0.0f) {
        rate = 5.0f;
    } else if (d->boost > 0.0f) {
        rate = 3.0f;
    }
    if (game->calm) {
        rate = fminf(rate, 5.0f);
    }
    // Up at once (a charge is read as it builds); let go, it runs down from
    // the charge it had (the ram carries that spin, not a fixed one), settling
    // in about a second and a half.
    d->spin_rate = approach(d->spin_rate, rate, rate > d->spin_rate ? 16.0f : 2.5f, dt);
    // The body turns at this rate (dreidels.c drive_spin): its angle is the
    // spin, so the drawn box is the one that collides.
    d->spin = wrap_angle(upright_yaw(b3Body_GetRotation(d->body)));
    d->lift = approach(d->lift, arena_ramp_lift(game, dreidel_position(game, i)), 18.0f, dt);

    // Half from the keys, so it answers before the body has moved.
    vec3 lean = vec3_add(vec3_scale(d->wish, 0.10f),
                         vec3_scale(v, 0.05f / fmaxf(1.0f, speed / MOVE_SPEED)));
    if (d->dash_left > 0.0f) {
        lean = vec3_scale(d->dash_dir, 0.34f);
    } else if (d->dodge_left > 0.0f) {
        lean = vec3_scale(d->dodge_dir, 0.4f);
    } else if (d->stagger > 0.0f) {
        lean = vec3_scale(v, -0.06f);
    } else if (d->windup > 0.0f) {
        lean = vec3_scale(d->aim, -0.28f); // rears back
    } else if (d->charging) {
        vec3 aim = planar_length(d->wish) > 0.1f
                       ? d->wish
                       : vec3_make(-sinf(d->heading), 0.0f, -cosf(d->heading));
        lean = vec3_scale(aim, -0.22f * d->charge); // rears back as it fills
    } else if (d->teeter > 0.0f) {
        // Rocking out over the edge it caught itself on.
        vec3 at = dreidel_position(game, i);
        vec3 out = fabsf(at.x) > fabsf(at.z) ? vec3_make(at.x > 0.0f ? 1.0f : -1.0f, 0.0f, 0.0f)
                                             : vec3_make(0.0f, 0.0f, at.z > 0.0f ? 1.0f : -1.0f);
        lean = vec3_scale(out, 0.3f + 0.12f * sinf(game->time * 11.0f));
    } else if (d->dizzy > 0.0f || d->reel > 0.0f) {
        lean = vec3_make(0.3f * cosf(game->time * 9.0f), 0.0f, 0.3f * sinf(game->time * 9.0f));
    }
    d->lean.x = approach(d->lean.x, lean.x, 22.0f, dt);
    d->lean.z = approach(d->lean.z, lean.z, 22.0f, dt);
    motion_for_sound(d, v, dt);
}

// A spawned copy of one of the gallery's skins (a boss, a mini, the Twin) is
// the whole stand-in, its contact shadow included, so its body hangs below the
// gallery's lean (tipped 6° about x) and a turn of its own about y, as the
// scene has them. The pose takes both back out (look_unturn), so the box is
// drawn where the collider is. Every other look is bound or copied at its body
// group, which has nothing between it and the meshes.
static constexpr float GALLERY_TIP = 6.0f * MATH3D_PI / 180.0f;
static const struct {
    const char *node;
    float turn; // degrees
} GALLERY_TURN[] = {
    {"skins_gallery/skin_marble", 180.0f}, {"skins_gallery/skin_gold", 0.0f},
    {"skins_gallery/skin_starry", 70.0f},  {"skins_gallery/skin_ice", 90.0f},
    {"skins_gallery/skin_holo", -90.0f},   {"skins_gallery/skin_olive", 0.0f},
};

static quat look_unturn(const char *look) {
    for (size_t k = 0; look != nullptr && k < sizeof GALLERY_TURN / sizeof GALLERY_TURN[0]; ++k) {
        if (strcmp(look, GALLERY_TURN[k].node) == 0) {
            float turn = GALLERY_TURN[k].turn * MATH3D_PI / 180.0f;
            return quat_mul(yaw_rotation(-turn),
                            quat_from_axis_angle(vec3_make(1.0f, 0.0f, 0.0f), GALLERY_TIP));
        }
    }
    return quat_identity();
}

// The lean and the sway are the drawing's: the collider stands upright. Tipped
// by an angle about its tip, no point of the body (its top rim, the bevel, the
// cap: all within TILT_REACH of the tip, in the mesh's units; the handle within
// HANDLE_REACH) moves further than that reach times the angle, so the drawn
// dreidel gets ahead of its colliders by at most that, the way it tips. So
// toward another dreidel it tips only as far as the gap between their
// colliders allows, half of it each (the other may be tipping this way too):
// drawn, they meet no sooner than the colliders do. Pressed together, they
// stand straight.
static constexpr float TILT_MAX = 0.45f;
static constexpr float SWAY = 0.035f;
static constexpr float TILT_REACH = 0.70f;   // the body's top rim and cap, from its tip
static constexpr float HANDLE_REACH = 0.86f; // the handle's top
static constexpr float TILT_CORNER = 0.31f;  // the body's corners, from its axis

// One collider of a neighbour's say in how this dreidel may tip: no further
// toward it (along `flat`, the contact's way across the board) than `room`,
// the half of the gap that is this one's, over `reach`; and `steep`, how much
// tipping any way costs of that room where the contact is not side on (a
// giant's cone over a little one: the corners swing up or down into it).
typedef struct tilt_limit {
    vec3 flat;
    float room;
    float reach;
    float steep;
    float up; // the contact's way, upward (> 0: the neighbour is above, across it)
} tilt_limit;

// How far the tilt may go toward the neighbour, at this much tilt in all.
static float tilt_allowed(const tilt_limit *l, float amount) {
    return (l->room - l->steep * amount) / l->reach;
}

// ── The gaps between the colliders, once a step ────────────────────────────
//
// The lifts and the tilts both need, for every two dreidels near each other,
// the gap between each one's colliders (body and handle) and the way across
// it. Found once a step for both (find_gaps), and only where a gap could
// matter: where the most the two could tip and be raised could close it.
// (Recomputed before each use: all the table keeps between steps is where
// each search ended, to start the next from.)
typedef struct piece_gap {
    bool found; // near enough to matter: gap and n are set
    float gap;  // between the colliders, half of it each
    vec3 n;     // the way across it, from the lower-numbered dreidel
    // Where the last distance search ended, to start the next from (the pair
    // moves little in a step), and the sizes it was for. (Not the contact
    // face's: Box3D's SAT cache keeps the face it last found while it still
    // separates, which on a turning many-sided body is often not the face in
    // contact now, and the tilt would be limited along the wrong way.)
    b3SimplexCache cache;
    float size_a, size_b;
} piece_gap;

static piece_gap gaps[DREIDEL_COUNT][DREIDEL_COUNT][2][2]; // [i][j][i's piece][j's piece], i < j
static vec3 wanted_tilt[DREIDEL_COUNT];                    // the lean and sway, before any limit

static const b3HullData *piece_hull(const dreidel *d, int piece) {
    return piece == 0 ? dreidels_hull(d->size) : dreidels_handle_hull(d->size);
}

// A sphere round each collider, in the dreidel's units: the body's about the
// middle of the box, the handle's about its own.
static void piece_sphere(const dreidel *d, int piece, vec3 *center, float *radius) {
    const float drawn = DREIDEL_SCALE * DREIDEL_DRAWN * d->size;
    b3Transform t = b3Body_GetTransform(d->body);
    b3Vec3 local = {0.0f, (piece == 0 ? 0.36f : 0.725f) * drawn, 0.0f};
    b3Vec3 w = b3TransformPoint(t, local);
    *center = vec3_make(w.x, w.y, w.z);
    *radius = (piece == 0 ? 0.52f : 0.15f) * drawn;
}

// The gap between two colliders, and the way across it (from a to b), into
// `g` (whose caches it starts from).
static void gap_between(piece_gap *g, const b3HullData *ha, b3Transform ta, const b3HullData *hb,
                        b3Transform tb, vec3 middle_a, vec3 middle_b) {
    b3DistanceInput input = {
        .proxyA = {b3GetHullPoints(ha), ha->vertexCount, 0.0f},
        .proxyB = {b3GetHullPoints(hb), hb->vertexCount, 0.0f},
        .transform = b3InvMulTransforms(ta, tb),
        .useRadii = false,
    };
    b3DistanceOutput out = b3ShapeDistance(&input, &g->cache, nullptr, 0);
    b3Vec3 local = out.normal;
    if (out.distance < 1e-3f) {
        // Touching: the way the contact faces (the separating axis Box3D
        // pushes them apart along), not the line between their middles, which
        // a corner on a face is far from.
        b3LocalManifoldPoint points[8];
        b3LocalManifold manifold = {.points = points};
        b3SATCache sat = {0};
        b3CollideHulls(&manifold, 8, ha, hb, input.transform, &sat);
        local = manifold.pointCount > 0 ? manifold.normal : (b3Vec3){0.0f, 0.0f, 0.0f};
    }
    vec3 n = direction_to(middle_a, middle_b);
    if (b3Length(local) > 0.5f) {
        b3Vec3 w = b3RotateVector(ta.q, local);
        n = vec3_make(w.x, w.y, w.z);
    }
    g->found = true;
    g->gap = out.distance;
    g->n = n;
}

static bool drawn_here(const dreidel *d) {
    return !d->benched && d->mode != DREIDEL_OUT;
}

static void find_gaps(const game_state *game) {
    for (int i = 0; i < DREIDEL_COUNT; ++i) {
        const dreidel *d = &game->dreidels[i];
        if (!drawn_here(d)) {
            continue;
        }
        const float reach_i = HANDLE_REACH * DREIDEL_SCALE * DREIDEL_DRAWN * d->size;
        for (int j = i + 1; j < DREIDEL_COUNT; ++j) {
            const dreidel *o = &game->dreidels[j];
            for (int a = 0; a < 2; ++a) {
                for (int b = 0; b < 2; ++b) {
                    gaps[i][j][a][b].found = false;
                }
            }
            if (!drawn_here(o)) {
                continue;
            }
            // The most this pair could close a gap by, drawn: both tipping
            // all the way toward each other, and one raised over the other.
            const float reach_j = HANDLE_REACH * DREIDEL_SCALE * DREIDEL_DRAWN * o->size;
            float could = planar_length(wanted_tilt[i]) * reach_i +
                          planar_length(wanted_tilt[j]) * reach_j + fabsf(d->lift - o->lift) +
                          0.01f;
            b3Transform ta = b3Body_GetTransform(d->body);
            b3Transform tb = b3Body_GetTransform(o->body);
            vec3 p = dreidel_position(game, i);
            vec3 q = dreidel_position(game, j);
            for (int a = 0; a < 2; ++a) {
                vec3 ca;
                float ra;
                piece_sphere(d, a, &ca, &ra);
                for (int b = 0; b < 2; ++b) {
                    vec3 cb;
                    float rb;
                    piece_sphere(o, b, &cb, &rb);
                    if (vec3_length(vec3_sub(ca, cb)) - ra - rb > could) {
                        continue; // they could not meet however they are drawn
                    }
                    piece_gap *g = &gaps[i][j][a][b];
                    if (g->size_a != d->size || g->size_b != o->size) {
                        g->cache = (b3SimplexCache){0}; // other hulls: start afresh
                        g->size_a = d->size;
                        g->size_b = o->size;
                    }
                    gap_between(g, piece_hull(d, a), ta, piece_hull(o, b), tb, p, q);
                }
            }
        }
    }
}

// One of i's colliders' say about one of j's, from i's side: half the gap, the
// way across from i.
static bool gap_from(int i, int j, int a, int b, float *half, vec3 *n) {
    const piece_gap *g = i < j ? &gaps[i][j][a][b] : &gaps[j][i][b][a];
    if (!g->found) {
        return false;
    }
    *half = 0.5f * g->gap;
    *n = i < j ? g->n : vec3_scale(g->n, -1.0f);
    return true;
}

// The ramps' banks are drawn, not solid: a dreidel on one is drawn raised by
// its `lift` while its collider stays on the flat board. Raised beside one that
// is not, where their contact is not side on (a little one under a giant's
// cone), it would be drawn up into the other: so it is raised no further than
// half the gap between their colliders allows (the tilt gets the rest).
static void settle_lifts(game_state *game) {
    for (int i = 0; i < DREIDEL_COUNT; ++i) {
        dreidel *d = &game->dreidels[i];
        d->lift_drawn = d->mode == DREIDEL_ON_BOARD ? d->lift : 0.0f;
    }
    for (int round = 0; round < 2; ++round) {
        for (int i = 0; i < DREIDEL_COUNT; ++i) {
            dreidel *d = &game->dreidels[i];
            if (d->benched || d->mode != DREIDEL_ON_BOARD || d->lift_drawn <= 0.0f) {
                continue;
            }
            for (int j = 0; j < DREIDEL_COUNT; ++j) {
                if (j == i || !drawn_here(&game->dreidels[j])) {
                    continue;
                }
                for (int a = 0; a < 2; ++a) {
                    for (int b = 0; b < 2; ++b) {
                        float half;
                        vec3 n;
                        if (gap_from(i, j, a, b, &half, &n) && n.y > 0.05f) {
                            float most = game->dreidels[j].lift_drawn + half / n.y;
                            d->lift_drawn = fmaxf(0.0f, fminf(d->lift_drawn, most));
                        }
                    }
                }
            }
        }
    }
}

static vec3 tilt_room(const game_state *game, int i, vec3 tilt) {
    const dreidel *d = &game->dreidels[i];
    const float drawn = DREIDEL_SCALE * DREIDEL_DRAWN * d->size;
    const float reach[2] = {TILT_REACH * drawn, HANDLE_REACH * drawn};
    const float corner[2] = {TILT_CORNER * drawn, 0.07f * drawn};
    tilt_limit limits[4 * DREIDEL_COUNT];
    int count = 0;
    for (int j = 0; j < DREIDEL_COUNT; ++j) {
        const dreidel *o = &game->dreidels[j];
        if (j == i || !drawn_here(o)) {
            continue;
        }
        for (int a = 0; a < 2; ++a) {
            for (int b = 0; b < 2; ++b) {
                float half;
                vec3 n;
                if (!gap_from(i, j, a, b, &half, &n)) {
                    continue;
                }
                // Drawn raised more than the other, it has come that much
                // nearer already (settle_lifts keeps it to half the gap).
                float raised = (d->lift_drawn - o->lift_drawn) * n.y;
                limits[count++] = (tilt_limit){
                    .flat = vec3_make(n.x, 0.0f, n.z),
                    .room = fmaxf(0.0f, half - 0.5f * fmaxf(0.0f, raised)),
                    .reach = reach[a],
                    .steep = fabsf(n.y) * corner[a],
                    .up = n.y,
                };
            }
        }
    }
    // Each limit is a line the tilt must stay behind; meeting one can push it
    // past another, so a few rounds, then whatever is left over comes out of
    // the whole tilt (toward upright, which every limit allows).
    for (int k = 0; k < count; ++k) {
        float amount = planar_length(tilt);
        if (limits[k].steep * amount > 0.5f * limits[k].room && amount > 1e-6f) {
            tilt = vec3_scale(tilt, 0.5f * limits[k].room / (limits[k].steep * amount));
        }
    }
    for (int round = 0; round < 4; ++round) {
        for (int k = 0; k < count; ++k) {
            const tilt_limit *l = &limits[k];
            float allowed = tilt_allowed(l, planar_length(tilt));
            float toward = vec3_dot(tilt, l->flat);
            float flat2 = vec3_dot(l->flat, l->flat);
            if (toward > allowed && flat2 > 1e-6f) {
                tilt = vec3_sub(tilt, vec3_scale(l->flat, (toward - allowed) / flat2));
            }
        }
    }
    float keep = 1.0f;
    for (int k = 0; k < count; ++k) {
        float allowed = fmaxf(0.0f, tilt_allowed(&limits[k], planar_length(tilt)));
        float toward = vec3_dot(tilt, limits[k].flat);
        if (toward > allowed) {
            keep = fminf(keep, allowed / toward);
        }
    }
    return vec3_scale(tilt, keep);
}

// How it would tip, if nothing were near: the lean (the handle toward it) and,
// as an upright top is stiff, a whisper of precession to keep it alive.
static vec3 lean_and_sway(const game_state *game, int i) {
    const dreidel *d = &game->dreidels[i];
    if (d->benched || d->mode != DREIDEL_ON_BOARD) {
        return vec3_make(0.0f, 0.0f, 0.0f);
    }
    vec3 lean = d->lean;
    float amount = planar_length(lean);
    if (amount > TILT_MAX) {
        lean = vec3_scale(lean, TILT_MAX / amount);
    }
    float phase = game->time * 5.0f + (float)i;
    return vec3_add(lean, vec3_make(-SWAY * sinf(phase), 0.0f, SWAY * cosf(phase)));
}

static void pose(runtime_state *runtime, game_state *game, int i, bool teleport) {
    dreidel *d = &game->dreidels[i];
    if (d->benched) {
        return;
    }
    vec3 p = dreidel_position(game, i);
    p.y += d->lift_drawn;
    quat root;
    quat body;
    if (d->mode == DREIDEL_ON_BOARD) {
        // Upright when set down (a snap); else as wanted, as far as the gaps
        // round it let it (view_publish found them).
        vec3 tilt = teleport ? vec3_make(0.0f, 0.0f, 0.0f) : tilt_room(game, i, wanted_tilt[i]);
        float amount = planar_length(tilt);
        quat tipped = quat_identity();
        if (amount > 1e-5f) {
            vec3 axis = vec3_make(tilt.z / amount, 0.0f, -tilt.x / amount);
            tipped = quat_from_axis_angle(axis, amount);
        }
        root = yaw_rotation(d->heading);
        body = quat_mul(tipped, yaw_rotation(d->spin));
    } else {
        // Off the board the body tumbles, spin and all (dreidels.c): drawn
        // exactly as it is. The root keeps the heading it had.
        b3Quat q = b3Body_GetRotation(d->body);
        body = (quat){q.v.x, q.v.y, q.v.z, q.s};
        quat tumble = quat_mul(body, yaw_rotation(-d->spin_at_release));
        root = quat_mul(tumble, yaw_rotation(d->heading));
    }
    if (BODY_MESH_NODE[i] == nullptr) {
        // One rigid copy: the body's turn is the whole thing's.
        runtime_set_pose(runtime, SLOT_DREIDEL + (uint32_t)i, p,
                         quat_mul(body, look_unturn(d->look_shown)), teleport);
        return;
    }
    runtime_set_pose(runtime, SLOT_DREIDEL + (uint32_t)i, p, root, teleport);
    runtime_set_pose(runtime, SLOT_BODY + (uint32_t)i, p, body, teleport);
}

void view_snap_dreidel(runtime_state *runtime, game_state *game, int who) {
    game->dreidels[who].lift_drawn = 0.0f;
    pose(runtime, game, who, true);
}

// ── To the page ────────────────────────────────────────────────────────────

static int track_flags(const game_state *game, int i) {
    const dreidel *d = &game->dreidels[i];
    if (d->benched || d->mode != DREIDEL_ON_BOARD) {
        return 0;
    }
    vec3 p = dreidel_position(game, i);
    int flags = TRACK_VISIBLE;
    flags |= d->invulnerable > 0.0f ? TRACK_SAFE : 0;
    flags |= d->windup > 0.0f ? TRACK_WINDUP : 0;
    flags |= d->dizzy > 0.0f ? TRACK_DIZZY : 0;
    flags |= arena_danger_distance(game, p) < EDGE_DANGER ? TRACK_DANGER : 0;
    flags |= d->charging ? TRACK_CHARGING : 0;
    flags |= d->shoving > 0.0f ? TRACK_SHOVING : 0;
    flags |= d->type == TYPE_HEAVY || d->type == TYPE_BOSS + BOSS_GOLDEN ? TRACK_ARMORED : 0;
    flags |= d->type >= TYPE_BOSS ? TRACK_BOSS : 0;
    flags |= d->spin_up > 0.0f ? TRACK_SPINNING : 0;
    flags |= d->teeter > 0.0f ? TRACK_TEETER : 0;
    flags |= d->hatch > 0.0f ? TRACK_HATCHING : 0;
    flags &= d->dropping ? ~(TRACK_SAFE | TRACK_DANGER) : ~0;
    return flags;
}

static void send_tracks(runtime_state *runtime, game_state *game) {
    for (int i = 0; i < DREIDEL_COUNT; ++i) {
        const dreidel *d = &game->dreidels[i];
        vec3 p = dreidel_position(game, i);
        // The top of the handle (0.85 of the drawn height): the page puts
        // the tag a few pixels over it, so it hugs the dreidel whatever the
        // camera (a point a fixed height above it put YOU over the dreidel
        // behind yours at a low camera).
        p.y += 0.85f * DREIDEL_SCALE * DREIDEL_DRAWN * d->size + d->lift_drawn;
        int flags = track_flags(game, i);
        // For the sound of its movement: where it is on the board, its
        // velocity, size and spin, and the forces (motion_for_sound). Skid,
        // press and wobble share a word (game.h TRACK_WORDS).
        bool on = flags != 0 && d->mode == DREIDEL_ON_BOARD;
        vec3 at = dreidel_position(game, i);
        vec3 v = on ? dreidel_velocity(game, i) : vec3_make(0.0f, 0.0f, 0.0f);
        float skid_wobble = on ? roundf(clampf(d->snd_skid, 0.0f, 1.0f) * 63.0f) * 4096.0f +
                                     roundf(clampf(d->snd_press, 0.0f, 1.0f) * 63.0f) * 64.0f +
                                     roundf(clampf(d->snd_wobble, 0.0f, 1.0f) * 63.0f)
                               : 0.0f;
        const float more[TRACK_WORDS] = {at.x,
                                         at.z,
                                         v.x,
                                         v.z,
                                         d->size,
                                         d->spin_rate,
                                         on ? d->snd_along : 0.0f,
                                         on ? d->snd_lat : 0.0f,
                                         skid_wobble};
        vec3 ndc = mat4_transform_point(game->view_projection, p);
        const float *m = game->view_projection.m;
        float w = m[3] * p.x + m[7] * p.y + m[11] * p.z + m[15];
        if (w < 0.1f) {
            ndc = vec3_make(9.0f, 9.0f, 0.0f); // behind the camera: off screen
        }
        runtime_send_cue_more(runtime, GAME_CUE_TRACK, (float)i,
                              vec3_make(ndc.x, ndc.y, (float)(flags + 4096 * d->type)), more,
                              TRACK_WORDS);
    }

    // Your ram's aim while you charge it: the same direction and reach the
    // ram would take if let go now (dreidels_ram_preview), so the arrow
    // shows the pull toward a rival too, and grows with the charge. Its tail
    // is the dreidel's centre, on the axis of its stick.
    const dreidel *you = &game->dreidels[PLAYER];
    bool aiming = you->charging && !you->benched && you->mode == DREIDEL_ON_BOARD &&
                  B3_IS_NON_NULL(you->body) && game->phase == PHASE_PLAYING &&
                  game->cutin_blend <= 0.0f;
    if (aiming) {
        vec3 point;
        bool mouse = game->ram_by_mouse && game_pointer_on_board(runtime, game, &point);
        float reach = 0.0f;
        bool assisted = false;
        vec3 dir =
            dreidels_ram_preview(game, mouse ? &point : nullptr, you->charge, &reach, &assisted);
        vec3 from = from_b3(b3Body_GetWorldCenter(you->body));
        vec3 to = vec3_add(from, vec3_scale(dir, DREIDEL_RADIUS + reach));
        view_cue(runtime, game, GAME_CUE_AIM, 1.0f, from, clampf(you->charge, 0.0f, 1.0f));
        view_cue(runtime, game, GAME_CUE_AIM, 2.0f, to, assisted ? 1.0f : 0.0f);
    } else if (game->aim_shown || runtime_current_step(runtime) % 48u == 0u) {
        view_cue(runtime, game, GAME_CUE_AIM, 0.0f, vec3_make(0.0f, 0.0f, 0.0f), 0.0f);
    }
    game->aim_shown = aiming;
}

static void send_hud(runtime_state *runtime, game_state *game) {
    const dreidel *player = &game->dreidels[PLAYER];
    runtime_send_cue(runtime, GAME_CUE_HUD, (float)game->score,
                     vec3_make((float)game->night, (float)game->lives, (float)game->letter_bits));
    float ready = 1.0f - player->dash_cooldown / DASH_COOLDOWN;
    runtime_send_cue(runtime, GAME_CUE_HUD2, (float)game->phase,
                     vec3_make(game->phase_timer, fmaxf(game->miracle, 0.0f), ready));
    runtime_send_cue(
        runtime, GAME_CUE_HUD3, game->paused ? 1.0f : 0.0f,
        vec3_make((float)game->knockouts, (float)game->miracles, (float)game->bosses_beaten));
    bool chained = game->combo_timer > 0.0f && game->combo >= 1;
    int multiplier = chained ? (game->combo < COMBO_MAX ? game->combo : COMBO_MAX) : 1;
    runtime_send_cue(runtime, GAME_CUE_HUD4, (float)game->night_left,
                     vec3_make((float)game->night_total, (float)multiplier,
                               chained ? game->combo_timer / COMBO_SECONDS : 0.0f));
    // 0..1 filling, then 1..2 held at full toward the fizzle.
    float charge =
        player->charging ? player->charge + player->overcharge / OVERCHARGE_SECONDS : -1.0f;
    runtime_send_cue(
        runtime, GAME_CUE_HUD5, charge,
        vec3_make((float)bosses_on_board(game), (float)game->best_combo, (float)game->camera_mode));
}

void view_publish(runtime_state *runtime, game_state *game, float dt) {
    if (!game->paused) {
        for (int i = 0; i < DREIDEL_COUNT; ++i) {
            animate(game, i, dt * game->time_scale);
        }
    }
    for (int i = 0; i < DREIDEL_COUNT; ++i) {
        wanted_tilt[i] = lean_and_sway(game, i);
    }
    find_gaps(game);
    settle_lifts(game);
    for (int i = 0; i < DREIDEL_COUNT; ++i) {
        pose(runtime, game, i, false);
    }
    game->hud_timer -= dt;
    if (game->hud_timer <= 0.0f) {
        game->hud_timer = 0.05f;
        send_hud(runtime, game);
        // A pause stands the scene's own motion still too (flames, glowing
        // rings, everything a material animates), so a paused frame is a
        // still picture. Sent with the HUD rather than once, so a renderer
        // that attached since (a hot swap) hears it as well.
        runtime_set_clock(runtime, game->paused ? 0.0f : 1.0f);
    }
    if (runtime_current_step(runtime) % 4u == 0u) {
        // The camera turns while paused too (C, right-drag).
        send_listener(runtime, game);
        if (!game->paused) {
            send_tracks(runtime, game);
        }
    }
}

// A copy, of the look it is dressed as, at its size. Dressed again as the same
// look it is only resized.
void view_dress(runtime_state *runtime, game_state *game, int who) {
    dreidel *d = &game->dreidels[who];
    const char *look = d->look != nullptr ? d->look : ROOT_NODE[who];
    uint32_t slot = SLOT_DREIDEL + (uint32_t)who;
    if (look == nullptr) {
        return;
    }
    if (look != d->look_shown) {
        runtime_destroy_body(runtime, slot); // nothing, the first time
        runtime_spawn_node(runtime, slot, look, PARKED, quat_identity());
        d->look_shown = look;
        // Its material instances are copies of the source's as it is now
        // (perhaps mid-flash): nothing lit, before it is ever drawn (a copy
        // stays hidden until its first pose; this applies on arrival).
        runtime_set_slot_uniform(runtime, slot, "flash", 0.0f);
        runtime_set_slot_uniform(runtime, slot, "tint", 0.0f);
        d->flash_sent = 0.0f;
        d->tint_sent = 0.0f;
        d->look_size = 0.0f; // scaled below (DREIDEL_DRAWN, the size)
        d->shown = false;
        if (!d->benched) {
            d->shown = true; // posed from the next step
        }
    }
    if (d->size != d->look_size) {
        runtime_set_scale(runtime, slot, d->size * DREIDEL_DRAWN);
        d->look_size = d->size;
    }
}

void view_bind(runtime_state *runtime, game_state *game) {
    for (int i = 0; i < DREIDEL_COUNT; ++i) {
        dreidel *d = &game->dreidels[i];
        vec3 start = d->benched ? PARKED : dreidels_start(i);
        if (BODY_MESH_NODE[i] == nullptr) {
            d->look_shown = nullptr; // a fresh scene: nothing is spawned yet
            d->look_size = 1.0f;
            view_dress(runtime, game, i);
            d->shown = false;
            continue;
        }
        runtime_bind_node(runtime, SLOT_DREIDEL + (uint32_t)i, ROOT_NODE[i], start,
                          yaw_rotation(d->heading));
        runtime_set_scale(runtime, SLOT_DREIDEL + (uint32_t)i, DREIDEL_DRAWN);
        runtime_bind_node(runtime, SLOT_BODY + (uint32_t)i, BODY_MESH_NODE[i], start,
                          quat_identity());
        // Bound, the body leaves the root's hierarchy (and its scale): it is
        // scaled on its own, to the size its collider is (dreidels.c).
        runtime_set_scale(runtime, SLOT_BODY + (uint32_t)i, DREIDEL_DRAWN);
        runtime_set_uniform(runtime, BODY_NODE[i], "flash", 0.0f);
        runtime_set_uniform(runtime, BODY_NODE[i], "tint", 0.0f);
        runtime_set_uniform(runtime, BODY_NODE[i], "power", 0.0f);
        d->flash_sent = 0.0f;
        d->tint_sent = 0.0f;
        if (SWIRL_NODE[i] != nullptr) {
            runtime_set_visible(runtime, SWIRL_NODE[i], false);
        }
        d->swirl_shown = false;
        d->shown = true;
        runtime_set_visible(runtime, ROOT_NODE[i], !d->benched);
        d->shown = !d->benched;
    }
    const char *const placed[] = {FX_SPARKS, FX_GLINT, FX_BURST, FX_KO};
    for (uint32_t k = 0; k < 4; ++k) {
        runtime_bind_node(runtime, SLOT_FX_SPARKS + k, placed[k], vec3_make(0.0f, -5.0f, 0.0f),
                          quat_identity());
        runtime_set_visible(runtime, placed[k], false);
    }
    runtime_bind_node(runtime, SLOT_KEY_LIGHT, KEY_LIGHT, KEY_POSITION,
                      rotation_between(vec3_make(0.0f, 0.0f, -1.0f),
                                       vec3_normalize(vec3_scale(KEY_POSITION, -1.0f))));
    // The scene shows some of these for its stills.
    runtime_set_visible(runtime, FX_SHIELD, false);
    runtime_set_visible(runtime, FX_DASH, false);
    runtime_set_visible(runtime, FX_EDGE, false);
    game->time_scale = 1.0f;
}
