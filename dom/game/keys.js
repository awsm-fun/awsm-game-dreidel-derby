// keys.js — which keyboard keys are game keys (KeyboardEvent.code → the
// bridge's KEY), and what game.c's game_key does with a few of them. Plain
// data, no DOM, so dom/test/ can check it under node. dom/game.js re-exports
// KEY_CODES for runtime/main.js, which reports these keys to the app.

import { KEY } from '../runtime/bridge.js';

export const KEY_CODES = {
  KeyW: KEY.W,
  KeyA: KEY.A,
  KeyS: KEY.S,
  KeyD: KEY.D,
  ArrowUp: KEY.UP,
  ArrowDown: KEY.DOWN,
  ArrowLeft: KEY.LEFT,
  ArrowRight: KEY.RIGHT,
  Space: KEY.SPACE, // hold to charge, release to ram
  ShiftLeft: KEY.SHIFT, // the same
  ShiftRight: KEY.SHIFT,
  Enter: KEY.ENTER,
  NumpadEnter: KEY.ENTER,
  Escape: KEY.ESCAPE,
  KeyP: KEY.ESCAPE,
  KeyR: KEY.R, // restart, from pause or the results
  KeyC: KEY.CAMERA, // overview / close
};

// The keys game_key resumes a paused round on (game.c: ESCAPE, ENTER and
// SPACE). Of these only ESCAPE also pauses a live one (a toggle); ENTER and
// SPACE do nothing in play, so they are the safe way to say "resume" from a
// button whose press may land a frame after the round was resumed anyway.
export const RESUME_KEYS = new Set([KEY.ESCAPE, KEY.ENTER, KEY.SPACE]);
