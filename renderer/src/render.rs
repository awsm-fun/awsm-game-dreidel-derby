//! The render worker's life: start the renderer, load the scene, then draw a
//! frame per display refresh from whatever the app has published.
//!
//! Everything here runs on one thread, entered in four ways:
//!
//! * a message from the page ([`init`], [`resize`], [`kit_message`],
//!   [`attach`], [`detach`]);
//! * the asynchronous start-up that `init` kicks off ([`App::boot`]);
//! * the `requestAnimationFrame` callback ([`on_frame`]), once start-up is
//!   done;
//! * a [`Job`]: an anti-aliasing change or a scene reload being carried out,
//!   which is asynchronous too ([`run_job`]).
//!
//! The `AwsmRenderer` itself is only ever touched from the frame callback (and
//! from start-up, before the first frame, and while a job has it away from
//! the frame loop). A message from the page changes what surrounds it — the
//! canvas size, which app is attached, the anti-aliasing wanted — and anything
//! that needs the renderer, such as an `attach`, waits for the next frame.

use std::cell::{Cell, RefCell};
use std::collections::VecDeque;

use awsm_renderer::core::renderer::{AwsmRendererWebGpuBuilder, DeviceRequestLimits};
use awsm_renderer::web_global;
use awsm_renderer::{AwsmRenderer, AwsmRendererBuilder, RendererLoadingPhase};
use awsm_renderer_scene_loader::basis::{configure, BasisWorkerConfig};
use awsm_renderer_settings::{
    apply_anti_aliasing, apply_taa_scale, frame_interval, post_to_page, probe_gpu, AaDefaults,
    AaMode, ResolutionPolicy, SettingsConfig, SettingsOptions, SettingsToPage, SettingsToWorker,
};
use awsm_renderer_stats::{
    post_report, stats_logging, FrameInput, RendererTimings, StatsCollector, StatsToWorker,
};
use js_sys::SharedArrayBuffer;
use wasm_bindgen::prelude::*;
use web_sys::{DedicatedWorkerGlobalScope, OffscreenCanvas};

use crate::bridge::{self, Bridge, Command, Record};
use crate::camera;
use crate::page;
use crate::scene::{self, SceneIndex};
use crate::slots::{self, Slots};
use crate::stats::{self, AppStats, Phase};

/// The awsm-renderer release the vendored Basis transcoder files came with.
/// It is appended to their URLs as `?v=…`: those files keep their names from
/// one release to the next, so after a deployed upgrade a browser could
/// otherwise pair a cached old transcoder with the new worker script. Bump it
/// together with the awsm-renderer version in Cargo.toml.
const BASIS_VERSION: &str = "0.50.2";

/// Frames drawn before the page is told the scene is on screen. The very
/// first frames after a load still have uploads settling; this is when the
/// picture is actually there, and the loading overlay can go.
const FRAMES_BEFORE_READY: u32 = 3;

/// How long a frame waits for the app's burst before it draws what there is.
const APP_WAIT_MS: f64 = 2.5;

/// Frame pacing: while the GPU cannot keep up with every refresh, draw on
/// every k-th one instead (queued frames are input lag, and an even 72 looks
/// and feels better than 90-odd with gaps). k is the smallest that leaves
/// headroom, and never more than the kit's `frame_interval` (the slowest rate
/// at or above 60 fps that divides the refresh: 2 at 120–179 Hz, 4 at 240 Hz,
/// 1 under 120 Hz, where halving would drop under 60 and the page lowers the
/// resolution instead). The kit's auto-tuner budgets the same interval.
/// Draw on fewer refreshes above this share of k refreshes in GPU time …
const SLOWER_ABOVE: f64 = 0.86;
/// … and on more again below this share of k − 1.
const FASTER_BELOW: f64 = 0.62;

/// What the page's messages have asked for, and the running renderer.
#[derive(Default)]
struct State {
    /// The canvas handed over by `init`. Kept here so `resize` works at any
    /// time, including while the scene is still loading.
    canvas: Option<OffscreenCanvas>,
    /// The latest `attach` that has not been acted on yet.
    pending_attach: Option<AttachRequest>,
    /// The latest anti-aliasing change that has not been applied yet.
    pending_anti_alias: Option<AaMode>,
    /// The latest TAA render scale the page's auto-tuner asked for (the kit's
    /// `taa-scale`), not applied yet.
    pending_taa_scale: Option<f32>,
    /// `{type: 'taa-debug', view}` (a dev tool): the TAA resolve's debug view,
    /// an index into `TaaDebugView::ALL`, not applied yet.
    pending_taa_debug: Option<u32>,
    /// `{type: 'taa-tune', key, value}` (a dev tool): TAA resolve tuning
    /// fields to set on the running config, by name.
    pending_taa_tune: Vec<(String, f32)>,
    /// `{type: 'lite'}`: switch the scene on screen to the lite profile (the
    /// page's automatic last resort), not done yet.
    pending_lite: bool,
    /// Set while a [`Job`] is running. `app` is `None` for that time: the job
    /// owns the renderer across its awaits.
    busy: bool,
    /// A `detach` that arrived while `busy`, to be acted on when the renderer
    /// comes back.
    detach_while_busy: bool,
    /// `None` until start-up has finished, and while `busy`.
    app: Option<App>,
}

/// Work that needs the renderer across awaits, so it cannot run inside a
/// frame. While one runs no frame is drawn, and the app, which is woken by
/// drawn frames, waits too.
enum Job {
    /// The page's Settings changed the anti-aliasing: recompile pipelines.
    AntiAlias(AaMode),
    /// The app asked for the whole scene to be loaded again.
    ReloadScene,
    /// The page asked for lite graphics on the scene on screen.
    Lite,
}

struct AttachRequest {
    memory: SharedArrayBuffer,
    bridge_ptr: u32,
}

thread_local! {
    static STATE: RefCell<State> = RefCell::new(State::default());

    /// The one `requestAnimationFrame` callback, created on first use and
    /// handed to the browser again after every frame.
    static FRAME_CALLBACK: Closure<dyn FnMut(f64)> = Closure::new(on_frame);

    /// This worker's global object, looked up once. (The renderer's own
    /// `request_animation_frame` helper works out whether it is on a page or
    /// in a worker on every call, which costs a caught exception per frame
    /// here. This module always runs in a dedicated worker.)
    static WORKER_SCOPE: DedicatedWorkerGlobalScope = js_sys::global().unchecked_into();

    /// The stats panel's numbers (awsm-renderer-stats), from the module's
    /// start: the page's `stats-view` and `stats-page` can arrive before the
    /// renderer exists.
    static STATS: RefCell<StatsCollector> = RefCell::new(StatsCollector::new(stats::config()));

    /// The GPU device is gone (`GPUDevice.lost`): nothing more can be drawn
    /// with it, so the frame loop stops and the page is told (`gpu-lost`).
    static DEVICE_LOST: Cell<bool> = const { Cell::new(false) };
}

/// Watches the device for loss (a driver reset, the GPU process restarting,
/// the browser reclaiming it), with awsm-renderer-core's own hook (which also
/// logs the browser's message). Without this the page sat on its last frame,
/// frozen, while every frame's commands failed against the dead device; now
/// the loop stops and the page is told (`gpu-lost`): it pauses, keeps any
/// record and reloads (dom/runtime/main.js). A "destroyed" device was
/// destroyed on purpose (this renderer never does: a scene reload keeps it),
/// so it is reported but the page does not reload for it.
fn watch_device_lost(gpu: &awsm_renderer::core::renderer::AwsmRendererWebGpu) {
    gpu.on_device_lost(|reason| {
        DEVICE_LOST.with(|lost| lost.set(true));
        tracing::warn!("the GPU device was lost ({reason}); drawing has stopped");
        page::post_gpu_lost(&reason);
    });
}

/// Canvas pixels the default resolution allows: 6 million, enough for a
/// Retina laptop's whole screen at native resolution. The desktop default is
/// TAA upscaling from 67% (below): the scene is drawn at under half of that
/// and TAA reconstructs the native image, so the output (edges, HUD, the
/// resolved picture) stays native. On a display under 1.5 device pixels per CSS
/// pixel the kit makes the default plain TAA instead, and lets the canvas go
/// above native. It is only the first guess: the kit's auto-tuner
/// (dom/runtime/kit/tune.js) follows the GPU from the title screen on,
/// lowering TAA's render scale first and the canvas only after, and raising a
/// ~1x display's canvas above native as far as the GPU has time for.
///
/// Measured on an M1 Max at 3024x1720 (2026-12-03, renderer 0.46.6): TAA
/// Quality at a native canvas ~15.7 ms of GPU on the title, ~14.3 in play,
/// against a 60 Hz budget of 16.7.
const PIXEL_BUDGET: f64 = 6_000_000.0;

/// The Settings this game offers: every anti-aliasing mode, TAA upscaling
/// (Quality, 67%) by default on a desktop and Off on a touch device or a
/// software GPU, and the shared resolution policy with this game's pixel
/// budget (awsm-renderer-settings).
///
/// (2026-12-03, the day's detour: the player found TAA 67% awful, and the
/// default went to SMAA, then native TAA on a 70% canvas. The real causes were
/// bugs, since fixed: the half-resolution shadow mask following TAA's jitter
/// (awsm-renderer 0.46.6), custom-material textures sampled at full size
/// (0.46.5), ETC1S textures, and a scene clip spinning the dreidels. A 70%
/// canvas, scaled up by the browser, then looked far worse than TAA's own
/// reconstruction at native resolution, at about the same cost.)
fn settings_config() -> SettingsConfig {
    SettingsConfig {
        defaults: AaDefaults {
            desktop: AaMode::TaaQuality,
            ..AaDefaults::default()
        },
        resolution: ResolutionPolicy {
            pixel_budget: PIXEL_BUDGET,
            ..ResolutionPolicy::default()
        },
        ..SettingsConfig::default()
    }
}

/// Runs once, when the module starts: asks the GPU what the page needs to
/// size the canvas and pick the defaults, then posts `settings-options`
/// (the menu, the defaults, the resolution policy and that GPU probe) and
/// the stats panel's "starting…" report. The page sends `init` once it has
/// the options. The probe is a separate, lightweight adapter request, made
/// before the renderer builds its own device.
pub fn start() {
    wasm_bindgen_futures::spawn_local(async {
        let gpu = probe_gpu().await;
        tracing::info!(
            "gpu: fallback adapter {}, largest 2D texture {}",
            gpu.is_fallback,
            gpu.max_texture_dim
        );
        post_to_page(&SettingsToPage::SettingsOptions(SettingsOptions::new(
            &settings_config(),
            Some(gpu),
        )));
        post_report(STATS.with_borrow(StatsCollector::placeholder));
    });
}

/// `{type: 'init'}`: start rendering to `canvas`. `base_url` is the absolute
/// URL of the site root; a worker cannot rely on relative URLs resolving
/// against the page.
pub fn init(
    canvas: OffscreenCanvas,
    base_url: String,
    width: u32,
    height: u32,
    anti_alias: AaMode,
) {
    let first = STATE.with(|state| {
        let mut state = state.borrow_mut();
        if state.canvas.is_some() {
            return false;
        }
        state.canvas = Some(canvas.clone());
        true
    });
    if !first {
        page::post_error("the renderer was sent `init` more than once");
        return;
    }
    resize(width, height);

    let base_url = if base_url.ends_with('/') {
        base_url
    } else {
        format!("{base_url}/")
    };
    wasm_bindgen_futures::spawn_local(async move {
        match App::boot(canvas, base_url, anti_alias).await {
            Ok(app) => {
                STATE.with(|state| state.borrow_mut().app = Some(app));
                request_frame();
            }
            Err(message) => page::post_error(&message),
        }
    });
}

/// `{type: 'resize'}`: the canvas's backing store should be `width` × `height`
/// device pixels. The renderer reads the surface size back every frame, so
/// resizing the canvas is all there is to do.
pub fn resize(width: u32, height: u32) {
    // A canvas with a zero side has no surface to draw to. Keep the last good
    // size until the page reports a real one.
    if width == 0 || height == 0 {
        return;
    }
    STATE.with(|state| {
        if let Some(canvas) = &state.borrow().canvas {
            // Assigning a dimension discards the current drawing buffer even
            // when the value is unchanged, so only assign on a real change.
            if canvas.width() != width {
                canvas.set_width(width);
            }
            if canvas.height() != height {
                canvas.set_height(height);
            }
        }
    });
}

/// The kit's messages from the page: `anti-alias` (the page's Settings
/// changed the mode; applied by the next frame, or once start-up has
/// finished, and a newer change replaces one not applied yet), `taa-scale`
/// (the kit's auto-tuner moves TAA's internal render scale: no pipeline
/// compiles, and TAA's history survives, where a canvas resize would reset
/// it; applied by the next frame, ignored without TAA), and the stats panel's
/// `stats-view` and `stats-page`. Anything else is reported.
pub fn kit_message(message: JsValue) {
    if let Some(parsed) = SettingsToWorker::from_js(&message) {
        match parsed {
            Ok(SettingsToWorker::AntiAlias { mode }) => {
                STATE.with(|state| {
                    let mut state = state.borrow_mut();
                    state.pending_anti_alias = Some(mode);
                    // The new mode brings its own render scale.
                    state.pending_taa_scale = None;
                });
            }
            Ok(SettingsToWorker::Resize { width, height }) => resize(width, height),
            Ok(SettingsToWorker::TaaScale { scale }) => {
                STATE.with(|state| state.borrow_mut().pending_taa_scale = Some(scale));
            }
            Err(err) => page::post_error(&format!("a settings message did not parse: {err}")),
        }
    } else if let Some(parsed) = StatsToWorker::from_js(&message) {
        match parsed {
            Ok(message) => STATS.with_borrow_mut(|stats| stats.handle(message)),
            Err(err) => page::post_error(&format!("a stats message did not parse: {err}")),
        }
    } else {
        tracing::warn!("render worker: ignoring an unknown kit message {message:?}");
    }
}

/// `{type: 'lite'}`: the page's last resort for a device that misses its
/// frame budget with the resolution at its floor (the kit's auto-tuner,
/// dom/runtime/kit/tune.js, `onStruggling`):
/// lite graphics on the running scene, no reload. Done instead of the next
/// frame (it rebuilds some pipelines, so the page asks at a quiet moment).
pub fn lite() {
    STATE.with(|state| state.borrow_mut().pending_lite = true);
}

/// `{type: 'taa-debug', view}`: a dev tool, from the console
/// (`window.__awsm.renderer.postMessage({type: 'taa-debug', view: 4})`): the
/// TAA resolve's debug view, an index into `TaaDebugView::ALL` (0 normal,
/// 1 motion vectors, 2 reprojection error, 3 history length, 4 rejection,
/// 5 reactive, 6 confidence, 7 frozen jitter, 8 history only, 9 current only).
pub fn taa_debug(view: u32) {
    STATE.with(|state| state.borrow_mut().pending_taa_debug = Some(view));
}

/// `{type: 'taa-tune', key, value}`: a dev tool, from the console: sets one
/// field of the running TAA config's `TaaTuning` by name (the resolve reads
/// them as uniforms: no recompile). Unknown keys are logged.
pub fn taa_tune(key: String, value: f32) {
    STATE.with(|state| state.borrow_mut().pending_taa_tune.push((key, value)));
}

/// `{type: 'attach'}`: an app instance is running; its bridge block is at
/// byte offset `bridge_ptr` of `memory`. May arrive before the scene has
/// loaded, and again whenever the app is replaced.
pub fn attach(memory: JsValue, bridge_ptr: u32) {
    match memory.dyn_into::<SharedArrayBuffer>() {
        Ok(memory) => STATE.with(|state| {
            state.borrow_mut().pending_attach = Some(AttachRequest { memory, bridge_ptr });
        }),
        Err(_) => page::post_error(
            "attach: `memory` is not a SharedArrayBuffer (is the page cross-origin isolated?)",
        ),
    }
}

/// `{type: 'detach'}`: the app is going away. Stop touching its memory; the
/// scene stays on screen as it last was.
pub fn detach() {
    STATE.with(|state| {
        let mut state = state.borrow_mut();
        state.pending_attach = None;
        if let Some(app) = state.app.as_mut() {
            app.detach();
        } else if state.busy {
            state.detach_while_busy = true;
        }
    });
}

fn request_frame() {
    FRAME_CALLBACK.with(|callback| {
        let function = callback.as_ref().unchecked_ref();
        let requested = WORKER_SCOPE.with(|scope| scope.request_animation_frame(function));
        if let Err(err) = requested {
            page::post_error(&format!("requestAnimationFrame failed: {err:?}"));
        }
    });
}

/// The `requestAnimationFrame` callback. `frame_ms` is the browser's timestamp
/// for the frame being prepared.
fn on_frame(frame_ms: f64) {
    if DEVICE_LOST.with(Cell::get) {
        return; // the loop ends here: nothing can be drawn (watch_device_lost)
    }
    let job = STATE.with(|state| {
        let mut state = state.borrow_mut();
        let State {
            app,
            pending_attach,
            pending_anti_alias,
            pending_taa_scale,
            pending_taa_debug,
            pending_taa_tune,
            pending_lite,
            busy,
            ..
        } = &mut *state;
        let running = app.as_mut()?;
        if !running.pacing.refresh(frame_ms) {
            if let Some(bridge) = running.bridge.as_ref() {
                bridge.paced_skip();
            }
            running.paced_skips += 1;
            return None;
        }
        if pending_anti_alias.is_none() {
            if let Some(scale) = pending_taa_scale.take() {
                running.set_taa_scale(scale);
            }
        }
        if let Some(view) = pending_taa_debug.take() {
            let all = awsm_renderer::taa::TaaDebugView::ALL;
            if (view as usize) < all.len() {
                running.renderer.set_taa_debug_view_raw(None);
                running.renderer.set_taa_debug_view(all[view as usize]);
            } else {
                // A shader id past the named views (12 alpha, 13 motion edge, ...).
                running
                    .renderer
                    .set_taa_debug_view(awsm_renderer::taa::TaaDebugView::Velocity);
                running.renderer.set_taa_debug_view_raw(Some(view));
            }
            tracing::info!("TAA debug view: {view}");
        }
        for (key, value) in pending_taa_tune.drain(..) {
            if let Some(taa) = running.renderer.anti_aliasing.taa.as_mut() {
                let t = &mut taa.tuning;
                let slot = match key.as_str() {
                    "gamma_still" => Some(&mut t.gamma_still),
                    "gamma_moving" => Some(&mut t.gamma_moving),
                    "gamma_moving_speed" => Some(&mut t.gamma_moving_speed),
                    "max_history_native" => Some(&mut t.max_history_native),
                    "max_history_upscaling" => Some(&mut t.max_history_upscaling),
                    "max_history_moving" => Some(&mut t.max_history_moving),
                    "max_history_moving_speed" => Some(&mut t.max_history_moving_speed),
                    "motion_alpha" => Some(&mut t.motion_alpha),
                    "motion_alpha_speed" => Some(&mut t.motion_alpha_speed),
                    "motion_edge_alpha" => Some(&mut t.motion_edge_alpha),
                    "motion_edge_speed" => Some(&mut t.motion_edge_speed),
                    "disocclusion_threshold" => Some(&mut t.disocclusion_threshold),
                    "clip_alpha" => Some(&mut t.clip_alpha),
                    "reject_soften" => Some(&mut t.reject_soften),
                    "motion_ring_alpha" => Some(&mut t.motion_ring_alpha),
                    "sharpen" => Some(&mut taa.sharpen),
                    _ => None,
                };
                match slot {
                    Some(field) => {
                        *field = value;
                        tracing::info!("TAA tuning: {key} = {value}");
                    }
                    None => tracing::warn!("TAA tuning: no field {key}"),
                }
            }
        }
        // An anti-aliasing change is applied instead of drawing a frame; a
        // scene reload is something the app asks for during one.
        let job = match pending_anti_alias.take() {
            Some(mode) => Job::AntiAlias(mode),
            None if std::mem::take(pending_lite) => Job::Lite,
            None => {
                STATS.with_borrow_mut(|stats| running.frame(frame_ms, pending_attach, stats))?
            }
        };
        *busy = true;
        app.take().map(|app| (app, job))
    });
    // Started only now that STATE is released: the job borrows it again
    // when it hands the `App` back.
    if let Some((app, job)) = job {
        wasm_bindgen_futures::spawn_local(run_job(app, job));
    }
    request_frame();
}

/// Runs a [`Job`], then hands the `App` back to the frame loop, whether the
/// job worked or not (a failure has posted an `error`), so the page is never
/// left frozen. A `detach` that arrived meanwhile is acted on now; an
/// `attach`, an anti-aliasing change or a `resize` needs nothing special: the
/// first two wait in `State` for the next frame, and the canvas is resized
/// directly.
async fn run_job(mut app: App, job: Job) {
    match job {
        Job::AntiAlias(mode) => app.apply_anti_aliasing(mode).await,
        Job::ReloadScene => app.reload_scene().await,
        Job::Lite => match scene::go_lite(&mut app.renderer, &app.scene).await {
            Ok(casters) => {
                page::post_progress(&format!(
                    "graphics: switched to lite ({casters} shadow-casting lights off)"
                ));
                page::post_graphics(true);
            }
            Err(message) => page::post_error(&message),
        },
    }
    STATE.with(|state| {
        let mut state = state.borrow_mut();
        if std::mem::take(&mut state.detach_while_busy) {
            app.detach();
        }
        state.busy = false;
        state.app = Some(app);
    });
}

/// Whether to draw on this refresh (see [`SLOWER_ABOVE`]).
#[derive(Default)]
struct Pacing {
    last_refresh_ms: Option<f64>,
    /// The display's refresh period: follows a shorter interval quickly and a
    /// longer one slowly, so missed refreshes do not stretch it.
    period_ms: f64,
    gpu_ms: f64,
    gpu_totals: Option<(f64, f64)>,
    /// Refreshes per drawn frame (0 until the first refresh: 1).
    interval: u32,
    /// Refreshes skipped since the last drawn frame.
    skipped: u32,
}

impl Pacing {
    fn refresh(&mut self, now_ms: f64) -> bool {
        if let Some(last) = self.last_refresh_ms {
            let interval = now_ms - last;
            if interval > 2.0 && interval < 100.0 {
                let rate = if self.period_ms == 0.0 {
                    1.0
                } else if interval < self.period_ms {
                    0.25
                } else {
                    0.01
                };
                self.period_ms += (interval - self.period_ms) * rate;
            }
        }
        self.last_refresh_ms = Some(now_ms);
        let period = self.period_ms;
        let most = if period > 0.0 {
            frame_interval(Some(period))
        } else {
            1
        };
        let mut k = self.interval.clamp(1, most);
        if k < most && self.gpu_ms > f64::from(k) * period * SLOWER_ABOVE {
            k += 1;
        } else if k > 1 && self.gpu_ms < f64::from(k - 1) * period * FASTER_BELOW {
            k -= 1;
        }
        self.interval = k;
        if self.skipped + 1 >= k {
            self.skipped = 0;
            true
        } else {
            self.skipped += 1;
            false
        }
    }

    /// Refreshes per drawn frame, for the stats.
    fn interval(&self) -> u32 {
        self.interval.max(1)
    }

    fn gpu_sample(&mut self, total_ms: f64, count: f64) {
        if let Some((last_ms, last_count)) = self.gpu_totals {
            if count > last_count {
                let mean = (total_ms - last_ms) / (count - last_count);
                self.gpu_ms += (mean - self.gpu_ms) * 0.1;
            }
        }
        self.gpu_totals = Some((total_ms, count));
    }
}

/// The running renderer and everything that feeds it.
struct App {
    renderer: AwsmRenderer,
    /// For measuring how long a frame's work takes.
    performance: web_sys::Performance,
    scene: SceneIndex,
    slots: Slots,
    /// The absolute URL of the site root, ending in `/`: where the scene is
    /// loaded from, again on a reload.
    base_url: String,
    /// The app's bridge block. `None` while no app is attached.
    bridge: Option<Bridge>,
    /// Whether an app has changed the scene since it was loaded: the `used`
    /// flag of the next SCENE_BEGIN. Set by the first command an app sends,
    /// cleared by a reload.
    scene_used: bool,
    /// `performance.timeOrigin`: added to a frame's timestamp, it puts the
    /// frame on the frame clock the app and the page also use (bridge.h,
    /// "Frame pacing").
    time_origin_ms: f64,
    /// The app's f-stop (SET_LENS); `None`: the scene camera's.
    lens: Option<f32>,
    pacing: Pacing,
    /// Scene records still to be handed to the app. They are queued here and
    /// moved into the ring as it has room, so a scene with more colliders than
    /// the ring holds is still described completely.
    outbox: VecDeque<Record>,
    /// The camera in use: the app's latest valid one, or the start-up view.
    camera: bridge::Camera,
    frames_drawn: u32,
    /// The renderer's GPU frame-time sample count last published to the
    /// bridge. Timestamp readbacks arrive a few frames late, so the totals are
    /// only written when a new sample has come in.
    gpu_samples_published: Option<u64>,
    /// The C app's and Box3D's groups of the stats report (see [`AppStats`]).
    app_stats: AppStats,
    /// Refreshes skipped on purpose since the last frame drawn ([`Pacing`]),
    /// for the stats.
    paced_skips: u32,
    /// The previous frame's `requestAnimationFrame` timestamp, for the frame
    /// span the page's stats panel turns into missed frames.
    last_frame_ms: Option<f64>,
    /// Set while frames are failing, so a persistent failure is reported once
    /// rather than sixty times a second.
    render_failing: bool,
    /// The same for advancing the scene's clips.
    animation_failing: bool,
    warned_unknown_record: bool,
    /// How fast the scene's own clock runs (`BRIDGE_CMD_SET_CLOCK`): 1 real
    /// time, 0 still (the game's pause).
    clock_rate: f32,
    /// The scene's own clock, in seconds: the time its clips, particles and
    /// materials animate by. It runs at `clock_rate`, so a pause stands still
    /// everything the scene moves by itself (a flame, a glowing ring) as well
    /// as what the app moves.
    scene_clock_s: f64,
}

impl App {
    /// Creates the renderer on `canvas` and loads the scene into it.
    async fn boot(
        canvas: OffscreenCanvas,
        base_url: String,
        anti_alias: AaMode,
    ) -> Result<Self, String> {
        let gpu = web_global::navigator_gpu()
            .ok_or("WebGPU is not available in this browser (the worker has no navigator.gpu)")?;
        let performance =
            web_global::performance().ok_or("the worker has no `performance` object")?;

        // Compressed textures are transcoded in a helper worker. The loader
        // does not know where the page serves that worker and its transcoder
        // module from, so it has to be told before the first load.
        let basis_worker = format!("{base_url}workers/basis-worker.js?v={BASIS_VERSION}");
        let basis_js = format!("{base_url}vendor/basis/basis_transcoder.js?v={BASIS_VERSION}");
        // The module next to its script, as the basis worker locates it.
        let basis_wasm = format!("{base_url}vendor/basis/basis_transcoder.wasm?v={BASIS_VERSION}");
        configure(BasisWorkerConfig::player(
            basis_worker.clone(),
            basis_js.clone(),
        ));
        // That worker only starts once the packs are in (the first texture),
        // and then fetches its three files one after the other. Fetched now,
        // while the packs still download, they come from the HTTP cache then
        // (a versioned deploy caches them for good). The URLs must be exactly
        // the worker's, so a plain fetch: gloo-net's Request turns
        // `…?v=0.46.0` into `…?v=0.46.0&`, a different cache entry, and the
        // files were downloaded twice (2026-12-07).
        let scope: web_sys::WorkerGlobalScope = js_sys::global().unchecked_into();
        for url in [basis_worker, basis_js, basis_wasm] {
            let fetched = scope.fetch_with_str(&url);
            wasm_bindgen_futures::spawn_local(async move {
                let Ok(response) = wasm_bindgen_futures::JsFuture::from(fetched).await else {
                    return;
                };
                if let Ok(body) = response
                    .unchecked_into::<web_sys::Response>()
                    .array_buffer()
                {
                    let _ = wasm_bindgen_futures::JsFuture::from(body).await;
                }
            });
        }

        page::post_progress("render worker: requesting WebGPU device…");
        let gpu_builder = AwsmRendererWebGpuBuilder::new_with_offscreen_canvas(gpu, canvas)
            .with_device_request_limits(DeviceRequestLimits::max_all());
        let mut renderer = AwsmRendererBuilder::new(gpu_builder)
            // Built with the page's anti-aliasing from the start, so start-up
            // compiles exactly the pipelines this session uses.
            .with_anti_aliasing(anti_alias.to_anti_aliasing())
            // GPU timestamp queries, folded into one whole-frame time for the
            // page's stats panel ("gpu time"). Cheap, and silently off on a
            // device without `timestamp-query`.
            .with_logging(stats_logging())
            .with_phase_handler(|phase| {
                if matches!(phase, RendererLoadingPhase::Init) {
                    page::post_progress("renderer init: GPU device + core resources…");
                }
            })
            .build()
            .await
            .map_err(|err| format!("could not create the renderer: {err}"))?;
        watch_device_lost(&renderer.gpu);
        page::post_progress(&format!(
            "render worker: WebGPU device + renderer ready (anti-aliasing: {})",
            AaMode::from_anti_aliasing(&renderer.anti_aliasing).label()
        ));

        let scene = scene::load(&mut renderer, &base_url).await?;
        page::post_progress("starting render loop…");

        Ok(Self {
            renderer,
            time_origin_ms: performance.time_origin(),
            performance,
            scene,
            slots: Slots::new(),
            base_url,
            bridge: None,
            scene_used: false,
            lens: None,
            pacing: Pacing::default(),
            outbox: VecDeque::new(),
            camera: camera::STARTUP,
            frames_drawn: 0,
            gpu_samples_published: None,
            app_stats: AppStats::default(),
            paced_skips: 0,
            last_frame_ms: None,
            render_failing: false,
            animation_failing: false,
            warned_unknown_record: false,
            clock_rate: 1.0,
            scene_clock_s: 0.0,
        })
    }

    /// One display frame. Returns the job the app asked for during it, if
    /// any: a scene reload.
    fn frame(
        &mut self,
        frame_ms: f64,
        pending_attach: &mut Option<AttachRequest>,
        stats: &mut StatsCollector,
    ) -> Option<Job> {
        let work_start = self.performance.now();

        // The app is told about the scene only once the scene is on screen.
        if self.frames_drawn >= FRAMES_BEFORE_READY {
            if let Some(request) = pending_attach.take() {
                self.attach(request);
                // A new app's counters start from zero: the stats start over.
                self.app_stats.reset();
                post_report(stats.restart());
            }
        }

        // The moment this frame shows: one step before its own time. The app
        // is woken with that time now and waited for below; its burst ends on
        // a step at or after that moment (`frame time - leftover`, with the
        // leftover under one step).
        let mut display_us = None;
        // Phase timing for the stats panel, only while it shows the
        // renderer's breakdown (awsm-renderer-stats).
        stats.begin_renderer_frame(&mut self.renderer, work_start);
        let timing = stats.renderer_detail();
        let performance = self.performance.clone();
        let lap = |stats: &mut StatsCollector, phase: Phase| {
            if timing {
                stats.lap(phase as usize, performance.now());
            }
        };
        let mut late = false;
        let mut job = None;
        if let Some(bridge) = self.bridge.as_ref() {
            let step_us = (1e6 / f64::from(bridge.step_hz())).round() as u32;
            // Wrapped to 32 bits.
            let frame_us = ((self.time_origin_ms + frame_ms) * 1000.0).round() as u64 as u32;
            display_us = Some(frame_us.wrapping_sub(step_us));
            bridge.begin_frame(frame_us);
        }

        // The scene's own motion, by the real time since the previous frame.
        // Before the app's commands and poses below, so on a node the app
        // drives, the app's pose is the one drawn.
        lap(stats, Phase::ReadApp);
        let dt_ms = self
            .last_frame_ms
            .map_or(0.0, |last| (frame_ms - last).max(0.0));
        // By the scene's clock, which a pause stands still.
        let scene_dt_ms = dt_ms * f64::from(self.clock_rate);
        self.scene_clock_s += scene_dt_ms / 1000.0;
        self.renderer.set_time_source(self.scene_clock_s as f32);
        self.animate(scene_dt_ms);
        lap(stats, Phase::Animate);

        if let Some(bridge) = self.bridge.as_mut() {
            // Hand over as much of the scene description as the ring takes.
            while let Some(record) = self.outbox.front() {
                if !bridge.try_send(record) {
                    break;
                }
                self.outbox.pop_front();
            }

            if let Some(moment) = display_us {
                let deadline = self.performance.now() + APP_WAIT_MS;
                bridge.wait_for(moment, || self.performance.now() >= deadline);
            }

            // Act on what the app asked for, this frame's burst included.
            while let Some(record) = bridge.receive() {
                // The newest step is read after the record on purpose. The
                // app keeps running while this frame is prepared, and a
                // command's step stamp is only meaningful next to a step
                // count at least as recent as the command itself.
                let at_step = slots::effect_step(record.step(), bridge.latest_step());
                let command = record.command();
                if matches!(
                    command,
                    Command::Bind { .. } | Command::Spawn { .. } | Command::Despawn { .. }
                ) {
                    self.scene_used = true;
                }
                match command {
                    Command::Bind {
                        slot,
                        node,
                        variant,
                    } => self.slots.bind(
                        &mut self.renderer,
                        &self.scene,
                        slot,
                        node,
                        variant,
                        at_step,
                    ),
                    Command::Spawn {
                        slot,
                        node,
                        variant,
                    } => self.slots.spawn(
                        &mut self.renderer,
                        &self.scene,
                        slot,
                        node,
                        variant,
                        at_step,
                    ),
                    Command::Despawn { slot } => {
                        self.slots
                            .despawn(&mut self.renderer, &self.scene, slot, at_step)
                    }
                    Command::SetVisible { node, visible } => {
                        self.scene_used = true;
                        self.scene.set_visible(&mut self.renderer, node, visible)
                    }
                    Command::SetUniform {
                        node,
                        uniform,
                        value,
                    } => {
                        self.scene_used = true;
                        self.scene
                            .set_uniform(&mut self.renderer, node, uniform, value)
                    }
                    Command::SetSlotUniform {
                        slot,
                        uniform,
                        value,
                    } => {
                        self.scene_used = true;
                        self.slots.set_uniform(
                            &mut self.renderer,
                            &self.scene,
                            slot,
                            uniform,
                            value,
                        )
                    }
                    Command::SetLight { node, intensity } => {
                        self.scene_used = true;
                        self.scene.set_light(&mut self.renderer, node, intensity)
                    }
                    Command::SetLens { f_stop } => self.lens = Some(f_stop),
                    Command::SetScale { slot, factor } => self.slots.set_scale(slot, factor),
                    Command::SetClock { rate } => {
                        self.clock_rate = if rate.is_finite() { rate.max(0.0) } else { 1.0 };
                    }
                    Command::ReloadScene => {
                        // Anything the app sent after this is meant for the
                        // reloaded scene, so it stays in the ring until then.
                        job = Some(Job::ReloadScene);
                        break;
                    }
                    Command::Unknown { kind } => {
                        if !self.warned_unknown_record {
                            self.warned_unknown_record = true;
                            tracing::warn!(
                                "skipping app-to-renderer records of unknown type {kind} \
                                 (is the renderer older than the app?)"
                            );
                        }
                    }
                }
            }

            // Move everything to that moment: poses interpolated between the
            // two steps around it. The camera is taken whole from the newer
            // one: the app applies a page frame's input in the first step of
            // a burst, and the newer step always includes it, so every frame
            // shows exactly one page frame's turn of the camera.
            let (sample, held) = bridge.sample_at(display_us);
            late = held;
            self.slots.apply(&mut self.renderer, &self.scene, &sample);
            let published_camera = camera::newest_usable(
                sample.older.map(|snapshot| snapshot.camera()),
                sample.newer.map(|snapshot| snapshot.camera()),
            );
            if let Some(published_camera) = published_camera {
                self.camera = published_camera;
            }
        }

        // The camera is set every frame, even when it has not moved: this is
        // where the renderer picks up the surface's current aspect ratio.
        let (view, params) = camera::to_renderer(&self.camera, self.lens.or(self.scene.aperture));
        lap(stats, Phase::ReadApp);
        let camera_set = self
            .renderer
            .set_camera(view, params)
            .map_err(|err| err.to_string());
        lap(stats, Phase::SetCamera);
        let drawn = camera_set.and_then(|()| {
            // Resolves the transforms written above into world matrices
            // and refreshes everything derived from them (bounds, culling,
            // light and shadow bookkeeping).
            self.renderer.update_transforms();
            // Lights keep a world position of their own: bring the ones
            // whose node moved (a driven group, a clip) along.
            self.scene.sync_lights(&mut self.renderer);
            lap(stats, Phase::UpdateTransforms);
            self.renderer.render(None).map_err(|err| err.to_string())
        });
        lap(stats, Phase::Render);
        match drawn {
            Ok(()) => {
                self.render_failing = false;
                self.frames_drawn = self.frames_drawn.saturating_add(1);
                if self.frames_drawn == FRAMES_BEFORE_READY {
                    page::post_ready();
                    // The scene is on screen: the stats warm up from here.
                    post_report(stats.mark_ready());
                }
            }
            Err(message) => {
                if !self.render_failing {
                    self.render_failing = true;
                    page::post_error(&format!("drawing a frame failed: {message}"));
                }
            }
        }

        // The frame's stats. (The app was already woken at the start of the
        // frame, whether or not the frame could be drawn: a rendering problem
        // should not also freeze the simulation.) The bridge block's renderer
        // counters stay up to date for anything that reads them; the stats
        // panel gets its numbers from the report below.
        let work_ms = self.performance.now() - work_start;
        if let Some(bridge) = self.bridge.as_mut() {
            if let Some(gpu) = awsm_renderer::profiling::gpu_frame_timing() {
                if self.gpu_samples_published != Some(gpu.count) {
                    self.gpu_samples_published = Some(gpu.count);
                    self.pacing.gpu_sample(gpu.total_ms, gpu.count as f64);
                    // Both wrap at 2^32, like every counter in the stats.
                    bridge.set_gpu_totals((gpu.total_ms * 1000.0) as u64 as u32, gpu.count as u32);
                }
            }
            let work_us = work_ms * 1000.0;
            // Rounded per frame; the page divides whole seconds of these by a
            // refresh period, so sub-microsecond loss does not matter.
            let span_us = self
                .last_frame_ms
                .map_or(0.0, |last| ((frame_ms - last) * 1000.0).round());
            bridge.set_frame_interval(self.pacing.interval());
            bridge.frame_presented(
                work_us.max(0.0) as u32,
                span_us.clamp(0.0, u32::MAX as f64) as u32,
                late,
            );
        }
        // Pacing: a paced frame rate has k refreshes per frame (the
        // frame budget and the display group follow), and the refreshes
        // skipped on purpose are not missed frames.
        let input = FrameInput {
            late,
            interval: self.pacing.interval(),
            paced_skips: std::mem::take(&mut self.paced_skips),
            ..FrameInput::new(frame_ms, work_ms)
        };
        if let Some(window) = stats.end_frame(input, &RendererTimings) {
            let sections = self
                .app_stats
                .sections(stats, &window, self.bridge.as_ref());
            post_report(stats.report(&window, sections));
        }
        // The app times its phases, and Box3D its stages, only while their
        // groups are open.
        if let Some(bridge) = self.bridge.as_ref() {
            bridge.set_detail(stats::detail(stats));
        }
        self.last_frame_ms = Some(frame_ms);
        job
    }

    /// The page's auto-tuner asked for another TAA render scale (the kit's
    /// `taa-scale`, [`kit_message`]). Ignored without TAA (a mode change
    /// raced it).
    fn set_taa_scale(&mut self, scale: f32) {
        match apply_taa_scale(&mut self.renderer, scale) {
            Ok(Some(applied)) => tracing::info!("auto-tune: TAA render scale {applied:.2}"),
            Ok(None) => {}
            Err(err) => tracing::warn!("auto-tune: {err}"),
        }
    }

    /// Advances what the scene animates by itself: its clips and texture UV
    /// flows (`update_animations`, which writes the transforms, morphs and
    /// material values they target) and its particle emitters.
    ///
    /// A clip is best kept off the nodes the app drives: a slot writes its
    /// pose only when the pose changes, so on a node at rest the clip would
    /// show.
    fn animate(&mut self, dt_ms: f64) {
        match self.renderer.update_animations(dt_ms) {
            Ok(()) => self.animation_failing = false,
            Err(err) => {
                if !self.animation_failing {
                    self.animation_failing = true;
                    tracing::warn!("advancing the scene's clips failed: {err}");
                }
            }
        }
        self.scene
            .particles
            .tick(&mut self.renderer, (dt_ms / 1000.0) as f32);
    }

    /// Connects to an app instance's bridge block, replacing any previous one.
    fn attach(&mut self, request: AttachRequest) {
        // Whatever happens next, the previous app's memory is not read again.
        self.detach();

        let bridge = match Bridge::attach(&request.memory, request.bridge_ptr) {
            Ok(bridge) => bridge,
            Err(message) => {
                page::post_error(&format!("cannot attach to the app: {message}"));
                return;
            }
        };

        // A new app instance knows nothing of what the previous one set up, so
        // it gets the scene exactly as it was loaded.
        self.slots
            .reset(&mut self.renderer, &self.scene, bridge.pose_capacity());
        self.lens = None;
        // A new app has not paused anything.
        self.clock_rate = 1.0;
        // The new block's GPU totals start at zero; publish ours on the next
        // frame rather than waiting for the next sample.
        self.gpu_samples_published = None;

        self.describe_scene();
        self.bridge = Some(bridge);
    }

    /// Queues the scene description for the app: BEGIN, every collider, READY.
    fn describe_scene(&mut self) {
        self.outbox.push_back(Record::scene_begin(self.scene_used));
        self.outbox
            .extend(self.scene.colliders.iter().map(Record::scene_collider));
        self.outbox
            .push_back(Record::scene_ready(self.scene.colliders.len() as u32));
    }

    /// [`Job::AntiAlias`]: applies an anti-aliasing change. Only the first
    /// switch to a given mode really compiles anything; the renderer keeps the
    /// pipelines of modes it has used, so switching back is quick. The page
    /// shows its "compiling pipelines" overlay from the `aa-compile-*`
    /// messages (`aa-compile-done` is always posted).
    async fn apply_anti_aliasing(&mut self, mode: AaMode) {
        let applied = apply_anti_aliasing(&mut self.renderer, mode, |event| {
            post_to_page(&SettingsToPage::from(event));
        })
        .await;
        match applied {
            Ok(()) => tracing::info!("anti-aliasing applied: {}", mode.label()),
            Err(message) => page::post_error(&message),
        }
    }

    /// [`Job::ReloadScene`]: throws the whole scene away and loads it again
    /// from the bundle, on the same GPU device, then starts over exactly as
    /// after the first load: the page shows its loading screen until `ready`,
    /// and the app gets a fresh description (BEGIN with `used` false).
    async fn reload_scene(&mut self) {
        page::post_loading();
        // Nothing is counted until the scene is back on screen.
        post_report(STATS.with_borrow_mut(StatsCollector::reset));
        page::post_progress("reloading the scene…");
        if let Err(message) = self.replace_scene().await {
            page::post_error(&format!("reloading the scene failed: {message}"));
        }

        // Nothing measured or queued before the reload carries over.
        self.outbox.clear();
        // `ready` is posted again once the new scene is on screen.
        self.frames_drawn = 0;
        self.render_failing = false;
        self.lens = None;
        // The pause is not reported as a frame.
        self.last_frame_ms = None;
        self.gpu_samples_published = None;
        // Until the app publishes a camera again, the start-up view.
        self.camera = camera::STARTUP;
        self.scene_used = false;
        if self.bridge.is_some() {
            self.describe_scene();
        }
    }

    /// The renderer half of [`App::reload_scene`]. On an error the renderer
    /// holds either the old scene, as loaded (the wipe failed), or no scene
    /// at all (loading failed); `scene` and `slots` match it either way.
    async fn replace_scene(&mut self) -> Result<(), String> {
        let capacity = self.bridge.as_ref().map_or(0, Bridge::pose_capacity);
        // Undo every bind and spawn while the renderer they belong to still
        // exists: if the wipe below fails, the old scene is what stays, and
        // it has to be as loaded.
        self.slots.reset(&mut self.renderer, &self.scene, capacity);

        // `remove_all` rebuilds the renderer on the same device from the
        // settings it was BUILT with (logging and GPU timing included). The
        // anti-aliasing may have changed since, through the page's Settings,
        // so the current mode is put back afterwards.
        let anti_aliasing = self.renderer.anti_aliasing.clone();
        self.renderer
            .remove_all()
            .await
            .map_err(|err| format!("could not clear the renderer: {err}"))?;

        // Everything derived from the old scene names renderer objects that
        // no longer exist (transforms, meshes, materials). It is dropped,
        // never released against the new renderer.
        self.scene = SceneIndex::default();
        self.slots = Slots::new();
        self.slots.reset(&mut self.renderer, &self.scene, capacity);

        // Before the load, so its pipeline compile includes this mode.
        if let Err(err) = self.renderer.set_anti_aliasing(anti_aliasing).await {
            page::post_error(&format!("restoring the anti-aliasing: {err}"));
        }
        self.scene = scene::load(&mut self.renderer, &self.base_url).await?;
        Ok(())
    }

    /// Forgets the attached app. Everything it was driving stays where it is.
    fn detach(&mut self) {
        self.bridge = None;
        self.outbox.clear();
    }
}
