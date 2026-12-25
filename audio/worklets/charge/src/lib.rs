//! The ram's charge: warm, with a little magic on top (2026-12-04, after the
//! player found the shimmering two-octave version "too high-pitched and
//! annoying", and the old soft hum "nicer and more magical").
//!
//! * **Hold**: a soft hum, A2 → A3 (110 → 220 Hz) as the charge fills, a
//!   triangle-ish stack (f, 2f a hair sharp for a slow beat, a little 3f and
//!   5f; nothing above 1.1 kHz), pulsing gently like a top winding up
//!   (2.5 → 6.5 Hz, never rough), with a breath of noise under it. The magic
//!   is the **dust**: sparse soft sine glints from a window of notes (A5 up
//!   to A6) that walks up as it fills, so the sparkle rises and the hum
//!   stays low.
//! * **Full**: it **blooms**, a short soft chime (A5, A6, E7), and the hum
//!   drops away: a held breath, the moment to let go. The chime's tail is the
//!   PERFECT window.
//! * **Held too long**: the hum droops a couple of semitones and wilts.
//! * **Let go**: the hum falls an octave and fades; a soft whoosh (450 Hz up
//!   to ~3 kHz for a full charge, gone in about the dash's time); a low thump
//!   for a strong charge; a short comet of dust. PERFECT adds a warm chime
//!   (E5, E6, B6, E7 in turn).
//!
//! | # | name    | range  | meaning                                            |
//! |---|---------|--------|----------------------------------------------------|
//! | 0 | charge  | -1..2  | ≤ 0 not charging; 0..1 filling; 1..2 held past full |
//! | 1 | release | any    | a new value lets go                                |
//! | 2 | power   | 0..1   | how full it was when let go                        |
//! | 3 | perfect | 0..1   | 1: let go in the PERFECT window                    |
//! | 4 | air     | 0..1   | distance: 1 is far and dull                        |
//! | 5 | gain    | 0..2   | output level                                       |

use awsm_audio_worklet::{ParamDesc, Params, Processor};

const TAU: f32 = core::f32::consts::TAU;
const PI: f32 = core::f32::consts::PI;
const BLOCK: usize = awsm_audio_worklet::MAX_FRAMES;
const GRAINS: usize = 16;
/// A2: an empty charge; a full one is an octave up.
const ROOT: f32 = 110.0;
/// The hum's partials: (harmonic, level at empty, level at full).
const HUM: [(f32, f32, f32); 4] = [
    (1.0, 1.0, 1.0),
    (2.0035, 0.45, 0.45),
    // A tap is mostly its fundamental; a little more 3f keeps it on small
    // speakers.
    (3.0, 0.18, 0.20),
    (5.0, 0.04, 0.08),
];
/// The dust's notes (A5 B5 C#6 E6 F#6 A6): a window of three walks up them.
const DUST: [f32; 6] = [880.0, 987.8, 1_108.7, 1_318.5, 1_480.0, 1_760.0];
/// The PERFECT chime's dust (E6 … E7).
const PERFECT_DUST: [f32; 4] = [1_318.5, 1_760.0, 1_975.5, 2_637.0];

// Levels (dBFS as linear), checked with `examples/render.rs`.
/// The hum's fundamental amplitude at empty (≈ −30 dBFS RMS) and full (−27).
const HUM_EMPTY: f32 = 0.040;
const HUM_FULL: f32 = 0.057;
/// The breath: 24 dB under the hum.
const BREATH: f32 = 0.0035;
/// A dust glint's peak (≤ −40 dBFS).
const DUST_PEAK: f32 = 0.009;
/// The bloom's loudest note (−24 dBFS peak).
const BLOOM_PEAK: f32 = 0.063;
/// The whoosh: tap → full.
const WHOOSH: (f32, f32) = (0.10, 0.17);
/// The thump at full power (about −16 dBFS peak).
const THUMP: f32 = 0.15;
/// The PERFECT chime's loudest note (about −22 dBFS peak).
const PERFECT_PEAK: f32 = 0.075;

#[derive(Clone, Copy, Default)]
struct Grain {
    freq: f32,
    /// A second oscillator, a hair off (±1.5 cents), for a soft shimmer.
    phase: [f32; 2],
    amp: f32,
    age: f32,
    delay: f32,
    attack: f32,
    tau: f32,
}

/// A tiny LCG, interior-mutable so it can be drawn from in arguments.
struct Lcg(core::cell::Cell<u32>);

impl Lcg {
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
    #[inline]
    fn uni(&self) -> f32 {
        0.5 + 0.5 * self.bi()
    }
}

/// A TPT state-variable filter, band-pass out (peak gain 1 / k).
#[derive(Clone, Copy, Default)]
struct Svf {
    ic1: f32,
    ic2: f32,
}

impl Svf {
    /// The coefficients for a centre frequency and Q.
    fn coefs(fc: f32, q: f32, sr: f32) -> (f32, f32) {
        ((PI * fc.min(sr * 0.45) / sr).tan(), 1.0 / q)
    }

    #[inline]
    fn bandpass(&mut self, x: f32, (g, k): (f32, f32)) -> f32 {
        let a1 = 1.0 / (1.0 + g * (g + k));
        let a2 = g * a1;
        let a3 = g * a2;
        let v3 = x - self.ic2;
        let v1 = a1 * self.ic1 + a2 * v3;
        let v2 = self.ic2 + a2 * self.ic1 + a3 * v3;
        self.ic1 = 2.0 * v1 - self.ic1;
        self.ic2 = 2.0 * v2 - self.ic2;
        v1 * k
    }
}

pub struct Charge {
    sr: f32,
    rng: Lcg,
    /// The charge, smoothed; the hold's fade; the hum's level after a bloom.
    level: f32,
    hold: f32,
    bloom_dip: f32,
    phases: [f32; 4],
    pulse: f32,
    waver: f32,
    breath: Svf,
    dust_clock: f32,
    grains: [Grain; GRAINS],
    bloomed: bool,
    /// The release: time since, power; the hum's tail and its pitch.
    last_release: f32,
    released: f32,
    power: f32,
    tail: f32,
    tail_f0: f32,
    whoosh: Svf,
    thump_phase: f32,
    comet: f32,
    air_lp: [f32; 2],
    out_level: f32,
}

impl Processor for Charge {
    const PARAMS: &'static [ParamDesc] = &[
        ParamDesc::new("charge", -1.0, 2.0, -1.0),
        ParamDesc::new("release", 0.0, 1.0e6, 0.0),
        ParamDesc::new("power", 0.0, 1.0, 0.0),
        ParamDesc::new("perfect", 0.0, 1.0, 0.0),
        ParamDesc::new("air", 0.0, 1.0, 0.0),
        ParamDesc::new("gain", 0.0, 2.0, 1.0),
    ];

    fn new(sample_rate: f32) -> Self {
        Charge {
            sr: sample_rate,
            rng: Lcg(core::cell::Cell::new(0x0bad_cafe)),
            level: 0.0,
            hold: 0.0,
            bloom_dip: 1.0,
            phases: [0.0; 4],
            pulse: 0.0,
            waver: 0.0,
            breath: Svf::default(),
            dust_clock: 0.0,
            grains: [Grain::default(); GRAINS],
            bloomed: false,
            last_release: 0.0,
            released: f32::INFINITY,
            power: 0.0,
            tail: 0.0,
            tail_f0: ROOT,
            whoosh: Svf::default(),
            thump_phase: 0.0,
            comet: 0.0,
            air_lp: [0.0; 2],
            out_level: 0.0,
        }
    }

    fn process(&mut self, _input: &[&[f32]], output: &mut [&mut [f32]], params: &Params) {
        let frames = output.first().map(|c| c.len()).unwrap_or(0).min(BLOCK);
        let charge = params.get(0).clamp(-1.0, 2.0);
        let release = params.get(1);
        let power = params.get(2).clamp(0.0, 1.0);
        let perfect = params.get(3) > 0.5;
        let air = params.get(4).clamp(0.0, 1.0);
        let gain = params.get(5).clamp(0.0, 2.0);

        if release != self.last_release {
            self.last_release = release;
            if release != 0.0 {
                self.let_go(power, perfect);
            }
        }
        let holding = charge > 0.0;
        if holding && self.released.is_finite() && self.released > 0.05 {
            self.tail = 0.0; // a new charge: the hum is the hold's again
        }
        // The hum's tail after a release, until a new charge takes over (the
        // whoosh, thump and comet play on regardless).
        let tailing = self.released.is_finite() && !holding;
        if !holding && self.hold < 1.0e-4 {
            self.bloomed = false;
            self.bloom_dip = 1.0;
        }

        let idle = !holding
            && self.hold < 1.0e-4
            && self.tail < 1.0e-4
            && self.released > 0.8
            && self.out_level < 1.0e-5
            && self.grains.iter().all(|g| g.amp < 1.0e-5);
        if idle {
            for ch in output.iter_mut() {
                ch[..frames].fill(0.0);
            }
            return;
        }

        let sr = self.sr;
        let inv_sr = 1.0 / sr;
        let cutoff = 6_000.0 * (1_500.0f32 / 6_000.0).powf(air);
        let a_air = 1.0 - (-TAU * cutoff * inv_sr).exp();
        let glide = 1.0 - (-inv_sr / 0.04).exp();
        let c_hold = (1.0 - (-inv_sr / 0.06).exp(), 1.0 - (-inv_sr / 0.12).exp());
        let c_dip = 1.0 - (-inv_sr / 0.08).exp();
        let c_tail = 1.0 - inv_sr / 0.06;
        // Pitches and filter coefficients move slowly: once per 16 samples.
        let mut f0 = self.tail_f0;
        let mut breath_c = Svf::coefs(700.0, 2.0, sr);
        let mut whoosh_c = Svf::coefs(450.0, 1.3, sr);
        let mut thump_f = 150.0;
        let mut block = [0.0f32; BLOCK];
        let mut peak = 0.0f32;
        for (i, out) in block[..frames].iter_mut().enumerate() {
            if self.released.is_finite() {
                self.released += inv_sr;
                if self.released > 1.0 {
                    self.released = f32::INFINITY;
                }
            }
            // ── The hold ───────────────────────────────────────────────────
            let target = if holding { charge } else { 0.0 };
            self.level += glide * (target - self.level);
            let fill = self.level.min(1.0);
            // Past the PERFECT window (1.4) toward the fizzle (2): it wilts.
            let wilt = ((self.level - 1.4) / 0.6).clamp(0.0, 1.0);
            let (want, c) = if holding {
                (1.0, c_hold.0)
            } else {
                (0.0, c_hold.1)
            };
            self.hold += (want - self.hold) * c;
            if holding && fill > 0.995 && !self.bloomed {
                self.bloomed = true;
                self.bloom();
            }
            if self.bloomed {
                // The held breath: −9 dB over ~250 ms.
                self.bloom_dip += (0.355 - self.bloom_dip) * c_dip;
            }

            let mut x = 0.0f32;
            // The hum: held, or its tail falling an octave after a release.
            let sub = i % 16 == 0;
            let hum_amp = if tailing {
                let t = self.released.min(1.0);
                if sub {
                    f0 = self.tail_f0 * 2f32.powf(-(t / 0.12).min(1.0));
                }
                self.tail *= c_tail;
                self.tail
            } else {
                self.waver += TAU * 4.0 * inv_sr;
                if self.waver > TAU {
                    self.waver -= TAU;
                }
                if sub {
                    let droop = 2f32.powf(-(1.0 + 2.0 * wilt) * wilt / 12.0);
                    let wave = 2f32.powf(0.15 / 12.0 * wilt * self.waver.sin());
                    f0 = ROOT * 2f32.powf(fill) * droop * wave;
                    self.tail_f0 = f0;
                    breath_c = Svf::coefs(700.0 + 600.0 * fill, 2.0, sr);
                }
                (HUM_EMPTY + (HUM_FULL - HUM_EMPTY) * fill) * self.hold * self.bloom_dip
            };
            if hum_amp > 1.0e-6 {
                // The pulse of a top winding up: 2.5 → 6.5 Hz, 6 → 14 %.
                self.pulse += TAU * (2.5 + 4.0 * fill) * inv_sr;
                if self.pulse > TAU {
                    self.pulse -= TAU;
                }
                let depth = if tailing { 0.0 } else { 0.06 + 0.08 * fill };
                let pulse = 1.0 - depth + depth * self.pulse.sin();
                let mut hum = 0.0;
                for (k, (h, lo, hi)) in HUM.iter().enumerate() {
                    let mut a = lo + (hi - lo) * fill;
                    if k >= 2 {
                        a *= 1.0 - wilt; // the upper partials fade as it wilts
                    }
                    self.phases[k] += TAU * f0 * h * inv_sr;
                    if self.phases[k] > TAU {
                        self.phases[k] -= TAU;
                    }
                    hum += a * self.phases[k].sin();
                }
                x += hum * hum_amp * pulse;
                // The breath under it, dipping with the hum at the bloom.
                if !tailing {
                    let b = BREATH * 6.0 * self.hold * self.bloom_dip * (1.0 - wilt);
                    x += self.breath.bandpass(self.rng.bi(), breath_c) * b;
                }
            }

            // ── The dust: sparse glints, rising with the charge ───────────
            if holding && self.hold > 0.1 && !self.bloomed {
                self.dust_clock += (3.0 + 6.0 * fill) * inv_sr;
                if self.dust_clock >= 1.0 {
                    self.dust_clock -= 1.0 + 0.3 * self.rng.bi();
                    let lo = (fill * 3.0).round() as usize;
                    let i = (lo + (self.rng.uni() * 3.0) as usize).min(DUST.len() - 1);
                    let amp = DUST_PEAK * (0.5 + 0.5 * self.rng.uni());
                    let tau = 0.15 + 0.2 * self.rng.uni();
                    self.spawn(DUST[i], amp, 0.0, 0.01, tau);
                }
            }

            // ── The release: whoosh, thump, comet ─────────────────────────
            if self.released < 0.8 {
                let t = self.released;
                let p = self.power;
                let env = (t / 0.012).min(1.0) * (-t / (0.055 + 0.045 * p)).exp();
                if sub {
                    let fc = 450.0 + (1_800.0 + 1_400.0 * p - 450.0) * (1.0 - (-t / 0.07).exp());
                    whoosh_c = Svf::coefs(fc, 1.3, sr);
                    thump_f = 60.0 + 90.0 * (-t / 0.05).exp();
                }
                let level = WHOOSH.0 + (WHOOSH.1 - WHOOSH.0) * p;
                x += self.whoosh.bandpass(self.rng.bi(), whoosh_c) * env * level * 2.5;
                if p > 0.5 {
                    self.thump_phase += TAU * thump_f * inv_sr;
                    if self.thump_phase > TAU {
                        self.thump_phase -= TAU;
                    }
                    x += self.thump_phase.sin()
                        * THUMP
                        * p
                        * (t / 0.004).min(1.0)
                        * (-t / 0.045).exp();
                }
                // The comet: a few glints over the first 250 ms.
                if self.comet > 0.0 && t < 0.25 {
                    let due = (3.0 + 4.0 * p) * (t / 0.25);
                    while self.comet > 0.0 && (3.0 + 4.0 * p) - self.comet < due {
                        self.comet -= 1.0;
                        let i = 2 + (self.rng.uni() * 4.0) as usize;
                        let amp = (0.016 + 0.016 * p) * (0.6 + 0.4 * self.rng.uni());
                        self.spawn(
                            DUST[i.min(DUST.len() - 1)],
                            amp,
                            0.0,
                            0.006,
                            0.12 + 0.1 * self.rng.uni(),
                        );
                    }
                }
            }

            // ── Grains: dust, bloom and PERFECT chimes ────────────────────
            for g in self.grains.iter_mut() {
                if g.amp < 1.0e-6 {
                    continue;
                }
                if g.delay > 0.0 {
                    g.delay -= inv_sr;
                    continue;
                }
                g.age += inv_sr;
                for (j, ph) in g.phase.iter_mut().enumerate() {
                    let d = if j == 0 { 1.000_87 } else { 0.999_13 };
                    *ph += TAU * g.freq * d * inv_sr;
                    if *ph > TAU {
                        *ph -= TAU;
                    }
                }
                let attack = (g.age / g.attack).min(1.0);
                x += g.amp * attack * 0.5 * (g.phase[0].sin() + g.phase[1].sin());
                g.amp *= 1.0 - inv_sr / g.tau;
            }

            // ── Out: the air, the gain, a gentle ceiling ──────────────────
            self.air_lp[0] += a_air * (x - self.air_lp[0]);
            self.air_lp[1] += a_air * (self.air_lp[0] - self.air_lp[1]);
            let y = soft(self.air_lp[1] * gain);
            peak = peak.max(y.abs());
            *out = y;
        }
        self.out_level = peak;
        for ch in output.iter_mut() {
            ch[..frames].copy_from_slice(&block[..frames]);
        }
    }
}

impl Charge {
    fn let_go(&mut self, power: f32, perfect: bool) {
        self.power = power;
        self.released = 0.0;
        self.whoosh = Svf::default();
        self.thump_phase = 0.0;
        // The hum carries on as the tail, from where it was.
        self.tail =
            (HUM_EMPTY + (HUM_FULL - HUM_EMPTY) * self.level.min(1.0)) * self.hold * self.bloom_dip;
        self.hold = 0.0;
        self.comet = (3.0 + 4.0 * power).round();
        if perfect {
            // E5, E6, B6, E7 in turn.
            let notes = [
                (659.3, 0.5, 0.0),
                (1_318.5, 1.0, 0.0),
                (1_975.5, 0.7, 0.04),
                (2_637.0, 0.4, 0.08),
            ];
            for (f, a, delay) in notes {
                self.spawn(f, PERFECT_PEAK * a, delay, 0.004, 0.18);
            }
            for _ in 0..5 {
                let i = (self.rng.uni() * PERFECT_DUST.len() as f32) as usize % PERFECT_DUST.len();
                let delay = 0.05 + 0.2 * self.rng.uni();
                self.spawn(PERFECT_DUST[i], DUST_PEAK * 2.0, delay, 0.008, 0.15);
            }
        }
    }

    /// Full: a short soft chime (A5, A6, then E7).
    fn bloom(&mut self) {
        self.spawn(880.0, BLOOM_PEAK * 0.5, 0.0, 0.004, 0.156);
        self.spawn(1_760.0, BLOOM_PEAK, 0.0, 0.004, 0.156);
        self.spawn(2_637.0, BLOOM_PEAK * 0.56, 0.04, 0.004, 0.156);
    }

    fn spawn(&mut self, freq: f32, amp: f32, delay: f32, attack: f32, tau: f32) {
        // The quietest grain makes room.
        let mut slot = 0;
        let mut least = f32::INFINITY;
        for (i, g) in self.grains.iter().enumerate() {
            if g.amp < least {
                least = g.amp;
                slot = i;
            }
        }
        self.grains[slot] = Grain {
            freq: freq.min(self.sr * 0.4),
            phase: [0.0; 2],
            amp,
            age: 0.0,
            delay,
            attack,
            tau,
        };
    }
}

/// A gentle ceiling: linear to ±0.5, a knee to ±1.
fn soft(x: f32) -> f32 {
    let a = x.abs();
    if a < 0.5 {
        x
    } else {
        let over = (a - 0.5) / 0.5;
        (0.5 + 0.5 * over / (1.0 + over)).copysign(x)
    }
}

#[cfg(target_arch = "wasm32")]
awsm_audio_worklet::awsm_worklet!(Charge);
