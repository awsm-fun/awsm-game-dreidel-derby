// Going into play takes the page fullscreen (dom/game/play-fullscreen.js):
// which keys and buttons do, the request's one-at-a-time rule (which must
// never let a refused or lost request hold back the next press), what pauses a
// round from the page's side, the iPad exception, and the phone's "turn
// sideways" screen offering to rotate.
import { test } from 'node:test';
import assert from 'node:assert/strict';

const { isAppleTouchWebKit, isPhoneScreen, keyEntersPlay, playControls, playFullscreen, resultsReady, rotateOffer, RESULTS_LOCK_SECONDS } =
  await import('../game/play-fullscreen.js');
const { PHASE, RESUME_KEY } = await import('../game/hud.js');
const { KEY_CODES, RESUME_KEYS } = await import('../game/keys.js');
const { KEY } = await import('../runtime/bridge.js');

const at = (phase, paused = false, up = true, timer = 5) => ({ phase, paused, up, timer });
const ROUND = [PHASE.COUNTDOWN, PHASE.PLAYING, PHASE.CLEARED];
const settle = () => new Promise((resolve) => setTimeout(resolve, 0));

// ── Keys ─────────────────────────────────────────────────────────────────

test('the title starts on Space and Enter only', () => {
  for (const code of ['Space', 'Enter', 'NumpadEnter']) assert.equal(keyEntersPlay(code, at(PHASE.TITLE)), true, code);
  for (const code of ['KeyR', 'KeyP', 'Escape', 'KeyF', 'KeyW', 'ShiftLeft']) assert.equal(keyEntersPlay(code, at(PHASE.TITLE)), false, code);
});

test('pause resumes on Space, Enter and P, restarts on R; Escape is no gesture', () => {
  for (const phase of ROUND) {
    for (const code of ['Space', 'Enter', 'NumpadEnter', 'KeyP', 'KeyR']) assert.equal(keyEntersPlay(code, at(phase, true)), true, `${phase} ${code}`);
    for (const code of ['Escape', 'KeyH', 'KeyC', 'KeyM']) assert.equal(keyEntersPlay(code, at(phase, true)), false, `${phase} ${code}`);
  }
});

test('the key the pause screen offers for resuming resumes the game AND goes fullscreen', () => {
  // hud.js shows it on the pause card and the peek chip. It must be a key the
  // game resumes on (keys.js KEY_CODES → game.c's RESUME_KEYS) and one that
  // goes fullscreen; Escape resumes too, but the browser never lets Escape
  // go fullscreen.
  const code = `Key${RESUME_KEY}`;
  assert.ok(code in KEY_CODES, `${code} is a game key`);
  assert.ok(RESUME_KEYS.has(KEY_CODES[code]), `${code} resumes a paused round in game.c`);
  assert.notEqual(code, 'Escape');
  for (const phase of ROUND) assert.equal(keyEntersPlay(code, at(phase, true)), true, `${phase}`);
});

test('the results go on (or again) on Space, Enter and R, not to the title, and not in their first second', () => {
  for (const code of ['Space', 'Enter', 'KeyR']) assert.equal(keyEntersPlay(code, at(PHASE.OVER)), true, code);
  assert.equal(keyEntersPlay('Escape', at(PHASE.OVER)), false);
  // the game's results lock (game.h RESULTS_LOCK_SECONDS): it takes no key, so no fullscreen
  for (const timer of [0, 0.5, RESULTS_LOCK_SECONDS]) {
    for (const code of ['Space', 'Enter', 'KeyR']) assert.equal(keyEntersPlay(code, at(PHASE.OVER, false, true, timer)), false, `${timer} ${code}`);
  }
  assert.equal(resultsReady(at(PHASE.OVER, false, true, RESULTS_LOCK_SECONDS + 0.01)), true);
  assert.equal(resultsReady(at(PHASE.TITLE)), false);
});

test('in play nothing asks (P and Escape pause), nor anything behind the loading screen', () => {
  for (const phase of ROUND) {
    for (const code of ['Space', 'Enter', 'KeyP', 'KeyR', 'Escape']) assert.equal(keyEntersPlay(code, at(phase)), false, `${phase} ${code}`);
  }
  assert.equal(keyEntersPlay('Space', at(PHASE.TITLE, false, false)), false);
});

// ── Which screens ────────────────────────────────────────────────────────

test('a phone is a short side of 600 CSS pixels or less, either way round', () => {
  assert.equal(isPhoneScreen({ width: 390, height: 844 }), true);
  assert.equal(isPhoneScreen({ width: 915, height: 412 }), true);
  assert.equal(isPhoneScreen({ width: 820, height: 1180 }), false); // a tablet
  assert.equal(isPhoneScreen({ width: 1512, height: 982 }), false);
  assert.equal(isPhoneScreen(undefined), false);
});

test('an Apple touch browser (iPad, also as "Macintosh") never goes fullscreen by itself; others do', () => {
  const ua = {
    ipadDesktop: 'Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/18.1 Safari/605.1.15',
    ipadMobile: 'Mozilla/5.0 (iPad; CPU OS 18_1 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/18.1 Mobile/15E148 Safari/604.1',
    ipadChrome: 'Mozilla/5.0 (iPad; CPU OS 18_1 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) CriOS/131.0 Mobile/15E148 Safari/604.1',
    iphone: 'Mozilla/5.0 (iPhone; CPU iPhone OS 18_1 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/18.1 Mobile/15E148 Safari/604.1',
    macChrome: 'Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/158.0.0.0 Safari/537.36',
    android: 'Mozilla/5.0 (Linux; Android 14; Pixel 8) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/158.0.0.0 Mobile Safari/537.36',
    androidTablet: 'Mozilla/5.0 (Linux; Android 14; SM-X710) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/158.0.0.0 Safari/537.36',
    windows: 'Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/158.0.0.0 Safari/537.36',
    firefoxMac: 'Mozilla/5.0 (Macintosh; Intel Mac OS X 14.1; rv:133.0) Gecko/20100101 Firefox/133.0',
  };
  assert.equal(isAppleTouchWebKit({ userAgent: ua.ipadDesktop, maxTouchPoints: 5 }), true);
  assert.equal(isAppleTouchWebKit({ userAgent: ua.ipadMobile, maxTouchPoints: 5 }), true);
  assert.equal(isAppleTouchWebKit({ userAgent: ua.ipadChrome, maxTouchPoints: 5 }), true);
  assert.equal(isAppleTouchWebKit({ userAgent: ua.iphone, maxTouchPoints: 5 }), true);
  // a Mac: the same "Macintosh", no touch points
  assert.equal(isAppleTouchWebKit({ userAgent: ua.ipadDesktop, maxTouchPoints: 0 }), false);
  assert.equal(isAppleTouchWebKit({ userAgent: ua.macChrome, maxTouchPoints: 0 }), false);
  assert.equal(isAppleTouchWebKit({ userAgent: ua.firefoxMac, maxTouchPoints: 0 }), false);
  // Android phones and tablets, a Windows touch laptop
  assert.equal(isAppleTouchWebKit({ userAgent: ua.android, maxTouchPoints: 5 }), false);
  assert.equal(isAppleTouchWebKit({ userAgent: ua.androidTablet, maxTouchPoints: 10 }), false);
  assert.equal(isAppleTouchWebKit({ userAgent: ua.windows, maxTouchPoints: 10 }), false);
  assert.equal(isAppleTouchWebKit(undefined), false);
});

// ── The request ──────────────────────────────────────────────────────────

// A stand-in for the browser: each request answers when told to; timers run
// when told to.
function browser({ available = true } = {}) {
  const b = { full: false, asked: 0, answer: null, timers: [] };
  b.enter = playFullscreen({
    available: () => available,
    active: () => b.full,
    request: () => {
      b.asked += 1;
      return new Promise((resolve) => {
        b.answer = (granted) => {
          b.full = granted;
          resolve(); // the kit's toggleFullscreen settles either way
        };
      });
    },
    setTimer: (fn, ms) => b.timers.push({ fn, ms }) - 1,
    clearTimer: (id) => {
      if (b.timers[id]) b.timers[id].cleared = true;
    },
  });
  b.runTimers = () => {
    for (const t of b.timers) if (!t.cleared && !t.ran) ((t.ran = true), t.fn());
  };
  return b;
}

test('a keydown and the click it makes on a focused button ask once', async () => {
  const b = browser();
  assert.equal(b.enter(), true);
  assert.equal(b.enter(), false); // pending
  assert.equal(b.asked, 1);
  b.answer(true);
  await settle();
  assert.equal(b.enter(), false); // fullscreen already
  assert.equal(b.asked, 1);
});

test('a refused request does not hold back the next press, however soon', async () => {
  const b = browser();
  b.enter();
  b.answer(false); // no gesture: the browser said no
  await settle();
  assert.equal(b.enter(), true); // the click 100 ms later asks again
  assert.equal(b.asked, 2);
});

test('a request that never settles holds nothing back: the timer, or a fullscreen event, ends the wait', async () => {
  const b = browser();
  assert.equal(b.enter(), true);
  assert.equal(b.timers[0].ms, 1000);
  assert.equal(b.enter(), false);
  b.runTimers(); // ~1 s later, still no answer
  assert.equal(b.enter.pending(), false);
  assert.equal(b.enter(), true);
  assert.equal(b.asked, 2);
  // fullscreenerror / fullscreenchange
  b.enter.settled();
  assert.equal(b.enter(), true);
  assert.equal(b.asked, 3);
});

test('an old request answering late does not end a newer one\'s wait', async () => {
  const b = browser();
  b.enter();
  const first = b.answer;
  b.runTimers(); // the first gave up waiting
  b.enter(); // a second press
  const second = b.answer;
  first(false); // the first answers at last
  await settle();
  assert.equal(b.enter.pending(), true, 'still waiting on the second');
  assert.equal(b.enter(), false);
  second(true);
  await settle();
  assert.equal(b.enter.pending(), false);
});

test('a request that throws does not stay pending; a page that cannot go fullscreen never asks', async () => {
  let asked = 0;
  const enter = playFullscreen({
    available: () => true,
    active: () => false,
    request: () => {
      asked += 1;
      throw new Error('no');
    },
  });
  assert.equal(enter(), true);
  await settle();
  assert.equal(enter(), true); // not stuck pending
  assert.equal(asked, 2);
  enter.settled();
  const iphone = browser({ available: false });
  assert.equal(iphone.enter(), false);
  assert.equal(iphone.asked, 0);
});

// ── The page's side of the round ─────────────────────────────────────────

function round(over = {}) {
  const sent = [];
  const asked = [];
  const state = { phase: PHASE.PLAYING, paused: false, up: true, touch: false, timer: 5, ...over };
  const controls = playControls({ tap: (key) => sent.push(key), state, enter: () => asked.push(true) });
  return { sent, asked, state, controls };
}

test('RESUME sends ENTER (resumes a paused round, nothing in a live one), never the Escape toggle; and asks for fullscreen', () => {
  const r = round({ paused: true });
  r.controls.resume();
  assert.deepEqual(r.sent, [KEY.ENTER]);
  assert.equal(r.asked.length, 1);
  assert.ok(RESUME_KEYS.has(KEY.ENTER));
  assert.notEqual(r.sent[0], KEY.ESCAPE);
});

test('PLAY and Restart ask for fullscreen; from the results not in their first second', () => {
  const title = round({ phase: PHASE.TITLE });
  title.controls.start();
  assert.deepEqual(title.sent, [KEY.ENTER]);
  assert.equal(title.asked.length, 1);
  const locked = round({ phase: PHASE.OVER, timer: 0.4 });
  locked.controls.start();
  locked.controls.restart();
  assert.deepEqual(locked.sent, [KEY.ENTER, KEY.R]); // the game ignores them itself
  assert.equal(locked.asked.length, 0);
  const ready = round({ phase: PHASE.OVER, timer: 2 });
  ready.controls.restart();
  assert.equal(ready.asked.length, 1);
  const paused = round({ paused: true });
  paused.controls.restart();
  assert.deepEqual(paused.sent, [KEY.R]);
  assert.equal(paused.asked.length, 1);
});

test('the browser leaving fullscreen pauses a live round with AWAY (never the Escape toggle); the page\'s own exit does not', () => {
  for (const phase of ROUND) {
    const r = round({ phase });
    r.controls.fullscreenChanged(false, { byPage: false });
    assert.deepEqual(r.sent, [KEY.AWAY], `${phase}`);
  }
  const own = round();
  own.controls.fullscreenChanged(false, { byPage: true });
  assert.deepEqual(own.sent, []);
  const entering = round();
  entering.controls.fullscreenChanged(true, { byPage: true });
  assert.deepEqual(entering.sent, []);
  for (const over of [{ paused: true }, { phase: PHASE.TITLE }, { phase: PHASE.OVER }]) {
    const r = round(over);
    r.controls.fullscreenChanged(false, { byPage: false });
    assert.deepEqual(r.sent, [], JSON.stringify(over));
  }
});

test('a phone turned upright mid-round pauses with AWAY (touch only); turned back, nothing', () => {
  const r = round({ touch: true });
  r.controls.uprightChanged(true);
  assert.deepEqual(r.sent, [KEY.AWAY]);
  const back = round({ touch: true });
  back.controls.uprightChanged(false);
  assert.deepEqual(back.sent, []);
  const keyboard = round({ touch: false });
  keyboard.controls.uprightChanged(true);
  assert.deepEqual(keyboard.sent, []);
  const paused = round({ touch: true, paused: true });
  paused.controls.uprightChanged(true);
  assert.deepEqual(paused.sent, []);
});

test('the touch Pause button (and the gear) pause with AWAY', () => {
  const r = round({ touch: true });
  r.controls.pause();
  r.controls.pause(); // twice, before the game's answer: still only pauses
  assert.deepEqual(r.sent, [KEY.AWAY, KEY.AWAY]);
});

// ── The "turn sideways" screen ───────────────────────────────────────────

function phone({ eligible = true, refusedBefore = false } = {}) {
  const p = { full: false, asked: 0, answer: null, exits: 0, remembered: 0, renders: [] };
  p.offer = rotateOffer({
    eligible,
    refusedBefore,
    request: () => {
      p.asked += 1;
      return new Promise((resolve) => {
        p.answer = (granted) => {
          p.full = granted;
          resolve();
        };
      });
    },
    active: () => p.full,
    exit: () => {
      p.exits += 1;
      p.full = false;
    },
    remember: () => {
      p.remembered += 1;
    },
    render: (mode) => p.renders.push(mode),
  });
  return p;
}

test('rotate: not offered where it cannot help, nor after a refusal this session', () => {
  const none = phone({ eligible: false });
  assert.equal(none.offer.mode, 'passive');
  assert.equal(none.offer.tap(), false);
  assert.equal(none.asked, 0);
  const before = phone({ refusedBefore: true });
  assert.equal(before.offer.mode, 'refused');
  assert.equal(before.offer.tap(), false);
  assert.deepEqual(phone().renders, ['offered']);
});

test('rotate: a tap asks for fullscreen once; locked, it stays fullscreen and offered', async () => {
  const p = phone();
  assert.equal(p.offer.tap(), true);
  assert.equal(p.offer.tap(), false); // under way
  p.answer(true);
  await settle();
  p.offer.locked(true); // game.js, on entering fullscreen
  assert.equal(p.offer.mode, 'offered');
  assert.equal(p.exits, 0);
  assert.equal(p.full, true);
});

test('rotate: fullscreen refused changes nothing; the next tap asks again', async () => {
  const p = phone();
  p.offer.tap();
  p.answer(false);
  await settle();
  assert.equal(p.offer.mode, 'offered');
  assert.equal(p.offer.tap(), true);
  assert.equal(p.asked, 2);
});

test('rotate: the lock refused with fullscreen granted: fullscreen is left, the refusal kept, the tap gone', async () => {
  const p = phone();
  p.offer.tap();
  p.answer(true);
  await settle();
  p.offer.locked(false);
  assert.equal(p.exits, 1);
  assert.equal(p.full, false);
  assert.equal(p.remembered, 1);
  assert.equal(p.offer.mode, 'refused');
  assert.deepEqual(p.renders, ['offered', 'refused']);
  assert.equal(p.offer.tap(), false);
});

test('rotate: a lock refused after PLAY (not this screen\'s tap) drops the offer but stays fullscreen', () => {
  const p = phone();
  p.full = true; // PLAY went fullscreen
  p.offer.locked(false);
  assert.equal(p.offer.mode, 'refused');
  assert.equal(p.exits, 0);
  assert.equal(p.remembered, 1);
});

test('rotate: fullscreen left before the lock answered: the next tap asks again', async () => {
  const p = phone();
  p.offer.tap();
  p.answer(true);
  await settle();
  p.full = false;
  p.offer.left();
  assert.equal(p.offer.tap(), true);
});
