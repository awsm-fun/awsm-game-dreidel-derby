//! Every impact in Dreidel Derby, by modal synthesis.
//!
//! A strike is a few *contacts* (a short raised-cosine force pulse plus a
//! burst of filtered contact noise: the grain) that ring a set of *modes*
//! (two-pole resonators), grouped in banks: the dreidels' turned wood, the
//! lacquered board (or whatever it lands on), a hard pitched part (a PERFECT
//! ram's woodblock "tock", armour's dense wood, a bumper's brass cap, the
//! Pot's rim) and an aux bank for small loose things (gelt, the table's wooden
//! bits). A few *thumps* (a sine falling in pitch) add the low weight a
//! 2-pole bank does not have. It is all wood but the brass: heavily damped,
//! low, inharmonic partials, the high ones dying first.
//!
//! **Strength is timbre, not just level.** A harder hit has a *shorter*
//! contact (a 1 ms push becomes a 0.2 ms crack), and a short pulse has a wide
//! spectrum: it reaches the upper modes the soft one never does. On top of
//! that the excitation tilt flattens (more partials), the wood stiffens for
//! an instant (a pitch that drops back over ~25 ms), the noise of the contact
//! grows and brightens, the board and the body thump ring longer and lower,
//! and a spinning dreidel's faces knock again: a gentle bump is one tok, a
//! full ram is a "trrrak" of up to four re-contacts.
//!
//! The node is persistent: the game keeps a small pool of them and strikes
//! one by setting `kind`, `strength`, the sizes, `ring` and `air`, and THEN
//! changing `trigger` (any new value strikes; params are k-rate, so values
//! set earlier in time are already in place). A node that is still ringing
//! fades its old sound out over one render quantum first. Idle, it costs one
//! early return per quantum.
//!
//! ## Params
//!
//! | # | name     | range   | meaning                                              |
//! |---|----------|---------|------------------------------------------------------|
//! | 0 | trigger  | any     | a new value strikes                                  |
//! | 1 | kind     | 0..10   | which sound, see [`Kind`]                            |
//! | 2 | strength | 0..1    | how hard                                             |
//! | 3 | size_a   | 0.4..3  | the striker's size, × a dreidel (a boss ≈ 2)         |
//! | 4 | size_b   | 0.4..3  | what it struck                                       |
//! | 5 | ring     | 0..1    | a PERFECT (or Miracle Spin) ram's woodblock "tock"   |
//! | 6 | air      | 0..1    | distance from the listener: 1 is far and dull        |
//! | 7 | gain     | 0..2    | output level                                         |

use awsm_audio_worklet::{ParamDesc, Params, Processor};
use core::sync::atomic::{AtomicU32, Ordering};

#[inline]
fn cosf(x: f32) -> f32 {
    x.cos()
}
#[inline]
fn sinf(x: f32) -> f32 {
    x.sin()
}
#[inline]
fn expf(x: f32) -> f32 {
    x.exp()
}
#[inline]
fn powf(x: f32, y: f32) -> f32 {
    x.powf(y)
}

const TAU: f32 = core::f32::consts::TAU;
const MAX_MODES: usize = 48;
const MAX_CONTACTS: usize = 96;
const MAX_THUMPS: usize = 4;
const BANKS: usize = 4;
const BLOCK: usize = awsm_audio_worklet::MAX_FRAMES;

/// Per-voice entropy, so no two strikes are identical.
static VOICE_COUNTER: AtomicU32 = AtomicU32::new(0x2545_f491);

/// What rings.
#[derive(Clone, Copy, PartialEq, Eq)]
pub enum Bank {
    /// The dreidels' painted wood.
    Wood = 0,
    /// What it lands on: the board, the floor, the Pot's well.
    Board = 1,
    /// The hard, pitched part of a strike: a bumper's brass cap, the Pot's
    /// rim, armour's dense wood, a PERFECT ram's woodblock "tock".
    Hard = 2,
    /// Small loose things: gelt, the table's knick-knacks.
    Aux = 3,
}

/// Which sound (`kind` param).
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Kind {
    /// Two dreidels knock, nobody rammed.
    Bump = 0,
    /// The player's ram lands.
    Ram = 1,
    /// The player is rammed.
    Rammed = 2,
    /// A rival rams a rival.
    Rivals = 3,
    /// A bumper post kicks a dreidel.
    Bumper = 4,
    /// A Bully, Heavy or boss shoves the player.
    Shove = 5,
    /// A ram bounces off armour (a Heavy, the Golden Giant).
    Clang = 6,
    /// A boss lands on the board.
    BossLand = 7,
    /// A boss teeters on the lip.
    Teeter = 8,
    /// Off the edge: over the lip, then the floor.
    Fall = 9,
    /// Into the Pot: its brass rim, the felt, the gelt.
    Pot = 10,
}

impl Kind {
    pub const ALL: [Kind; 11] = [
        Kind::Bump,
        Kind::Ram,
        Kind::Rammed,
        Kind::Rivals,
        Kind::Bumper,
        Kind::Shove,
        Kind::Clang,
        Kind::BossLand,
        Kind::Teeter,
        Kind::Fall,
        Kind::Pot,
    ];

    fn from_param(v: f32) -> Kind {
        let i = (v + 0.5) as i32;
        Kind::ALL[i.clamp(0, Kind::ALL.len() as i32 - 1) as usize]
    }
}

/// One two-pole resonator: `y = 2r·cos(ω)·y1 − r²·y2 + sin(ω)·x`. The input
/// is scaled by `sin ω` so a unit-area pulse rings at about unit amplitude
/// whatever the frequency.
#[derive(Clone, Copy, Default)]
struct Mode {
    bank: u8,
    freq: f32,
    r: f32,
    b1: f32,
    b2: f32,
    gin: f32,
    gain: f32,
    /// Extra pitch at the strike (stiffening), decaying with `glide_k`.
    glide: f32,
    y1: f32,
    y2: f32,
}

/// One scheduled contact, in samples from the strike.
#[derive(Clone, Copy, Default)]
struct Contact {
    start: u32,
    /// Force pulse: length (samples) and area.
    len: u32,
    area: f32,
    /// Contact noise: level, length (samples), one-pole low-pass coefficient.
    noise: f32,
    noise_len: u32,
    noise_a: f32,
    noise_lp: f32,
    /// How much of the excitation each bank gets.
    gains: [f32; BANKS],
    /// Raw high-passed noise straight to the output: the crack of a hard hit.
    direct: f32,
}

impl Contact {
    fn end(&self) -> u32 {
        self.start + self.len.max(self.noise_len)
    }
}

/// A sine with a falling pitch and its own envelope: the weight under a hit,
/// a bumper's spring.
#[derive(Clone, Copy, Default)]
struct Thump {
    start: u32,
    f0: f32,
    f1: f32,
    glide: f32,
    amp: f32,
    attack: f32,
    decay: f32,
    vib_rate: f32,
    vib_depth: f32,
    phase: f32,
}

/// A tiny LCG. Interior-mutable so the recipes can draw from it while
/// building (`v.mode(.., f * v.rng.jit(0.03), ..)`).
struct Lcg(core::cell::Cell<u32>);

impl Lcg {
    /// Uniform in [-1, 1).
    #[inline]
    fn bi(&self) -> f32 {
        let x = self
            .0
            .get()
            .wrapping_mul(1_664_525)
            .wrapping_add(1_013_904_223);
        self.0.set(x);
        ((x >> 8) as f32 / 8_388_608.0) - 1.0
    }
    /// Uniform in [0, 1).
    #[inline]
    fn uni(&self) -> f32 {
        0.5 + 0.5 * self.bi()
    }
    /// Uniform in [1 - j, 1 + j].
    #[inline]
    fn jit(&self, j: f32) -> f32 {
        1.0 + j * self.bi()
    }
}

/// The strike's settings, read from the params when it is triggered.
#[derive(Clone, Copy)]
pub struct Strike {
    pub kind: Kind,
    pub strength: f32,
    pub size_a: f32,
    pub size_b: f32,
    pub ring: f32,
}

pub struct Impact {
    sr: f32,
    rng: Lcg,
    last_trigger: f32,
    /// A strike waiting for the old one to fade out (one quantum).
    pending: Option<Strike>,
    active: bool,
    /// Samples since the strike.
    n: u32,
    /// After this sample (and silence) the voice goes idle.
    events_end: u32,
    quiet_blocks: u32,
    modes: [Mode; MAX_MODES],
    mode_count: usize,
    contacts: [Contact; MAX_CONTACTS],
    contact_count: usize,
    thumps: [Thump; MAX_THUMPS],
    thump_count: usize,
    /// Glide decay per quantum (stiffening), and whether any mode glides.
    glide_k: f32,
    glide_now: f32,
    out_gain: f32,
    air_lp: f32,
    hp_state: f32,
    exc: [[f32; BLOCK]; BANKS],
    direct: [f32; BLOCK],
    mix: [f32; BLOCK],
}

impl Processor for Impact {
    const PARAMS: &'static [ParamDesc] = &[
        ParamDesc::new("trigger", 0.0, 1.0e6, 0.0),
        ParamDesc::new("kind", 0.0, 10.0, 1.0),
        ParamDesc::new("strength", 0.0, 1.0, 0.6),
        ParamDesc::new("size_a", 0.4, 3.0, 1.0),
        ParamDesc::new("size_b", 0.4, 3.0, 1.0),
        ParamDesc::new("ring", 0.0, 1.0, 0.0),
        ParamDesc::new("air", 0.0, 1.0, 0.0),
        ParamDesc::new("gain", 0.0, 2.0, 1.0),
    ];

    fn new(sample_rate: f32) -> Self {
        let seed = VOICE_COUNTER.fetch_add(0x6d2b_79f5, Ordering::Relaxed);
        Impact {
            sr: sample_rate,
            rng: Lcg(core::cell::Cell::new(seed)),
            last_trigger: 0.0,
            pending: None,
            active: false,
            n: 0,
            events_end: 0,
            quiet_blocks: 0,
            modes: [Mode::default(); MAX_MODES],
            mode_count: 0,
            contacts: [Contact::default(); MAX_CONTACTS],
            contact_count: 0,
            thumps: [Thump::default(); MAX_THUMPS],
            thump_count: 0,
            glide_k: 0.0,
            glide_now: 0.0,
            out_gain: 1.0,
            air_lp: 0.0,
            hp_state: 0.0,
            exc: [[0.0; BLOCK]; BANKS],
            direct: [0.0; BLOCK],
            mix: [0.0; BLOCK],
        }
    }

    fn process(&mut self, _input: &[&[f32]], output: &mut [&mut [f32]], params: &Params) {
        let frames = output.first().map(|c| c.len()).unwrap_or(0).min(BLOCK);
        let trigger = params.get(0);
        let mut fade = false;
        if trigger != self.last_trigger {
            self.last_trigger = trigger;
            if trigger != 0.0 {
                let strike = Strike {
                    kind: Kind::from_param(params.get(1)),
                    strength: params.get(2).clamp(0.0, 1.0),
                    size_a: params.get(3).clamp(0.4, 3.0),
                    size_b: params.get(4).clamp(0.4, 3.0),
                    ring: params.get(5).clamp(0.0, 1.0),
                };
                if self.active {
                    // Still ringing: fade it out over this quantum, strike next.
                    self.pending = Some(strike);
                    fade = true;
                } else {
                    self.strike(strike);
                }
            }
        } else if let Some(strike) = self.pending.take() {
            self.strike(strike);
        }

        if !self.active {
            for ch in output.iter_mut() {
                ch[..frames].fill(0.0);
            }
            return;
        }

        let air = params.get(6).clamp(0.0, 1.0);
        let gain = params.get(7).clamp(0.0, 2.0);
        self.render(frames, air, gain * self.out_gain);

        if fade {
            for (i, s) in self.mix[..frames].iter_mut().enumerate() {
                let g = 1.0 - (i as f32 + 1.0) / frames as f32;
                *s *= g * g;
            }
            self.active = false;
        }
        for ch in output.iter_mut() {
            ch[..frames].copy_from_slice(&self.mix[..frames]);
        }
    }
}

impl Impact {
    /// Render one quantum into `self.mix`.
    fn render(&mut self, frames: usize, air: f32, gain: f32) {
        let n0 = self.n;
        for bank in self.exc.iter_mut() {
            bank[..frames].fill(0.0);
        }
        self.direct[..frames].fill(0.0);
        self.mix[..frames].fill(0.0);

        // ── Contacts → per-bank excitation ────────────────────────────────
        let n1 = n0 + frames as u32;
        // Which banks are struck this quantum (the rest only ring down).
        let mut hot = [false; BANKS];
        for c in self.contacts[..self.contact_count].iter_mut() {
            if c.start >= n1 || c.end() <= n0 {
                continue;
            }
            for (b, hot) in hot.iter_mut().enumerate() {
                *hot |= c.gains[b] != 0.0;
            }
            let from = c.start.max(n0);
            let to = c.end().min(n1);
            for i in from..to {
                let t = i - c.start;
                let mut x = 0.0;
                if t < c.len {
                    // Raised cosine of unit area times `area`.
                    let ph = (t as f32 + 0.5) / c.len as f32;
                    x += c.area * (1.0 - cosf(TAU * ph)) / c.len as f32;
                }
                let mut raw = 0.0;
                if t < c.noise_len {
                    let fall = 1.0 - t as f32 / c.noise_len as f32;
                    raw = self.rng.bi() * c.noise * fall * fall;
                    c.noise_lp += c.noise_a * (raw - c.noise_lp);
                    x += c.noise_lp;
                }
                let k = (i - n0) as usize;
                for b in 0..BANKS {
                    self.exc[b][k] += x * c.gains[b];
                }
                if c.direct > 0.0 {
                    self.direct[k] += (raw - c.noise_lp) * c.direct;
                }
            }
        }

        // ── Modes ─────────────────────────────────────────────────────────
        let gliding = self.glide_now > 1.0e-4;
        for m in self.modes[..self.mode_count].iter_mut() {
            if gliding && m.glide > 0.0 {
                let w = TAU * m.freq * (1.0 + m.glide * self.glide_now) / self.sr;
                m.b1 = 2.0 * m.r * cosf(w);
                m.gin = sinf(w);
            }
            // Rung down below hearing and not struck: skip it (most of a
            // strike's modes are gone long before its board stops ringing).
            if !hot[m.bank as usize] && (m.y1.abs() + m.y2.abs()) * m.gain < 1.0e-6 {
                continue;
            }
            let e = &self.exc[m.bank as usize];
            let (b1, b2, gin, g) = (m.b1, m.b2, m.gin, m.gain);
            let (mut y1, mut y2) = (m.y1, m.y2);
            for k in 0..frames {
                let y = b1 * y1 + b2 * y2 + gin * e[k];
                y2 = y1;
                y1 = y;
                self.mix[k] += y * g;
            }
            m.y1 = y1;
            m.y2 = y2;
        }
        self.glide_now *= self.glide_k;

        // ── Thumps ────────────────────────────────────────────────────────
        let inv_sr = 1.0 / self.sr;
        for th in self.thumps[..self.thump_count].iter_mut() {
            for (k, out) in self.mix[..frames].iter_mut().enumerate() {
                let i = n0 + k as u32;
                if i < th.start {
                    continue;
                }
                let t = (i - th.start) as f32 * inv_sr;
                let env_dec = expf(-t / th.decay);
                if env_dec < 1.0e-4 {
                    break;
                }
                let env = env_dec * (1.0 - expf(-t / th.attack));
                let mut f = th.f1 + (th.f0 - th.f1) * expf(-t / th.glide);
                if th.vib_depth > 0.0 {
                    f *= 1.0 + th.vib_depth * env_dec * sinf(TAU * th.vib_rate * t);
                }
                th.phase += TAU * f * inv_sr;
                if th.phase > TAU {
                    th.phase -= TAU;
                }
                *out += th.amp * env * sinf(th.phase);
            }
        }

        // ── Out: the crack, distance, level, a soft ceiling ───────────────
        // `air` 0 → open (~16 kHz), 1 → far and dull (~2.2 kHz).
        let cutoff = 16_000.0 * powf(2_200.0 / 16_000.0, air);
        let a = 1.0 - expf(-TAU * cutoff / self.sr);
        let mut peak = 0.0f32;
        for k in 0..frames {
            // A one-pole high-pass on the crack keeps it a snap, not a hiss.
            let d = self.direct[k];
            self.hp_state += 0.35 * (d - self.hp_state);
            let x = self.mix[k] + (d - self.hp_state);
            self.air_lp += a * (x - self.air_lp);
            let y = soft_clip(self.air_lp * gain);
            self.mix[k] = y;
            peak = peak.max(y.abs());
        }

        self.n = n1;
        if self.n > self.events_end && peak < 3.0e-5 {
            self.quiet_blocks += 1;
            if self.quiet_blocks > 2 {
                self.active = false;
            }
        } else {
            self.quiet_blocks = 0;
        }
    }

    /// Set up a new strike: clear the old one and build the new sound.
    pub fn strike(&mut self, s: Strike) {
        self.mode_count = 0;
        self.contact_count = 0;
        self.thump_count = 0;
        self.glide_now = 0.0;
        self.air_lp = 0.0;
        self.hp_state = 0.0;
        self.n = 0;
        self.events_end = 0;
        self.quiet_blocks = 0;
        self.out_gain = 1.0;
        build(self, s);
        for c in &self.contacts[..self.contact_count] {
            self.events_end = self.events_end.max(c.end());
        }
        for th in &self.thumps[..self.thump_count] {
            let end = th.start as f32 + th.decay * 9.2 * self.sr;
            self.events_end = self.events_end.max(end as u32);
        }
        self.active = true;
    }

    // ── Building blocks for the recipes ──────────────────────────────────

    fn secs(&self, t: f32) -> u32 {
        (t * self.sr) as u32
    }

    fn mode(&mut self, bank: Bank, freq: f32, tau: f32, gain: f32, glide: f32) {
        if self.mode_count >= MAX_MODES {
            return;
        }
        let f = freq.min(self.sr * 0.45);
        let r = expf(-1.0 / (tau * self.sr));
        let w = TAU * f / self.sr;
        self.modes[self.mode_count] = Mode {
            bank: bank as u8,
            freq: f,
            r,
            b1: 2.0 * r * cosf(w),
            b2: -r * r,
            gin: sinf(w),
            gain,
            glide,
            y1: 0.0,
            y2: 0.0,
        };
        self.mode_count += 1;
    }

    /// A family of modes at `f0 · ratios`, decays falling with frequency, the
    /// excitation tilted down by `tilt` (dB-ish per ratio octave: 0 flat).
    #[allow(clippy::too_many_arguments)]
    fn family(
        &mut self,
        bank: Bank,
        f0: f32,
        ratios: &[f32],
        tau0: f32,
        tau_slope: f32,
        gain: f32,
        tilt: f32,
        glide: f32,
        spread: f32,
    ) {
        for (k, &ratio) in ratios.iter().enumerate() {
            let rr = ratio * self.rng.jit(spread);
            let tau = tau0 * powf(1.0 / rr, tau_slope) * self.rng.jit(0.15);
            let g = gain * powf(rr, -tilt) / (1.0 + 0.12 * k as f32);
            self.mode(bank, f0 * rr, tau, g, glide);
        }
    }

    #[allow(clippy::too_many_arguments)]
    fn contact(
        &mut self,
        at: f32,
        len: f32,
        area: f32,
        noise: f32,
        noise_len: f32,
        noise_cut: f32,
        gains: [f32; BANKS],
        direct: f32,
    ) {
        if self.contact_count >= MAX_CONTACTS || area <= 0.0 && noise <= 0.0 {
            return;
        }
        let cut = noise_cut.min(self.sr * 0.45);
        self.contacts[self.contact_count] = Contact {
            start: self.secs(at.max(0.0)),
            len: self.secs(len).max(2),
            area,
            noise,
            noise_len: self.secs(noise_len),
            noise_a: 1.0 - expf(-TAU * cut / self.sr),
            noise_lp: 0.0,
            gains,
            direct,
        };
        self.contact_count += 1;
    }

    #[allow(clippy::too_many_arguments)]
    fn thump(
        &mut self,
        at: f32,
        f0: f32,
        f1: f32,
        glide: f32,
        amp: f32,
        attack: f32,
        decay: f32,
        vib: (f32, f32),
    ) {
        if self.thump_count >= MAX_THUMPS || amp <= 0.0 {
            return;
        }
        self.thumps[self.thump_count] = Thump {
            start: self.secs(at),
            f0,
            f1,
            glide,
            amp,
            attack,
            decay,
            vib_rate: vib.0,
            vib_depth: vib.1,
            phase: 0.0,
        };
        self.thump_count += 1;
    }

    /// The wood stiffens for an instant on a hard strike: the modes that
    /// glide start `glide` sharp and settle over `secs`.
    fn stiffen(&mut self, secs: f32) {
        self.glide_now = 1.0;
        self.glide_k = expf(-(BLOCK as f32) / (secs * self.sr));
    }
}

fn soft_clip(x: f32) -> f32 {
    // Linear to ±0.6, then a smooth knee to ±1.
    let a = x.abs();
    if a < 0.6 {
        x
    } else {
        let over = (a - 0.6) / 0.4;
        let y = 0.6 + 0.4 * over / (1.0 + over);
        if x < 0.0 {
            -y
        } else {
            y
        }
    }
}

fn lerp(a: f32, b: f32, t: f32) -> f32 {
    a + (b - a) * t
}

/// Bigger is lower: a body's frequencies scale as 1/size^0.8.
fn pitch_of(size: f32) -> f32 {
    powf(size, -0.8)
}

// ── The sounds ────────────────────────────────────────────────────────────
//
// Everything here is wood: turned hardwood tops and a lacquered wooden board.
// Wood is the opposite of metal: few, low, inharmonic partials, heavily damped
// and more so the higher they are (decay ∝ f^-1.6 here: the fundamental
// rings ~14 ms, the top partial ~2 ms), a hollow body knock under them, and a
// grainy, noisy contact. Only a bumper's brass cap and the Pot's brass rim
// and gelt are metal, and they ring short.

/// A dreidel's turned wood body: a squarish hollow top, its partials low and
/// inharmonic.
const WOOD: [f32; 6] = [1.0, 1.37, 1.83, 2.41, 3.05, 3.9];
/// The lacquered board: low plate modes, short.
const BOARD: [f32; 5] = [1.0, 1.52, 2.26, 3.1, 4.6];
/// A bumper post: a turned wood block, pitched.
const POST: [f32; 3] = [1.0, 2.42, 3.91];
/// Brass (a bumper's cap, the Pot's rim, gelt): short here, never a bell.
const BRASS: [f32; 4] = [1.0, 1.59, 2.31, 3.12];

/// Wood body base frequency for a dreidel of size 1, and the board's.
const WOOD_F0: f32 = 620.0;
const BOARD_F0: f32 = 135.0;
/// The fundamental's decay; the rest fall off as (f/f0)^-WOOD_SLOPE.
const WOOD_TAU: f32 = 0.014;
const WOOD_SLOPE: f32 = 1.6;

fn build(v: &mut Impact, s: Strike) {
    let st = s.strength;
    match s.kind {
        Kind::Bump => bump(v, s, st),
        Kind::Ram | Kind::Rivals | Kind::Rammed => ram(v, s, st),
        Kind::Bumper => bumper(v, s, st),
        Kind::Shove => shove(v, s, st),
        Kind::Clang => clang(v, s, st),
        Kind::BossLand => boss_land(v, s, st),
        Kind::Teeter => teeter(v, s),
        Kind::Fall => fall(v, s, st),
        Kind::Pot => pot(v, s, st),
    }
    // Level: each kind normalized so a full-strength strike peaks where it
    // should in the mix (measured: `CALIBRATE=1 cargo run --example render`),
    // then louder with strength on top of what the recipe's timbre already
    // adds, so light is ~14 dB under hard and medium ~6 dB.
    let (norm, slope) = match s.kind {
        Kind::Bump => (NORM[0], 0.0),
        Kind::Ram | Kind::Rammed => (NORM[1], 0.6),
        Kind::Rivals => (NORM[1], 0.6),
        Kind::Bumper => (NORM[2], 0.3),
        Kind::Shove => (NORM[3], 0.5),
        Kind::Clang => (NORM[4], 0.3),
        Kind::BossLand => (NORM[5], 0.3),
        Kind::Teeter => (NORM[6], 0.0),
        Kind::Fall => (NORM[7], 0.4),
        Kind::Pot => (NORM[8], 0.8),
    };
    v.out_gain = norm * powf(0.3 + 0.7 * st, slope);
}

/// Per-kind level (bump, ram, bumper, shove, clang, boss land, teeter, fall,
/// pot), from CALIBRATE.
const NORM: [f32; 9] = [0.2, 0.2, 0.265, 0.26, 0.2, 0.34, 1.36, 0.43, 1.03];

/// One wooden body: its partials and the hollow knock under them (the air
/// and the box together, about an octave and a bit below).
#[allow(clippy::too_many_arguments)]
fn wood_body(v: &mut Impact, bank: Bank, size: f32, st: f32, gain: f32, tilt: f32, pitch: f32) {
    let f0 = WOOD_F0 * pitch * pitch_of(size) * v.rng.jit(0.05);
    let tau = WOOD_TAU * powf(size, 0.5);
    let glide = 0.02 * st * st;
    v.family(bank, f0, &WOOD, tau, WOOD_SLOPE, gain, tilt, glide, 0.05);
    v.mode(
        bank,
        f0 * 0.44 * v.rng.jit(0.04),
        tau * 1.1,
        gain * 0.75,
        0.0,
    );
    // The clack: the hardwood's short high partials. Only a short, hard
    // contact reaches them (a soft one's pulse is longer than their period).
    v.mode(bank, f0 * 3.6 * v.rng.jit(0.06), 0.0022, gain * 0.9, 0.0);
    v.mode(bank, f0 * 5.3 * v.rng.jit(0.06), 0.0014, gain * 0.7, 0.0);
}

/// Two dreidels' wood, the struck one a little louder. Harder: the partials
/// above the fundamental get more of the blow.
fn two_woods(v: &mut Impact, s: Strike, st: f32, gain: f32) {
    let tilt = lerp(1.7, 0.6, st);
    wood_body(v, Bank::Wood, s.size_a, st, gain * 0.45, tilt, 1.0);
    wood_body(v, Bank::Wood, s.size_b, st, gain * 0.55, tilt, 1.13);
    if st > 0.2 {
        v.stiffen(0.02);
    }
}

/// The lacquered board: low plate modes, and the lacquer's own short click.
fn board(v: &mut Impact, tau: f32, gain: f32, low: f32) {
    let f0 = BOARD_F0 * low * v.rng.jit(0.03);
    v.family(Bank::Board, f0, &BOARD, tau, 1.2, gain, 0.5, 0.0, 0.03);
    v.mode(
        Bank::Board,
        950.0 * v.rng.jit(0.05),
        0.005,
        gain * 0.35,
        0.0,
    );
    v.mode(
        Bank::Board,
        1_650.0 * v.rng.jit(0.05),
        0.003,
        gain * 0.2,
        0.0,
    );
}

/// A soft, grainy wooden contact: a force pulse, `len` long (shorter is
/// brighter), and the noise of the grain, low-passed (brighter when harder).
fn knock(v: &mut Impact, at: f32, st: f32, area: f32, gains: [f32; 4]) {
    let len = lerp(0.0016, 0.00045, st);
    let noise = (0.06 + 0.34 * st) * area;
    v.contact(
        at,
        len,
        area,
        noise,
        0.0025,
        lerp(2_200.0, 8_000.0, st),
        gains,
        0.7 * st * st * area,
    );
}

/// The spinning faces knock again: a "trrk", one re-contact per ~10 ms.
fn chatter(v: &mut Impact, count: usize, area: f32, st: f32, gains: [f32; 4]) {
    let mut t = 0.0;
    let mut a = area;
    for _ in 0..count {
        t += 0.0105 * v.rng.jit(0.25) * (1.0 + 0.15 * (t / 0.01));
        a *= 0.5 * v.rng.jit(0.2);
        knock(v, t, st * 0.6, a, gains);
    }
}

fn bump(v: &mut Impact, s: Strike, st: f32) {
    two_woods(v, s, st, 1.0);
    board(v, 0.03, 0.25, 1.0);
    let area = 0.4 + 0.6 * st;
    let gains = [1.0, 0.3, 0.0, 0.0];
    knock(v, 0.0, st, area, gains);
    chatter(v, (st * 3.0) as usize, area * 0.7, st, gains);
}

fn ram(v: &mut Impact, s: Strike, st: f32) {
    let taken = s.kind == Kind::Rammed;
    // Taken, it is your body that is thrown: darker, heavier.
    let wood = if taken { 1.0 } else { 1.5 };
    let thud = if taken { 1.6 } else { 1.0 };
    two_woods(v, s, st, wood);
    // The board takes the blow: longer and lower the harder it is.
    board(
        v,
        0.03 + 0.03 * st,
        (0.22 + 0.18 * st) * thud,
        1.0 - 0.12 * st,
    );
    let gains = [1.0, 0.6 + 0.4 * st, s.ring, 0.0];
    knock(v, 0.0, st, 1.0, gains);
    chatter(
        v,
        1 + (st * 3.5) as usize,
        0.8,
        st,
        [1.0, 0.3, 0.3 * s.ring, 0.0],
    );
    // The weight: a body thud, lower and longer for a harder ram.
    let size = if taken { s.size_a } else { s.size_b };
    let heft = powf(size, 0.4);
    let (hi, lo, amp) = if taken {
        (115.0, 42.0, 0.35 + 0.3 * st)
    } else {
        (140.0, 55.0, 0.05 + 0.09 * st)
    };
    v.thump(
        0.0,
        hi / heft,
        lo / heft,
        0.03,
        amp * heft,
        0.0015,
        0.05 + 0.05 * st,
        (0.0, 0.0),
    );
    if taken {
        // Skidding across the board, thrown.
        v.contact(
            0.012,
            0.004,
            0.0,
            0.03 + 0.03 * st,
            0.12,
            1_400.0,
            [0.6, 0.4, 0.0, 0.0],
            0.0,
        );
    }
    if s.ring > 0.0 {
        // The sweet spot: a pitched woodblock "tock!" over the knock, as if
        // it found the hollow of the wood. Still wood: short, two partials.
        let f = 1_380.0 * v.rng.jit(0.02);
        v.mode(Bank::Hard, f, 0.03, 0.9 * s.ring, 0.0);
        v.mode(Bank::Hard, f * 2.76, 0.008, 0.35 * s.ring, 0.0);
        v.mode(Bank::Hard, f * 0.5, 0.02, 0.4 * s.ring, 0.0);
    }
}

fn bumper(v: &mut Impact, s: Strike, st: f32) {
    // The post: a turned wood block, pitched.
    let f0 = 380.0 * v.rng.jit(0.03);
    let tilt = lerp(1.2, 0.4, st);
    v.family(
        Bank::Board,
        f0,
        &POST,
        0.03 + 0.01 * st,
        1.3,
        1.0,
        tilt,
        0.02 * st,
        0.02,
    );
    // The dreidel's own wood, lighter.
    wood_body(v, Bank::Wood, s.size_a, st, 0.45, tilt, 1.0);
    // Its brass cap: a little brightness, short.
    v.family(
        Bank::Hard,
        2_050.0 * v.rng.jit(0.03),
        &BRASS,
        0.07 + 0.04 * st,
        0.8,
        0.22,
        lerp(1.4, 0.5, st),
        0.0,
        0.01,
    );
    knock(v, 0.0, st, 1.0, [0.8, 1.0, 0.25 + 0.5 * st, 0.0]);
    // Its spring: a soft twang that falls and shakes as it settles.
    v.thump(
        0.0,
        300.0 * (1.0 + 0.3 * st),
        180.0,
        0.1,
        0.07 * (0.4 + 0.6 * st),
        0.004,
        0.1 + 0.06 * st,
        (17.0, 0.04 * (0.5 + st)),
    );
}

fn shove(v: &mut Impact, s: Strike, st: f32) {
    // A blunt push: a long, soft contact that only reaches the low modes.
    two_woods(v, s, st * 0.3, 0.55);
    board(v, 0.05 + 0.03 * st, 1.0, 0.9);
    let len = lerp(0.0045, 0.0025, st);
    v.contact(
        0.0,
        len,
        1.0,
        0.04,
        0.004,
        1_000.0,
        [0.6, 1.0, 0.0, 0.0],
        0.0,
    );
    let heft = powf(s.size_a, 0.4);
    v.thump(
        0.0,
        95.0 / heft,
        48.0 / heft,
        0.05,
        (0.3 + 0.25 * st) * heft,
        0.003,
        0.09,
        (0.0, 0.0),
    );
    // Feet sliding.
    v.contact(
        0.01,
        0.004,
        0.0,
        0.04 + 0.04 * st,
        0.12,
        900.0,
        [0.4, 0.8, 0.0, 0.0],
        0.0,
    );
}

fn clang(v: &mut Impact, s: Strike, st: f32) {
    // Armour that will not budge: a big, dense hardwood body. A dead,
    // heavy "thock", lower the bigger it is, the ram bouncing off it.
    let size = s.size_b.max(1.0);
    let tilt = lerp(1.4, 0.5, st);
    let f0 = 430.0 * pitch_of(size) * v.rng.jit(0.03);
    let tau = 0.02 * powf(size, 0.5);
    v.family(Bank::Hard, f0, &WOOD, tau, 1.4, 1.0, tilt, 0.015 * st, 0.04);
    v.mode(Bank::Hard, f0 * 0.42, tau * 1.3, 0.8, 0.0);
    wood_body(v, Bank::Wood, s.size_a, st, 0.4, tilt, 1.0);
    board(v, 0.04, 0.35, 0.9);
    knock(v, 0.0, st, 1.0, [0.6, 0.35, 1.0, 0.0]);
    // Your ram bouncing back off it: a second, lighter knock.
    knock(
        v,
        0.045 * v.rng.jit(0.15),
        st * 0.5,
        0.3,
        [1.0, 0.2, 0.25, 0.0],
    );
    v.thump(
        0.0,
        110.0 / powf(size, 0.5),
        50.0,
        0.04,
        0.25 + 0.2 * st,
        0.002,
        0.08,
        (0.0, 0.0),
    );
}

fn boss_land(v: &mut Impact, s: Strike, st: f32) {
    let size = s.size_a.max(1.2);
    let heft = powf(size, 0.5);
    // The board booms: low plate modes, longer for a giant.
    board(v, 0.08 * heft, 1.0, 0.75);
    v.mode(Bank::Board, 58.0 * v.rng.jit(0.03), 0.16, 0.8, 0.0);
    v.mode(Bank::Board, 84.0 * v.rng.jit(0.03), 0.12, 0.6, 0.0);
    wood_body(v, Bank::Wood, size, st, 0.6, 1.0, 1.0);
    // The wooden bits on the table jump: short dry clicks.
    v.family(
        Bank::Aux,
        2_100.0 * v.rng.jit(0.05),
        &WOOD,
        0.005,
        1.4,
        1.6,
        0.3,
        0.0,
        0.08,
    );
    let land = 0.4 + 0.6 * st;
    v.contact(
        0.0,
        0.006,
        land,
        0.05,
        0.006,
        900.0,
        [0.6, 1.0, 0.0, 0.0],
        0.0,
    );
    v.thump(0.0, 72.0, 33.0, 0.06, 0.7 * land, 0.004, 0.22, (0.0, 0.0));
    // The rattle.
    let count = 8 + (st * 10.0) as usize;
    for _ in 0..count {
        let t = 0.015 + 0.3 * v.rng.uni() * v.rng.uni();
        let a = 0.6 * (1.0 - t / 0.35) * v.rng.uni();
        v.contact(t, 0.0003, a, 0.0, 0.0, 1_000.0, [0.0, 0.0, 0.0, 1.0], 0.0);
    }
    // It settles: two small hops on its tip.
    v.contact(
        0.14,
        0.003,
        0.22 * land,
        0.0,
        0.0,
        1_000.0,
        [0.8, 0.8, 0.0, 0.0],
        0.0,
    );
    v.contact(
        0.235,
        0.0025,
        0.09 * land,
        0.0,
        0.0,
        1_000.0,
        [0.8, 0.6, 0.0, 0.0],
        0.0,
    );
}

// The floor, the Pot and the teeter (2026-12-04). Since the collisions moved
// to the dreidels' own bodies (audio/worklets/spin), these are all this
// worklet plays, and they follow the same wood: a few sparse modes, decay
// falling steeply with frequency, no dense partial banks, no glides, no
// bright crack. (The lip knock of a fall is the dreidel's body too.)

fn teeter(v: &mut Impact, s: Strike) {
    // Stick-slip on the lip: a creak, three times, as it rocks.
    let size = s.size_a.max(1.0);
    let f0 = 330.0 * pitch_of(size) * v.rng.jit(0.04);
    v.mode(Bank::Wood, f0, 0.02, 1.0, 0.0);
    v.mode(Bank::Wood, f0 * 2.1, 0.007, 0.35, 0.0);
    v.mode(Bank::Board, 180.0 * v.rng.jit(0.03), 0.02, 0.6, 0.0);
    for rock in 0..3 {
        let t0 = rock as f32 * 0.2;
        let dur = 0.14;
        let mut t = 0.0;
        while t < dur {
            let x = t / dur;
            // Slip rate rises and falls through the rock (a creak's "eee-aw").
            let rate = 30.0 + 70.0 * sinf(core::f32::consts::PI * x);
            let a = 0.1 * (0.5 + 0.5 * sinf(core::f32::consts::PI * x)) * v.rng.jit(0.3);
            v.contact(
                t0 + t,
                0.0004,
                a,
                a * 0.1,
                0.0008,
                1_600.0,
                [1.0, 0.2, 0.0, 0.0],
                0.0,
            );
            t += 1.0 / rate * v.rng.jit(0.15);
        }
        // The tip comes back down.
        v.contact(
            t0 + dur,
            0.0025,
            0.3 - 0.07 * rock as f32,
            0.0,
            0.0,
            800.0,
            [0.6, 1.0, 0.0, 0.0],
            0.0,
        );
    }
}

fn fall(v: &mut Impact, s: Strike, st: f32) {
    // A table's height below, the wooden floor: low, dull, three bounces to
    // a stop. (Over the lip, it knocks its own body: game.js EDGE.)
    let floor = 0.40 * v.rng.jit(0.05);
    let heft = powf(s.size_a, 0.4);
    let f0 = 92.0 / heft * v.rng.jit(0.04);
    v.mode(Bank::Board, f0, 0.045, 1.0, 0.0);
    v.mode(Bank::Board, f0 * 1.63, 0.025, 0.55, 0.0);
    v.mode(Bank::Board, f0 * 2.7, 0.012, 0.25, 0.0);
    // The dreidel's own wood, faintly, on each bounce.
    let fw = 250.0 * pitch_of(s.size_a) * v.rng.jit(0.04);
    v.mode(Bank::Wood, fw, 0.0115, 0.5, 0.0);
    v.mode(Bank::Wood, fw * 2.08, 0.016, 0.8, 0.0);
    let mut t = floor;
    let mut a = 0.45 + 0.2 * st;
    let mut gap = 0.11;
    for _ in 0..3 {
        v.contact(
            t,
            0.003,
            a,
            a * 0.03,
            0.003,
            900.0,
            [0.4, 1.0, 0.0, 0.0],
            0.0,
        );
        t += gap * v.rng.jit(0.1);
        gap *= 0.6;
        a *= 0.45;
    }
    v.thump(
        floor,
        80.0 / heft,
        60.0 / heft,
        0.03,
        0.2,
        0.003,
        0.06,
        (0.0, 0.0),
    );
}

fn pot(v: &mut Impact, s: Strike, st: f32) {
    // The brass rim on the way in: two short partials, quiet.
    v.mode(Bank::Hard, 980.0 * v.rng.jit(0.02), 0.03, 0.5, 0.0);
    v.mode(Bank::Hard, 2_300.0 * v.rng.jit(0.02), 0.012, 0.2, 0.0);
    v.contact(
        0.0,
        0.001,
        0.2 + 0.2 * st,
        0.01,
        0.002,
        2_000.0,
        [0.4, 0.0, 1.0, 0.0],
        0.0,
    );
    // The well: hollow wood.
    v.mode(Bank::Board, 230.0 * v.rng.jit(0.03), 0.04, 1.0, 0.0);
    v.mode(Bank::Board, 470.0 * v.rng.jit(0.03), 0.015, 0.4, 0.0);
    let fw = 250.0 * pitch_of(s.size_a) * v.rng.jit(0.04);
    v.mode(Bank::Wood, fw, 0.0115, 0.5, 0.0);
    v.mode(Bank::Wood, fw * 2.08, 0.016, 0.8, 0.0);
    // Onto the felt at the bottom: soft.
    let felt = 0.24 * v.rng.jit(0.05);
    v.contact(
        felt,
        0.006,
        0.9,
        0.01,
        0.01,
        600.0,
        [0.5, 1.0, 0.0, 0.0],
        0.0,
    );
    v.thump(felt, 110.0, 80.0, 0.03, 0.22, 0.003, 0.07, (0.0, 0.0));
    // The gelt it lands in: a few small coin clicks, quiet and short.
    for (f, tau) in [(2_400.0, 0.010), (3_300.0, 0.007), (4_300.0, 0.005)] {
        v.mode(Bank::Aux, f * v.rng.jit(0.05), tau, 0.35, 0.0);
    }
    let coins = 3 + (st * 2.0) as usize;
    for i in 0..coins {
        let t = felt + 0.01 + 0.2 * (i as f32 / coins as f32) * v.rng.jit(0.4);
        let a = 0.08 * v.rng.uni() * (1.0 - 0.1 * i as f32);
        v.contact(t, 0.0003, a, 0.0, 0.0, 1_000.0, [0.0, 0.0, 0.0, 1.0], 0.0);
    }
}

#[cfg(target_arch = "wasm32")]
awsm_audio_worklet::awsm_worklet!(Impact);
