// play-fullscreen.js — when going into play takes the page fullscreen
// (dom/game.js; 2026-12-04, the player's ask, and before release, the owner's:
// "start and resume go fullscreen"), what pauses a round on the page's side,
// and the phone's "turn sideways" screen offering to rotate. Plain logic, no
// DOM, so dom/test/ can check it under node.
//
// The browser only grants fullscreen inside a user gesture ("transient
// activation"): a click, a key press other than Escape, a mouse press, the end
// of a touch. So the request is made in the very handler of the press that
// starts or resumes play (a button's `click`, the key's `keydown`), never
// later: not after a timer or an await, not from a cue the game sends back
// (that comes a frame later, with the gesture gone), not from a touch's start.
// Every way back into play that has no gesture of its own (the tab coming
// back, a phone turned back to landscape) goes through the pause menu, whose
// RESUME button is a click.

import { KEY } from '../runtime/bridge.js';
import { PHASE } from './hud.js';

// The keys that start a run from the title, go on from the results, and
// resume from pause (game.c game_key: ENTER and SPACE).
const PLAY_KEYS = new Set(['Space', 'Enter', 'NumpadEnter']);

// The phases a round is in (a pause applies to them).
export const ACTIVE_PHASES = new Set([PHASE.COUNTDOWN, PHASE.PLAYING, PHASE.CLEARED]);

// The results take no key for this long (game.h RESULTS_LOCK_SECONDS: a
// mashed Space cannot skip the score), in the phase's own time.
export const RESULTS_LOCK_SECONDS = 1.0;

// Whether the results take a key now: the game's phase timer (`s.timer`, from
// its HUD2 cue) is past the lock. The page hears it a frame late, so when it
// says yes, the game already does.
export function resultsReady(s) {
  return s.phase === PHASE.OVER && s.timer > RESULTS_LOCK_SECONDS;
}

// Whether a key press puts the player into play, so it should take the page
// fullscreen too. `code` is the KeyboardEvent.code, `s` what the page knows of
// the game: { phase, paused, up (the scene is on screen), timer (the phase's
// time) }. game.c decides what a key does; this follows it:
//
//   paused     Space, Enter: resume; P: resume (it is Escape's twin, the
//              pause key while fullscreen); R: restart. Escape resumes too,
//              but the browser never counts Escape as a gesture.
//   title      Space, Enter: start.
//   results    Space, Enter: go on (or again); R: again. Escape: the title.
//              Nothing in their first second (resultsReady).
//   in play    nothing: Escape and P pause.
export function keyEntersPlay(code, s) {
  if (!s.up) return false; // the loading screen: the game does not see keys yet
  if (s.paused) return PLAY_KEYS.has(code) || code === 'KeyP' || code === 'KeyR';
  if (s.phase === PHASE.TITLE) return PLAY_KEYS.has(code);
  if (s.phase === PHASE.OVER) return resultsReady(s) && (PLAY_KEYS.has(code) || code === 'KeyR');
  return false;
}

// A phone, not a tablet: the short side of its screen is at most 600 CSS
// pixels (the same line as the "turn your phone sideways" screen, game.js
// UPRIGHT). The game is landscape-only there, so fullscreen also locks the
// screen to landscape. `screen` is window.screen.
export function isPhoneScreen(screen) {
  const short = Math.min(screen?.width ?? 0, screen?.height ?? 0);
  return short > 0 && short <= 600;
}

// An iPad (or iPhone) browser: all of them are WebKit, and iPadOS reports
// `fullscreenEnabled` but leaves element fullscreen by itself (a swipe down,
// its "looks like typing" rapid-tap guess) and lays its own close button
// over the page. Every such exit pauses the round, and RESUME would go
// fullscreen again: a loop of pauses. So there the game never goes
// fullscreen by itself; the Fullscreen button still does. Untested on a real
// iPad (2026-12-07), so on the safe side: an iPad asking for the desktop
// site says "Macintosh", and only its touch points tell it from a Mac.
// `nav` is window.navigator.
export function isAppleTouchWebKit(nav) {
  const ua = String(nav?.userAgent ?? '');
  if (!/AppleWebKit/.test(ua) || /Android/.test(ua)) return false;
  if (/iPad|iPhone|iPod/.test(ua)) return true;
  return /Macintosh/.test(ua) && (nav?.maxTouchPoints ?? 0) > 1;
}

// The fullscreen request for going into play. `available()`: the page may go
// fullscreen at all (an iPhone and an iframe without allow="fullscreen" may
// not); `active()`: it is fullscreen now; `request()`: asks for it, returning
// a promise that settles once the browser has answered either way (the kit's
// toggleFullscreen).
//
// One request at a time: a key on a focused PLAY button is a keydown AND a
// click, and the second must not ask again while the first is pending. A
// request the browser refused (asked without a gesture) holds nothing back:
// the next press asks again, however soon. Nor does one that never settles:
// `enter.settled()` (call it on fullscreenchange and fullscreenerror) and a
// timer (`timeoutMs`) end the wait too. Returns whether it asked.
export function playFullscreen({ available, active, request, timeoutMs = 1000, setTimer = setTimeout, clearTimer = clearTimeout }) {
  let pending = 0; // the request waited on (its number), or 0
  let count = 0;
  let timer = null;
  const settle = (which) => {
    if (which !== undefined && which !== pending) return; // an older request's answer
    pending = 0;
    if (timer !== null) clearTimer(timer);
    timer = null;
  };
  function enter() {
    if (pending || !available() || active()) return false;
    const which = ++count;
    pending = which;
    timer = setTimer(() => settle(which), timeoutMs);
    let asked;
    try {
      asked = Promise.resolve(request());
    } catch {
      asked = Promise.resolve();
    }
    asked.catch(() => {}).then(() => settle(which));
    return true;
  }
  enter.settled = () => settle();
  enter.pending = () => pending !== 0;
  return enter;
}

// What the page does to the round from its side. `tap(key)` sends a key to
// the game (page.tap), `state` is game.js's state (read live), `enter()` the
// play-fullscreen request above.
//
//   pause()    pauses a round; never resumes one. Not Escape, which TOGGLES
//              pause in the game: `state.paused` only catches up a frame
//              after the game paused (its HUD3 cue), so an Escape sent in
//              between (leaving fullscreen as the tab is hidden, which pauses
//              it too: runtime/main.js away) would resume the round behind
//              the player's back, with no RESUME press and so no way back to
//              fullscreen. AWAY is the game's "pause if in play" (game_key).
//   resume()   the RESUME button: ENTER, which resumes a paused round and
//              does nothing in a live one (keys.js RESUME_KEYS), so a press
//              that lands just after the round resumed some other way does
//              not pause it again (Escape would).
//   start(), restart()  the title's PLAY, the results' buttons, the pause
//              menu's Restart.
// Each that goes into play asks for fullscreen first, in the press, except
// from the results in their first second, when the game takes no key.
export function playControls({ tap, state, enter }) {
  const pause = () => tap(KEY.AWAY);
  const intoPlay = (key) => {
    if (state.phase !== PHASE.OVER || resultsReady(state)) enter();
    tap(key);
  };
  return {
    pause,
    start: () => intoPlay(KEY.ENTER),
    resume: () => intoPlay(KEY.ENTER),
    restart: () => intoPlay(KEY.R),
    // The page left fullscreen. By the browser (Escape, which the game never
    // sees; a phone's home gesture; another app) it pauses a round, as Escape
    // would have. By the page's own button or F (`byPage`) it does not: that
    // was on purpose.
    fullscreenChanged(active, { byPage }) {
      if (!active && !byPage && ACTIVE_PHASES.has(state.phase) && !state.paused) pause();
    },
    // A phone turned upright mid-round: the board is covered (hud.css), so
    // it pauses. Turned back, the pause menu's RESUME is the way on.
    uprightChanged(upright) {
      if (upright && state.touch && ACTIVE_PHASES.has(state.phase) && !state.paused) pause();
    },
  };
}

// The phone's "turn your phone sideways" screen (hud.js, shown upright), as a
// button where a tap can turn the game for the player: it asks for fullscreen,
// and the page's fullscreen handler then locks the screen to landscape
// (game.js). It starts and resumes nothing. Its state:
//
//   'passive'  words only: nothing to offer here (no fullscreen, no
//              orientation lock, not a phone, an Apple touch browser).
//   'offered'  a button: "…or tap to rotate".
//   'refused'  the lock was refused while fullscreen was granted (the phone's
//              own rotation lock, most likely): fullscreen is left again, and
//              for the rest of the session the words say so instead.
//
// `eligible`: offering makes sense here at all; `refusedBefore`: this session
// already saw a refusal; `request()` asks for fullscreen (a promise that
// settles either way); `active()`: fullscreen now; `exit()` leaves it;
// `remember()` keeps the refusal for the session; `render(mode)` shows it.
// The page tells it each lock's outcome (`locked(ok)`).
export function rotateOffer({ eligible, refusedBefore = false, request, active, exit, remember = () => {}, render = () => {} }) {
  let mode = !eligible ? 'passive' : refusedBefore ? 'refused' : 'offered';
  let asking = false; // a tap's request (and then its lock) is under way
  const set = (next) => {
    if (next === mode) return;
    mode = next;
    render(mode);
  };
  render(mode);
  return {
    get mode() {
      return mode;
    },
    // A tap on the button. Returns whether it asked for anything.
    tap() {
      if (mode !== 'offered' || asking) return false;
      asking = true;
      let asked;
      try {
        asked = Promise.resolve(request());
      } catch {
        asked = Promise.resolve();
      }
      asked
        .catch(() => {})
        .then(() => {
          // Fullscreen refused: nothing changes; the next tap asks again.
          if (!active()) asking = false;
        });
      return true;
    },
    // Fullscreen was left: whatever a tap was waiting for is over.
    left() {
      asking = false;
    },
    // The outcome of a landscape lock (game.js, on entering fullscreen).
    // Refused while fullscreen: it is no use here this session. After this
    // screen's tap, fullscreen is left again (it bought nothing); after a
    // PLAY, it stays (the player is in a run).
    locked(ok) {
      const fromTap = asking;
      asking = false;
      if (ok || !eligible) return;
      remember();
      set('refused');
      if (fromTap && active()) exit();
    },
  };
}
