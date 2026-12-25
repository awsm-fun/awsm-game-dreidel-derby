// YOUR GAME: start here
//
// game.js — Dreidel Derby's side of the page: the keys, the state the cues
// add up to, and what each event looks and sounds like. The drawing is
// dom/game/hud.js, the impacts dom/game/audio.js (in the world, around the
// camera) and the rest of the sound dom/game/sfx.js; the runtime
// (dom/runtime/main.js) owns the canvas, the workers and the input plumbing.
//
// The game itself is in C (app/src/game/). It reaches the page as cues
// (GAME_CUE_* in app/src/game/game.h; change the table below with it):
//
//   HUD      value = score,        where = (night, lives, letter bits)
//   HUD2     value = phase,        where = (phase timer, miracle left, ram ready 0..1)
//   HUD3     value = paused,       where = (knockouts, miracles, bosses beaten)
//   HUD4     value = rivals left,  where = (rivals this night, combo ×, combo time left 0..1)
//   HUD5     value = charge 0..1 (1..2 held at full, toward a fizzle) or -1,
//            where = (boss on the board: its type, or -1; best combo, camera)
//   TRACK    value = slot (0 you, 1..15 rivals, bosses, minis), where = (screen x, screen y,
//            flags + 4096 × type), then game.h TRACK_WORDS (world x, z, velocity x, z, size,
//            spin rad/s, along and lat m/s², skid·press·wobble packed)
//   events   value = …,            where = (screen x, screen y, extra), then for the sound
//            (world x, y, z, SOUND_* flags + slot << 8, size, the other's size); a CLASH
//            then the closing speed m/s, the winner's and the loser's slots
//   LISTENER value = camera mode,  where = the camera's eye, then the point it looks at
//
// The keys reach the app as they go down and up (runtime/main.js), so the
// ram's hold-to-charge, release-to-ram needs nothing here.

import { KEY } from './runtime/bridge.js';
import { fullscreenAvailable, installFullscreen, isFullscreen, toggleFullscreen } from './runtime/kit/fullscreen.js';
import { BOSS_HINTS, Hud, MAX_LIVES, MAX_TRACKS, PHASE, TRACK, TYPE_BOSS, typeName } from './game/hud.js';
import { IMPACT, KNOCK, KNOCK_FLAG, SOUND, SOUND_SLOT_SHIFT, WorldSound } from './game/audio.js';
import { KEY_CODES } from './game/keys.js';
import {
  ACTIVE_PHASES,
  isAppleTouchWebKit,
  isPhoneScreen,
  keyEntersPlay,
  playControls,
  playFullscreen,
  rotateOffer,
} from './game/play-fullscreen.js';
import { Sfx } from './game/sfx.js';
import { TouchControls } from './game/touch.js';

export const GAME_NAME = 'Dreidel Derby';

// localStorage keys start with this (shared origin with other projects).
export const STORAGE_PREFIX = 'dreidel_derby_';

// The game keys (game/keys.js), for runtime/main.js too.
export { KEY_CODES };
// ?dev: N skips to tonight's boss; again, it clears the night on the spot.
const DEV = new URLSearchParams(location.search).has('dev');
if (DEV) KEY_CODES.KeyN = KEY.SKIP;

const MOVE_KEYS = new Set([KEY.W, KEY.A, KEY.S, KEY.D, KEY.UP, KEY.DOWN, KEY.LEFT, KEY.RIGHT]);

const CUE = {
  CLASH: 1,
  EDGE: 2,
  LAND: 3,
  LIFE: 4,
  RESPAWN: 5,
  COIN: 6,
  LETTER: 7,
  MIRACLE: 8,
  DASH: 9,
  KO: 10,
  HUD: 11,
  HUD2: 12,
  HUD3: 13,
  TRACK: 14,
  LANE: 15,
  TELEGRAPH: 16,
  STEAL: 17,
  NOT_READY: 18,
  MIRACLE_END: 19,
  HUD4: 20,
  HUD5: 21,
  KO_INFO: 22, // right before its KO
  NIGHT: 23,
  CHARGE: 24,
  BUMPER: 25,
  SPLIT: 26,
  DODGE: 27,
  SHOVE: 28,
  COMBO: 29,
  POT: 30,
  CUTIN: 31,
  SLINGSHOT: 32,
  CANDLE: 33,
  AIM: 34,
  BOSS: 35,
  LISTENER: 36,
  SHIELD: 37,
};
// SHIELD's other word (SHIELD_* in game.h): why the ram could not land.
const SHIELD = { LANDED: 1, HAULED: 2 };
// One SHIELD label per protected dreidel this often at most: mashing the ram
// key into one must not stack them.
const SHIELD_POP_MS = 1000;
// BOSS's value (BOSS_CUE_* in game.h); its extra is the boss's type.
const BOSS_CUE = {
  INTRO: 0,
  LAND: 1,
  DOWN: 2,
  CLANG: 3,
  HATCH: 4,
  SPIN_UP: 5,
  BLAST: 6,
  STOPPED: 7,
  DODGE: 8,
  ANGRY: 9,
  PHASE: 10,
  TEETER: 11,
};
// GAME's CAMERA_*: what C cycles through, and what changes with it (the
// second word on a touch screen).
const CAMERA_NAMES = [
  ['OVERVIEW', 'right-drag to turn · wheel to zoom', 'the whole board'],
  ['CLOSE', 'following you · right-drag to turn', 'following you'],
  ['CHASE CAM', 'W is forward', 'up is forward'],
  ['DREIDEL’S-EYE', 'W is forward', 'up is forward'],
];

// Touch mode: the on-screen controls (dom/game/touch.js) and the words for
// them. On from the start on a phone or tablet, or with ?touch; a touch on
// the screen turns it on and a game key on the keyboard turns it off, so a
// laptop with a touch screen gets whichever it is used with.
const COARSE = matchMedia('(pointer: coarse)').matches && !matchMedia('(any-pointer: fine)').matches;
const FORCE_TOUCH = new URLSearchParams(location.search).has('touch');
// A phone held upright: the board and the band above it need the width.
const UPRIGHT = matchMedia('(orientation: portrait) and (max-width: 600px)');
const CUE_NAMES = Object.fromEntries(Object.entries(CUE).map(([name, id]) => [id, name]));
const QUIET_CUES = new Set([CUE.HUD, CUE.HUD2, CUE.HUD3, CUE.HUD4, CUE.HUD5, CUE.TRACK, CUE.AIM, CUE.KO_INFO, CUE.LISTENER]);

const HIT = { BUMP: 0, LANDED: 1, TAKEN: 2, RIVALS: 3 };
const NIGHT_KIND = { INTRO: 0, CLEARED: 1, GAME_OVER: 2, VICTORY: 3 };

// KO_INFO's value: the bonuses a knockout came with, in the order the pop
// lists them (after the combo).
const KO_FLAG = { CAROM: 1, POT: 2, BAITED: 4, MIRACLE: 8, BANK: 16, LAST: 32, PERFECT: 64 };
const KO_BONUSES = [
  [KO_FLAG.PERFECT, 'PERFECT'],
  [KO_FLAG.CAROM, 'CAROM'],
  [KO_FLAG.POT, 'INTO THE POT'],
  [KO_FLAG.BAITED, 'BAITED'],
  [KO_FLAG.BANK, 'BANK SHOT'],
  [KO_FLAG.MIRACLE, 'MIRACLE ×2'],
];

// A rival type met for the first time keeps its name up this long.
const MEET_SECONDS = 4;
// How long the results wait for the game to say whether it was a victory.
const ENDING_WAIT_MS = 200;

// ── Storage ────────────────────────────────────────────────────────────────
// Optional: blocked storage only means nothing is remembered.

function load(key) {
  try {
    return localStorage.getItem(STORAGE_PREFIX + key);
  } catch {
    return null;
  }
}

function save(key, value) {
  try {
    localStorage.setItem(STORAGE_PREFIX + key, String(value));
  } catch {}
}

// ── State ──────────────────────────────────────────────────────────────────

const state = {
  up: false, // the scene is on screen
  phase: PHASE.TITLE,
  paused: false,
  score: 0,
  shownScore: 0,
  best: Number.parseInt(load('best') ?? '0', 10) || 0,
  bestNight: Number.parseInt(load('best_night') ?? '0', 10) || 0,
  night: 1,
  timer: 0,
  lives: MAX_LIVES,
  bits: 0,
  miracle: 0,
  ram: 1,
  charge: -1, // 0..1 while the ram is held, else -1
  rivalsLeft: 0,
  rivalsTotal: 0,
  combo: 1,
  comboLeft: 0,
  bestCombo: 1,
  camera: 0, // CAMERA_NAMES: 0 overview, 1 close, 2 chase, 3 dreidel's-eye
  touch: COARSE || FORCE_TOUCH, // the on-screen controls are up
  // Your ram's aim while it charges (GAME_CUE_AIM): from your dreidel's
  // centre to where the ram would carry, NDC; `assisted`: a rival pulled it.
  aim: { shown: false, x1: 0, y1: 0, x2: 0, y2: 0, assisted: false },
  mouseDown: false, // the left button is down on the board (a mouse ram)
  pot: { shown: false, x: 0, y: 0 },
  boss: -1, // the type of the boss on the board, or -1
  cutin: false,
  muted: load('muted') === '1',
  knockouts: 0,
  miracles: 0,
  bosses: 0,
  // For the results' tip.
  selfFalls: 0,
  knockedOff: 0,
  potKnockouts: 0,
  perfects: 0,
  // Seconds of unpaused play: this night, and this run.
  nightClock: 0,
  playClock: 0,
  meeting: new Map(), // rival type → playClock when first met
  ending: null, // 'victory' or 'over', from the NIGHT cue
  won: false, // all eight nights, this run
  result: null, // { record, nightRecord } once the results are up
  tracks: Array.from({ length: MAX_TRACKS }, () => ({ x: 0, y: 0, flags: 0, type: 0 })),
};

let page;
let hud;
let sfx;
let world; // audio.js: the impacts and the spin, in the world
let touch;
let overAt = null; // when the phase became OVER, until the results are up
let lastCount = null;
let lastFrame = null;
let gpuGone = false; // the GPU device was lost: the page is reloading (onGpuLost)
let lastRammedAt = -Infinity;
let lastShovedAt = -Infinity;
let chargeStoppedAt = -Infinity;
let bedsDirty = false;
let bedsFrame = 0;
// audio/src/sound.rs: slot, x, y, z, vx, vz, spin (rad/s), size, mine,
// along, lat (m/s²), skid, wobble.
const BED_STRIDE = 14;
const beds = new Float32Array(16 * BED_STRIDE);
let koInfo = null; // the next KO's details
let bossDownAt = -Infinity; // the night's cleared banner says so
const shieldPopAt = new Map(); // slot → when its last SHIELD label went up
const learned = new Set((load('learned') ?? '').split(',').filter(Boolean));

function learn(id) {
  if (learned.has(id)) return;
  learned.add(id);
  save('learned', [...learned].join(','));
}

// Every gesture: browsers allow sound only after one. The world sound starts
// on sfx.js's context once that exists.
function unlockSound() {
  if (gpuGone) return; // the page is about to reload: it stays quiet (onGpuLost)
  sfx.unlock();
  world.attach(sfx.context, sfx.bus);
}

function setMuted(muted) {
  state.muted = muted;
  save('muted', muted ? '1' : '0');
  sfx.setMuted(muted);
  hud.setMuted(muted);
}

// ── What the runtime calls ─────────────────────────────────────────────────

// Once, before the workers are up. `api`: tap(key), hold(key, down),
// openSettings(), plus what the cue handler gets.
export function installGame(api) {
  if (DEV) window.dreidelState = state; // to look at from the console
  page = api;
  sfx = new Sfx(state.muted);
  world = new WorldSound(new URL('./', document.baseURI).href, { hrtf: !COARSE });
  if (DEV) {
    window.dreidelSound = world; // dreidelSound.stats() in the console
    window.dreidelSfx = sfx;
  }
  hud = new Hud(
    {
      start: () => controls.start(),
      resume: () => controls.resume(),
      // From the results or from pause: a new run, into play either way.
      restart: () => controls.restart(),
      // The phone's "turn sideways" screen, where it offers to rotate.
      rotate: () => rotate?.tap(),
      quit: () => page.tap(KEY.QUIT),
      toggleSound: () => setMuted(!state.muted),
      settings: () => page.openSettings(),
      peek: () => hud.setPeek(true),
      // The gear: from a round, pause it first (Settings closes onto pause).
      settingsAnywhere() {
        if (ACTIVE_PHASES.has(state.phase) && !state.paused) controls.pause();
        page.openSettings();
      },
      learn,
    },
    learned,
  );
  if (DEV) window.dreidelHud = hud; // pop-ups and banners, to try from the console
  hud.setMuted(state.muted);
  touch = new TouchControls(hud.touchLayer, {
    stick: (x, y) => page.stick(x, y),
    ram: (down) => page.hold(KEY.SPACE, down),
    pause: () => controls.pause(),
    camera: () => page.tap(KEY.CAMERA),
    moved() {
      const inRound = state.phase === PHASE.PLAYING || state.phase === PHASE.COUNTDOWN;
      if (inRound && !state.paused) learn('move');
    },
  });
  setTouch(state.touch);

  window.addEventListener(
    'pointerdown',
    (event) => {
      unlockSound();
      if (event.pointerType === 'touch') setTouch(true);
    },
    { capture: true },
  );
  // iOS lets sound start on the end of a touch more readily than its start.
  window.addEventListener('pointerup', unlockSound, { capture: true });
  // A mouse ram: while it charges, its aim arrow is the pointer (see onFrame).
  const canvas = document.getElementById('view');
  canvas.addEventListener('pointerdown', (event) => {
    if (event.pointerType === 'mouse' && event.button === 0) state.mouseDown = true;
  });
  for (const type of ['pointerup', 'pointercancel']) {
    canvas.addEventListener(type, () => {
      state.mouseDown = false;
    });
  }
  // Turned upright mid-round: paused (play-fullscreen.js playControls).
  UPRIGHT.addEventListener('change', () => controls.uprightChanged(UPRIGHT.matches));
  window.addEventListener(
    'keydown',
    (event) => {
      unlockSound();
      if (event.repeat || event.ctrlKey || event.metaKey || event.altKey) return;
      if (event.code in KEY_CODES && !FORCE_TOUCH) setTouch(false);
      if (event.code === 'KeyM') setMuted(!state.muted);
      // The keys that start, go on or resume (game.c) take the page
      // fullscreen too, as the buttons do (play-fullscreen.js). Only when the
      // game gets the key (runtime/main.js): not with a panel open, and not
      // Space or Enter pressing a focused button (that button's click acts).
      if (keyReachesGame(event) && keyEntersPlay(event.code, state)) enterFullscreen();
      if (event.code === 'KeyH' && state.paused) hud.setPeek(!hud.peeking);
      const inRound = state.phase === PHASE.PLAYING || state.phase === PHASE.COUNTDOWN;
      if (inRound && !state.paused && MOVE_KEYS.has(KEY_CODES[event.code])) learn('move');
    },
    { capture: true },
  );
  matchMedia('(prefers-reduced-motion: reduce)').addEventListener('change', sendCalm);

  // The "turn your phone sideways" screen offers to rotate where a tap can
  // (fullscreen, then the landscape lock): play-fullscreen.js rotateOffer.
  rotate = rotateOffer({
    eligible:
      AUTO_FULLSCREEN &&
      typeof window.screen.orientation?.lock === 'function' &&
      isPhoneScreen(window.screen),
    refusedBefore: sessionFlag(ROTATE_REFUSED_KEY),
    // Already fullscreen (a run went fullscreen, then the phone was turned
    // upright): the lock alone, in this tap.
    request: () => {
      if (!isFullscreen()) return toggleFullscreen();
      lockLandscape();
      return Promise.resolve();
    },
    active: isFullscreen,
    exit: () => {
      if (isFullscreen()) toggleFullscreen();
    },
    remember: () => sessionFlag(ROTATE_REFUSED_KEY, true),
    render: (mode) => hud.setRotate(mode),
  });

  // The bottom-right button and F, and every way into or out of fullscreen.
  // Leaving it may pause a round (playControls.fullscreenChanged). Entering
  // it, on a phone, locks the screen to landscape, the only way the game is
  // played there (the lock goes with fullscreen); leaving it lets go.
  installFullscreen({
    button: hud.fullscreenButton,
    onChange(active, { byPage }) {
      hud.setFullscreen(active);
      enterFullscreen.settled();
      if (active) {
        lockLandscape();
      } else {
        rotate.left();
        try {
          window.screen.orientation?.unlock?.();
        } catch {
          // nothing was locked
        }
      }
      controls.fullscreenChanged(active, { byPage });
    },
  });
  // A request the browser refused (no gesture, an iPad's own rules): the
  // next press may ask again at once.
  document.addEventListener('fullscreenerror', () => enterFullscreen.settled());
}

// Locks a phone's screen to landscape (on entering fullscreen) and tells the
// rotate offer how it went. Elsewhere, or without the API, nothing: turning a
// phone upright pauses instead (UPRIGHT).
function lockLandscape() {
  if (!isPhoneScreen(window.screen)) return;
  let locking;
  try {
    locking = window.screen.orientation?.lock?.('landscape');
  } catch {
    locking = null;
  }
  if (!locking || typeof locking.then !== 'function') {
    rotate?.locked(false);
    return;
  }
  locking.then(
    () => rotate?.locked(true),
    () => rotate?.locked(false),
  );
}

// A flag for this tab's session (sessionStorage; without it, never set).
const ROTATE_REFUSED_KEY = `${STORAGE_PREFIX}rotate_refused`;
function sessionFlag(key, value) {
  try {
    if (value === undefined) return sessionStorage.getItem(key) === '1';
    sessionStorage.setItem(key, '1');
  } catch {
    // storage blocked
  }
  return false;
}

// Starting, going on or resuming takes the page fullscreen (2026-12-04, the
// player's ask): from the buttons (start, resume, restart) and the keys that
// do the same (keyEntersPlay), in the press itself, the only moment the
// browser allows it. Leaving it (the button, F, Escape) holds until the next
// time. Nothing where the page cannot go fullscreen (an iPhone, an iframe
// without the permission), nor on an iPad (isAppleTouchWebKit: its browser
// leaves fullscreen by itself, and each exit would pause the round); the
// Fullscreen button works everywhere it can.
const AUTO_FULLSCREEN = fullscreenAvailable() && !isAppleTouchWebKit(window.navigator);
const enterFullscreen = playFullscreen({
  available: () => AUTO_FULLSCREEN,
  active: isFullscreen,
  request: toggleFullscreen,
});
// The page's side of the round (play-fullscreen.js): pause, resume, start,
// restart, and what leaving fullscreen or turning a phone upright does.
const controls = playControls({ tap: (key) => page.tap(key), state, enter: enterFullscreen });
let rotate = null; // the "turn sideways" screen's offer (installGame)

// Whether a key press reaches the game (runtime/main.js's keydown): not while
// a Settings or About panel is open, and not Space or Enter on a button that
// has the keyboard's focus (the browser presses that button instead).
function keyReachesGame(event) {
  if (document.querySelector('.settings-overlay:not([hidden]), .about-overlay:not([hidden])')) return false;
  const pressing = event.code === 'Enter' || event.code === 'NumpadEnter' || event.code === 'Space';
  const target = event.target;
  return !(pressing && target instanceof Element && target.matches('button:focus-visible, select:focus-visible, a[href]:focus-visible'));
}

function setTouch(on) {
  if (!on) touch?.release();
  state.touch = on;
  hud.setTouch(on);
}

// Reduced motion: the game also leaves out its cut-ins.
function sendCalm() {
  page.hold(KEY.CALM, matchMedia('(prefers-reduced-motion: reduce)').matches);
}

// An app worker is running (at start, and after a hot swap).
export function onAppReady() {
  sendCalm();
}

// The page lost focus or was hidden.
export function onAway() {
  touch?.release();
  sfx?.endMiracle();
  stopChargeSound();
  sfx?.suspend();
}

// The GPU device was lost (runtime/main.js gpuLost): nothing more will be
// drawn and the page is about to reload. The sound stops now and stays
// stopped; a record the run had already set is kept. Returns whether a run
// was under way (it cannot be kept: the reload starts afresh).
export function onGpuLost() {
  gpuGone = true;
  onAway();
  if (!hud) return false;
  const inRun = state.phase === PHASE.PLAYING || state.phase === PHASE.COUNTDOWN || state.phase === PHASE.CLEARED;
  if (inRun) keepRecords();
  return inRun;
}

export function onSceneShown() {
  state.up = true;
  // The world sound loads now, not during start-up (audio.js load): the
  // title does not need it. If a gesture has already made the AudioContext,
  // it starts at once; otherwise on the first gesture (unlockSound).
  world?.load().then(() => {
    if (!gpuGone && sfx?.context) world.attach(sfx.context, sfx.bus);
  });
}

export function onSceneGone() {
  state.up = false;
  state.cutin = false;
  sfx?.endMiracle();
  stopChargeSound();
  hud?.clearMessages();
}

// A good moment to change the resolution upward (it costs a hitch).
export function canRetune() {
  return state.phase === PHASE.TITLE || state.phase === PHASE.OVER;
}

// A good moment for a short freeze (the switch to Lite graphics rebuilds some
// pipelines): not while the player is steering. Between nights (the
// chanukiah interlude) and paused count, as well as the title and results.
export function canSwapGraphics() {
  return canRetune() || state.phase === PHASE.CLEARED || state.paused;
}

export function onFrame(now) {
  if (!hud) return;
  const seconds = lastFrame === null ? 0 : Math.min(0.1, (now - lastFrame) / 1000);
  lastFrame = now;
  if (state.phase === PHASE.PLAYING && !state.paused) {
    state.nightClock += seconds;
    state.playClock += seconds;
  }
  for (const [type, since] of state.meeting) {
    if (state.playClock - since < MEET_SECONDS) continue;
    state.meeting.delete(type);
    learn(`rival${type}`);
  }
  // The score counts up to itself, so a change is seen.
  const gap = state.score - state.shownScore;
  state.shownScore = gap > 0 ? state.shownScore + Math.ceil(gap * 0.22) : state.score;
  // After this frame's other cues (the last of the score may be among them),
  // and once the game has said how it ended: lives at 0 says it too.
  if (overAt !== null && (state.ending || state.lives <= 0 || performance.now() - overAt > ENDING_WAIT_MS)) {
    overAt = null;
    finishRun();
  }
  hud.render(state, now);
  sendBeds();
  // Thumbs off while the controls are away (a pause, the results, a phone
  // turned upright), so nothing stays held behind a menu.
  const live = ACTIVE_PHASES.has(state.phase) && !state.paused;
  const controls = state.touch && live && !UPRIGHT.matches;
  if (controls) touch.render(state);
  else touch.release();
  // A crosshair to aim with, in play with the mouse; none while a mouse ram
  // charges: its aim arrow follows the mouse, and a second pointer beside it
  // read as two arrows.
  const mouseAiming = state.mouseDown && state.charge >= 0 && state.aim.shown;
  const cursor = live && !state.touch ? (mouseAiming ? 'none' : 'crosshair') : '';
  const canvas = document.getElementById('view');
  if (canvas && canvas.style.cursor !== cursor) canvas.style.cursor = cursor;
}

export function gameStatsRows(activePoses) {
  return [['driven nodes', `${activePoses}`]];
}

// ── Phases ─────────────────────────────────────────────────────────────────

// From the title, from the results, or R from pause: night 1 again.
function newRun() {
  hud.newRun();
  state.meeting.clear();
  Object.assign(state, {
    ending: null,
    won: false,
    result: null,
    selfFalls: 0,
    knockedOff: 0,
    potKnockouts: 0,
    perfects: 0,
    playClock: 0,
    nightClock: 0,
  });
  lastRammedAt = -Infinity;
  lastShovedAt = -Infinity;
  koInfo = null;
}

// Saves this run's score and night if they are records (at the run's end, or
// when it cannot go on: onGpuLost).
function keepRecords() {
  // A run started on a later night (?dev&night=N, runtime/main.js) sets no records.
  const night = Number(new URLSearchParams(location.search).get('night'));
  const devStart = DEV && Number.isInteger(night) && night >= 1 && night <= 8;
  const record = !devStart && state.score > state.best;
  const nightRecord = !devStart && state.night > state.bestNight;
  if (record) {
    state.best = state.score;
    save('best', state.best);
  }
  if (nightRecord) {
    state.bestNight = state.night;
    save('best_night', state.bestNight);
  }
  return { record, nightRecord };
}

function finishRun() {
  const victory = state.ending === 'victory';
  const { record, nightRecord } = keepRecords();
  state.result = { record, nightRecord };
  hud.showResults({ ...state, record, nightRecord, victory });
  sfx.endMiracle();
  stopChargeSound();
  if (victory) sfx.victory();
  else sfx.roundOver(record || nightRecord);
}

function setPhase(next) {
  const previous = state.phase;
  if (next === previous) return;
  state.phase = next;
  lastCount = null;
  if (next !== PHASE.PLAYING) {
    stopChargeSound();
  }
  if (next !== PHASE.OVER) {
    overAt = null;
    state.result = null;
  }
  if (next === PHASE.COUNTDOWN) {
    // A run starts from the title, or from game over's results. (From the
    // victory screen it goes on; R there is told by the NIGHT cue's night 1.)
    if (previous === PHASE.TITLE || (previous === PHASE.OVER && !state.won)) newRun();
    state.ending = null;
    sfx.endMiracle();
  } else if (next === PHASE.PLAYING) {
    state.nightClock = 0;
    if (previous === PHASE.COUNTDOWN) {
      sfx.go();
      hud.banner('GO!', '', 'var(--green)');
    }
  } else if (next === PHASE.OVER) {
    overAt = performance.now();
  } else if (next === PHASE.TITLE) {
    state.cutin = false;
    hud.clearMessages();
    sfx.endMiracle();
  }
}

function countSound() {
  if (state.paused || state.phase !== PHASE.COUNTDOWN) return;
  const count = Math.ceil(state.timer);
  if (count > 0 && count !== lastCount) {
    lastCount = count;
    sfx.count();
  }
}

// "+450 / ×3 COMBO · INTO THE POT", from KO_INFO when it came first.
function knockoutPop(points, x, y, info, pan) {
  const parts = [];
  if (info?.multiplier > 1) parts.push(`×${info.multiplier} COMBO`);
  for (const [bit, text] of KO_BONUSES) if ((info?.flags ?? 0) & bit) parts.push(text);
  const special = parts.length > 0;
  sfx.knockout(special, pan);
  hud.pop(x, y, `+${points}`, {
    color: special ? 'var(--gold)' : 'var(--green)',
    big: true,
    detail: parts.join(' · ') || 'KNOCKOUT',
  });
}

// ── Bosses ─────────────────────────────────────────────────────────────────

// `at`: where in the world, `pan` the same for sfx.js; `size` the boss's,
// `other` a clang's strength.
function onBossCue(kind, x, y, type, live, { at, pan, size, other, flags }) {
  if (!live) return;
  const name = typeName(type);
  switch (kind) {
    case BOSS_CUE.INTRO:
      sfx.bossIntro();
      // The Hound Brothers come as a pair: one intro for both.
      hud.banner(`BOSS: ${name}${type === TYPE_BOSS + 6 ? 'S' : ''}`, BOSS_HINTS[type - TYPE_BOSS] ?? '', 'var(--red)', 3.4);
      break;
    case BOSS_CUE.LAND:
      if (!world.knock(flags >> SOUND_SLOT_SHIFT, 6, size, KNOCK.BOARD, at)) sfx.bossLand(pan);
      break;
    case BOSS_CUE.DOWN:
      sfx.bossDown();
      bossDownAt = performance.now();
      hud.banner('BOSS DOWN!', name, 'var(--gold)', 2.4);
      break;
    case BOSS_CUE.CLANG:
      // Your ram on the Golden Giant's armour, `other` how hard (0..1).
      if (!world.knock(0, 3 + 6 * other, 1, KNOCK.ARMOUR, at, { guestSize: size, flags: KNOCK_FLAG.RAMMED | KNOCK_FLAG.GOLDEN })) {
        sfx.clang(pan);
      }
      hud.pop(x, y, 'CLANG!', { color: 'var(--gold)', detail: 'only a PERFECT ram moves it' });
      break;
    case BOSS_CUE.HATCH:
      sfx.hatch(pan);
      break;
    case BOSS_CUE.SPIN_UP:
      sfx.spinUp(pan);
      hud.pop(x, y, 'WHIRLWIND!', { color: 'var(--red)', detail: 'ram it now, or hold on' });
      break;
    case BOSS_CUE.BLAST:
      sfx.blast(pan);
      break;
    case BOSS_CUE.STOPPED:
      sfx.stopped(pan);
      hud.pop(x, y, 'STOPPED IT!', { color: 'var(--green)', detail: 'it is dizzy' });
      break;
    case BOSS_CUE.DODGE:
      sfx.dodge(pan);
      hud.pop(x, y, 'DODGED!', { color: '#bfe8ff', detail: 'now it wobbles: ram it!' });
      break;
    case BOSS_CUE.ANGRY:
      sfx.angry(pan);
      hud.pop(x, y, 'ANGRY!', { color: 'var(--red)', detail: 'faster now' });
      break;
    case BOSS_CUE.PHASE:
      sfx.angry(pan);
      hud.banner(type >= 2 ? 'IT WHIRLS!' : 'IT RAMS!', type >= 2 ? 'ram it while it spins up' : 'sidestep it', 'var(--red)', 1.8);
      break;
    case BOSS_CUE.TEETER:
      if (!world.strike(IMPACT.TEETER, 0.6, at, size, 1, 0, 1)) sfx.teeter(pan);
      hud.pop(x, y, 'TEETERING!', { color: 'var(--gold)', big: true, detail: 'one more ram!' });
      break;
    default:
      break;
  }
}

// ── The dreidels' beds ─────────────────────────────────────────────────────

// Every frame, the dreidels on the board for audio.js's beds: their movement
// (it pans with them, and its timbre follows the forces) and their spin.
// Quiet while paused.
function sendBeds() {
  bedsFrame += 1;
  if (!world?.ready || (!bedsDirty && bedsFrame % 30 !== 0)) return;
  bedsDirty = false;
  const on = !state.paused && state.phase !== PHASE.OVER;
  let n = 0;
  if (on) {
    state.tracks.forEach((t, slot) => {
      if ((t.flags & TRACK.VISIBLE) === 0 || t.vx === undefined) return;
      const o = n * BED_STRIDE;
      beds[o] = slot;
      beds[o + 1] = t.wx;
      beds[o + 2] = 0.1;
      beds[o + 3] = t.wz;
      beds[o + 4] = t.vx;
      beds[o + 5] = t.vz;
      beds[o + 6] = t.spin;
      beds[o + 7] = t.size || 1;
      beds[o + 8] = slot === 0 ? 1 : 0;
      beds[o + 9] = t.along;
      beds[o + 10] = t.lat;
      beds[o + 11] = t.skid;
      beds[o + 12] = t.wobble;
      beds[o + 13] = t.press;
      n += 1;
    });
  }
  world.beds(beds.subarray(0, n * BED_STRIDE));
}

// The charge's sound, stopped (sfx.js's hum and audio.js's alike).
function stopChargeSound() {
  sfx?.stopCharge();
  world?.charge(-1, playerAt());
}

// Where you are, for your charge's sound.
function playerAt() {
  const t = state.tracks[0];
  return t && t.wx !== undefined ? [t.wx, 0.4, t.wz] : null;
}

// ── The sound of a clash ───────────────────────────────────────────────────

// A CLASH cue: the two dreidels' bodies ring (audio.js collide). `size` is
// the winner's, `other` the loser's; the cue's last words are the closing
// speed (m/s) and the winner's and loser's slots. Outside play only yours
// sound, and the title's demo at a rival's level. False if the world sound is
// not up.
function clashSound(record, kind, at, flags, size, other, live) {
  // The title's demo drives your slot too: there, every knock is a rival's.
  if (state.phase === PHASE.TITLE) flags &= ~SOUND.MINE;
  const mine = (flags & SOUND.MINE) !== 0;
  if (!live && !mine && state.phase !== PHASE.TITLE) return true;
  if ((flags & SOUND.ARMORED) !== 0 && (flags & SOUND.BOSS) !== 0 && kind !== HIT.TAKEN) {
    // The Golden Giant: its own CLANG cue (BOSS_CUE.CLANG) voices it.
    return true;
  }
  const v = record.f(11);
  const winner = Math.round(record.f(12));
  const loser = Math.round(record.f(13));
  return world.collide(kind, v, winner, loser, size, other, flags, at);
}

// ── Cues ───────────────────────────────────────────────────────────────────

export function onGameCue(record) {
  const cue = record.u(0);
  const value = record.f(1);
  const x = record.f(2);
  const y = record.f(3);
  const extra = record.f(4);
  // For the sound: where it happened in the world, and how (game.h SOUND_*).
  const at = [record.f(5), record.f(6), record.f(7)];
  const flags = Math.round(record.f(8));
  const size = record.f(9);
  const other = record.f(10);
  const pan = world.pan(at);
  const mine = (flags & SOUND.MINE) !== 0;
  const playing = state.phase === PHASE.PLAYING;
  // The last knockout of a night can land in the slow-motion that follows.
  const live = playing || state.phase === PHASE.CLEARED;

  // The Pot repeats itself so its label can follow it: only a payout is news.
  const quiet = QUIET_CUES.has(cue) || (cue === CUE.POT && extra < 0.5);
  if (!quiet) page.showCue((CUE_NAMES[cue] ?? `cue ${cue}`).toLowerCase(), value);

  switch (cue) {
    case CUE.HUD: {
      const lives = Math.round(y);
      state.score = Math.round(value);
      state.night = Math.max(1, Math.round(x));
      state.lives = lives;
      state.bits = Math.round(extra);
      break;
    }
    case CUE.HUD2:
      state.timer = x;
      state.miracle = y;
      state.ram = extra;
      setPhase(Math.round(value));
      countSound();
      break;
    case CUE.HUD3: {
      const paused = value > 0.5;
      if (paused && !state.paused) {
        sfx.endMiracle();
        stopChargeSound();
      } else if (!paused && state.paused && state.miracle > 0) {
        sfx.resumeMiracle();
      }
      state.paused = paused;
      state.knockouts = Math.round(x);
      state.miracles = Math.round(y);
      state.bosses = Math.round(extra);
      break;
    }
    case CUE.HUD4:
      state.rivalsLeft = Math.round(value);
      state.rivalsTotal = Math.round(x);
      state.combo = Math.max(1, Math.round(y));
      state.comboLeft = extra;
      break;
    case CUE.HUD5:
      state.charge = value;
      state.boss = Math.round(x);
      state.bestCombo = Math.max(1, Math.round(y));
      {
        const camera = Math.round(extra);
        if (camera !== state.camera && state.phase !== PHASE.TITLE) {
          const [name, keys, touched] = CAMERA_NAMES[camera] ?? ['CAMERA', '', ''];
          const detail = state.touch ? touched : keys;
          hud.pop(0, -0.35, name, { color: 'var(--you)', detail });
        }
        state.camera = camera;
      }
      // CHARGE starts and stops the hum; this keeps it in step (its pitch,
      // and a charge held through a pause). A stale level right after a
      // release does not start it again.
      if (value < 0 || !playing || state.paused) {
        stopChargeSound();
      } else if (performance.now() - chargeStoppedAt > 100 && !world.charge(value, playerAt())) {
        if (!sfx.charging) sfx.startCharge();
        sfx.chargeLevel(value);
      }
      break;
    case CUE.TRACK: {
      const track = state.tracks[Math.round(value)];
      if (!track) break;
      const bits = Math.round(extra);
      const flags = bits % 4096;
      const type = Math.floor(bits / 4096);
      // Where it is in the world, how fast it slides and spins: its bed.
      // Where it is on the board and how it moves (game.h TRACK_WORDS): its
      // bed in audio.js follows the forces, not the speed alone.
      const vx = record.f(7);
      const vz = record.f(8);
      const sw = record.f(13);
      Object.assign(track, {
        x,
        y,
        flags,
        type,
        wx: record.f(5),
        wz: record.f(6),
        vx,
        vz,
        speed: Math.hypot(vx, vz),
        size: record.f(9),
        spin: record.f(10),
        along: record.f(11),
        lat: record.f(12),
        // round(skid·63)·4096 + round(press·63)·64 + round(wobble·63)
        skid: Math.floor(sw / 4096) / 63,
        press: Math.floor((sw % 4096) / 64) / 63,
        wobble: (sw % 64) / 63,
      });
      bedsDirty = true;
      // The first sight of a type, ever: its name stays up a while.
      const seen = playing && type > 0 && (flags & TRACK.VISIBLE) !== 0;
      if (seen && !learned.has(`rival${type}`) && !state.meeting.has(type)) {
        state.meeting.set(type, state.playClock);
      }
      break;
    }
    case CUE.AIM: {
      const point = Math.round(value);
      const { aim } = state;
      if (point === 0) aim.shown = false;
      else if (point === 1) Object.assign(aim, { x1: x, y1: y });
      else Object.assign(aim, { x2: x, y2: y, assisted: extra > 0.5, shown: true });
      break;
    }
    case CUE.CLASH: {
      const kind = Math.round(extra);
      if (!live && state.phase !== PHASE.TITLE) break;
      if (!clashSound(record, kind, at, flags, size, other, live)) {
        if (kind === HIT.BUMP) sfx.bump(value, pan);
        else if (kind === HIT.TAKEN && live) sfx.rammed(pan);
        else sfx.ram(live && kind === HIT.LANDED, pan);
      }
      if (!live) break;
      if (kind === HIT.LANDED) {
        hud.pop(x, y, 'RAM!', { color: 'var(--green)' });
      } else if (kind === HIT.TAKEN) {
        lastRammedAt = performance.now();
        hud.pop(x, y, 'OUCH', { color: 'var(--red)' });
      }
      break;
    }
    case CUE.EDGE:
      if (!live) break;
      // Over the lip, its own body knocks (value: its slot; other: its speed
      // / 6); then the floor below, or the Pot.
      if (extra < 0.5) world.knock(Math.round(value), 1 + 5 * other, size, KNOCK.LIP, at);
      if (!world.strike(extra > 0.5 ? IMPACT.POT : IMPACT.FALL, other, at, size, 1, 0, mine ? 1 : 0.6)) {
        sfx.fall(Math.round(value) === 0, pan, extra > 0.5);
      }
      break;
    case CUE.LIFE: {
      sfx.lostLife();
      hud.lifeLost();
      const lives = Math.round(value);
      const pushed = extra > 0.5;
      if (pushed) state.knockedOff += 1;
      else state.selfFalls += 1;
      const left = `${lives} ${lives === 1 ? 'life' : 'lives'} left`;
      let text = 'YOU FELL!';
      if (pushed) text = lastShovedAt > lastRammedAt ? 'SHOVED OFF!' : 'RAMMED OFF!';
      if (lives > 0) hud.banner(text, left, 'var(--red)');
      break;
    }
    case CUE.RESPAWN:
      if (live && Math.round(value) === 0) sfx.respawn();
      break;
    case CUE.STEAL:
      if (!live) break;
      sfx.steal(pan);
      hud.pop(x, y, `${'נגהפ'[Math.round(extra)] ?? ''} SNATCHED!`, { color: 'var(--orange)', detail: 'beat them to it' });
      break;
    case CUE.LETTER: {
      const bit = 1 << Math.round(value);
      state.bits |= bit;
      let held = 0;
      for (let i = 0; i < 4; i++) held += (state.bits >> i) & 1;
      learn('letter');
      sfx.letter(held, pan);
      hud.pop(x, y, `${'נגהפ'[Math.round(value)]} +${Math.round(extra)}`, {
        color: 'var(--gold)',
        big: true,
        detail: held < 4 ? `${4 - held} to go` : '',
      });
      break;
    }
    case CUE.MIRACLE:
      state.bits = 0;
      sfx.miracle();
      hud.banner('MIRACLE SPIN!', 'Unstoppable. Just drive into them', 'var(--gold)');
      break;
    case CUE.MIRACLE_END:
      sfx.endMiracle();
      break;
    case CUE.DASH: {
      const dasher = Math.round(value) === 0;
      if (!live) break;
      // Yours: the charge's release (audio.js), else sfx.js's whoosh.
      const released = dasher && world.release(Math.min(1, extra), extra > 1.5, at);
      if (!released) sfx.dash(dasher, pan, dasher ? extra : 0);
      // Held long enough to have meant it.
      if (dasher && extra >= 0.5) learn('charge');
      // extra 2: let go in the PERFECT window.
      if (dasher && extra > 1.5) {
        learn('perfect');
        state.perfects += 1;
        if (!released) sfx.perfect(pan);
        hud.pop(x, y + 0.08, 'PERFECT!', { color: 'var(--gold)' });
      }
      break;
    }
    case CUE.CHARGE:
      if (value > 0.5) {
        if (playing && !state.paused && !world.charge(0, at)) sfx.startCharge();
      } else {
        chargeStoppedAt = performance.now();
        // A release (DASH) has already let it go; otherwise it sinks away.
        stopChargeSound();
      }
      break;
    case CUE.TELEGRAPH:
      if (live) sfx.telegraph(pan);
      break;
    case CUE.NOT_READY:
      if (!live) break;
      sfx.notReady();
      hud.ramDenied();
      // value 1: a charge held at full too long fizzled.
      if (value > 0.5) hud.pop(x, y, 'FIZZLED', { color: 'var(--red)', detail: 'let go sooner' });
      break;
    case CUE.KO_INFO:
      koInfo = { flags: Math.round(value), multiplier: Math.round(x), type: Math.round(y), bonus: Math.round(extra) };
      break;
    case CUE.KO: {
      const info = koInfo;
      koInfo = null;
      if (live) learn('knockout');
      if ((info?.flags ?? 0) & KO_FLAG.POT) state.potKnockouts += 1;
      knockoutPop(Math.round(value), x, y, info, pan);
      break;
    }
    case CUE.COMBO:
      learn('combo');
      sfx.combo(Math.round(value));
      hud.comboUp();
      break;
    case CUE.BUMPER:
      // value: the kick's speed / 7.
      if (live && !world.knock(flags >> SOUND_SLOT_SHIFT, 7 * value, size, KNOCK.BUMPER, at)) sfx.bumper(value, pan);
      break;
    case CUE.SHIELD: {
      // A ram that stopped against a protected dreidel (refunded): say why,
      // so it does not feel like a dud. Yours, or one stopped against you.
      // `extra` is the one protected (yours, when you both are); `other`
      // why: it has just landed, or it is a giant being hauled back on.
      const rammer = Math.round(value);
      const shielded = Math.round(extra);
      if (!live || (rammer !== 0 && shielded !== 0)) break;
      sfx.shielded(pan);
      const now = performance.now();
      if (now - (shieldPopAt.get(shielded) ?? -Infinity) < SHIELD_POP_MS) break;
      shieldPopAt.set(shielded, now);
      const style = { color: '#bfe8ff' };
      if (shielded === 0) {
        // Your own protection: no hits either way until it ends.
        if (rammer === 0) hud.pop(x, y, 'STILL PROTECTED', { ...style, detail: 'your rams land once it ends' });
        else hud.pop(x, y, 'SAFE', { ...style, detail: 'you are protected' });
      } else if (Math.round(other) === SHIELD.HAULED) {
        hud.pop(x, y, 'CAN’T BE HIT', { ...style, detail: 'stepping back on' });
      } else {
        hud.pop(x, y, 'SAFE', { ...style, detail: 'just landed · ram again' });
      }
      break;
    }
    case CUE.SPLIT:
      if (!live) break;
      sfx.split(pan);
      hud.pop(x, y, 'SPLIT!', { color: '#7d8cff', detail: 'now there are two' });
      break;
    case CUE.DODGE:
      if (!live) break;
      sfx.dodge(pan);
      hud.pop(x, y, 'DODGED', { color: '#bfe8ff' });
      break;
    case CUE.SHOVE: {
      const shoved = extra > 0.5;
      if (!live) break;
      if (shoved) lastShovedAt = performance.now();
      // value: the shove's speed / 4; the shover's body sounds it.
      const by = flags >> SOUND_SLOT_SHIFT;
      const heard = world.knock(by, 4 * value, size, KNOCK.DREIDEL, at, { guestSize: other, flags: KNOCK_FLAG.SHOVE });
      if (!heard) sfx.shove(value, shoved, pan);
      break;
    }
    case CUE.SLINGSHOT:
      if (live) sfx.slingshot(pan);
      break;
    case CUE.POT:
      Object.assign(state.pot, { shown: value >= 0, x, y });
      break;
    case CUE.BOSS:
      onBossCue(Math.round(value), x, y, Math.round(extra), live, { at, pan, size, other, flags });
      break;
    case CUE.CUTIN:
      state.cutin = value > 0.5;
      if (state.cutin) sfx.cutin(Math.round(extra));
      break;
    case CUE.NIGHT: {
      const night = Math.max(1, Math.round(value));
      const kind = Math.round(x);
      state.night = night;
      if (kind === NIGHT_KIND.INTRO) {
        if (night === 1) newRun();
        hud.nightIntro(night, Math.round(extra));
        sfx.nightIntro();
      } else if (kind === NIGHT_KIND.CLEARED) {
        // No life back: the run's lives are all it gets (2026-12-04).
        const bonus = Math.round(y);
        const detail = bonus > 0 ? `+${bonus}` : '';
        // Usually it is the boss that clears it: one banner says both.
        const boss = performance.now() - bossDownAt < 1500;
        hud.banner(boss ? 'BOSS DOWN!' : `NIGHT ${night} CLEARED`, boss ? [`Night ${night} cleared`, detail].filter(Boolean).join(' · ') : detail, 'var(--gold)', 3.2);
      } else {
        state.ending = kind === NIGHT_KIND.VICTORY ? 'victory' : 'over';
        if (kind === NIGHT_KIND.VICTORY) state.won = true;
        // Later than the results waited for: put it right, without a second fanfare.
        if (state.result) hud.showResults({ ...state, ...state.result, victory: state.ending === 'victory' });
      }
      break;
    }
    case CUE.LISTENER:
      // The camera: where the world sound is heard from.
      world.camera(x, y, extra, at[0], at[1], at[2]);
      break;
    case CUE.CANDLE:
      sfx.candle(Math.round(value));
      hud.candles(Math.round(value));
      break;
    default:
      break;
  }
}
