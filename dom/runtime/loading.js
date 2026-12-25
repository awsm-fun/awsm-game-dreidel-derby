// RUNTIME: shared by every game; your game goes in app/src/game/ and dom/game.js
//
// loading.js — the loading screen and the "cannot start" screen.
//
// The loading screen is in the static HTML, so it shows the moment the page
// arrives, while the wasm modules are still downloading. Progress lines from
// this page and from the render worker are appended to it, and it fades out
// once the first frames are on screen. It comes back whenever the renderer
// loads the scene again (the app asked for a reload).

import { GAME_NAME } from '../game.js';

// The newest loading lines kept on screen (older ones fade out at the top).
const MAX_LOADING_LINES = 14;

// Adds a line to the loading screen, and to the console. Every line is stamped
// with the seconds since the page started loading: the gaps between stamps
// show where a slow start spends its time, in a form a user can copy into a
// report.
export function loadingLog(message) {
  const seconds = (performance.now() / 1000).toFixed(2).padStart(6);
  const line = `[${seconds}s] ${message}`;
  console.log(`loading: ${line}`);
  const log = document.getElementById('loading-log');
  const row = document.createElement('div');
  row.textContent = line;
  log.append(row);
  while (log.childElementCount > MAX_LOADING_LINES) {
    log.firstElementChild.remove();
  }
}

// The scene's download (the render worker's `download` messages: bytes of the
// bundle's packs, most of a first visit): a bar and "6.1 of 13.8 MB" under the
// note, while it lasts. A cached visit flies through it: it only shows once
// the download has taken a moment. `stopped`: the worker will say no more (a
// pack failed there and the renderer fetches it itself, or the early
// download was dropped), so the bar goes rather than stand still.
let downloadSince = null;
export function loadingProgress(loaded, total, stopped = false) {
  const box = document.getElementById('loading-progress');
  if (!box || !(total > 0)) return;
  downloadSince ??= performance.now();
  const share = Math.max(0, Math.min(1, loaded / total));
  const mb = (bytes) => (bytes / 1e6).toFixed(1);
  box.hidden = stopped || share >= 1 || performance.now() - downloadSince < 400;
  box.querySelector('i')?.style.setProperty('--done', share.toFixed(3));
  const words = `Downloading the table · ${mb(loaded)} of ${mb(total)} MB`;
  const text = box.querySelector('span');
  if (text) text.textContent = words;
  // For a screen reader: a progress bar (index.html gives it its role, label
  // and range), its value in percent.
  box.setAttribute('aria-valuenow', String(Math.round(share * 100)));
  box.setAttribute('aria-valuetext', words);
}

// Shows the loading screen again, with an empty log: a new load is starting.
export function loadingStart() {
  document.getElementById('loading-log').replaceChildren();
  document.getElementById('loading').classList.remove('done');
  startFacts();
}

// ── Chanukah facts, while it loads (2026-12-04) ──────────────────────────
// One every FACT_SECONDS, faded, from a shuffled order, so a slow first visit
// is worth the wait. The facts are dom/facts.txt (plain text, made to be
// edited: a blank line between facts, a line break inside one is kept).
const FACT_SECONDS = 6;
let factTimer = null;

// facts.txt → the facts: `#` lines are notes, blank lines separate, and the
// line breaks inside a fact stay (the box keeps them: white-space pre-line).
function parseFacts(text) {
  const facts = [];
  let lines = [];
  for (const raw of text.split(/\r?\n/)) {
    const line = raw.trim();
    if (line.startsWith('#')) continue;
    if (line === '') {
      if (lines.length) facts.push(lines.join('\n'));
      lines = [];
    } else {
      lines.push(line);
    }
  }
  if (lines.length) facts.push(lines.join('\n'));
  return facts;
}

async function startFacts() {
  const box = document.getElementById('loading-fact');
  const text = box?.querySelector('span');
  if (!text || factTimer !== null) return;
  factTimer = 0; // starting
  let facts = [];
  try {
    const response = await fetch(new URL('facts.txt', document.baseURI));
    if (response.ok) facts = parseFacts(await response.text());
  } catch {
    // No facts: the box stays hidden.
  }
  // Loaded already, or nothing to show.
  if (factTimer === null || facts.length === 0) return;
  // A shuffled order, the first one shown at once.
  const order = facts.map((_, i) => i).sort(() => Math.random() - 0.5);
  let at = 0;
  text.textContent = facts[order[0]];
  box.classList.remove('fading');
  if (facts.length < 2) return;
  factTimer = setInterval(() => {
    box.classList.add('fading');
    setTimeout(() => {
      at = (at + 1) % order.length;
      text.textContent = facts[order[at]];
      box.classList.remove('fading');
    }, 400);
  }, FACT_SECONDS * 1000);
}

function stopFacts() {
  if (factTimer) clearInterval(factTimer);
  factTimer = null;
}

startFacts();

// Fades the loading screen out (style.css). It stays in the page, hidden,
// for the next loadingStart().
export function loadingDone() {
  document.getElementById('loading').classList.add('done');
  const progress = document.getElementById('loading-progress');
  if (progress) progress.hidden = true;
  stopFacts();
}

// The page cannot run at all (no cross-origin isolation, no WebGPU, …): show
// why, and nothing else, instead of starting into a confusing failure.
export function fatal(message) {
  loadingLog(`FATAL: ${message}`);
  loadingDone();
  document.getElementById('ui').hidden = true;
  const screen = document.createElement('div');
  screen.className = 'hud fatal';
  const detail = document.createElement('span');
  detail.textContent = message;
  screen.append(`${GAME_NAME} — cannot start\n\n`, detail);
  document.body.append(screen);
}
