// YOUR GAME: start here
//
// sfx.js — the game's musical and UI sounds, synthesized with WebAudio on the
// spot: no files to load, and no wait between an event and its sound.
//
// The impacts (rams, bumps, bumpers, shoves, clangs, a boss landing, falls),
// the dreidels' spin and scrape, and your charge (its spin-up and its release)
// are dom/game/audio.js: Rust worklets placed in the world around the camera.
// They run on this file's AudioContext and into its bus (`context`, `bus`),
// so mute, the limiter and `unlock` cover them too. The methods for those
// below stay as the fallback for when that module is not up yet or failed to
// load (and the rivals' dashes still whoosh here).
//
// Each event has a shape of its own, so it can be told apart without looking:
//
//   ram        a low thump under a wood crack      (fallback; audio.js)
//   bump       a small dry clack                   (fallback; audio.js)
//   charging   a hum that climbs, a ping when full   (fallback; audio.js)
//   ram away   a rising whoosh, a kick if charged    (rivals'; yours: audio.js)
//   bumper     a bright boing                      (fallback; audio.js)
//   shove      a dull thud                         (fallback; audio.js)
//   split      a glassy pop and a scatter of shards
//   dodge      a quick falling whoosh
//   slingshot  a whoosh up
//   boss       a drum roll and a horn as it comes, a thump as it lands, a
//              fanfare as it falls; a clang, a pop, a whirlwind, a growl
//   letter     a bell, one note higher for each letter held
//   miracle    the four notes, then a shimmer for as long as it lasts
//   knockout   a falling slide into a chord
//   combo      a rising chime, a step higher for each multiplier
//   life lost  a falling minor third
//   cut-in     a soft whoosh over a low bwong
//   night      a short fanfare at its start, a warm bell for its candle
//   victory    the long fanfare
//
// Positions are a pan, -1..1, left to right of the listener (audio.js `pan`).

const MASTER_LEVEL = 0.85;
// The room's share (−23 dB): a knock stays a knock, not a knock in a hall
// (the collisions' design: 100–200 ms after a hit ≥ 45 dB under it). `?room=0`
// turns it off, to hear the dry sound.
const ROOM_SEND = new URLSearchParams(location.search).get('room') === '0' ? 0 : 0.07;

// A small warm room's impulse response, made here (no file to load): a short
// dark tail (τ 50 ms) whose highs fall away (5 → 1.2 kHz), with no lows under
// 180 Hz to muddy it. No discrete early reflections: on short wooden knocks
// they read as a flam, a second hit.
function warmRoom(ctx) {
  const sr = ctx.sampleRate;
  const length = Math.round(sr * 0.35);
  const ir = ctx.createBuffer(2, length, sr);
  for (let ch = 0; ch < 2; ch++) {
    const data = ir.getChannelData(ch);
    let lp = 0;
    let hpIn = 0;
    let hpOut = 0;
    const hpA = Math.exp((-2 * Math.PI * 180) / sr);
    for (let i = 0; i < length; i++) {
      const t = i / sr;
      const fc = 5000 * (1200 / 5000) ** (t / 0.5);
      const a = 1 - Math.exp((-2 * Math.PI * fc) / sr);
      lp += a * ((Math.random() * 2 - 1) - lp);
      // one-pole high-pass
      hpOut = hpA * (hpOut + lp - hpIn);
      hpIn = lp;
      const onset = Math.min(1, t / 0.012);
      data[i] = hpOut * Math.exp(-t / 0.05) * onset * 0.053;
    }
  }
  return ir;
}
// More than this many sounds starting within a tenth of a second is noise.
const MAX_BURST = 10;
// The charge hum sits under everything: it lasts, so it stays quiet.
const CHARGE_LEVEL = 0.045;

const semitones = (root, steps) => root * 2 ** (steps / 12);
const clamp01 = (value) => Math.max(0, Math.min(1, value));

export class Sfx {
  #ctx = null;
  #master = null;
  #noise = null;
  #shimmer = null;
  #charge = null;
  #muted;
  #recent = [];

  constructor(muted = false) {
    this.#muted = muted;
  }

  get muted() {
    return this.#muted;
  }

  // The AudioContext (null until the first gesture) and the bus everything
  // goes into, before the mute and the limiter: audio.js plays into it.
  get context() {
    return this.#ctx;
  }

  get bus() {
    return this.#master;
  }

  setMuted(muted) {
    this.#muted = muted;
    if (!this.#ctx) return;
    this.#master.gain.setTargetAtTime(muted ? 0 : MASTER_LEVEL, this.#ctx.currentTime, 0.01);
  }

  // Call from a key or pointer handler: browsers allow sound only after one.
  // Safe to call on every gesture, and harmless where WebAudio is missing.
  unlock() {
    try {
      if (!this.#ctx) this.#create();
      if (this.#ctx && this.#ctx.state !== 'running') this.#ctx.resume().catch(() => {});
    } catch (err) {
      console.warn('[sfx] sound is off:', err);
      this.#ctx = null;
    }
  }

  #create() {
    const Context = window.AudioContext;
    if (!Context) return;
    const ctx = new Context({ latencyHint: 'interactive' });
    // The limiter catches peaks only. (A DynamicsCompressorNode adds makeup
    // gain by its own formula: at the old −14 dB / ratio 8 that lifted every
    // quiet sound about 7 dB and squeezed the impacts against the movement.)
    const limiter = new DynamicsCompressorNode(ctx, {
      threshold: -8,
      knee: 4,
      ratio: 12,
      attack: 0.002,
      release: 0.15,
    });
    // Warmth (2026-12-04): a gentle shelf off the top, and a small warm room
    // (a table in a living room: a short dark tail) that everything sits in
    // a little.
    const shelf = new BiquadFilterNode(ctx, { type: 'highshelf', frequency: 4500, gain: -2.5 });
    const room = new ConvolverNode(ctx, { buffer: warmRoom(ctx), disableNormalization: true });
    const roomSend = new GainNode(ctx, { gain: ROOM_SEND });
    const master = new GainNode(ctx, { gain: this.#muted ? 0 : MASTER_LEVEL });
    master.connect(shelf).connect(limiter).connect(ctx.destination);
    master.connect(roomSend).connect(room).connect(limiter);

    const noise = ctx.createBuffer(1, ctx.sampleRate, ctx.sampleRate);
    const data = noise.getChannelData(0);
    for (let i = 0; i < data.length; i++) data[i] = Math.random() * 2 - 1;

    this.#ctx = ctx;
    this.#master = master;
    this.#noise = noise;
  }

  get #ready() {
    return this.#ctx?.state === 'running' && !this.#muted;
  }

  #admit() {
    if (!this.#ready) return false;
    const now = this.#ctx.currentTime;
    this.#recent = this.#recent.filter((time) => now - time < 0.1);
    if (this.#recent.length >= MAX_BURST) return false;
    this.#recent.push(now);
    return true;
  }

  // ── The two voices everything is made of ─────────────────────────────────

  #envelope({ at, attack, decay, gain, pan }) {
    const ctx = this.#ctx;
    const amp = new GainNode(ctx, { gain: 0 });
    amp.gain.setValueAtTime(0, at);
    amp.gain.linearRampToValueAtTime(gain, at + attack);
    amp.gain.exponentialRampToValueAtTime(0.0001, at + attack + decay);
    const panner = new StereoPannerNode(ctx, { pan: Math.max(-1, Math.min(1, pan)) * 0.6 });
    amp.connect(panner).connect(this.#master);
    const release = () => {
      amp.disconnect();
      panner.disconnect();
    };
    return { amp, until: at + attack + decay + 0.02, release };
  }

  #tone({ freq, to = freq, type = 'sine', delay = 0, attack = 0.002, decay = 0.15, gain = 0.3, pan = 0 }) {
    const at = this.#ctx.currentTime + delay;
    const { amp, until, release } = this.#envelope({ at, attack, decay, gain, pan });
    const osc = new OscillatorNode(this.#ctx, { type, frequency: freq });
    osc.frequency.setValueAtTime(freq, at);
    if (to !== freq) osc.frequency.exponentialRampToValueAtTime(to, at + attack + decay);
    osc.connect(amp);
    osc.onended = release;
    osc.start(at);
    osc.stop(until);
  }

  #hiss({ freq, to = freq, q = 1, filter = 'bandpass', delay = 0, attack = 0.002, decay = 0.1, gain = 0.3, pan = 0 }) {
    const at = this.#ctx.currentTime + delay;
    const { amp, until, release } = this.#envelope({ at, attack, decay, gain, pan });
    const source = new AudioBufferSourceNode(this.#ctx, { buffer: this.#noise, loop: true });
    const shape = new BiquadFilterNode(this.#ctx, { type: filter, frequency: freq, Q: q });
    shape.frequency.setValueAtTime(freq, at);
    if (to !== freq) shape.frequency.exponentialRampToValueAtTime(to, at + attack + decay);
    source.connect(shape).connect(amp);
    source.onended = () => {
      shape.disconnect();
      release();
    };
    source.start(at, Math.random() * 0.5);
    source.stop(until);
  }

  // ── The sounds ───────────────────────────────────────────────────────────

  // The page went away: silence at once, until the next gesture.
  suspend() {
    if (this.#ctx?.state === 'running') this.#ctx.suspend().catch(() => {});
  }

  bump(strength, pan) {
    if (!this.#admit()) return;
    const vary = 0.92 + Math.random() * 0.16;
    this.#hiss({ freq: 2100 * vary, q: 3, decay: 0.05, gain: 0.25 + strength * 0.4, pan });
    this.#tone({ freq: 520 * vary, to: 380, decay: 0.07, gain: 0.12, pan });
  }

  // `big`: the player is in it.
  ram(big, pan) {
    if (!this.#admit()) return;
    const level = big ? 1 : 0.4;
    const vary = 0.94 + Math.random() * 0.12;
    this.#tone({ freq: 170 * vary, to: 48, decay: 0.24, gain: 0.8 * level, pan });
    this.#hiss({ freq: 1500 * vary, q: 1.2, decay: 0.09, gain: 0.9 * level, pan });
    this.#hiss({ freq: 4200, q: 5, decay: 0.04, gain: 0.4 * level, pan });
    this.#tone({ freq: 760 * vary, to: 560, type: 'triangle', decay: 0.1, gain: 0.2 * level, pan });
  }

  rammed(pan) {
    if (!this.#admit()) return;
    this.#tone({ freq: 120, to: 40, decay: 0.3, gain: 0.8, pan });
    this.#hiss({ freq: 700, q: 0.8, decay: 0.16, gain: 0.7, pan });
    this.#tone({ freq: 330, to: 150, type: 'sawtooth', decay: 0.18, gain: 0.12, pan });
  }

  // `charge`: 0..1, how long the player held it (rivals' rams are 0).
  dash(mine, pan, charge = 0) {
    if (!this.#admit()) return;
    const power = clamp01(charge);
    const gain = (mine ? 0.45 : 0.22) * (1 + power * 0.4);
    this.#hiss({ freq: 500, to: 3200 + power * 2400, q: 1.5, attack: 0.02, decay: 0.16 + power * 0.08, gain, pan });
    if (power > 0.5) this.#tone({ freq: 150, to: 55, decay: 0.2, gain: 0.3 * power, pan });
  }

  // Let go in the window: a bright chime over the whoosh.
  perfect(pan) {
    if (!this.#admit()) return;
    this.#tone({ freq: 1318, decay: 0.12, gain: 0.16, pan });
    this.#tone({ freq: 1976, delay: 0.04, decay: 0.2, gain: 0.14, pan });
  }

  // ── The charge: a hum for as long as the key is held ─────────────────────

  get charging() {
    return this.#charge !== null;
  }

  startCharge() {
    if (!this.#ready) return;
    this.stopCharge();
    const ctx = this.#ctx;
    const amp = new GainNode(ctx, { gain: 0 });
    amp.gain.setTargetAtTime(CHARGE_LEVEL, ctx.currentTime, 0.02);
    const filter = new BiquadFilterNode(ctx, { type: 'lowpass', frequency: 500, Q: 1 });
    // Soft on purpose: it is held for a long time. A triangle for the body, a
    // sine an octave up and a little off for a slow beat.
    const voices = [
      new OscillatorNode(ctx, { type: 'triangle', frequency: 110 }),
      new OscillatorNode(ctx, { type: 'sine', frequency: 220.8 }),
    ];
    for (const osc of voices) {
      osc.connect(filter);
      osc.start();
    }
    filter.connect(amp).connect(this.#master);
    this.#charge = { amp, filter, voices, full: false };
  }

  // Once a frame while charging, from HUD5: the pitch and brightness follow
  // the charge, and a full one pings once and then goes quiet (holding at
  // full is a held breath, not a drone; the meter says when to let go).
  chargeLevel(level) {
    const charge = this.#charge;
    if (!charge) return;
    const now = this.#ctx.currentTime;
    const power = clamp01(level);
    const freq = 110 * 2 ** power;
    charge.voices[0].frequency.setTargetAtTime(freq, now, 0.03);
    charge.voices[1].frequency.setTargetAtTime(freq * 2.007, now, 0.03);
    charge.filter.frequency.setTargetAtTime(500 + power * 700, now, 0.03);
    const gain = power >= 0.999 ? CHARGE_LEVEL * 0.3 : CHARGE_LEVEL * (1 + power * 0.25);
    charge.amp.gain.setTargetAtTime(gain, now, power >= 0.999 ? 0.12 : 0.05);
    if (power >= 0.999 && !charge.full) {
      charge.full = true;
      this.#tone({ freq: 1760, decay: 0.16, gain: 0.12 });
      this.#tone({ freq: 2637, delay: 0.04, decay: 0.22, gain: 0.08 });
    }
  }

  stopCharge() {
    const charge = this.#charge;
    if (!charge) return;
    this.#charge = null;
    const now = this.#ctx.currentTime;
    charge.amp.gain.cancelScheduledValues(now);
    charge.amp.gain.setTargetAtTime(0, now, 0.02);
    for (const osc of charge.voices) osc.stop(now + 0.15);
    charge.voices[0].onended = () => {
      charge.filter.disconnect();
      charge.amp.disconnect();
    };
  }

  // A post kicked someone: a sprung note that shakes as it fades.
  bumper(strength, pan) {
    if (!this.#admit()) return;
    const ctx = this.#ctx;
    const at = ctx.currentTime;
    const decay = 0.38;
    const gain = 0.12 + clamp01(strength) * 0.16;
    const { amp, until, release } = this.#envelope({ at, attack: 0.004, decay, gain, pan });
    const osc = new OscillatorNode(ctx, { type: 'triangle', frequency: 330 });
    osc.frequency.setValueAtTime(330, at);
    osc.frequency.exponentialRampToValueAtTime(190, at + decay);
    const wobble = new OscillatorNode(ctx, { frequency: 21 });
    const depth = new GainNode(ctx, { gain: 0 });
    depth.gain.setValueAtTime(70, at);
    depth.gain.exponentialRampToValueAtTime(1, at + decay);
    wobble.connect(depth).connect(osc.frequency);
    osc.connect(amp);
    osc.onended = () => {
      wobble.disconnect();
      depth.disconnect();
      release();
    };
    osc.start(at);
    wobble.start(at);
    osc.stop(until);
    wobble.stop(until);
    this.#hiss({ freq: 3000, q: 2, decay: 0.03, gain: 0.15 + clamp01(strength) * 0.15, pan });
  }

  shove(strength, mine, pan) {
    if (!this.#admit()) return;
    const level = (mine ? 1 : 0.45) * (0.4 + 0.6 * clamp01(strength));
    this.#tone({ freq: 95, to: 50, decay: 0.18, gain: 0.55 * level, pan });
    this.#hiss({ freq: 320, filter: 'lowpass', q: 0.7, decay: 0.1, gain: 0.45 * level, pan });
  }

  // A splitter came apart: a pop, a hiss, and shards at odd pitches.
  split(pan) {
    if (!this.#admit()) return;
    this.#tone({ freq: 900, to: 2400, decay: 0.05, gain: 0.18, pan });
    this.#hiss({ freq: 6000, filter: 'highpass', q: 0.7, decay: 0.18, gain: 0.22, pan });
    for (const freq of [2637, 3322, 3951, 4699, 5588]) {
      this.#tone({
        freq: freq * (0.97 + Math.random() * 0.06),
        delay: Math.random() * 0.07,
        decay: 0.12 + Math.random() * 0.12,
        gain: 0.05,
        pan: pan + (Math.random() - 0.5) * 0.6,
      });
    }
  }

  dodge(pan) {
    if (!this.#admit()) return;
    this.#hiss({ freq: 3200, to: 900, q: 2, attack: 0.012, decay: 0.12, gain: 0.28, pan });
  }

  // A ram turned away by spawn protection: a light glassy tink, nothing
  // like a hit.
  shielded(pan) {
    if (!this.#admit()) return;
    this.#tone({ freq: 1320, to: 1180, type: 'triangle', decay: 0.12, gain: 0.07, pan });
    this.#tone({ freq: 1980, delay: 0.04, decay: 0.16, gain: 0.045, pan });
  }

  slingshot(pan) {
    if (!this.#admit()) return;
    this.#hiss({ freq: 400, to: 5000, q: 1.2, attack: 0.05, decay: 0.28, gain: 0.3, pan });
    this.#tone({ freq: 180, to: 720, type: 'triangle', attack: 0.05, decay: 0.25, gain: 0.08, pan });
  }

  notReady() {
    if (!this.#admit()) return;
    this.#tone({ freq: 190, to: 160, type: 'square', decay: 0.07, gain: 0.07 });
  }

  telegraph(pan) {
    if (!this.#admit()) return;
    this.#tone({ freq: 230, to: 700, type: 'sawtooth', attack: 0.3, decay: 0.38, gain: 0.09, pan });
  }

  coin(recharged, pan) {
    if (!this.#admit()) return;
    this.#tone({ freq: 1568, decay: 0.09, gain: 0.18, pan });
    this.#tone({ freq: 2093, delay: 0.055, decay: 0.16, gain: 0.18, pan });
    if (recharged) this.#tone({ freq: 3136, delay: 0.11, decay: 0.22, gain: 0.12, pan });
  }

  // The Pot paid out: coins all over, then the last one rings.
  jackpot(pan) {
    if (!this.#admit()) return;
    const scale = [0, 2, 4, 7, 9, 12, 14, 16, 19, 21, 24];
    for (let i = 0; i < 12; i++) {
      this.#tone({
        freq: semitones(1318.5, scale[Math.floor(Math.random() * scale.length)]),
        delay: i * 0.045 + Math.random() * 0.02,
        decay: 0.12,
        gain: 0.11 - i * 0.005,
        pan: pan + (Math.random() - 0.5) * 0.8,
      });
    }
    this.#tone({ freq: 2093, delay: 0.58, decay: 0.4, gain: 0.12, pan });
  }

  steal(pan) {
    if (!this.#admit()) return;
    this.#tone({ freq: 900, to: 760, decay: 0.07, gain: 0.05, pan });
  }

  // `held`: how many letters are held with this one.
  letter(held, pan) {
    if (!this.#admit()) return;
    const root = semitones(587.33, [0, 4, 7, 12][Math.max(0, Math.min(3, held - 1))]);
    this.#tone({ freq: root, decay: 0.5, gain: 0.3, pan });
    this.#tone({ freq: root * 2.76, decay: 0.22, gain: 0.1, pan });
  }

  // Miracle Spin is still on after a pause.
  resumeMiracle() {
    if (this.#ready) this.#startShimmer();
  }

  miracle() {
    if (!this.#ready) return;
    [0, 4, 7, 12].forEach((step, i) => {
      const freq = semitones(523.25, step);
      this.#tone({ freq, type: 'triangle', delay: i * 0.1, decay: i === 3 ? 0.9 : 0.3, gain: 0.35 });
      this.#tone({ freq: freq * 2, delay: i * 0.1, decay: 0.3, gain: 0.1 });
    });
    this.#hiss({ freq: 2000, to: 8000, q: 0.7, attack: 0.3, decay: 0.7, gain: 0.15 });
    this.#startShimmer();
  }

  #startShimmer() {
    this.endMiracle();
    const ctx = this.#ctx;
    const amp = new GainNode(ctx, { gain: 0 });
    amp.gain.setTargetAtTime(0.035, ctx.currentTime + 0.4, 0.2);
    amp.connect(this.#master);
    const voices = [1046.5, 1052, 1568, 1575].map((frequency) => {
      const osc = new OscillatorNode(ctx, { type: 'sine', frequency });
      osc.connect(amp);
      osc.start();
      return osc;
    });
    this.#shimmer = { amp, voices };
  }

  endMiracle() {
    if (!this.#shimmer) return;
    const { amp, voices } = this.#shimmer;
    this.#shimmer = null;
    const now = this.#ctx.currentTime;
    amp.gain.cancelScheduledValues(now);
    amp.gain.setTargetAtTime(0, now, 0.08);
    for (const osc of voices) osc.stop(now + 0.5);
    voices[0].onended = () => amp.disconnect();
  }

  knockout(doubled, pan) {
    if (!this.#ready) return;
    this.#tone({ freq: 1250, to: 300, decay: 0.26, gain: 0.2, pan });
    for (const step of doubled ? [0, 4, 7, 12, 16] : [0, 4, 7]) {
      this.#tone({
        freq: semitones(659.25, step),
        type: 'triangle',
        delay: 0.16,
        decay: 0.45,
        gain: 0.17,
      });
    }
  }

  // `pot`: into the hole in the middle, which ends in a plunk.
  fall(mine, pan, pot = false) {
    if (!this.#admit()) return;
    this.#tone({ freq: mine ? 700 : 500, to: 170, decay: 0.28, gain: mine ? 0.2 : 0.07, pan });
    if (pot) this.#tone({ freq: 140, to: 70, delay: 0.26, decay: 0.2, gain: 0.25, pan });
  }

  // 2..5: one step up the major chord per multiplier, from a fourth below.
  combo(multiplier) {
    if (!this.#ready) return;
    const step = [0, 4, 7, 12][Math.max(0, Math.min(3, multiplier - 2))];
    const freq = semitones(1046.5, step);
    this.#tone({ freq: semitones(freq, -5), decay: 0.1, gain: 0.12 });
    this.#tone({ freq, delay: 0.06, decay: 0.35, gain: 0.18 });
    this.#tone({ freq: freq * 2.76, delay: 0.06, decay: 0.15, gain: 0.05 });
  }

  // kind: 0 a knockout, 1 Miracle Spin (which has its own sound), 2 a night.
  cutin(kind) {
    if (!this.#ready) return;
    this.#hiss({ freq: 300, to: 1800, filter: 'lowpass', q: 0.7, attack: 0.08, decay: 0.3, gain: 0.14 });
    if (kind === 1) return;
    const root = kind === 2 ? 130.81 : 98;
    this.#tone({ freq: root, to: root * 0.86, attack: 0.01, decay: 0.7, gain: 0.22 });
    this.#tone({ freq: root * 1.5, type: 'triangle', attack: 0.01, decay: 0.4, gain: 0.05 });
  }

  // A night begins: up a fifth and an octave.
  nightIntro() {
    if (!this.#ready) return;
    [0, 7, 12].forEach((step, i) => {
      const freq = semitones(523.25, step);
      this.#tone({ freq, type: 'triangle', delay: i * 0.11, decay: i === 2 ? 0.5 : 0.18, gain: 0.22 });
      if (i === 2) this.#tone({ freq: freq * 2, delay: 0.22, decay: 0.3, gain: 0.06 });
    });
  }

  // A candle catches: a warm bell, one step up the scale per candle, so the
  // eighth is an octave over the first.
  candle(lit) {
    if (!this.#ready) return;
    const root = semitones(392, [0, 2, 4, 5, 7, 9, 11, 12][Math.max(1, Math.min(8, lit)) - 1]);
    this.#hiss({ freq: 1200, to: 400, filter: 'lowpass', attack: 0.05, decay: 0.35, gain: 0.05 });
    this.#tone({ freq: root, attack: 0.005, decay: 1.6, gain: 0.26 });
    this.#tone({ freq: root / 2, type: 'triangle', attack: 0.01, decay: 1.2, gain: 0.1 });
    this.#tone({ freq: root * 2, decay: 1.0, gain: 0.07 });
    this.#tone({ freq: root * 3.01, decay: 0.5, gain: 0.04 });
  }

  // All eight nights: a run up to the chord, rung out under a shimmer.
  victory() {
    if (!this.#ready) return;
    [-5, 0, 4, 7].forEach((step, i) => {
      this.#tone({ freq: semitones(523.25, step), type: 'triangle', delay: i * 0.12, decay: 0.3, gain: 0.24 });
    });
    for (const step of [0, 4, 7, 12]) {
      const freq = semitones(523.25, step);
      this.#tone({ freq, type: 'triangle', delay: 0.5, attack: 0.01, decay: 1.5, gain: 0.14 });
      this.#tone({ freq: freq * 2, delay: 0.5, decay: 0.9, gain: 0.04 });
    }
    [12, 16, 19, 24].forEach((step, i) => {
      this.#tone({ freq: semitones(1046.5, step), delay: 0.62 + i * 0.08, decay: 0.4, gain: 0.06 });
    });
    this.#hiss({ freq: 2000, to: 8000, q: 0.7, delay: 0.5, attack: 0.4, decay: 1.0, gain: 0.1 });
  }

  // ── The bosses ───────────────────────────────────────────────────────────

  // A boss is coming: a low drum roll and a minor horn falling into place.
  bossIntro() {
    if (!this.#ready) return;
    for (let i = 0; i < 8; i++) {
      this.#tone({ freq: 70, to: 45, delay: i * 0.07, decay: 0.12, gain: 0.25 + i * 0.04 });
      this.#hiss({ freq: 220, filter: 'lowpass', delay: i * 0.07, decay: 0.06, gain: 0.12 + i * 0.02 });
    }
    [0, 3, 7].forEach((step, i) => {
      const freq = semitones(196, step);
      this.#tone({ freq, type: 'sawtooth', delay: 0.56 + i * 0.05, attack: 0.03, decay: 0.9, gain: 0.07 });
      this.#tone({ freq: freq / 2, type: 'triangle', delay: 0.56, attack: 0.02, decay: 1.0, gain: 0.12 });
    });
  }

  // It lands: the table shakes.
  bossLand(pan) {
    if (!this.#ready) return;
    this.#tone({ freq: 90, to: 28, decay: 0.6, gain: 0.9, pan });
    this.#hiss({ freq: 400, filter: 'lowpass', q: 0.6, decay: 0.35, gain: 0.7, pan });
    this.#hiss({ freq: 2600, q: 1.5, delay: 0.02, decay: 0.12, gain: 0.25, pan });
  }

  // Beaten: a big rising fanfare.
  bossDown() {
    if (!this.#ready) return;
    [0, 4, 7, 12].forEach((step, i) => {
      this.#tone({ freq: semitones(392, step), type: 'triangle', delay: i * 0.09, decay: 0.25, gain: 0.22 });
    });
    for (const step of [12, 16, 19, 24]) {
      this.#tone({ freq: semitones(392, step), type: 'triangle', delay: 0.4, attack: 0.01, decay: 1.1, gain: 0.1 });
    }
    this.#hiss({ freq: 1500, to: 7000, q: 0.7, delay: 0.38, attack: 0.2, decay: 0.8, gain: 0.08 });
  }

  // Metal on metal: the Golden Giant shrugs off a ram.
  clang(pan) {
    if (!this.#admit()) return;
    for (const freq of [523, 1307, 2093, 3389]) {
      this.#tone({ freq: freq * (0.98 + Math.random() * 0.04), decay: 0.5, gain: 0.08, pan });
    }
    this.#hiss({ freq: 5000, q: 3, decay: 0.05, gain: 0.25, pan });
  }

  // A little one pops out.
  hatch(pan) {
    if (!this.#admit()) return;
    this.#tone({ freq: 500, to: 1400, decay: 0.08, gain: 0.18, pan });
    this.#tone({ freq: 1400, to: 2100, delay: 0.07, decay: 0.1, gain: 0.1, pan });
  }

  // The whirlwind builds...
  spinUp(pan) {
    if (!this.#admit()) return;
    this.#hiss({ freq: 300, to: 3000, q: 2.5, attack: 1.1, decay: 0.25, gain: 0.3, pan });
    this.#tone({ freq: 110, to: 440, type: 'sawtooth', attack: 1.1, decay: 0.2, gain: 0.05, pan });
  }

  // ...and goes.
  blast(pan) {
    if (!this.#admit()) return;
    this.#tone({ freq: 120, to: 35, decay: 0.5, gain: 0.7, pan });
    this.#hiss({ freq: 3500, to: 300, q: 0.8, decay: 0.55, gain: 0.55, pan });
  }

  // A ram broke the spin-up: a bonk.
  stopped(pan) {
    if (!this.#admit()) return;
    this.#tone({ freq: 880, to: 220, type: 'triangle', decay: 0.25, gain: 0.22, pan });
    this.#tone({ freq: 1760, delay: 0.05, decay: 0.15, gain: 0.08, pan });
  }

  // A growl: angrier now.
  angry(pan) {
    if (!this.#admit()) return;
    this.#tone({ freq: 82, to: 65, type: 'sawtooth', attack: 0.04, decay: 0.45, gain: 0.16, pan });
    this.#tone({ freq: 87, to: 69, type: 'square', attack: 0.04, decay: 0.45, gain: 0.06, pan });
  }

  // On the lip: a creak, rocking.
  teeter(pan) {
    if (!this.#admit()) return;
    [0, 0.18, 0.36].forEach((delay, i) => {
      this.#tone({ freq: i % 2 ? 330 : 294, to: i % 2 ? 300 : 320, type: 'triangle', delay, decay: 0.16, gain: 0.12, pan });
    });
  }

  lostLife() {
    if (!this.#ready) return;
    this.#tone({ freq: 392, type: 'triangle', decay: 0.25, gain: 0.3 });
    this.#tone({ freq: 329.63, type: 'triangle', delay: 0.17, decay: 0.5, gain: 0.3 });
  }

  respawn() {
    if (!this.#admit()) return;
    this.#tone({ freq: 330, to: 660, decay: 0.2, gain: 0.14 });
  }

  count() {
    if (!this.#ready) return;
    this.#tone({ freq: 660, decay: 0.12, gain: 0.22 });
  }

  go() {
    if (!this.#ready) return;
    this.#tone({ freq: 990, decay: 0.35, gain: 0.3 });
    this.#tone({ freq: 1320, decay: 0.35, gain: 0.15 });
  }

  roundOver(record) {
    if (!this.#ready) return;
    const notes = record ? [0, 4, 7, 12, 7, 12] : [0, -3, -5];
    notes.forEach((step, i) => {
      this.#tone({ freq: semitones(523.25, step), type: 'triangle', delay: i * 0.14, decay: 0.4, gain: 0.25 });
    });
  }
}
