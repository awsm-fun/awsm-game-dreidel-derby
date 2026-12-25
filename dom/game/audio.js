// audio.js — the game's impacts, its dreidels' movement and your charge, in
// the world.
//
// Three Rust AudioWorklets (audio/worklets/), played by the Rust module audio/
// (awsm-audio-player) from the awsm-audio project in audio-project/:
//
//   body    each dreidel, voiced: its movement and its collisions (below)
//   impact  the floor below, the Pot, a teeter: one-shots
//
// A dreidel's body is one voice (audio/worklets/spin) for all its sound, so
// its knocks are its own wood, panned with it: a hollow pock and the tok that
// names it (each dreidel a step apart in pitch), the other party's few modes,
// the board under it. It shapes runs of contacts live: a rattle of bumps gets
// quieter, softer and duller; two within 25 ms are one thud; faster than
// ~6 a second they become a rub.
//
//   move    a dreidel's movement: wood sliding on wood, a soft dark "hrrsh"
//           louder and brighter as it slips faster (pushing, braking,
//           turning), a judder when thrown, a faint sway when spinning in
//           place, dull thuds when it wobbles; panned with it, quiet, far
//           under the collisions. Silent standing still (yours: a whisper)
//   charge  your ram's charge, the one magical sound: a shimmering spin-up
//           that climbs with the charge, a gold bloom at full, a whoosh with
//           a glittering tail when you let go (brighter for PERFECT)
//
// Each is placed where it happened, around a listener that follows the camera
// (the app's LISTENER cue), so a hit on your left is on your left whichever
// way the camera faces.
//
// The rest of the sound is dom/game/sfx.js: this runs on its AudioContext and
// into its bus, so mute, the limiter and the first-gesture unlock cover both.
// Until the module is up (it loads once the scene is on screen, and starts on
// the first gesture) or if it fails, `strike` returns false and the caller
// plays sfx.js's own version.
//
// The sounds (the worklet's kinds):
//
//   BUMP       two dreidels knock: one tok soft, a "trrk" of faces hard
//   RAM        yours lands: wood crack, board thump, the faces chatter; a
//              charged one cracks brighter and booms lower; PERFECT rings tin
//   RAMMED     you are rammed: darker, a heavier thud, a skid
//   RIVALS     a rival rams a rival
//   BUMPER     a post kicks: a hollow wood block and its spring
//   SHOVE      a Bully, Heavy or boss pushes you: a blunt thud, feet sliding
//   CLANG      a ram bounces off armour: gold rings, longer the harder
//   BOSS_LAND  a giant lands: the board booms, the table's bits rattle
//   TEETER     a giant on the lip: wood creaks as it rocks
//   FALL       off the edge: a scrape over the lip, then the floor below
//   POT        into the Pot: its brass rim, the felt, the gelt

export const IMPACT = {
  BUMP: 0,
  RAM: 1,
  RAMMED: 2,
  RIVALS: 3,
  BUMPER: 4,
  SHOVE: 5,
  CLANG: 6,
  BOSS_LAND: 7,
  TEETER: 8,
  FALL: 9,
  POT: 10,
};

// SOUND_* in game.h: the flags word of an event cue; its slot above bit 8
// (SOUND_SLOT_SHIFT): whose body a bumper, shove or landing knocks.
export const SOUND = { PERFECT: 1, MIRACLE: 2, ARMORED: 4, BOSS: 8, MINE: 16 };
export const SOUND_SLOT_SHIFT = 8;

// What knocked a body (the movement worklet's `hit_guest`): armour, a bumper
// post, the board's lip (going over the edge), the board itself (a giant
// landing); a shove is a dreidel, shoving.
export const KNOCK = { DREIDEL: 0, ARMOUR: 1, BUMPER: 2, LIP: 3, BOARD: 4 };
// The `flags` of a knock: 1 this body did the hitting, 8 golden armour, 16 a
// shove.
export const KNOCK_FLAG = { RAMMED: 1, GOLDEN: 8, SHOVE: 16 };

// How far from the camera's target the listener sits (audio/src/sound.rs
// LISTEN_DISTANCE): sfx.js's pan uses the same pose.
const LISTEN_DISTANCE = 3.0;

const sub = (a, b) => [a[0] - b[0], a[1] - b[1], a[2] - b[2]];
const dot = (a, b) => a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
const len = (a) => Math.sqrt(dot(a, a));

export class WorldSound {
  #module = null;
  #project = null;
  #audio = null;
  #starting = false;
  #failed = false;
  #hrtf;
  #baseUrl;
  #loading = null;
  #pose = { at: [0, 4, 3], forward: [0, -0.8, -0.6], right: [1, 0, 0] };
  #camera = null;
  // While a movement audition plays, the game's own beds wait.
  #auditioning = 0;

  // `hrtf`: a desktop (more voices, HRTF for the spin); false on a phone.
  constructor(baseUrl, { hrtf = true } = {}) {
    this.#hrtf = hrtf;
    this.#baseUrl = baseUrl;
  }

  // Starts loading the module and the project (once: later calls return the
  // same promise, which never rejects). dom/game.js calls it once the scene
  // is up (2026-12-07): its ~0.5 MB and its compile are not needed before the
  // first gesture, and on a phone's first visit they only slowed the scene's
  // download. Until it is in, sfx.js plays instead, as it does if it fails.
  load() {
    this.#loading ??= this.#load(this.#baseUrl);
    return this.#loading;
  }

  async #load(baseUrl) {
    try {
      // Relative to this module (dist/game/). Dynamic, so a missing build
      // only loses these sounds.
      const module = await import('../audio/audio.js');
      await module.default();
      this.#project = await module.AudioProject.load(baseUrl);
      this.#module = module;
    } catch (err) {
      this.#fail(err);
    }
  }

  #fail(err) {
    if (this.#failed) return;
    this.#failed = true;
    this.#audio = null;
    console.error('[audio] world sound is off (sfx.js plays instead):', err);
  }

  // The page's AudioContext exists (after a gesture): start the voices on it,
  // into `bus`. Safe to call on every gesture.
  attach(ctx, bus) {
    if (this.#audio || this.#starting || this.#failed || !this.#project || !ctx || !bus) return;
    this.#starting = true;
    const project = this.#project;
    this.#project = null;
    this.#module.Audio.create(project, ctx, bus, this.#hrtf).then(
      (audio) => {
        this.#audio = audio;
        if (this.#camera) audio.camera(...this.#camera);
      },
      (err) => this.#fail(err),
    );
  }

  get ready() {
    return this.#audio !== null;
  }

  // The camera's eye and target (GAME_CUE_LISTENER).
  camera(ex, ey, ez, tx, ty, tz) {
    this.#camera = [ex, ey, ez, tx, ty, tz];
    const d = [tx - ex, ty - ey, tz - ez];
    const dist = len(d);
    if (dist > 1e-3) {
      const forward = d.map((v) => v / dist);
      const back = Math.min(dist, LISTEN_DISTANCE);
      // Level right: forward × up.
      const r = [-forward[2], 0, forward[0]];
      const rl = len(r) || 1;
      this.#pose = {
        at: [tx - forward[0] * back, ty - forward[1] * back, tz - forward[2] * back],
        forward,
        right: r.map((v) => v / rl),
      };
    }
    this.#call((audio) => audio.camera(ex, ey, ez, tx, ty, tz));
  }

  // Left/right of the listener, -1..1, for sfx.js's own positional sounds.
  pan(at) {
    if (!at) return 0;
    const d = sub(at, this.#pose.at);
    const l = len(d);
    if (l < 1e-3) return 0;
    return Math.max(-1, Math.min(1, (dot(d, this.#pose.right) / l) * 1.4));
  }

  // A strike (IMPACT.*): false if it could not be voiced here.
  strike(kind, strength, at, sizeA = 1, sizeB = 1, ring = 0, level = 1) {
    if (!this.#audio || !at) return false;
    const [x, y, z] = at;
    return this.#call((audio) => audio.impact(kind, strength, x, y, z, sizeA || 1, sizeB || 1, ring, level));
  }

  // Two dreidels met (a CLASH cue): their wooden bodies ring, in the bed
  // voices. `kind` HIT.*, `v` the closing speed m/s, winner and loser track
  // slots and sizes, the SOUND_* flags. False if not voiced here.
  collide(kind, v, winner, loser, winnerSize, loserSize, flags, at) {
    if (!this.#audio || !at) return false;
    const [x, y, z] = at;
    return this.#call((audio) =>
      audio.collide(kind, v, winner, loser, winnerSize || 1, loserSize || 1, flags, x, y, z),
    );
  }

  // A dreidel's body knocked by something else (KNOCK.*: a bumper post, the
  // board under a landing giant, a shove, armour), at closing speed `v`.
  knock(slot, v, size, guest, at, { guestSize = 1, flags = 0 } = {}) {
    if (!this.#audio || !at) return false;
    const [x, y, z] = at;
    return this.#call((audio) => audio.knock(slot, v, size || 1, guest, guestSize || 1, flags, x, y, z));
  }

  // The dreidels on the board, for their beds: a Float32Array of 14 numbers
  // each (slot, x, y, z, vx, vz, spin rad/s, size, 1 if yours, along and lat
  // m/s², skid, wobble, press: game.js sendBeds). Empty: all quiet.
  beds(data) {
    if (performance.now() < this.#auditioning) return;
    this.#call((audio) => audio.beds(data));
  }

  // Plays your dreidel's movement sound alone through the game's path, along
  // a made-up path (in the console: dreidelSound.auditionMove('roll'); with
  // no name, lists them). Each scene: speed m/s, turn rad/s, spin rad/s,
  // skid, wobble over time t (s).
  auditionMove(name) {
    const scenes = {
      // still, the slow turn: should be all but silent
      idle: { secs: 2.5, at: () => ({ v: 0, turn: 0, spin: 1.2 }) },
      // push off to 3 m/s, cruise, brake to a stop
      roll: {
        secs: 3.2,
        at: (t) => ({ v: t < 0.4 ? 7.5 * t : t < 2.0 ? 3 : Math.max(0, 3 - 7.5 * (t - 2.0)), turn: 0, spin: 2 }),
      },
      // cruising, weaving left and right
      weave: { secs: 3.5, at: (t) => ({ v: 3, turn: 2.5 * Math.sin(2 * Math.PI * 0.6 * t), spin: 2 }) },
      // straight, then a hard U-turn
      turn: { secs: 2.6, at: (t) => ({ v: 3, turn: t > 1 && t < 1.6 ? 5.2 : 0, spin: 2 }) },
      // standing, spinning up (the charge) and holding
      spin: { secs: 3.5, at: (t) => ({ v: 0, turn: 0, spin: Math.min(40, 1 + 20 * t) }) },
      // thrown at 7 m/s, sliding to a stop
      skid: { secs: 2.5, at: (t) => ({ v: Math.max(0, 7 - 6 * t), turn: 0, spin: 3, skid: Math.max(0, 1 - t / 1.2) }) },
      // slow and dizzy, wobbling
      wobble: { secs: 3, at: () => ({ v: 0.5, turn: 0.6, spin: 3, wobble: 0.6 }) },
    };
    const scene = scenes[name];
    if (!scene) return Object.keys(scenes);
    const data = new Float32Array(14);
    let x = 0;
    let z = 0;
    let heading = 0;
    let last = scene.at(0);
    const dt = 1 / 60;
    let t = 0;
    this.#auditioning = performance.now() + scene.secs * 1000 + 300;
    const timer = setInterval(() => {
      t += dt;
      const now = scene.at(t);
      heading += now.turn * dt;
      const vx = now.v * Math.sin(heading);
      const vz = -now.v * Math.cos(heading);
      x = Math.max(-2.5, Math.min(2.5, x + vx * dt));
      z = Math.max(-2.5, Math.min(2.5, z + vz * dt));
      const along = (now.v - last.v) / dt;
      const lat = Math.abs(now.v * now.turn);
      last = now;
      data.set([0, x, 0.1, z, vx, vz, now.spin, 1, 1, along, lat, now.skid ?? 0, now.wobble ?? 0, 0]);
      const done = t >= scene.secs;
      if (done) {
        clearInterval(timer);
        data.set([0, x, 0.1, z, 0, 0, 1.2, 1, 1, 0, 0, 0, 0, 0]);
      }
      this.#call((audio) => audio.beds(data));
    }, 1000 * dt);
    return true;
  }

  // Your charge, live: -1 none, 0..1 filling, 1..2 held past full. False if
  // it could not be voiced here (sfx.js's hum then).
  charge(level, at) {
    if (!at) return false;
    return this.#call((audio) => audio.charge(level, at[0], at[1], at[2]));
  }

  // You let go: how full it was, PERFECT or not. False if not voiced here.
  release(power, perfect, at) {
    if (!at) return false;
    return this.#call((audio) => audio.release(power, perfect, at[0], at[1], at[2]));
  }

  // Plays one of the game's collision sounds by name, through the same path
  // the game uses (in the console: dreidelSound.audition('bump'); with no
  // name, lists them). Your own dreidel is the body for the ones you are in.
  // Movement: auditionMove.
  audition(name) {
    const at = [0, 0.1, 0];
    const sounds = {
      'bump-soft': () => this.collide(0, 1, 0, 1, 1, 1, SOUND.MINE, at),
      bump: () => this.collide(0, 2.5, 0, 1, 1, 1, SOUND.MINE, at),
      'bump-hard': () => this.collide(0, 4.5, 0, 1, 1, 1, SOUND.MINE, at),
      ram: () => this.collide(1, 6, 0, 1, 1, 1, SOUND.MINE, at),
      perfect: () => this.collide(1, 9, 0, 1, 1, 1, SOUND.MINE | SOUND.PERFECT, at),
      rammed: () => this.collide(2, 6, 1, 0, 1, 1, SOUND.MINE, at),
      'rivals-bump': () => this.collide(0, 2.5, 1, 2, 1, 1, 0, at),
      'rivals-ram': () => this.collide(3, 6, 1, 2, 1, 1, 0, at),
      heavy: () => this.collide(1, 6, 0, 1, 1, 1.3, SOUND.MINE | SOUND.ARMORED, at),
      golden: () => this.knock(0, 6, 1, KNOCK.ARMOUR, at, { guestSize: 2.2, flags: KNOCK_FLAG.RAMMED | KNOCK_FLAG.GOLDEN }),
      bumper: () => this.knock(0, 3.5, 1, KNOCK.BUMPER, at),
      shove: () => this.knock(0, 3, 1, KNOCK.DREIDEL, at, { flags: KNOCK_FLAG.SHOVE }),
      landing: () => this.knock(0, 6, 2.2, KNOCK.BOARD, at),
      lip: () => this.knock(0, 4, 1, KNOCK.LIP, at),
      fall: () => this.strike(IMPACT.FALL, 0.6, at),
      pot: () => this.strike(IMPACT.POT, 0.6, at),
      teeter: () => this.strike(IMPACT.TEETER, 0.6, at, 2.2),
    };
    if (!sounds[name]) return Object.keys(sounds);
    return sounds[name]();
  }

  // For the console and tests: what has been struck, and the listener.
  stats() {
    if (!this.#audio) return { ready: false, failed: this.#failed };
    return { ready: true, ...JSON.parse(this.#audio.stats()) };
  }

  #call(fn) {
    if (!this.#audio) return false;
    try {
      fn(this.#audio);
      return true;
    } catch (err) {
      this.#fail(err);
      return false;
    }
  }
}
