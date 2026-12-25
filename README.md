# Dreidel Derby

A physics brawler on a Chanukah table, eight nights long. You are the blue dreidel: charge your
ram and knock the rivals off the edge or into the Pot, chain knockouts into combos, beat each
night's boss, and collect נ ג ה פ for eight seconds of Miracle Spin. Clear a night and a
candle is lit on the chanukiah; clear all eight and the game is won (and goes on, endless).

Built from the [physics-multithreaded-c](https://github.com/awsm-fun/awsm-template-physics-multithreaded-c)
template, now on awsm-renderer 0.50.2. That template's own documentation (architecture, bridge,
frame pacing, stats panel) is in [`docs/TEMPLATE.md`](docs/TEMPLATE.md); everything there
still applies.

## The rules, all of them

| | |
|---|---|
| **Nights** | Eight waves. Each is a line of rivals, a few on the board at a time, then its boss; knock them all off to clear it. Clearing gives a bonus (more for beating the night's par time). A run starts with five lives and never gets one back. Past par, letters stop coming. |
| **Move** | Full speed in about 0.1 s, stopped almost as fast. **The edge is a cliff**: walk off it and you fall. A passing rival's bump does not slide you off a lip you are not walking toward; a ram, a shove or a bumper does. |
| **Ram** | Space always charges: hold to charge (0.6 s to full), let go to ram. A tap is a weak jab; a full charge goes further, throws harder and wins a head-on clash with a Charger's ram. Let go within 0.36 s of it filling (it turns gold) for a **PERFECT** ram (+50 on its knockout); held longer, it goes weaker, then fizzles and leaves you wobbling. You move slower while charging. After a ram there is a 0.45 s lockout; letting go during it rams the moment it ends. The ram goes where you steer (with nothing held, the way you were going): a rival within about 10° of that line pulls it onto itself, and nothing else aims it. A ram does not stop at the edge, yours included. |
| **Edge** | Rivals keep their footing at the lip unless thrown (a ram, a bumper, the Dodger's own sidestep). |
| **Combo** | Knockouts within 4.5 s of each other multiply: ×2, ×3 … ×5. |
| **Bonuses** | Carom (a rival you launched took another off) +100, bank shot off a bumper +75, baited (a Charger's ram or a Dodger's sidestep took it off the edge) +50, PERFECT +50, into the Pot +100. |
| **Bosses** | Every night ends with one, dropped in once its rivals are gone: a giant that a ram only shoves (further for each ram that follows quickly), that catches itself on the lip once (TEETERING: one more ram) and that does not fit the Pot unless thrown in. 1 Big Top, plain. 2 Ice Skater, sidesteps a charge it sees, then wobbles. 3 Mother Star, hatches little ones (+50 each, not on the night's list). 4 The Bull, a giant Charger whose ram runs off the edge. 5 Golden Giant, only a PERFECT ram moves it. 6 The Whirlwind, spins up and blasts everything outward; a ram while it spins up stops it. 7 Hound Brothers, two taking turns, the one left angrier. 8 Grand Dreidel, hatches, then rams, then whirls as it is rammed. After the eighth they come round again, quicker. |
| **Letters** | +15 each (+5 for a duplicate). All four start Miracle Spin. The Wanderer, Hound, Dodger and Splitter race you for them: a letter one of them reaches is gone. |
| **Miracle Spin** | 8 s: faster, unstoppable, every touch rams, knockouts score double. |
| **Glow** | A dreidel flashes **white** only when it is hit. Everything else it shows (charging, spawn protection's blink, a ram turned away by protection, a windup, a boss's tell) is a glow in its **own colour**, so the blue player stays blue. |
| **Rivals** | Charger (red) hunts you: lane, ram, then dizzy. Prism (iridescent) is a quicker, stronger Charger. Wanderer (teal) is the easy one. Hound (orange) races you for the letters. Bully (marble) gets between you and the middle and shoves. Heavy (gold) only moves for a well-charged ram. Splitter (starry): a charged ram splits it into two Twins. Dodger (ice) sidesteps a ram it sees coming, edge or not. |
| **The table** | Nights 1–2 are the flat board. Night 3 opens the Pot (a hole in the middle: anyone in it is out). Then bumpers (they move; a rival you ram into one is thrown hard, one that only wanders into one is just nudged away from the edge) and banked corner ramps (a slingshot) rise and sink between nights. The kit's toy-block walls are never raised: the fun is moving freely round the table. |
| **Cut-ins** | The night's last knockout, a third combo knockout, a Pot, Heavy or boss knockout, a boss landing and Miracle Spin get a beat of slow motion and a punch-in camera (not with reduced motion). A boss landing and Miracle Spin's start look away from the play, so for that close-up (and when a boss lands during a knockout's close-up) **you are held**: nothing hits you, shoves you, or carries you over the lip or into the Pot, and your own hits wait too. A ram you let go in it waits and goes as the camera comes back (aimed where the mouse is then, for a mouse ram); pressing again meanwhile does not replace it; a charge you hold through it neither grows nor fizzles. Miracle Spin's 8 s start once its close-up is over. |
| **Spin** | Shows power: a dreidel turns faster the faster it moves, and fastest charging, ramming or in Miracle Spin. You hear it move, not just spin: standing still is silent (yours whispers as it slowly turns); gliding is a soft roll that brightens and flutters faster with speed; pushing off, braking, turning and reversing each scuff in their own way; thrown, it skids; spinning up, it purrs at its faces' real rate. Every dreidel's movement is panned with it across the table. |
| **Sound** | Every knock is placed where it happened, heard from the camera (left is left in every camera mode; far is quieter and duller, behind duller still), and sounds as hard as it was: a tap is a dry tok, a full ram cracks and booms with the faces chattering, a PERFECT one adds a woodblock "tock". Everything is wood but the charge, the one bit of magic: a warm hum rising an octave as it fills, with soft glints climbing above it; a short chime at full; a soft whoosh, a low thump and a little sparkle when let go. A small warm room holds it all. |

Every number is in `app/src/game/game.h`.

## Running it

```sh
task setup     # once: toolchain check, Box3D submodule, presets
task dev       # build, serve at http://127.0.0.1:8000, rebuild on save
task test      # native game tests (no browser): the rules and physics, bosses included
task check     # everything CI runs
task build     # release build into dist/ (deploy as-is to any static host with COOP/COEP)
```

## Deploying

It is the first entry in [awsm.fun/games](https://awsm.fun/games). `main-site` publishes it like
the experiments: `task cdn:publish -- dreidel-derby` there finds it at
`AWSM-REPOS/games/dreidel-derby`, runs `task build`, and uploads
`dist/` with the card in `meta.json` to `cdn.awsm.fun/games/dreidel-derby/`.

## Controls

| Key | |
|---|---|
| W/A/S/D or arrows | Move |
| Space or Shift | Hold to charge, release to ram |
| C | Camera: the whole board, close on you, a chase camera, or the dreidel's own eye (in the last two, W is forward) |
| Mouse | Hold the left button to charge, let go to ram toward the pointer. On the overview and close cameras: right-drag turns the view, the wheel zooms (the keys turn with it; C resets) |
| Touch | A stick under the left thumb (wherever it lands), a RAM button for the right; pause and camera buttons beside it. Phones play sideways |
| Space or Enter | Start / play again (on the victory screen: keep going) |
| Esc or P | Pause (losing focus pauses too). Pause stands everything still, flames and glows included |
| H | While paused: hide the menu, for a still picture (C and right-drag still move the camera) |
| R | Restart, from pause or the results |
| M | Sound |

`?dev` in the URL brings back the template's About button (the stats panel is in Settings), makes N clear the current
night on the spot (to get to the later ones quickly), and puts the page's game state on
`window.dreidelState`.
`?reset` forgets the stored graphics settings and the stats panel's layout; the best score, the
sound setting and what the coach has taught you stay. `?aa=<mode>` (`taa-quality`, `msaa`, …)
tries an anti-aliasing mode for one visit.
`?lite` / `?full` pick the Graphics profile for one visit (Settings → Graphics stores it). Full is
the default everywhere; Lite (no shadow maps, reflections or depth of field; bloom stays) is the last
resort: the page switches to it by itself, live (no reload; the worker's `lite` message), at the next
quiet moment (title, results, between nights or paused), says so in a banner with a "Use Full", and
starts Lite for a week after. That happens only when the player chose no graphics and the frame still
misses the budget for about 8 s with the resolution (and TAA's render scale) at their 50% floor
(the kit's auto-tuner, `dom/runtime/kit/tune.js`, `onStruggling`). The budget assumes a display of 60 Hz or more: a GPU that
cannot keep up holds the page's own frames back too, so the measured refresh is not trusted below
that. `window.__awsm.struggle()` asks for that switch as if the tuner had, to test it. `?touch` shows the touch
controls on a desktop. With `?dev`,
`&hide=a,b` leaves scene nodes out by name, and the effects `ssr`, `dof`, `bloom` and `sscs`, to
measure what costs what (read the GPU total with the stats panel's groups closed: opening the GPU
group adds per-pass timestamps, which on Apple GPUs inflate the very costs they measure).

Settings opens from the title, the pause menu and the button beside Fullscreen (which pauses a round
first). The resolution auto-tuner (awsm-renderer-kit's, `dom/runtime/kit/tune.js`) never moves a
resolution you chose, but if the GPU figures say it is well off it offers Auto, once, between rounds.
Settings → Resolution shows what it picked ("Auto · 140%"); the Auto button forgets your choice and
tunes again from scratch at once. On a ~1x display the resolution goes above 100%: the canvas renders
more pixels than the screen has and the browser scales it down (supersampling), as far as the GPU has
time for.

## Where things are

| | |
|---|---|
| `app/src/game/game.c` | the run, scoring and combos, the ram's charge, hooks |
| `app/src/game/nights.c` | each night's rivals and table, the interlude, the chanukiah |
| `app/src/game/arena.c` | the boards, the Pot, bumpers, walls, ramps |
| `app/src/game/dreidels.c` | steering, the ram, hits, splits, falls, respawn, the bench |
| `app/src/game/bots.c` | the rivals' minds |
| `app/src/game/bosses.c` | the eight bosses: their looks, tricks, minis, and how a ram moves them |
| `app/src/game/pickups.c` | the letter director, Miracle Spin |
| `app/src/game/view.c` | camera, close camera, chanukiah shot, cut-ins, poses, effects, cues for the page |
| `dom/game.js` | what each cue means on the page |
| `dom/game/hud.js`, `hud.css` | HUD, title, coach, pause, results |
| `dom/game/audio.js` | the impacts, the dreidels' movement and your charge, placed in the world around a listener that follows the camera |
| `audio/` | the Rust module that plays them (awsm-audio-player): a pool of persistent voices, the listener |
| `audio/worklets/` | their DSP, Rust AudioWorklets: `impact` (wood, by modal synthesis; strength changes the spectrum, not just the level), `spin` (a dreidel's movement: roll, scuffs, skid, purr and ticks driven by its speed and the forces on it, which the app derives in view.c `motion_for_sound`; designed 2026-12-04 with a sound designer's model, its targets checked by `examples/render.rs`) and `charge` (the magical one). `task audio:worklets` builds them into `media/audio/` (the awsm-audio project); `task audio:render` writes every sound at three strengths to WAVs, with levels |
| `dom/game/sfx.js` | the musical and UI sounds (stingers, chimes, the charge hum, boss fanfares), synthesized; the impacts' fallback |

## Performance

awsm-renderer 0.45.0 came out of profiling this game: its
[release notes](https://github.com/awsm-fun/awsm-renderer/blob/main/docs/RELEASE-NOTES-0.45.md)
have each fix and its cost. GPU time per frame at 1920×1435 on an M1 Max:

| | 0.44.2 | 0.45.0 |
|---|--:|--:|
| Title screen, MSAA 4× | 53.5 ms | 19.2 ms |
| Title screen, no AA | 18.6 ms | 13.8 ms |
| Mid-round, no AA | (not measured) | 10.5 ms |

Where the mid-round 10.5 ms goes: opaque shading 5.0 (2.0 of it the ~10 punctual lights that
reach each pixel through a clearcoat material, 0.7 IBL), the PCSS shadow prep 1.7, SSR 1.1, shadow
blur 0.5, transparent 0.5, bloom 0.4, the rest under 0.2 each. The title screen adds 2.6 ms of
depth of field. The light loop runs within about 1.5× of the GPU's arithmetic limit, so what is
left is the scene's content: fewer or shorter-range lights, 8 PCSS taps instead of 16 (0.4 ms),
or a cheaper depth of field. In play the resolution follows the GPU (below), so a Retina window
holds 60 fps at about 65%.

**Shading by what each surface needs (2026-12-04).** Built-in PBR is one heavyweight body: every
pixel unpacks and samples all five texture slots and the extensions its material has, and that
material evaluation, not the lights, is most of the opaque pass. Measured on a paused play frame
(M1 Max, 3024×1890 canvas, TAA Quality) with `?dev&mat=…` (renderer/src/scene.rs: `dump` lists the
365 materials; `unlit:`/`toon:`/`plain:` swap a subtree's; `mask:` gives its screen coverage):
the room is 52% of the screen and the board 36%, and all per-material shading is about 4 ms of a
16 ms frame (the rest is TAA, shadow prep, SSR and geometry). So the game shades the scene its own
way at load (`apply_shading`), the scene staying authored as PBR:

- the room (`room/…`) uses `matte` (renderer/src/matte.frag.wgsl), registered by the game: base,
  metal-roughness and normal maps only where a material has them, every light with its shadow, the
  environment's diffuse light, one cheap highlight sized by roughness, a cheap fabric sheen, the
  emissive;
- everything else drops clearcoat and sheen (the coat's gloss moves into the base roughness):
  two PBR variants fewer, so fewer pipelines to compile at start-up.

`?dev&mat=pbr` loads the scene as authored, to compare.

**Settings → Performance stats** opens the template's stats panel, under the clock. It is off by
default and remembered. Closed, it costs the renderer nothing beyond the one GPU timestamp pair
per pass the resolution governor reads anyway; open, only the groups you expand are measured.

## Changes to the template runtime

These live in the "shared" runtime files, so a later template merge will need care:

- **Group binding by name or path.** `BIND` drives the named node itself, a group included, so its children, clips and effects come along. Nodes are also addressable by path, e.g. `actors/dreidel_player/contact_shadow`, since names like `contact_shadow` repeat. (`renderer/src/scene.rs`)
- **Node slots.** `runtime_bind_node` + `runtime_set_pose` give a pose slot with no Box3D body, posed by the game (pickups, effects, and the dreidel roots, which follow their bodies with a game-chosen heading). (`app/src/runtime/runtime.{h,c}`)
- **Node commands.** These are new bridge record types (additive, so no version bump):
  - `BRIDGE_CMD_SET_VISIBLE` (36): show or hide a subtree; authored-hidden descendants stay hidden when showing.
  - `BRIDGE_CMD_SET_UNIFORM` (37): an f32 custom-material uniform on a subtree's meshes.
  - `BRIDGE_CMD_SET_LIGHT` (38): light intensity.
  - `BRIDGE_CMD_SET_LENS` (39): the camera aperture, eased by the game (title f/1.4, play f/64).

  Mirrored in `bridge.rs`, and `bridge_layout.c` / `check-bridge` agree.
- **The board's centre medallion is procedural** (a fourth custom material, `medallion`: `media/original/BLENDER/artwork/scene-build/wgsl/medallion.frag.wgsl`). The atlas version had ~670 texels across it, ETC1S-compressed, so its diagonals stair-stepped and its dotted pin lines shimmered. The shader draws the rings, sixteen rays, the hexagram and twelve brass pins as signed distances in metres, anti-aliased over the pixel footprint, with the board's own wood (the atlas, sampled in a plain region) as grain. Scene polish with it (2026-12-03, after an outside art-direction review): the board's brass border strip darker and rougher (it clipped to white), the board's skirt walnut instead of a black metal slab, the pillar candles' wax glow halved, the runner's weave calmer, a CSS vignette in play, and UASTC for the board atlas, the runner border, the mug and the gift-wrap stripes.
- **Dreidels are drawn at 0.87 of their authored size, and collide by the circle their corners sweep** (`DREIDEL_DRAWN`, `DREIDEL_RADIUS` 0.39 in `game.h`). The collider used to be the faces' half-width, and two dreidels' corners passed through each other by up to a third of a body. Bosses keep their bodies, not just their tips, clear of the Pot.
- **Shadows use a full-resolution mask** (`[shadows] mask_resolution = "full"` in the bundle; the editor project's default). The half-resolution mask, even with awsm-renderer 0.46.6's fixed sample pixel, steps a moving shadow edge in 2-pixel blocks that TAA cannot smooth (a visible shimmer in play); full costs ~1 ms at the default 70% canvas.
- **Lights follow their nodes.** awsm-renderer lights store their own world position. The renderer now moves point and spot lights after their node each frame, which is needed for `L_miracle` and `L_impact` inside moving prefabs. Worth upstreaming into the template, or into `awsm-renderer-scene-loader`.
- **Camera aperture.** The lens aperture comes from the scene's `cam_gameplay` (else the active camera), and the game can override it (`runtime_set_lens`).
- **Spawned nodes.** `runtime_spawn_node` poses a new copy of a scene node (the נ tile's halo and ring).
- **Input latency.** `GAME_IMMEDIATE_INPUT` applies input on the step it arrives. Box3D runs single-threaded (`APP_MAX_SOLVER_THREADS 0`): at this body count the worker handoff cost more than it saved. The renderer draws in the same frame: it wakes the app and waits up to 2.5 ms for its step.
- **Frame pacing.** While the GPU cannot keep up with every refresh, the renderer draws on every k-th one, k the smallest with headroom and never more than the kit's `frame_interval` (the slowest rate at or above 60 fps that divides the refresh: 2 at 120–179 Hz, 4 at 240 Hz, 1 under 120 Hz), so you get an even 60 or 72 rather than an uneven 90-something, and never under 60 by pacing. It tells the stats panel in two `bridge_stats` words, `frame_interval` and `paced_skips` (since upstreamed to the template's panel), so the budget reads 16.7 ms and skipped refreshes are not missed frames.
- **Settings and stats are awsm-renderer-kit's.** The Settings modal, the quality notice, the compile overlay and the stats panel are [awsm-renderer-kit](https://github.com/awsm-fun/awsm-renderer-kit)'s: its Rust crates in the renderer (`renderer/src/stats.rs` adds the app and Box3D groups), its JS twins synced into `dom/runtime/kit/` (update them with the kit's `scripts/sync-js.sh`, never by hand; `task dom:check` checks them). Anti-aliasing offers Off, SMAA, MSAA 4×, TAA and TAA upscaling from 67%, 58% or 50%; TAA upscaling from 67% at a native canvas is the default on a desktop with a dense display, plain TAA under 1.5 device pixels per CSS pixel (the kit's rule since 0.1.8; it was the game's), Off on a touch device. (On 2026-12-03 it briefly became SMAA, then native TAA on a 70% canvas: both looked worse. What made TAA look bad were bugs since fixed: the half-resolution shadow mask following TAA's jitter, awsm-renderer 0.46.6; custom-material textures sampled at full size, 0.46.5; ETC1S textures; a scene clip spinning the dreidels.) The game's parts are hooks: the 6-million-pixel budget (`render.rs`, `settings_config`), the Performance stats checkbox (an extra Settings row), Settings opening from the title and pause menus, Escape staying with an open panel, the notice's wording, and the game's stats rows.
- **Resolution follows the GPU.** The auto-tuner is awsm-renderer-kit's since 0.1.8 (`dom/runtime/kit/tune.js`; it began here as `dom/runtime/tune.js`). The Settings start from a pixel budget (at most native), then it follows the GPU from the stats reports, aiming at 80% of the frame budget: it lowers after two seconds over 92%, raises only on the title and results screens (`canRetune`, or with Settings open) and only when the cost predicted at the raised scale fits, never back to a scale that already went over budget, and never overrides the slider. Without TAA it moves the canvas resolution. Under TAA, plain or an upscaling preset, a canvas above native comes down to native first, then TAA's internal render scale (the kit's `taa-scale` message to the renderer: no pipeline compiles, and TAA keeps its history, which a canvas resize would reset), between 50% and the mode's own scale, and only past that floor the canvas below native; raising goes in the reverse order. On a ~1x display the canvas may go above native, up to two device pixels per CSS pixel within the pixel budget (2026-12-04: a dreidel ~100 pixels across stair-steps at one sample per screen pixel whatever TAA does; 140% at 1536x864 costs ~11.4 ms on an M1 Max). The game's parts are hooks: Lite graphics on `onStruggling`, the advice banner on `onAdvice` (so the kit's own banner never shows), and, with kit 0.1.9, each report's moment and context: a resize may land at the title, the results, a pause or between nights (`canSwapGraphics`); the title and results are the menu, the rest play (`canRetune() ? 'menu' : 'play'`), so the scale is chosen for play and the title's depth of field does not hold it down.
- **Back/forward cache.** A page the browser keeps in its back/forward cache stops its workers, and reloads if brought back; before, a left game kept rendering and keeping the GPU busy. (Since upstreamed to both C templates.)
- **The loading log** (`runtime/loading.js`) shows on the loading screen, not only with `?dev`.
- **Virtual keys** AWAY 14, QUIT 15, CALM 16, CAMERA 17 (C), SKIP 18 (N, `?dev` only: to tonight's boss, then the night cleared) (mirrored in JS and the layout test). Losing focus pauses.
- **`BRIDGE_CMD_SET_SCALE`** (40): draw what a pose slot drives at its authored scale times a factor (`runtime_set_scale`). The bosses and their minis are spawned copies of the scene's dreidels, drawn bigger or smaller with it.
- **`BRIDGE_CMD_SET_CLOCK`** (41): how fast the scene's own clock runs (`runtime_set_clock`): its clips, particles, and the time its materials animate by. The renderer pins awsm-renderer's shader time to that clock. The game sends 0 while paused, so a paused frame is a still picture.
- **`runtime_pointer_now`**: where the pointer is now (the page's `setPointer`, hovering included; `game_pointer` hears only of presses and drags), with `headless_hover` for the native tests. A mouse ram let go in a close-up aims there when the camera is back, so moving the mouse with the button up counts.
- **`BRIDGE_CMD_SET_SLOT_UNIFORM`** (42): an f32 uniform on what a pose slot drives (`runtime_set_slot_uniform`). A spawned copy has its own instances of its custom materials, so a boss, a mini or the Twin flashes and glows on its own, not through the dreidel it is a copy of.
- **The dreidels' spin is the game's alone.** The scene's `diorama_idle` clip (it plays in the game: its candle flicker, floating letters and effect swirls are wanted) also spun every dreidel's `wobble/lean/spin` node (7–11 rad/s), its `wobble` node and the bonus skins' gallery `turn` nodes, on top of the game's spin, so the idle spin was never what `view.c` asked for. Those 14 tracks were removed on 2026-12-03 from the bundle, the saved editor project (`media/original/BLENDER/awsm-scene/project.toml`) and the build script that made them (`media/original/BLENDER/artwork/scene-build/anim.mjs`), so a re-export or a rebuild keeps them out.
- **The dreidel body material** (`media/original/BLENDER/artwork/scene-build/wgsl/dreidel_body.frag.wgsl`, in the bundle as `new-material-2`): clean surfaces. A dreidel is ~200 px across in play, so the baked micro-detail (the ORM's roughness clouds, the mask's wear, grain and dirt) only ever read as dirt: gloss is the material's own roughness, form comes from a tone ramp toward each skin's deep colour at the tip, procedural patterns fade by the pixel footprint (`material_uv_derivs`, awsm-renderer 0.46.5+), and the lobes widen a little by it (specular anti-aliasing). The dreidel textures are UASTC (they were ETC1S, which smeared the mask's three channels into each other). The polish pass (with an outside art-direction review): polished gold letters with a faint self-light (metal in a dim room otherwise reflects darkness), matte letter beds in a deep tone of each body, gold handles and trim as one hardware kit (the red keeps its candy handle), coat highlights tinted by the body's hue with a soft knee (no facet washes white), a warm bounce from the board on the cone, and the resin's flow lines faded at play size. The bundle was patched in place (`assets/pack-*.bin`, repointed in `[pack.files]`, then compacted); the same shader, values and UASTC export settings are in the saved editor project, and the build scripts apply them (`actors.mjs` from `dreidel_look.json`), so a re-export or rebuild keeps them.
- **No Stats button.** The template's Stats button sat on the game's lives; the stats panel is Settings → Performance stats only (`dom/runtime/main.js`).
- **Slow motion.** `runtime_set_time_scale` makes the game and the world step by dt × a scale (the cut-ins); `game_after_physics` still runs once per real step.
- **Two lights on the body: `flash` and `tint`.** The dreidel body material has a `tint` uniform beside `flash` (2026-12-05): `flash` is a white highlight, for hits only; `tint` is a glow in the look's own identity colour (`rim_color`, at full strength and deepened), for charging, protection and every tell (`view.c` update_flash). Set by node for the bound dreidels (`runtime_set_uniform`), by slot for the copies (`runtime_set_slot_uniform`, below), which are zeroed as they are spawned.
- **GPU device loss.** The renderer watches `GPUDevice.lost` (awsm-renderer-core's `on_device_lost`); on a loss it stops its frame loop and posts `{type: 'gpu-lost', reason}`. The page (`dom/runtime/main.js` gpuLost) pauses the round and stops the sound at once, saves a best score or night the run had already reached (`game.js` onGpuLost), says the run could not be kept, and reloads after 1.5 s. It waits for a Reload button instead if a loss happened in the last minute (the time rides over the reload in `window.name`, and sessionStorage where it works), if it could not record that, or if the device was destroyed on purpose (`reason` "destroyed").
- **The audio crate is no longer loaded.** Sound is synthesized in `dom/game/sfx.js`.

## Concessions and known issues

- **Departures from the brief.** Eight nights of waves instead of a 60-second round. The player can fall off on their own; rivals only when thrown. The Derby board and its kit, five of the bonus skins (as new rivals) and the chanukiah are used in play. The gelt is kept off the table. The lens and key light were changed for play. The letter slots read right to left. Sound is synthesized, not the brief's sound project.
- **New rivals are the gallery's skins.** The Bully, Heavy, Splitter, Dodger and Prism are `skins_gallery/skin_*`, bound out of the hidden gallery. They have no swirl effect. The Twin is a spawned copy of the Splitter's skin: one rigid piece, and its contact shadow tilts with its lean.
- **One body per look.** A night's line-up names bodies, so a second Charger in a night waits for the first to be knocked off.
- **Bosses are spawned copies.** Each is a copy of an actor's body (`…/wobble/lean`) or a gallery skin, scaled up; the Whirlwind is the unused olive skin. Each copy has its own instance of the body's material (`BRIDGE_CMD_SET_SLOT_UNIFORM`), so a boss, a mini or the Twin flashes and glows on its own. The actor copies have no contact shadow.
- **The ramps** are rules (a lift for the eye, a rail, a boost), not colliders.
- **Nun.** The board's pickup group only has ג ה פ. נ uses the tile from the hidden `pickups_all_letters` row, scaled to match, with copies of gimel's halo and ring. It has no sparkle or float clip.
- **Charger telegraph.** A lane on the board and a body flash. There is no red flare prefab.
- **Commands land early.** Visibility and uniform commands apply when the renderer reads them, about one frame before the matching pose is on screen. A letter can appear for one frame at its old spot.
- **Only tested on one machine.** An M1 Max in Chrome. Sound has not been listened to, and latency was measured to the pose the renderer published, not to the screen.
- **Balance** has been checked by the native tests and by scripted play, not yet by people. The night plans are in `nights.c`; every number is in `game.h`.

## Next steps (suggested)

1. Play it and tune feel in `game.h` (the charge, the edge, bot speeds) and the night plans in `nights.c`.
2. Add a `letter_nun` pickup to the scene, re-export the bundle and copy it into `media/bundle`.
3. A recorded sound set, if the synthesized one is not enough.
4. Upstream the runtime additions (node slots, node commands, light sync, lens) to the template.
