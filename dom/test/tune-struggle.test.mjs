// The auto-Lite trigger: the kit's auto-tuner (dom/runtime/kit/tune.js, whose
// own tests are the kit's) as main.js wires it, `onStruggling` switching to
// Lite graphics. The cases the game cares about: the ones it must not fire
// on, and the phone it must.
import { test } from 'node:test';
import assert from 'node:assert/strict';

const { Tuner } = await import('../runtime/kit/tune.js');

let now = 0;
function make({ scale = 0.5, user = false, taaScale = 1 } = {}) {
  const settings = {
    attachTuner() {},
    isOpen: () => false,
    tuneView: () => ({ scale, minScale: 0.5, step: 0.05, tuneCeiling: 1, ceiling: 1, user, taaScale, nativePixels: 2e6 }),
    setAutoScale: (next) => {
      const applied = Math.max(next, 0.5);
      if (user || applied === scale) return null;
      scale = applied;
      return applied;
    },
    clearAutoScale() {},
  };
  const fired = [];
  const tuner = new Tuner({ settings, post() {}, log() {}, onStruggling: (f) => fired.push(f), now: () => now });
  now = 0;
  tuner.ready();
  return { tuner, fired, scale: () => scale };
}
// A report a second, after the tuner's warm-up; mid-round (no raising). Real
// GPU readings never repeat to the bit (the kit takes a repeat as stale): ±0.1%.
let jitter = 0;
function feed(tuner, n, summary) {
  for (let i = 0; i < n; i++) {
    now = Math.max(now + 1000, 10_000);
    const gpuMs = summary.gpuMs == null ? summary.gpuMs : summary.gpuMs * ((jitter += 1) % 2 ? 1.001 : 0.999);
    tuner.report({ summary: { refreshMs: 16.67, ...summary, gpuMs } }, false);
  }
}

test('at the floor, GPU over budget and fps down for 8 reports: fires once', () => {
  const { tuner, fired } = make();
  feed(tuner, 40, { gpuMs: 25, fps: 40 });
  assert.equal(fired.length, 1);
});

test('GPU over budget but the frame rate holds: never', () => {
  const { tuner, fired } = make();
  feed(tuner, 30, { gpuMs: 17.5, fps: 59 });
  assert.equal(fired.length, 0);
});

// The phone that never switched (2026-12-04): its GPU held the page's own
// frames back too, so its display measured as ~25 Hz and 25 fps met it.
test('the phone end to end: tuned down from its 60% start, then fires', () => {
  const { tuner, fired, scale } = make({ scale: 0.6, taaScale: null });
  for (let i = 0; i < 20; i++) feed(tuner, 1, { refreshMs: 40, gpuMs: null, fps: scale() > 0.55 ? 25 : 30 });
  assert.equal(scale(), 0.5);
  assert.equal(fired.length, 1);
});

test('a 120 Hz display at 60 fps (the frame rate halved on purpose): never', () => {
  const { tuner, fired } = make();
  feed(tuner, 30, { refreshMs: 8.33, gpuMs: 12, fps: 60 });
  assert.equal(fired.length, 0);
});

test('a user resolution above the floor: never (advice instead)', () => {
  const { tuner, fired } = make({ user: true, scale: 0.7 });
  feed(tuner, 30, { gpuMs: 25, fps: 40 });
  assert.equal(fired.length, 0);
});
