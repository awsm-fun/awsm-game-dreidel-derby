// touch.js — the on-screen controls of a touch screen: a stick for the left
// thumb, the RAM button for the right (hold to charge, let go to ram, as Space
// is), and small Pause and Camera buttons. Only shown in touch mode
// (dom/game.js decides; hud.css lays it out under `.dd.touch`), so a desktop
// never sees any of it.
//
// The stick goes to the game as an analog value (BRIDGE_EV_STICK): x right,
// y up, length at most 1, relative to the screen the way W A S D are.

// Past this share of the stick's reach it counts as pushed, and the rest is
// stretched over the whole range, so a resting thumb does not creep.
const DEAD_ZONE = 0.14;

const PAUSE_SVG =
  '<svg viewBox="0 0 24 24" aria-hidden="true"><path d="M7 4h3.5v16H7zM13.5 4H17v16h-3.5z"/></svg>';
// The stick at rest: four chevrons in its ring, so it reads as a stick.
const STICK_SVG =
  '<svg class="dd-stick-arrows" viewBox="0 0 100 100" aria-hidden="true"><path d="M50 7l8 9H42zM50 93l8-9H42zM7 50l9 8V42zM93 50l-9 8V42z"/></svg>';
const CAMERA_SVG =
  '<svg viewBox="0 0 24 24" aria-hidden="true"><path d="M4 7h3l2-2.5h6L17 7h3a1 1 0 0 1 1 1v10a1 1 0 0 1-1 1H4a1 1 0 0 1-1-1V8a1 1 0 0 1 1-1zm8 10a4 4 0 1 0 0-8 4 4 0 0 0 0 8z"/></svg>';

function el(tag, cls, parent, html) {
  const node = document.createElement(tag);
  if (cls) node.className = cls;
  if (html !== undefined) node.innerHTML = html; // only this file's own strings
  parent?.append(node);
  return node;
}

export class TouchControls {
  #actions;
  #zone;
  #base;
  #knob;
  #ram;
  #ramLabel;
  #stickId = null; // the pointer on the stick
  #origin = { x: 0, y: 0 };
  #ramId = null; // the pointer on the RAM button
  #sent = { x: 0, y: 0 };

  // actions: stick(x, y), ram(down), pause(), camera(), moved()
  constructor(parent, actions) {
    this.#actions = actions;
    const layer = el('div', 'dd-touch', parent);

    // The left thumb's half of the screen. Where the thumb lands is the
    // stick's centre; until then one sits where a thumb would rest, labelled,
    // and pulsing until the first touch of this visit (2026-12-04: players
    // did not see that the left side moves them).
    this.#zone = el('div', 'dd-stick-zone', layer);
    this.#base = el('div', 'dd-stick hint', this.#zone, STICK_SVG);
    this.#knob = el('i', '', this.#base);
    el('b', 'dd-stick-label', this.#base, 'MOVE');
    this.#zone.addEventListener('pointerdown', (event) => this.#stickDown(event));
    this.#zone.addEventListener('pointermove', (event) => this.#stickMove(event));
    for (const type of ['pointerup', 'pointercancel', 'lostpointercapture']) {
      this.#zone.addEventListener(type, (event) => this.#stickUp(event));
    }

    this.#ram = el('button', 'dd-ram-button', layer);
    this.#ram.type = 'button';
    this.#ram.setAttribute('aria-label', 'Ram: hold to charge, let go to ram');
    this.#ramLabel = el('span', '', this.#ram, 'RAM');
    this.#ram.addEventListener('pointerdown', (event) => this.#ramDown(event));
    for (const type of ['pointerup', 'pointercancel', 'lostpointercapture']) {
      this.#ram.addEventListener(type, (event) => this.#ramUp(event));
    }

    const small = el('div', 'dd-touch-buttons', layer);
    this.#smallButton(small, PAUSE_SVG, 'Pause', () => this.#actions.pause());
    this.#smallButton(small, CAMERA_SVG, 'Camera', () => this.#actions.camera());

    // Nothing here is a context menu or a text selection.
    layer.addEventListener('contextmenu', (event) => event.preventDefault());
  }

  #smallButton(parent, svg, label, action) {
    const button = el('button', 'dd-touch-button', parent, svg);
    button.type = 'button';
    button.setAttribute('aria-label', label);
    button.addEventListener('click', () => {
      button.blur();
      action();
    });
  }

  // Thumbs off: the page lost focus, a menu opened, the round ended.
  release() {
    this.#endStick();
    this.#endRam();
  }

  // ── The stick ──

  #reach() {
    return Math.max(42, Math.min(72, Math.min(window.innerWidth, window.innerHeight) * 0.15));
  }

  #stickDown(event) {
    if (this.#stickId !== null) return;
    event.preventDefault();
    this.#stickId = event.pointerId;
    try {
      this.#zone.setPointerCapture(event.pointerId);
    } catch {}
    const rect = this.#zone.getBoundingClientRect();
    this.#origin = { x: event.clientX, y: event.clientY };
    this.#base.style.left = `${event.clientX - rect.left}px`;
    this.#base.style.top = `${event.clientY - rect.top}px`;
    this.#base.style.bottom = 'auto';
    this.#base.classList.add('held');
    this.#base.classList.remove('hint');
    this.#place(event);
  }

  #stickMove(event) {
    if (event.pointerId !== this.#stickId) return;
    this.#place(event);
  }

  #stickUp(event) {
    if (event.pointerId !== this.#stickId) return;
    this.#endStick();
  }

  #endStick() {
    if (this.#stickId === null) return;
    try {
      this.#zone.releasePointerCapture(this.#stickId);
    } catch {}
    this.#stickId = null;
    this.#base.classList.remove('held');
    this.#base.style.left = '';
    this.#base.style.top = '';
    this.#base.style.bottom = '';
    this.#knob.style.transform = '';
    this.#send(0, 0);
  }

  #place(event) {
    const reach = this.#reach();
    let dx = event.clientX - this.#origin.x;
    let dy = event.clientY - this.#origin.y;
    const length = Math.hypot(dx, dy);
    // A thumb that runs past the rim drags the stick after it, so turning
    // back never has to cross the whole reach first.
    if (length > reach) {
      const over = length - reach;
      this.#origin.x += (dx / length) * over;
      this.#origin.y += (dy / length) * over;
      const rect = this.#zone.getBoundingClientRect();
      this.#base.style.left = `${this.#origin.x - rect.left}px`;
      this.#base.style.top = `${this.#origin.y - rect.top}px`;
      dx = (dx / length) * reach;
      dy = (dy / length) * reach;
    }
    this.#knob.style.transform = `translate(${dx.toFixed(1)}px, ${dy.toFixed(1)}px)`;
    const push = Math.min(1, Math.hypot(dx, dy) / reach);
    if (push < DEAD_ZONE) {
      this.#send(0, 0);
      return;
    }
    const scaled = (push - DEAD_ZONE) / (1 - DEAD_ZONE);
    const angle = Math.atan2(-dy, dx); // up is positive
    this.#send(Math.cos(angle) * scaled, Math.sin(angle) * scaled);
  }

  #send(x, y) {
    // Small changes are not news; the ring has room, but no need to fill it.
    if (Math.abs(x - this.#sent.x) < 0.01 && Math.abs(y - this.#sent.y) < 0.01 && (x !== 0 || y !== 0)) return;
    if (x === 0 && y === 0 && this.#sent.x === 0 && this.#sent.y === 0) return;
    this.#sent = { x, y };
    this.#actions.stick(x, y);
    if (Math.hypot(x, y) > 0.3) this.#actions.moved();
  }

  // ── The RAM button ──

  #ramDown(event) {
    if (this.#ramId !== null) return;
    event.preventDefault();
    this.#ramId = event.pointerId;
    try {
      this.#ram.setPointerCapture(event.pointerId);
    } catch {}
    this.#ram.classList.add('pressed');
    this.#actions.ram(true);
  }

  #ramUp(event) {
    if (event.pointerId !== this.#ramId) return;
    this.#endRam();
  }

  #endRam() {
    if (this.#ramId === null) return;
    try {
      this.#ram.releasePointerCapture(this.#ramId);
    } catch {}
    this.#ramId = null;
    this.#ram.classList.remove('pressed');
    this.#actions.ram(false);
  }

  // Once a frame, in play: the ring shows the ram, or the charge while held.
  render(s) {
    const charging = s.charge >= 0;
    const full = charging && s.charge >= 0.999;
    const straining = charging && s.charge >= 1.4;
    const ready = s.ram >= 0.999;
    const fill = Math.max(0, Math.min(1, charging ? s.charge : s.ram));
    this.#ram.style.setProperty('--fill', fill.toFixed(3));
    this.#ram.classList.toggle('charging', charging);
    this.#ram.classList.toggle('full', full && !straining);
    this.#ram.classList.toggle('straining', straining);
    this.#ram.classList.toggle('ready', ready && !charging);
    // Gold is the PERFECT window; after it the ram weakens.
    const text = straining ? 'TOO LONG' : full ? 'NOW!' : charging ? 'CHARGE' : 'RAM';
    if (this.#ramLabel.textContent !== text) this.#ramLabel.textContent = text;
  }
}
