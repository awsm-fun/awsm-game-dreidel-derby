// RUNTIME: shared by every game; your game goes in app/src/game/ and dom/game.js
//
// main.js — the main thread. Owns the page: the canvas, input, the HUD, sound,
// and the two workers. No framework, no build step. Everything about your
// game (its name, keys, HUD words, what its cues sound like) comes from
// dom/game.js.
//
//   renderer/worker.js  draws into the canvas (transferred to it as an
//                       OffscreenCanvas) from the snapshots the app publishes
//   app/worker.js       runs the C app (your game and its runtime); all logic
//                       and state live there
//
// The sound is the game's own (dom/game/sfx.js).
//
// The app's memory holds the shared "bridge block" (see
// app/src/runtime/bridge.h).
// When the app worker reports `ready`, this thread forwards its memory to the
// renderer (`attach`) and keeps its own view (bridge.js) to write input and
// read cues and stats. After that, nothing per-frame goes through postMessage;
// the only messages are rare ones, such as a Settings change.
//
// The panels over the canvas each have a module of their own:
//
//   loading.js        the loading screen and the "cannot start" screen
//   kit/settings.js   resolution and anti-aliasing (Settings, opened from the
//                     title and pause menus), and the canvas size that
//                     follows from them
//   kit/tune.js       the resolution auto-tuner on those Settings: follows
//                     the GPU, above native too on a ~1x display
//   kit/stats.js      the stats panel (Settings → Performance stats)
//   about.js          the About button (under ?dev)
//
// The ones in kit/ are awsm-renderer-kit's page side, shared by every
// awsm-renderer app: copies synced from the kit (its scripts/sync-js.sh),
// not edited here. They show what the render worker sends (the Settings
// menu and defaults in `settings-options`, a stats report each second in
// `stats`); the policy and the numbers live in the kit's Rust crates, which
// the renderer links. The renderer also reads the app's and Box3D's figures
// from the bridge block for that report; the page adds only what it alone
// knows (the game's rows from game.js, and the last sound cue).
//
// This file wires them to the workers, and owns the input and the sound.

import {
  KEY_CODES,
  STORAGE_PREFIX,
  canRetune,
  canSwapGraphics,
  gameStatsRows,
  installGame,
  onAppReady,
  onAway,
  onFrame,
  onGameCue,
  onGpuLost,
  onSceneGone,
  onSceneShown,
} from '../game.js';
import { BUTTON_CANCELLED, Bridge, KEY, POINTER, RECORD, frameClockUs } from './bridge.js';
import { installAbout } from './about.js';
import { fatal, loadingDone, loadingLog, loadingProgress, loadingStart } from './loading.js';
import { Settings, resetSettingsIfAsked } from './kit/settings.js';
import { storageGet, storageRemove, storageSet } from './kit/kit-web.js';
import { installStats } from './kit/stats.js';
import { Tuner } from './kit/tune.js';

// Settings → Graphics (see graphicsRow): `?lite` or `?full` for this visit,
// else the stored choice, else Lite if this device was switched to it
// automatically (the last resort, below) in the last week, else Full. Full
// on phones too: they start at a lower resolution and no anti-aliasing (the
// kit's touch defaults), and the tuner goes lower still before Lite.
const GRAPHICS_KEY = 'graphics';
// The automatic switch: the time (ms) it was made. It is not the player's
// choice (Settings → Graphics is), and it expires, so a device that was only
// busy for a while is tried at Full again.
const GRAPHICS_AUTO_KEY = 'graphics_auto_lite';
const GRAPHICS_AUTO_DAYS = 7;
const NOTICE_KEY = 'quality_notice_seen';
const LITE_NOTICE_KEY = 'lite_notice'; // (until 2026-12-04; only cleared now)
// Stored graphics and resolution choices from before this epoch are dropped
// once (2026-12-04): Lite used to be a phone's default and the automatic
// switch could not fire, so a choice made then may not be one the player
// would make now. Bump it to drop them again.
const SETTINGS_EPOCH_KEY = 'settings_epoch';
const SETTINGS_EPOCH = '2';
const KEEP_KEY = 'res_keep'; // a saved resolution the user said to keep
function graphicsChoice() {
  const query = new URLSearchParams(location.search);
  if (query.has('lite')) return { lite: true, source: '?lite' };
  if (query.has('full')) return { lite: false, source: '?full' };
  const stored = storageGet(STORAGE_PREFIX + GRAPHICS_KEY);
  if (stored === 'lite' || stored === 'full') return { lite: stored === 'lite', source: 'stored' };
  const auto = Number.parseFloat(storageGet(STORAGE_PREFIX + GRAPHICS_AUTO_KEY) ?? '');
  if (Number.isFinite(auto) && Date.now() - auto < GRAPHICS_AUTO_DAYS * 86_400_000) {
    return { lite: true, source: 'auto' };
  }
  return { lite: false, source: 'default' };
}

const canvas = document.getElementById('view');
const uiLayer = document.getElementById('ui');
const hud = document.getElementById('hud');
const errorPanel = document.getElementById('error');
const errorText = document.getElementById('error-text');

// ── Status ────────────────────────────────────────────────────────────────

// The game draws its own HUD (game.js). This line is for `?dev`, which also
// brings back the About button.
const dev = new URLSearchParams(window.location.search).has('dev');

let status = 'booting…';

function setStatus(text) {
  status = text;
  renderHud();
}

function renderHud() {
  hud.hidden = !dev;
  hud.textContent = status;
}

// ── Errors ────────────────────────────────────────────────────────────────

// Messages by source ('page', 'renderer', 'app'), so replacing the app worker
// can clear the old app's errors without hiding the renderer's. The latest one
// also shows on the HUD's status line and in the loading log; the panel at the
// bottom has them all in full.
const errors = new Map();

function showError(source, message) {
  console.error(`[${source}]`, message);
  loadingLog(`ERROR: ${message}`);
  const list = errors.get(source) ?? [];
  list.push(message);
  errors.delete(source); // re-inserted last: the newest source shows on the HUD
  errors.set(source, list);
  renderErrors();
}

function clearErrors(source) {
  errors.delete(source);
  renderErrors();
}

function renderErrors() {
  const lines = [];
  for (const [source, list] of errors) {
    for (const message of list) lines.push(`${source}: ${message}`);
  }
  errorText.textContent = lines.join('\n\n');
  errorPanel.hidden = lines.length === 0;
  renderHud();
}

// The GPU device was lost (GPUDevice.lost: a driver reset, the GPU process
// restarting, the browser taking the GPU back; once seen on 2026-12-04 after
// a display-density switch). The renderer has stopped drawing and nothing on
// that device comes back. The round is paused and the sound stopped at once
// (`pause`), a record already set is kept (game.js onGpuLost), and the page
// reloads after a moment, saying why. If that happens again within a minute,
// or the time of the last loss cannot be carried over the reload, or the
// device was destroyed on purpose ("destroyed": nothing here does that), it
// waits for the player instead: a loop of reloads would help nobody.
//
// The time of a loss rides over the reload in window.name (it survives a
// reload in the same tab, whatever the storage settings), and in
// sessionStorage where that works; window.name is put back as it was as soon
// as this page has read it.
const GPU_LOST_KEY = 'dreidel-derby:gpu-lost-at';
const GPU_LOST_NAME = 'dreidel-derby-gpu-lost:';
const GPU_LOST_RELOAD_MS = 1500;
const GPU_LOST_AGAIN_MS = 60_000;
const gpuLostBefore = (() => {
  let at = 0;
  if (window.name.startsWith(GPU_LOST_NAME)) {
    const rest = window.name.slice(GPU_LOST_NAME.length);
    const bar = rest.indexOf('|');
    at = Number(rest.slice(0, bar < 0 ? undefined : bar)) || 0;
    window.name = bar < 0 ? '' : rest.slice(bar + 1);
  }
  try {
    at = Math.max(at, Number(sessionStorage.getItem(GPU_LOST_KEY) ?? 0) || 0);
  } catch {
    // storage blocked: window.name alone
  }
  return at;
})();

// Marks this loss for the page after the reload. Returns whether it could.
function markGpuLost(now) {
  let marked = false;
  try {
    sessionStorage.setItem(GPU_LOST_KEY, String(now));
    marked = sessionStorage.getItem(GPU_LOST_KEY) === String(now);
  } catch {
    // storage blocked
  }
  try {
    const name = `${GPU_LOST_NAME}${now}|${window.name}`;
    window.name = name;
    marked = marked || window.name === name;
  } catch {
    // no window.name either
  }
  return marked;
}

let gpuLostShown = false;

function gpuLost(reason, pause) {
  if (gpuLostShown) return;
  gpuLostShown = true;
  console.warn(`[renderer] the GPU device was lost (${reason})`);
  pause();
  const inRun = onGpuLost();
  const now = Date.now();
  const deliberate = reason === 'destroyed';
  const again = now - gpuLostBefore < GPU_LOST_AGAIN_MS;
  const marked = !deliberate && markGpuLost(now);
  const reload = !deliberate && !again && marked;
  const note = document.createElement('div');
  note.className = 'gpu-lost';
  note.setAttribute('role', 'alert');
  const title = document.createElement('b');
  title.textContent = 'The graphics device was reset';
  note.append(title);
  const say = (text) => {
    const line = document.createElement('span');
    line.textContent = text;
    note.append(line);
  };
  if (inRun) say('The run could not be kept. Any new best score or night is saved.');
  if (reload) {
    say('Reloading the game…');
    setTimeout(() => window.location.reload(), GPU_LOST_RELOAD_MS);
  } else {
    if (again) say('It happened twice in a row.');
    say('Reload when you are ready.');
    const button = document.createElement('button');
    button.type = 'button';
    button.textContent = 'Reload';
    button.addEventListener('click', () => window.location.reload());
    note.append(button);
  }
  document.body.append(note);
}

// What game.js's cue handlers get to use: the stats panel's "last cue" line
// and a frame count.
const page = {
  showCue(name, intensity) {
    lastCue = { name, intensity };
  },
  frame: 0,
};

// ── Start ─────────────────────────────────────────────────────────────────

function main() {
  renderHud();
  document.documentElement.classList.toggle('dev', dev);
  if (!window.crossOriginIsolated) {
    // In a release build, the service-worker shim reloads the page once it is
    // installed; this first visit is expected to be un-isolated.
    const shimReloading =
      document.querySelector('script[src$="coi-serviceworker.js"]') !== null &&
      'serviceWorker' in navigator &&
      !navigator.serviceWorker.controller &&
      window.isSecureContext;
    if (shimReloading) {
      loadingLog('enabling cross-origin isolation (the page reloads once)…');
      return;
    }
    // There is nothing to fall back to: without isolation there is no shared
    // memory, and so no bridge block. Say why, rather than failing later
    // with an opaque error.
    fatal(
      'Cross-origin isolation is OFF — multithreading is unavailable, so this build cannot ' +
        'run. It needs COOP: same-origin + COEP: require-corp (sent by `task dev` and ' +
        '`task serve`, or re-imposed by coi-serviceworker.js on static hosts like GitHub ' +
        'Pages: `task build` includes a shim for that unless COI=0).',
    );
    return;
  }
  if (!('transferControlToOffscreen' in HTMLCanvasElement.prototype)) {
    fatal(
      'This browser cannot hand a canvas to a worker (OffscreenCanvas), which the renderer needs.',
    );
    return;
  }
  if (!('gpu' in navigator)) {
    fatal('This browser does not support WebGPU, which the renderer needs.');
    return;
  }

  // Before anything reads a stored setting. Clears the Settings and the
  // stats panel's keys only: the game's own (`muted`, `best`, `learned`,
  // game.js) are kept.
  if (resetSettingsIfAsked({ prefix: STORAGE_PREFIX, extraKeys: [STORAGE_PREFIX + GRAPHICS_KEY, STORAGE_PREFIX + GRAPHICS_AUTO_KEY, STORAGE_PREFIX + LITE_NOTICE_KEY, STORAGE_PREFIX + NOTICE_KEY, STORAGE_PREFIX + KEEP_KEY] })) {
    loadingLog('?reset — stored settings cleared, booting with defaults');
  }
  if (storageGet(STORAGE_PREFIX + SETTINGS_EPOCH_KEY) !== SETTINGS_EPOCH) {
    for (const key of [GRAPHICS_KEY, GRAPHICS_AUTO_KEY, LITE_NOTICE_KEY, 'res_scale', 'res_pixels', 'ss', 'ss_amount', KEEP_KEY]) {
      storageRemove(STORAGE_PREFIX + key);
    }
    storageSet(STORAGE_PREFIX + SETTINGS_EPOCH_KEY, SETTINGS_EPOCH);
    loadingLog(`settings epoch ${SETTINGS_EPOCH}: stored graphics and resolution choices dropped once`);
  }
  loadingLog('main thread booting');

  const graphics = graphicsChoice();
  // ?dev&hide=a,b: nodes (and effects) the renderer leaves out, to measure
  // what costs what (renderer/src/scene.rs, set_hide).
  const devQuery = new URLSearchParams(location.search);
  const devHide = devQuery.has('dev') ? (devQuery.get('hide') ?? '') : '';
  // ?dev&mat=dump|unlit:a,b|toon:a,b|plain:a,b|mask:a,b: the material cost probe
  // (renderer/src/scene.rs, set_dev_mat).
  const devMat = devQuery.has('dev') ? (devQuery.get('mat') ?? '') : '';
  loadingLog(`graphics: ${graphics.lite ? 'lite' : 'full'} (${graphics.source})`);

  // dist/ root, so the renderer can resolve asset URLs from its worker.
  const baseUrl = new URL('./', document.baseURI).href;

  let shown = false; // the scene is on screen

  // ── Renderer worker ──
  //
  // It starts by probing the GPU and posting `settings-options`: the
  // Settings menu, the defaults per device class and the resolution policy.
  // Only then can the page size the canvas and pick the anti-aliasing, so
  // `init` waits for it (see startRenderer below).

  loadingLog('spawning render worker…');
  const renderer = new Worker('renderer/worker.js', { type: 'module' });
  let settings = null; // once `settings-options` is in
  let tuner = null; // likewise
  let pendingAdvice = null; // the tuner's, until a good moment to show it
  let pendingLite = false; // switch to Lite graphics at the next good moment
  let liteAsked = false; // the worker is switching

  // After the automatic switch to Lite (done live, at a quiet moment): say
  // so, with the way back. It goes by itself after a while: it is news, not
  // a question.
  const LITE_NOTICE_SECONDS = 14;
  function showLiteNotice() {
    document.getElementById('res-advice')?.remove();
    const bar = document.createElement('div');
    bar.id = 'res-advice';
    bar.className = 'res-advice';
    bar.setAttribute('role', 'status');
    const text = document.createElement('span');
    text.textContent =
      'Graphics lowered to Lite to keep the game smooth on this device.';
    const full = document.createElement('button');
    full.type = 'button';
    full.textContent = 'Use Full';
    full.addEventListener('click', () => {
      // The player's own choice now: never switched automatically again.
      storageSet(STORAGE_PREFIX + GRAPHICS_KEY, 'full');
      storageRemove(STORAGE_PREFIX + GRAPHICS_AUTO_KEY);
      location.reload();
    });
    const ok = document.createElement('button');
    ok.type = 'button';
    ok.textContent = 'OK';
    ok.addEventListener('click', () => bar.remove());
    bar.append(text, full, ok);
    uiLayer.append(bar);
    setTimeout(() => bar.remove(), LITE_NOTICE_SECONDS * 1000);
  }

  // A resolution the user chose that the GPU figures say is well off: say
  // so, and offer Auto (the kit's, which re-tunes from scratch) or keeping
  // it (not asked again for that value).
  function showAdvice({ kind, scale, suggested }) {
    document.getElementById('res-advice')?.remove();
    const bar = document.createElement('div');
    bar.id = 'res-advice';
    bar.className = 'res-advice';
    bar.setAttribute('role', 'status');
    const pct = Math.round(scale * 100);
    const text = document.createElement('span');
    text.textContent =
      kind === 'slow'
        ? `Your saved resolution (${pct}%) is too much for this GPU to hold the frame rate.`
        : `This GPU has room for a sharper picture than your saved resolution (${pct}%, about ${Math.round(suggested * 100)}% fits).`;
    const auto = document.createElement('button');
    auto.type = 'button';
    auto.textContent = 'Use Auto';
    auto.addEventListener('click', () => {
      settings?.useAuto();
      bar.remove();
    });
    const keep = document.createElement('button');
    keep.type = 'button';
    keep.textContent = `Keep ${pct}%`;
    keep.addEventListener('click', () => {
      storageSet(STORAGE_PREFIX + KEEP_KEY, String(pct));
      bar.remove();
    });
    bar.append(text, auto, keep);
    uiLayer.append(bar);
  }
  let size = null; // the canvas's backing-store size the renderer has
  renderer.addEventListener('message', (event) => {
    const msg = event.data;
    if (msg?.type === 'settings-options') {
      startRenderer(msg);
      return;
    }
    // The kit's messages: the compiling overlay, the stats reports (which
    // also feed the auto-tuner, about once a second).
    if (settings?.handleMessage(msg)) return;
    if (stats.handleMessage(msg)) {
      lastReport = msg;
      // A resize may land wherever a short hitch costs the player nothing
      // (canSwapGraphics: the title, the results, a pause, between nights);
      // the title and the results are the menu, the rest is play (a pause
      // and the interlude show the board as play does).
      tuner?.report(msg, canSwapGraphics(), canRetune() ? 'menu' : 'play');
      // Live, in the worker, at a moment the short freeze does not cost
      // the player (game.js canSwapGraphics); remembered for a week, so the
      // next visits start Lite.
      if (pendingLite && canSwapGraphics()) {
        pendingLite = false;
        liteAsked = true;
        storageSet(STORAGE_PREFIX + GRAPHICS_AUTO_KEY, String(Date.now()));
        renderer.postMessage({ type: 'lite' });
        return;
      }
      // Between rounds only: a choice to make is not for the middle of one.
      if (pendingAdvice && canRetune()) {
        showAdvice(pendingAdvice);
        pendingAdvice = null;
      }
      return;
    }
    switch (msg?.type) {
      case 'progress':
        loadingLog(msg.message);
        break;
      // The scene bundle's download, in bytes (renderer/web/early.js
      // starts it as soon as the worker runs; `stopped`: no more is coming).
      case 'download':
        loadingProgress(msg.loaded, msg.total, msg.stopped === true);
        break;
      // The scene is being loaded again (the app asked: R, or a hot swap).
      // The same loading screen as at start-up, until the next `ready`.
      case 'loading':
        shown = false;
        loadingStart();
        // No cue comes until the new scene is up: game.js stops whatever
        // would keep sounding.
        onSceneGone(page);
        lastCue = null;
        setStatus('loading scene…');
        break;
      // The scene is on screen: after start-up, and after every reload.
      case 'ready':
        loadingLog('first frames rendered — ready');
        loadingDone();
        // The kit's reduced-quality notice (touch screens): once per device,
        // not on every visit; a phone is not a worse computer, it is a phone.
        if (settings && !storageGet(STORAGE_PREFIX + NOTICE_KEY)) {
          settings.ready();
          if (matchMedia('(pointer: coarse)').matches) storageSet(STORAGE_PREFIX + NOTICE_KEY, '1');
        }
        tuner?.ready();
        shown = true;
        onSceneShown();
        setStatus('');
        break;
      // The scene on screen is Lite now (the automatic switch, above).
      case 'graphics': {
        graphics.lite = Boolean(msg.lite);
        graphics.source = 'auto';
        // A frame costs less now: the auto-tuner forgets what Full cost
        // (the scales that failed there), TAA's render scale goes back to
        // the mode's own, and tuning starts afresh.
        tuner?.costChanged();
        const select = document.getElementById('graphics-select');
        if (select) select.value = graphics.lite ? 'lite' : 'full';
        if (liteAsked) showLiteNotice();
        liteAsked = false;
        break;
      }
      case 'error':
        showError('renderer', msg.message);
        break;
      case 'gpu-lost':
        gpuLost(msg.reason, away);
        break;
      // A dev tool's frame capture (tools/motion-capture.js listens itself).
      case 'capture':
        break;
      default:
        console.warn('[renderer] unexpected message', msg);
    }
  });
  renderer.addEventListener('error', (event) => {
    showError('renderer', event.message || 'the worker failed to load (see the console)');
  });
  // The renderer's options are in: the Settings can work out the canvas
  // size and the anti-aliasing. The size is set before the canvas is
  // transferred; after that only the renderer can change it. The
  // anti-aliasing comes with `init`, so the renderer is built with it
  // instead of recompiling right after start-up.
  // The defaults are the kit's: TAA upscaling (Quality, 67%) on a dense
  // display (renderer/src/render.rs), plain TAA under 1.5 device pixels per
  // CSS pixel (the kit's UPSCALE_MIN_DPR), and on such a display the
  // resolution may go above 100% (supersampling, up to two device pixels
  // per CSS pixel): the auto-tuner raises it as far as the GPU has time for,
  // because a dreidel ~100 pixels across stair-steps and sparkles at one
  // sample per screen pixel whatever TAA does (2026-12-04).
  function startRenderer(options) {
    if (settings) return;
    settings = new Settings({
      prefix: STORAGE_PREFIX,
      canvas,
      container: uiLayer,
      options,
      log: loadingLog,
      ui: {
        // Escape that closes a panel is the panel's, not the game's pause.
        escapeStops: true,
        noticeText:
          'Phones and tablets start at a lower resolution, so the game stays smooth. Settings (on the ' +
          'title and pause screens) has the resolution, anti-aliasing and graphics.',
      },
    });
    // The kit's auto-tuner (kit/tune.js): the Settings tell it about
    // resizes, the slider, mode changes and the Auto button; the stats
    // reports feed it (above), resizing only at a quiet moment
    // (canSwapGraphics), the title and results as the menu, the rest as play.
    tuner = new Tuner({
      settings,
      post: (msg) => renderer.postMessage(msg),
      log: (line) => console.info(`[tune] ${line}`),
      // The last resort: Full graphics is still too slow with everything at
      // its floor. Only when the player chose no graphics themselves;
      // switched live at the next quiet moment (see the stats reports above).
      onStruggling: (figures) => {
        if (graphics.lite || graphics.source !== 'default') return;
        loadingLog(`graphics: switching to Lite (${JSON.stringify(figures)})`);
        pendingLite = true;
      },
      onAdvice: (advice) => {
        // Not over a choice the user already kept at this value.
        if (storageGet(STORAGE_PREFIX + KEEP_KEY) === String(Math.round(advice.scale * 100))) return;
        pendingAdvice = advice;
      },
    });
    size = settings.backing();
    canvas.width = size.width;
    canvas.height = size.height;
    const offscreen = canvas.transferControlToOffscreen();
    const { width, height } = size;
    renderer.postMessage(
      { type: 'init', canvas: offscreen, baseUrl, width, height, aa: settings.aa(), lite: graphics.lite, hide: devHide, mat: devMat },
      [offscreen],
    );
    // An app that was ready first gets the size now (see spawnApp).
    app?.bridge?.setCanvasSize(size.width, size.height);
    settings.start({
      // A new backing-store size: the window was resized, the resolution
      // setting changed, or the auto-tuner moved it. The renderer owns the
      // canvas now, so it resizes it; the app gets the size for its aspect
      // ratio.
      onResize(next) {
        if (next.width === size.width && next.height === size.height) return;
        size = next;
        renderer.postMessage({ type: 'resize', width: size.width, height: size.height });
        app?.bridge?.setCanvasSize(size.width, size.height);
      },
      onAntiAlias(mode) {
        renderer.postMessage({ type: 'anti-alias', mode });
      },
      // Settings → Performance stats: shows and hides the stats panel.
      extraRows: () => [graphicsRow(), statsRow()],
    });
    // The advice is about a saved resolution: moot once it is changed or
    // Auto is pressed in Settings.
    for (const control of document.querySelectorAll('#res-slider, .settings-auto')) {
      control.addEventListener(control.matches('input') ? 'input' : 'click', () => {
        document.getElementById('res-advice')?.remove();
        pendingAdvice = null;
      });
    }
    watchPanels();
  }

  // ── App worker ──
  //
  // `app` is the current worker plus its bridge view (null until `ready`).
  // Replaced wholesale by swapApp().

  let app = null;

  function spawnApp() {
    loadingLog('spawning app worker (C + Box3D)…');
    const entry = { worker: new Worker('app/worker.js', { type: 'module' }), bridge: null };
    app = entry;
    entry.worker.addEventListener('message', (event) => {
      if (app !== entry) return; // from a worker that has since been replaced
      const msg = event.data;
      if (msg?.type === 'ready') {
        try {
          entry.bridge = new Bridge(msg.memory, msg.bridgePtr);
        } catch (err) {
          showError('app', err.message);
          return;
        }
        const threads = entry.bridge.readStats().solverThreads;
        loadingLog(`app ready — Box3D on ${threads} thread${threads === 1 ? '' : 's'}`);
        // Before the renderer's options are in there is no size yet:
        // startRenderer passes it on.
        if (size) entry.bridge.setCanvasSize(size.width, size.height);
        // ?dev&night=N: every run starts on night N (1..8; the app's game_dev_start).
        const devNight = dev ? Number(new URLSearchParams(window.location.search).get('night')) : 0;
        if (Number.isInteger(devNight) && devNight >= 1 && devNight <= 8) entry.bridge.sendDevStart(devNight);
        renderer.postMessage({ type: 'attach', memory: msg.memory, bridgePtr: msg.bridgePtr });
        onAppReady();
      } else if (msg?.type === 'error') {
        showError('app', msg.message);
      }
    });
    entry.worker.addEventListener('error', (event) => {
      if (app !== entry) return;
      showError('app', event.message || 'the worker failed to load (see the console)');
    });
  }

  // Hot swap: replace the app worker with a freshly loaded one (the dev
  // server's reload client calls this after an app rebuild). The renderer
  // keeps showing the last frame, then resets its scene for the new app.
  function swapApp() {
    if (app) {
      app.worker.terminate();
      renderer.postMessage({ type: 'detach' });
    }
    app = null;
    // The new app starts with nothing held or pressed. A key that is still
    // physically down reaches it through the keyboard's auto-repeat.
    heldKeys.clear();
    drag = null;
    // The new app sends no cue until its scene is up: game.js stops
    // whatever would keep sounding.
    onSceneGone(page);
    clearErrors('app');
    spawnApp();
  }

  // ── Panels ──

  // The stats panel is opt-in: Settings → Performance stats. The render worker measures and posts the numbers
  // (the app's and Box3D's too, from the bridge block); this shows them, and
  // tells it which groups are open. Closed, it costs the renderer nothing;
  // open, only the groups expanded in it are measured. The app's group ends
  // with what only the page knows: the game's rows (game.js) and the latest
  // sound cue.
  const about = installAbout();
  const statsButton = document.getElementById('stats-btn');
  const stats = installStats({
    prefix: STORAGE_PREFIX,
    panel: document.getElementById('stats'),
    button: statsButton,
    post: (msg) => renderer.postMessage(msg),
    onHelp: () => about.open('stats'),
    pagePart: 'frame marks + sound cues',
    sectionRows: (id) => (id === 'app' ? appRows() : []),
  });

  // The page's rows of the app's group, as of now.
  function appRows() {
    const bridge = app?.bridge;
    const rows = bridge ? gameStatsRows(bridge.readStats().activePoses) : [];
    rows.push(['last cue', lastCue ? `${lastCue.name} ${lastCue.intensity.toFixed(2)}` : '—']);
    return rows.map(([label, value]) => ({ label, value }));
  }

  // Settings → Performance stats: a checkbox that follows the panel both
  // ways.
  const statsToggle = document.createElement('input');
  // Settings → Graphics: Full (the scene as made) or Lite (renderer/src/scene.rs,
  // apply_lite). The scene is built with it, so a change reloads the page.
  function graphicsRow() {
    const row = document.createElement('div');
    row.className = 'settings-row';
    const label = document.createElement('label');
    label.className = 'settings-label';
    label.htmlFor = 'graphics-select';
    label.textContent = 'Graphics';
    const select = document.createElement('select');
    Object.assign(select, { className: 'settings-select', id: 'graphics-select' });
    select.setAttribute('aria-label', 'graphics');
    for (const [value, text, title] of [
      ['full', 'Full', 'Shadows, reflections, depth of field'],
      ['lite', 'Lite', 'No shadows, reflections or depth of field: for weak GPUs (bloom stays)'],
    ]) {
      const option = document.createElement('option');
      Object.assign(option, { value, textContent: text, title });
      select.append(option);
    }
    select.value = graphics.lite ? 'lite' : 'full';
    select.title = 'Changing it reloads the page';
    select.addEventListener('change', () => {
      storageSet(STORAGE_PREFIX + GRAPHICS_KEY, select.value);
      // Keep the rest of the query (?dev and the like), not a ?lite or ?full.
      const url = new URL(location.href);
      url.searchParams.delete('lite');
      url.searchParams.delete('full');
      location.replace(url.href);
    });
    row.append(label, select);
    return row;
  }

  function statsRow() {
    const row = document.createElement('div');
    row.className = 'settings-row';
    const label = document.createElement('label');
    label.className = 'settings-label';
    label.htmlFor = 'stats-toggle';
    label.textContent = 'Performance stats';
    Object.assign(statsToggle, { className: 'settings-check', id: 'stats-toggle', type: 'checkbox' });
    statsToggle.setAttribute('aria-label', 'performance stats');
    statsToggle.checked = stats.isOpen();
    statsToggle.addEventListener('change', () => stats.setOpen(statsToggle.checked));
    row.append(label, statsToggle);
    return row;
  }
  // After the kit's own listener: the panel has already changed.
  statsButton.addEventListener('click', () => {
    statsToggle.checked = stats.isOpen();
  });

  // Only About comes back under ?dev: the stats panel is Settings → Performance
  // stats, and a Stats button in the corner sat on top of the game's lives.
  document.getElementById('stats-btn').hidden = true;
  document.getElementById('about-btn').hidden = !dev;

  // While a panel is open the menus behind it take neither focus nor clicks.
  // (The Settings overlays are the kit's, built once its options are in.)
  function watchPanels() {
    const panels = [...document.querySelectorAll('.settings-overlay, .about-overlay')];
    let panelOpen = false;
    const panelWatch = new MutationObserver(() => {
      const open = panels.find((panel) => !panel.hidden);
      document.querySelector('.dd')?.toggleAttribute('inert', !!open);
      if (open && !panelOpen) open.querySelector('select, input, button')?.focus();
      if (!open && panelOpen) document.activeElement?.blur?.();
      panelOpen = !!open;
    });
    for (const panel of panels) panelWatch.observe(panel, { attributes: true, attributeFilter: ['hidden'] });
  }

  // ── The game's page ──

  installGame({
    showCue: page.showCue,
    tap(key) {
      app?.bridge?.sendKey(key, true);
      app?.bridge?.sendKey(key, false);
    },
    hold(key, down) {
      app?.bridge?.sendKey(key, down);
    },
    // A touch screen's stick: x right, y up, length at most 1 (0, 0: let go).
    stick(x, y) {
      app?.bridge?.sendStick(x, y);
    },
    openSettings: () => settings?.open(),
  });

  // ── Keyboard ──
  //
  // The page only reports which of game.js's KEY_CODES go down and up
  // (records on the dom → app ring); what they do is decided in the game.

  // The keys the current app has been told are down.
  const heldKeys = new Set();

  // Take the keyboard from the start, so W/A/S/D work without a click first.
  // In an iframe the browser ignores this without a user gesture: then the
  // page around it has to focus the frame (awsm.fun does, once it loads), or
  // the first press on the canvas takes the keyboard (see pointerdown).
  window.focus();

  window.addEventListener('keydown', (event) => {
    if (event.ctrlKey || event.metaKey || event.altKey) return; // leave shortcuts alone
    const key = KEY_CODES[event.code];
    if (key === undefined) return;
    // A button reached with the keyboard keeps the keys that press it. (One
    // that was clicked does not: `:focus-visible` is the browser's own test
    // for "focused from the keyboard", so the mouse never takes these keys
    // away from the game.)
    if (pressesFocusedControl(event)) return;
    // With a panel open, the keys are the panel's.
    if (document.querySelector('.settings-overlay:not([hidden]), .about-overlay:not([hidden])')) return;
    event.preventDefault(); // no page scrolling on Space / arrows
    // A held key repeats its keydown; only the first one is news. While no
    // app is listening nothing is remembered, so a key held through loading
    // is still reported (by its next repeat) once the app is up.
    const bridge = app?.bridge;
    // Nothing queues up behind the loading screen: the title has the rules.
    if (!bridge || !shown || heldKeys.has(key)) return;
    heldKeys.add(key);
    bridge.setKeyHeld(key, true);
    bridge.sendKey(key, true);
  });

  window.addEventListener('keyup', (event) => {
    // macOS sends no keyup for a key released while Cmd is down.
    if (event.key === 'Meta') releaseAllKeys();
    const key = KEY_CODES[event.code];
    if (key === undefined || !heldKeys.has(key)) return;
    heldKeys.delete(key);
    app?.bridge?.setKeyHeld(key, false);
    app?.bridge?.sendKey(key, false);
  });

  // Keys released while the page is not focused never send keyup.
  function releaseAllKeys() {
    for (const key of heldKeys) {
      app?.bridge?.setKeyHeld(key, false);
      app?.bridge?.sendKey(key, false);
    }
    heldKeys.clear();
  }
  // Losing the page pauses a round (the brief's rule).
  function away() {
    releaseAllKeys();
    onAway(); // now: a hidden page gets no frames, so no cue would come
    app?.bridge?.sendKey(KEY.AWAY, true);
    app?.bridge?.sendKey(KEY.AWAY, false);
  }
  window.addEventListener('blur', away);
  document.addEventListener('visibilitychange', () => {
    if (document.hidden) away();
  });

  // Leaving the page (a link, the back button) can keep it in the browser's
  // back/forward cache instead of unloading it, and its workers go on running
  // there: the renderer keeps drawing frames nobody sees, on the GPU the next
  // page needs. A page put in that cache stops its workers, and one brought
  // back from it starts again from the top.
  window.addEventListener('pagehide', (event) => {
    if (!event.persisted) return;
    renderer.terminate();
    app?.worker.terminate();
  });
  window.addEventListener('pageshow', (event) => {
    if (event.persisted) window.location.reload();
  });

  // ── Pointer ──
  //
  // The page only reports what happened, with what kind of device and
  // when. What it means (in the demo: a click that drops a ball, a
  // right-button drag that orbits, a touch swipe that throws) is decided in
  // the game. Pointer
  // capture keeps a drag going when it leaves the canvas.

  let drag = null; // { id, x, y } of the pressed pointer, in CSS pixels

  // Client (CSS pixel) coordinates → normalized device coordinates: x right,
  // y up, both -1..1 across the canvas.
  function pointerKind(event) {
    if (event.pointerType === 'touch') return POINTER.TOUCH;
    if (event.pointerType === 'pen') return POINTER.PEN;
    return POINTER.MOUSE;
  }

  function toNdc(clientX, clientY) {
    const rect = canvas.getBoundingClientRect();
    const x = ((clientX - rect.left) / rect.width) * 2 - 1;
    const y = 1 - ((clientY - rect.top) / rect.height) * 2;
    return [x, y];
  }

  canvas.addEventListener('pointerdown', (event) => {
    if (!event.isPrimary || drag) return; // one pointer at a time
    event.preventDefault();
    // Cancelling the press also cancels the focus change it would bring, so
    // focus is taken by hand. That matters inside an iframe (the awsm.fun
    // gallery shows the page in one): until the frame has focus, the
    // keyboard goes to the page around it.
    canvas.focus({ preventScroll: true });
    // Capture can only fail for a pointer the browser does not know (events
    // made by a test script); the press itself still counts.
    try {
      canvas.setPointerCapture(event.pointerId);
    } catch {}
    drag = { id: event.pointerId, x: event.clientX, y: event.clientY };
    const [x, y] = toNdc(event.clientX, event.clientY);
    app?.bridge?.setPointer(x, y, event.buttons);
    app?.bridge?.sendPointerDown(event.button, x, y, pointerKind(event), event.timeStamp);
  });

  canvas.addEventListener('pointermove', (event) => {
    if (!event.isPrimary) return;
    const [x, y] = toNdc(event.clientX, event.clientY);
    app?.bridge?.setPointer(x, y, event.buttons);
    // Movement events only while pressed: hovering needs no events (the
    // position above is enough), and it keeps the ring quiet.
    if (drag && event.pointerId === drag.id) {
      const dx = event.clientX - drag.x;
      const dy = event.clientY - drag.y;
      drag.x = event.clientX;
      drag.y = event.clientY;
      app?.bridge?.sendPointerMove(dx, dy, x, y, event.buttons, pointerKind(event), event.timeStamp);
    }
  });

  // A press ends with pointerup, or with pointercancel when the browser takes
  // the pointer away (a touch that became a scroll, a system gesture). The app
  // is told either way, so it never waits for a release that will not come. A
  // cancelled event carries no usable button or position: it is reported with
  // BUTTON_CANCELLED at the last place the pointer was seen.
  function endPress(event) {
    if (!drag || event.pointerId !== drag.id) return;
    const cancelled = event.type === 'pointercancel';
    const [x, y] = cancelled ? toNdc(drag.x, drag.y) : toNdc(event.clientX, event.clientY);
    drag = null;
    app?.bridge?.setPointer(x, y, cancelled ? 0 : event.buttons);
    app?.bridge?.sendPointerUp(
      cancelled ? BUTTON_CANCELLED : event.button,
      x,
      y,
      pointerKind(event),
      event.timeStamp,
    );
  }
  canvas.addEventListener('pointerup', endPress);
  canvas.addEventListener('pointercancel', endPress);

  canvas.addEventListener(
    'wheel',
    (event) => {
      event.preventDefault(); // zoom the scene, not the page
      let dy = event.deltaY;
      if (event.deltaMode === WheelEvent.DOM_DELTA_LINE) dy *= 16;
      else if (event.deltaMode === WheelEvent.DOM_DELTA_PAGE) dy *= canvas.clientHeight;
      app?.bridge?.sendWheel(dy);
    },
    { passive: false },
  );

  canvas.addEventListener('contextmenu', (event) => event.preventDefault());

  // ── Per frame: the frame mark, then cues ──

  function frame(timestamp) {
    const start = performance.now();
    const bridge = app?.bridge;
    if (bridge) {
      // Close this frame's input (if it had any). The browser delivers a
      // frame's input events before its animation frame callbacks, so
      // everything sent so far belongs to this frame or an earlier one. The
      // app applies input one page frame per burst by these marks, so that
      // each frame it draws carries exactly one frame of input
      // (BRIDGE_EV_FRAME_MARK in bridge.h).
      bridge.markFrame(frameClockUs(timestamp));
      // This is how the game tells the page something happened; game.js's
      // onGameCue decides what the page does about it.
      page.frame += 1;
      bridge.drain((record) => {
        if (record.type !== RECORD.CUE) return; // a record type this page does not know
        onGameCue(record, page);
      });
    }
    onFrame(timestamp);
    // For the stats panel: what this thread spends per frame.
    stats.pageFrame(performance.now() - start);
    requestAnimationFrame(frame);
  }
  requestAnimationFrame(frame);

  // ── Go ──

  window.__awsm = {
    swapApp,
    // The render worker, for dev messages from the console ({type: 'taa-debug', view}).
    renderer,
    // The latest stats report (GPU ms, fps): for measuring from the console.
    get report() {
      return lastReport;
    },
    get bridge() {
      return app?.bridge ?? null;
    },
    // The kit's Settings (scale(), isUserScale(), tuneView(), useAuto()).
    get settings() {
      return settings;
    },
    // As if the tuner had given up on Full graphics: the live switch to
    // Lite and its notice, at the next quiet moment (a test of that path).
    struggle() {
      pendingLite = !graphics.lite;
      return pendingLite;
    },
  };
  spawnApp();
  setStatus('loading scene…');
}

// Enter or Space on a control that has the keyboard's focus: the browser's
// to handle (it presses the control), not the game's.
function pressesFocusedControl(event) {
  const pressing = event.code === 'Enter' || event.code === 'NumpadEnter' || event.code === 'Space';
  return (
    pressing &&
    event.target instanceof Element &&
    event.target.matches('button:focus-visible, select:focus-visible, a[href]:focus-visible')
  );
}

// The latest stats report from the render worker (window.__awsm.report).
let lastReport = null;

// The latest cue game.js showed, for the stats panel: { name, intensity }.
let lastCue = null;

try {
  main();
} catch (err) {
  showError('page', err instanceof Error ? err.stack || err.message : String(err));
}
