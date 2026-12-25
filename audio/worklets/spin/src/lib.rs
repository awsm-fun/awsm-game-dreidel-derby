//! A dreidel on the wooden board, live: its movement, and its wooden body
//! when it collides (`strike`). Movement redesigned 2026-12-04 from first
//! principles (wood moving on wood; the one before read as tin: noise through
//! ringing resonators, its energy pushed up into 0.5–2 kHz, clicks, a purr
//! like a motor).
//!
//! What sounds is one tip slipping on a lacquered board, and the board is what
//! radiates (the top is too small to, until it is knocked):
//!
//! * **Standing still**: silence. Your own top, idling, a faint brush as it
//!   slowly turns.
//! * **Sliding**: a soft, dark "hrrsh": roughness noise whose corner rises
//!   with the slip (180 Hz + 150 Hz per m/s), louder as it slips faster,
//!   through the board's heavily damped "planks" (210/345/560 Hz, Q 2–3: a
//!   colour, never a pitch), which shift as the top crosses the board.
//! * **Push-off, braking, turning**: the tip slips faster than the top moves:
//!   the same noise louder and brighter, and a soft stick-slip chatter.
//! * **Thrown**: a skid, its judder slowing and coarsening as it stops.
//! * **Spinning in place**: almost no slip: a faint board rumble, swaying once
//!   per revolution.
//! * **Wobbling**: the shoulder knocks the board, separate dull thuds.
//!
//! Dry and dark (two poles from 2.6 kHz, lower with distance; 140 Hz up), far
//! under the collisions.
//!
//! | #  | name     | range   | meaning                                          |
//! |----|----------|---------|--------------------------------------------------|
//! | 0  | speed    | 0..10   | planar speed, m/s                                |
//! | 1  | along    | -60..60 | acceleration along the path, m/s² (peak-held)    |
//! | 2  | lat      | 0..60   | acceleration across it, m/s² (peak-held)         |
//! | 3  | skid     | 0..1    | thrown (stagger or dodge)                        |
//! | 4  | spin     | 0..50   | spin rate, rad/s (idle ~1.2, a full charge ~45)  |
//! | 5  | wobble   | 0..1    | the lean swinging                                |
//! | 6  | size     | 0.4..3  | × a dreidel: bigger is lower                     |
//! | 7  | mine     | 0..1    | the player's: the idle whisper                   |
//! | 8  | approach | -1..1   | coming toward the listener (+) or away (−)       |
//! | 9  | px       | -3..3   | where on the board (x), for the board's colour   |
//! | 10 | pz       | -3..3   | … and z                                          |
//! | 11 | air      | 0..1    | distance: 1 is far and dull                      |
//! | 12 | gain     | 0..2    | output level                                     |

use core::sync::atomic::{AtomicU32, Ordering};

use awsm_audio_worklet::{ParamDesc, Params, Processor};

const TAU: f32 = core::f32::consts::TAU;
const PI: f32 = core::f32::consts::PI;
const BLOCK: usize = awsm_audio_worklet::MAX_FRAMES;
/// Controls, coefficients and amplitudes are worked out once per this many
/// samples (they move slowly); noise, filters, modes and the Poisson draws run
/// per sample. (Transcendentals in wasm are software libm calls.)
const SUB: usize = 16;

// Movement (2026-12-04, from first principles: wood moving on wood). One tip
// slipping on a lacquered board, which is what radiates: broadband roughness
// noise whose corner rises with the slip, through the board's heavily damped,
// overlapping modes (no pitches: Q 2-3), dark, quiet, nothing ringing. Forces
// (push, brake, turn) slip the tip faster: louder, brighter, with a soft
// stick-slip chatter; a skid's judder is slower and coarser. Spinning in place
// slips almost nothing: a faint board rumble swaying once per revolution.
// Wobbling, the shoulder knocks the board: dull, separate thuds. Calibrated
// with `examples/render.rs` (mono, pre-panner, gain 1, size 1): cruise 3 m/s
// −47 dBFS RMS, a skid at 7 m/s −33 (loudest 50 ms), a full spin −46.5 RMS,
// your idle whisper under −66; all 14+ dB under the softest bump.
const K_SLIDE: f32 = 0.0068;
const K_SPINR: f32 = 0.0105;
const K_CHAT: f32 = 0.14;
const K_CHAT_SKID: f32 = 0.16;
const K_KNOCK: f32 = 9.0;
const K_WHISPER: f32 = 0.001;
const PLANK: [(f32, f32, f32, (f32, f32)); 3] = [
    (210.0, 0.0038, 1.0, (1.0, 1.0)),
    (345.0, 0.0026, 0.85, (2.0, 1.0)),
    (560.0, 0.0016, 0.7, (1.0, 2.0)),
];

/// Per-voice entropy, so no two voices make the same noise.
static VOICE_COUNTER: AtomicU32 = AtomicU32::new(0x7f4a_7c15);

/// A two-pole resonator, its output scaled to unit gain at its peak: a
/// band-pass that rings (left at the raw gain, a resonance driven by noise
/// rings up by ~1 / (2 (1 - r)), and the board's low modes swamped everything
/// above them).
#[derive(Clone, Copy, Default)]
struct Mode {
    b1: f32,
    b2: f32,
    gin: f32,
    norm: f32,
    y1: f32,
    y2: f32,
}

impl Mode {
    fn set(&mut self, freq: f32, tau: f32, sr: f32) {
        let r = (-1.0 / (tau * sr)).exp();
        let w = TAU * freq.min(sr * 0.45) / sr;
        self.b1 = 2.0 * r * w.cos();
        self.b2 = -r * r;
        self.gin = w.sin();
        self.norm = 2.0 * (1.0 - r);
    }

    #[inline]
    fn tick(&mut self, x: f32) -> f32 {
        let y = self.b1 * self.y1 + self.b2 * self.y2 + self.gin * x;
        self.y2 = self.y1;
        self.y1 = y;
        y * self.norm
    }

    fn clear(&mut self) {
        self.y1 = 0.0;
        self.y2 = 0.0;
    }
}

/// A TPT state-variable filter, band-pass out.
#[derive(Clone, Copy, Default)]
struct Svf {
    ic1: f32,
    ic2: f32,
}

/// An SVF's coefficients: (g, k, and the gain that holds white noise's power
/// constant whatever the centre and Q, so level and timbre stay separate).
#[derive(Clone, Copy, Default)]
struct SvfCoefs {
    g: f32,
    k: f32,
    norm: f32,
}

impl SvfCoefs {
    fn new(fc: f32, q: f32, sr: f32) -> SvfCoefs {
        let g = (PI * fc.min(sr * 0.45) / sr).tan();
        let k = 1.0 / q;
        SvfCoefs {
            g,
            k,
            norm: (k / g).sqrt(),
        }
    }
}

impl Svf {
    #[inline]
    fn bandpass(&mut self, x: f32, c: SvfCoefs) -> f32 {
        let a1 = 1.0 / (1.0 + c.g * (c.g + c.k));
        let a2 = c.g * a1;
        let a3 = c.g * a2;
        let v3 = x - self.ic2;
        let v1 = a1 * self.ic1 + a2 * v3;
        let v2 = self.ic2 + a2 * self.ic1 + a3 * v3;
        self.ic1 = 2.0 * v1 - self.ic1;
        self.ic2 = 2.0 * v2 - self.ic2;
        v1
    }
}

struct Lcg(u32);

impl Lcg {
    #[inline]
    fn bi(&mut self) -> f32 {
        self.0 = self.0.wrapping_mul(1_664_525).wrapping_add(1_013_904_223);
        ((self.0 >> 8) as f32 / 8_388_608.0) - 1.0
    }
    #[inline]
    fn uni(&mut self) -> f32 {
        0.5 + 0.5 * self.bi()
    }
}

/// One-pole coefficient for a time constant (seconds) over `dt`.
#[inline]
fn coef(tau: f32, dt: f32) -> f32 {
    1.0 - (-dt / tau.max(1.0e-4)).exp()
}

/// One-pole low-pass coefficient for a cutoff (Hz).
#[inline]
fn lp_coef(fc: f32, sr: f32) -> f32 {
    1.0 - (-TAU * fc.min(sr * 0.45) / sr).exp()
}

/// The board's low plate modes (Hz, decay s, gain, and its (n, m) shape on
/// the 6 × 6 m board) and the top's own wood (× size^-0.8).
const BOARD: [(f32, f32, f32, (f32, f32)); 4] = [
    (135.0, 0.028, 1.0, (1.0, 1.0)),
    (205.0, 0.022, 0.8, (2.0, 1.0)),
    (305.0, 0.016, 0.6, (1.0, 2.0)),
    (420.0, 0.012, 0.45, (2.0, 2.0)),
];
/// The top's own wood as its movement rings it (Hz, decay s, gain; × size^-0.8):
/// low-Q, so a roll's noise through it stays a texture. (The collisions'
/// body, below, is sharper: through that, a continuous roll rang like a pan.)
const TOP: [(f32, f32, f32); 4] = [
    (273.0, 0.009, 0.6),
    (620.0, 0.006, 0.5),
    (850.0, 0.0045, 0.35),
    (1_135.0, 0.003, 0.2),
];

/// The dreidel's body (Hz, decay s, gain; × size^-0.8 × its pitch identity):
/// a hollow "pock", the "tok" that names it, and two short upper modes more
/// than an octave apart. Wood: the decay falls steeply with frequency
/// (Q ≈ 26 at the tok), one partial dominates, nothing rings. (2026-12-04:
/// the collisions from first principles; the old bank sounded like sheet
/// metal: dense equal partials, re-contacts, a pitch glide, a bright crack.)
const BODY: [(f32, f32, f32); 4] = [
    (250.0, 0.0115, 0.5),
    (520.0, 0.016, 1.0),
    (1_362.0, 0.004, 0.28),
    (2_548.0, 0.0015, 0.12),
];
/// The board's lowest mode: only a heavy hit (J > 0.5) reaches it.
const BOARD_LOW: (f32, f32) = (78.0, 0.020);

/// What the other party of a collision is (`hit_guest`), as three modes
/// (Hz, decay s, gain) before its size and pitch.
fn guest_modes(guest: u32, golden: bool) -> [(f32, f32, f32); 3] {
    match guest {
        0 => [
            (250.0, 0.0115, 0.25),
            (520.0, 0.016, 0.55),
            (1_362.0, 0.004, 0.32),
        ],
        // armour: a dense, damped wood (Q 12); the Golden Giant a faint gleam
        1 => [
            (250.0, 0.0115, 0.25),
            (390.0, 0.0098, 0.55),
            if golden {
                (1_900.0, 0.0067, 0.126)
            } else {
                (0.0, 0.0, 0.0)
            },
        ],
        // a bumper post: turned wood, bigger and lower than a dreidel (no
        // brass: it read as metal)
        2 => [
            (300.0, 0.02, 0.7),
            (690.0, 0.012, 0.5),
            (1_450.0, 0.004, 0.2),
        ],
        // the board's lip
        3 => [(180.0, 0.020, 0.6), (410.0, 0.008, 0.4), (0.0, 0.0, 0.0)],
        _ => [(0.0, 0.0, 0.0); 3],
    }
}

// The collision's levels (examples/collide.rs): equal dreidels meeting at
// 6 m/s (J = 1) peak about +6 dBFS here, 16 dB over the design's -10 (its
// levels were for this voice's output, but the panner and the bus take ~16 dB
// more than the old impact voices': measured in the page, a ram now lands
// where the old one did). The output is float: the knee is set to match.
const K_HIT: f32 = 56.0 * HIT_LIFT;
const K_NOISE: f32 = 0.3 * HIT_LIFT;
const HIT_LIFT: f32 = 6.3;
/// The soft knee: above any movement, under the hardest hits.
const KNEE: f32 = 0.7 * HIT_LIFT;
const K_SCRAPE: f32 = 0.014;
const K_RUB: f32 = 0.016;

/// A short raised-cosine pulse, rung into the modes.
#[derive(Clone, Copy, Default)]
struct Pulse {
    left: f32,
    len: f32,
    amp: f32,
    board: f32,
    top: f32,
}

impl Pulse {
    #[inline]
    fn next(&mut self) -> f32 {
        if self.left <= 0.0 {
            return 0.0;
        }
        let ph = 1.0 - self.left / self.len;
        self.left -= 1.0;
        (1.0 - (TAU * ph).cos()) / self.len * self.amp
    }
}

/// What a sub-block works with (see [`SUB`]).
#[derive(Clone, Copy, Default)]
struct Frame {
    slide_on: bool,
    a_slide: f32,
    n1: f32,
    n2: f32,
    slide_amp: f32,
    mdry: f32,
    spin_on: bool,
    a_spinr: f32,
    spinr_norm: f32,
    spinr_amp: f32,
    whisper: f32,
    rot_rate: f32,
    chat_rate: f32,
    chat_amp: f32,
    knock_rate: f32,
    knock_amp: f32,
    a_mlp: f32,
    v: f32,
    gain: f32,
    a_tex: f32,
    tex_norm: f32,
    // the rub
    rub: SvfCoefs,
}

pub struct Spin {
    plank: [Mode; 3],
    plank_gain: [f32; 3],
    knock: Mode,
    sl1: f32,
    sl2: f32,
    sp1: f32,
    sp2: f32,
    rot: f32,
    chat_phase: f32,
    chat_jit: f32,
    knock_phase: f32,
    knock_jit: f32,
    chat: [Pulse; 2],
    mlp: [f32; 2],
    mhp: [f32; 2],
    sr: f32,
    rng: Lcg,
    detune: f32,
    tuned_size: f32,
    board: [Mode; 4],
    board_low: Mode,
    top: [Mode; 4],
    body: [Mode; 4],
    body_gain: [f32; 4],
    board_gain: [f32; 4],
    tuned_pitch: f32,
    // ── The body's collisions (see `strike`) ──
    guest: [Mode; 3],
    guest_gain: [f32; 3],
    tock: Mode,
    tock_gain: f32,
    last_hit: f32,
    since_hit: f32,
    hit_energy: f32,
    hit_habit: f32,
    hit_rate: f32,
    hit_pulses: [Pulse; 2],
    board_pulses: [Pulse; 2],
    low_on: bool,
    noise_left: f32,
    noise_len: f32,
    noise_amp: f32,
    noise_a: f32,
    noise_lp: [f32; 2],
    scrape_left: f32,
    scrape_len: f32,
    scrape_amp: f32,
    scrape: Svf,
    scrape_c: SvfCoefs,
    rub: Svf,
    press: f32,
    // smoothed controls
    speed: f32,
    along: f32,
    lat: f32,
    skid: f32,
    spin: f32,
    wobble: f32,
    gain: f32,
    texture: f32,
    // ticks: two slots, so a judder tick does not cut a bite short
    ticks: [Pulse; 2],
    // output
    hp1: f32,
    hp2: f32,
    hp_x1: f32,
    hp_x2: f32,
    air_lp: [f32; 4],
    level: f32,
}

impl Processor for Spin {
    const PARAMS: &'static [ParamDesc] = &[
        ParamDesc::new("speed", 0.0, 10.0, 0.0),
        ParamDesc::new("along", -60.0, 60.0, 0.0),
        ParamDesc::new("lat", 0.0, 60.0, 0.0),
        ParamDesc::new("skid", 0.0, 1.0, 0.0),
        ParamDesc::new("spin", 0.0, 50.0, 0.0),
        ParamDesc::new("wobble", 0.0, 1.0, 0.0),
        ParamDesc::new("size", 0.4, 3.0, 1.0),
        ParamDesc::new("mine", 0.0, 1.0, 0.0),
        ParamDesc::new("approach", -1.0, 1.0, 0.0),
        ParamDesc::new("px", -3.5, 3.5, 0.0),
        ParamDesc::new("pz", -3.5, 3.5, 0.0),
        ParamDesc::new("air", 0.0, 1.0, 0.0),
        ParamDesc::new("gain", 0.0, 2.0, 1.0),
        ParamDesc::new("hit", 0.0, 1.0e9, 0.0),
        ParamDesc::new("hit_v", 0.0, 12.0, 0.0),
        ParamDesc::new("hit_m", 0.2, 2.0, 1.0),
        ParamDesc::new("hit_guest", 0.0, 4.0, 0.0),
        ParamDesc::new("hit_gsize", 0.4, 3.0, 1.0),
        ParamDesc::new("hit_gpitch", 0.7, 1.4, 1.0),
        ParamDesc::new("hit_flags", 0.0, 255.0, 0.0),
        ParamDesc::new("hit_gain", 0.0, 1.0, 1.0),
        ParamDesc::new("press", 0.0, 1.0, 0.0),
        ParamDesc::new("pitch", 0.7, 1.4, 1.0),
    ];

    fn new(sample_rate: f32) -> Self {
        let seed = VOICE_COUNTER.fetch_add(0x6d2b_79f5, Ordering::Relaxed);
        let mut rng = Lcg(seed);
        let detune = 1.0 + 0.03 * rng.bi();
        let mut s = Spin {
            plank: [Mode::default(); 3],
            plank_gain: [1.0; 3],
            knock: Mode::default(),
            sl1: 0.0,
            sl2: 0.0,
            sp1: 0.0,
            sp2: 0.0,
            rot: 0.0,
            chat_phase: 0.0,
            chat_jit: 1.0,
            knock_phase: 0.0,
            knock_jit: 1.0,
            chat: [Pulse::default(); 2],
            mlp: [0.0; 2],
            mhp: [0.0; 2],
            sr: sample_rate,
            rng,
            detune,
            tuned_size: 0.0,
            board: [Mode::default(); 4],
            board_low: Mode::default(),
            top: [Mode::default(); 4],
            body: [Mode::default(); 4],
            body_gain: [BODY[0].2, BODY[1].2, BODY[2].2, BODY[3].2],
            board_gain: [1.0; 4],
            tuned_pitch: 1.0,
            guest: [Mode::default(); 3],
            guest_gain: [0.0; 3],
            tock: Mode::default(),
            tock_gain: 0.0,
            last_hit: 0.0,
            since_hit: 1.0,
            hit_energy: 0.0,
            hit_habit: 0.0,
            hit_rate: 0.0,
            hit_pulses: [Pulse::default(); 2],
            board_pulses: [Pulse::default(); 2],
            low_on: false,
            noise_left: 0.0,
            noise_len: 1.0,
            noise_amp: 0.0,
            noise_a: 0.1,
            noise_lp: [0.0; 2],
            scrape_left: 0.0,
            scrape_len: 1.0,
            scrape_amp: 0.0,
            scrape: Svf::default(),
            scrape_c: SvfCoefs::default(),
            rub: Svf::default(),
            press: 0.0,
            speed: 0.0,
            along: 0.0,
            lat: 0.0,
            skid: 0.0,
            spin: 0.0,
            wobble: 0.0,
            gain: 0.0,
            texture: 0.0,
            ticks: [Pulse::default(); 2],
            hp1: 0.0,
            hp2: 0.0,
            hp_x1: 0.0,
            hp_x2: 0.0,
            air_lp: [0.0; 4],
            level: 0.0,
        };
        s.tune(1.0);
        s
    }

    fn process(&mut self, _input: &[&[f32]], output: &mut [&mut [f32]], params: &Params) {
        let frames = output.first().map(|c| c.len()).unwrap_or(0).min(BLOCK);
        let p = |i: usize, lo: f32, hi: f32| params.get(i).clamp(lo, hi);
        let want_speed = p(0, 0.0, 10.0);
        let want_along = p(1, -60.0, 60.0);
        let want_lat = p(2, 0.0, 60.0);
        let want_skid = p(3, 0.0, 1.0);
        let want_spin = p(4, 0.0, 50.0);
        let want_wobble = p(5, 0.0, 1.0);
        let size = p(6, 0.4, 3.0);
        let mine = p(7, 0.0, 1.0);
        let approach = p(8, -1.0, 1.0);
        let px = p(9, -3.5, 3.5);
        let pz = p(10, -3.5, 3.5);
        let air = p(11, 0.0, 1.0);
        let want_gain = p(12, 0.0, 2.0);
        let pitch = p(22, 0.7, 1.4);
        if (size - self.tuned_size).abs() > 0.02 || (pitch - self.tuned_pitch).abs() > 0.005 {
            self.tuned_pitch = pitch;
            self.tune(size);
        }
        let block_dt = frames as f32 / self.sr;
        // The collision state runs down.
        self.since_hit += block_dt;
        self.hit_energy *= (-block_dt / 0.12).exp();
        self.hit_habit *= (-block_dt / 1.2).exp();
        self.hit_rate *= (-block_dt / 0.35).exp();
        let hit = params.get(13);
        if hit != self.last_hit {
            self.last_hit = hit;
            if hit != 0.0 {
                self.strike(
                    [
                        p(14, 0.0, 12.0),
                        p(15, 0.2, 2.0),
                        p(16, 0.0, 4.0),
                        p(17, 0.4, 3.0),
                        p(18, 0.7, 1.4),
                        p(19, 0.0, 255.0),
                        p(20, 0.0, 1.0),
                    ],
                    want_spin,
                    size,
                );
            }
        }
        // Pressed against another (a rub), or contacts so fast they are one.
        let rattle = ((self.hit_rate - 5.0) / 7.0).clamp(0.0, 1.0);
        let press_want = p(21, 0.0, 1.0).max(rattle);
        self.press += (press_want - self.press) * (1.0 - (-block_dt / 0.03).exp());

        // Idle: nothing to say, and the last of it has rung out. Your own
        // idle top still whispers (the slow turn), so it is never idle.
        let driven = want_speed > 0.05
            || want_along.abs() > 0.5
            || want_lat > 0.5
            || want_skid > 1.0e-3
            || want_spin > 4.0
            || want_wobble > 1.0e-3
            || mine > 0.5
            || self.press > 0.005
            || self.since_hit < 0.4;
        let moving = self.speed > 0.05
            || self.along.abs() > 0.5
            || self.lat > 0.5
            || self.skid > 1.0e-3
            || self.spin > 4.0
            || self.wobble > 1.0e-3;
        if !driven && !moving && self.level < 1.0e-6 {
            for ch in output.iter_mut() {
                ch[..frames].fill(0.0);
            }
            self.clear();
            // At its level already when something next happens: a hit on a
            // quiet body must not land in a gain ramp.
            self.gain = want_gain;
            return;
        }

        let sr = self.sr;
        let inv_sr = 1.0 / sr;
        let dt_sub = SUB as f32 * inv_sr;
        // The board's colour: each mode by its shape where the top is.
        for (k, (_, _, g, (n, m))) in BOARD.iter().enumerate() {
            let shape =
                ((PI * n * (px + 3.0) / 6.0).sin() * (PI * m * (pz + 3.0) / 6.0).sin()).abs();
            self.board_gain[k] = g * (0.35 + 0.65 * shape);
        }
        for (k, (_, _, g, (n, m))) in PLANK.iter().enumerate() {
            let shape =
                ((PI * n * (px + 3.0) / 6.0).sin() * (PI * m * (pz + 3.0) / 6.0).sin()).abs();
            self.plank_gain[k] = g * (0.4 + 0.6 * shape);
        }
        // Smoothing per sub-block: (attack, release).
        let c_acc = (coef(0.004, dt_sub), coef(0.05, dt_sub));
        let c_speed = coef(0.025, dt_sub);
        let c_skid = (coef(0.01, dt_sub), coef(0.08, dt_sub));
        let c_spin = coef(0.04, dt_sub);
        let c_wob = (coef(0.015, dt_sub), coef(0.1, dt_sub));
        // Gain: quick down (a duck under an impact), gentle up.
        let c_gain = (coef(0.02, dt_sub), coef(0.003, dt_sub));
        let size_lo = size.powf(-0.3);
        let size_purr = size.powf(1.5);
        // Warm on top: four poles from 3 kHz (lower with distance).
        let air_cut = lp_coef(3_000.0 * (700.0f32 / 3_000.0).powf(air), sr);
        let air_board = 1.0 + 0.5 * air;
        let air_close = 1.0 - 0.5 * air;
        // 70 Hz high-pass, 2-pole (bilinear Butterworth).
        let (hb0, hb1, hb2, ha1, ha2) = {
            let w = (PI * 70.0 / sr).tan();
            let q = core::f32::consts::FRAC_1_SQRT_2;
            let n = 1.0 / (1.0 + w / q + w * w);
            (
                n,
                -2.0 * n,
                n,
                2.0 * (w * w - 1.0) * n,
                (1.0 - w / q + w * w) * n,
            )
        };
        let approach_gain = 10f32.powf(approach / 20.0);
        let a_mhp = lp_coef(140.0, sr);

        let mut block = [0.0f32; BLOCK];
        let mut level = 0.0f32;
        let mut f = Frame::default();
        for (i, out) in block[..frames].iter_mut().enumerate() {
            if i % SUB == 0 {
                f = self.frame(
                    [
                        want_speed,
                        want_along,
                        want_lat,
                        want_skid,
                        want_spin,
                        want_wobble,
                        want_gain,
                    ],
                    (c_acc, c_speed, c_skid, c_spin, c_wob, c_gain),
                    (size, size_lo, size_purr, mine, approach_gain, approach),
                );
                f.a_mlp = lp_coef(2_600.0 * (900.0f32 / 2_600.0).powf(air), sr);
                f.mdry *= 1.0 - 0.6 * air;
            }
            let mut x_board = 1.0e-18f32;
            let mut x_top = 1.0e-18f32;
            let mut dry = 0.0f32;

            // ── Movement: one tip slipping on the board ───────────────────
            let mut mb = 1.0e-18f32;
            let mut md = 0.0f32;
            if f.slide_on {
                let n = self.rng.bi();
                self.sl1 += f.a_slide * (n - self.sl1);
                self.sl2 += f.a_slide * (self.sl1 - self.sl2);
                self.texture += f.a_tex * (self.rng.bi() - self.texture);
                let t = (1.0 + 0.35 * self.texture * f.tex_norm).max(0.15) * f.slide_amp;
                mb += self.sl2 * f.n2 * t;
                md += self.sl1 * f.n1 * t * f.mdry;
            }
            if f.spin_on {
                self.rot += f.rot_rate * inv_sr;
                if self.rot >= 1.0 {
                    self.rot -= 1.0;
                }
                let c = (TAU * self.rot).cos();
                let c4 = (4.0 * TAU * self.rot).cos();
                let m = 1.0 + 0.4 * c + 0.15 * c4;
                let n = self.rng.bi();
                self.sp1 += f.a_spinr * (n - self.sp1);
                self.sp2 += f.a_spinr * (self.sp1 - self.sp2);
                let h = 0.5 + 0.5 * c4;
                mb += self.sp2 * f.spinr_norm * (f.spinr_amp * m + f.whisper * h * h * h);
            }
            if f.chat_amp > 1.0e-5 {
                self.chat_phase += f.chat_rate * self.chat_jit * inv_sr;
                if self.chat_phase >= 1.0 {
                    self.chat_phase -= 1.0;
                    self.chat_jit = 1.0 + 0.25 * self.rng.bi();
                    let len = (0.0025 + 0.0015 * self.rng.uni()) * sr;
                    let k = if self.chat[0].left <= self.chat[1].left {
                        0
                    } else {
                        1
                    };
                    self.chat[k] = Pulse {
                        left: len,
                        len,
                        amp: f.chat_amp * (0.6 + 0.8 * self.rng.uni()),
                        board: 1.0,
                        top: 0.0,
                    };
                }
            }
            for c in self.chat.iter_mut() {
                let t = c.next();
                mb += t;
                md += 0.25 * t;
            }
            let mut x_knock = 0.0f32;
            if f.knock_amp > 0.0 {
                self.knock_phase += f.knock_rate * self.knock_jit * inv_sr;
                if self.knock_phase >= 1.0 {
                    self.knock_phase -= 1.0;
                    self.knock_jit = 1.0 + 0.3 * self.rng.bi();
                    let len = (0.003 + 0.002 * self.rng.uni()) * sr;
                    let u = self.rng.uni();
                    self.fire(len, f.knock_amp * (0.6 + 0.8 * u), 0.3, 1.0);
                }
            }
            for tick in self.ticks.iter_mut() {
                let t = tick.next();
                x_board += tick.board * t;
                x_knock += tick.top * t;
                mb += 0.5 * tick.top * t;
            }
            let mut ym = md;
            for (k, m) in self.plank.iter_mut().enumerate() {
                ym += m.tick(mb) * self.plank_gain[k];
            }
            ym += self.knock.tick(x_knock) * 0.6;
            self.mlp[0] += f.a_mlp * (ym - self.mlp[0]);
            self.mlp[1] += f.a_mlp * (self.mlp[0] - self.mlp[1]);
            let mut ym = self.mlp[1];
            for h in self.mhp.iter_mut() {
                *h += a_mhp * (ym - *h);
                ym -= *h;
            }

            // ── A collision: the contact, the board, the noise, a scrape ──
            let mut x_guest = 0.0f32;
            let mut x_body = 0.0f32;
            for hp in self.hit_pulses.iter_mut() {
                let t = hp.next();
                x_body += t;
                x_guest += t;
            }
            let mut x_low = 0.0f32;
            for bp in self.board_pulses.iter_mut() {
                let t = bp.next();
                x_board += bp.board * t;
                if self.low_on {
                    x_low += bp.board * t;
                }
            }
            if self.noise_left > 0.0 {
                let ph = 1.0 - self.noise_left / self.noise_len;
                self.noise_left -= 1.0;
                let w = 0.5 - 0.5 * (TAU * ph).cos();
                let n = self.rng.bi();
                self.noise_lp[0] += self.noise_a * (n - self.noise_lp[0]);
                self.noise_lp[1] += self.noise_a * (self.noise_lp[0] - self.noise_lp[1]);
                let c = self.noise_lp[1] * w * self.noise_amp;
                x_body += 0.6 * c;
                dry += 0.4 * c;
            }
            if self.scrape_left > 0.0 {
                let ph = 1.0 - self.scrape_left / self.scrape_len;
                self.scrape_left -= 1.0;
                let w = 0.5 - 0.5 * (TAU * ph).cos();
                let c = self.scrape.bandpass(self.rng.bi(), self.scrape_c)
                    * self.scrape_c.norm
                    * w
                    * self.scrape_amp;
                x_body += 0.5 * c;
                dry += 0.5 * c;
            }
            // The rub: pressed together, or a rattle too fast to be knocks.
            if self.press > 0.005 {
                let slip = f.v + 0.2 * size * self.spin;
                let am = if self.spin > 4.0 {
                    0.75 + 0.25 * (4.0 * TAU * self.rot).cos()
                } else {
                    1.0
                };
                let c = self.rub.bandpass(self.rng.bi(), f.rub)
                    * f.rub.norm
                    * K_RUB
                    * self.press
                    * (0.3 + slip / 9.0).powf(0.8)
                    * am;
                x_board += 0.4 * c;
                x_top += 0.4 * c;
                dry += 0.2 * c;
            }

            // ── Resonators ────────────────────────────────────────────────
            let mut y = dry * air_close + ym;
            let mut yb = 0.0;
            for (k, m) in self.board.iter_mut().enumerate() {
                yb += m.tick(x_board) * self.board_gain[k];
            }
            y += yb * air_board;
            y += self.board_low.tick(x_low) * air_board;
            let mut yt = 0.0;
            if self.press > 0.005 {
                for (k, m) in self.top.iter_mut().enumerate() {
                    yt += m.tick(x_top) * TOP[k].2;
                }
            }
            if self.since_hit < 0.4 {
                for (k, m) in self.body.iter_mut().enumerate() {
                    yt += m.tick(x_body) * self.body_gain[k];
                }
            }
            yt += self.tock.tick(x_guest) * self.tock_gain;
            for (k, m) in self.guest.iter_mut().enumerate() {
                if self.guest_gain[k] > 0.0 {
                    yt += m.tick(x_guest) * self.guest_gain[k];
                }
            }
            y += yt * air_close;

            // ── Out: 70 Hz high-pass, the air, the gain, a soft knee ──────
            let h = hb0 * y + hb1 * self.hp_x1 + hb2 * self.hp_x2 - ha1 * self.hp1 - ha2 * self.hp2;
            self.hp_x2 = self.hp_x1;
            self.hp_x1 = y;
            self.hp2 = self.hp1;
            self.hp1 = h;
            let mut x = h;
            for lp in self.air_lp.iter_mut() {
                *lp += air_cut * (x - *lp);
                x = *lp;
            }
            let mut s = x * f.gain;
            let mag = s.abs();
            if mag > KNEE {
                s = s.signum() * (KNEE + (mag - KNEE) / (1.0 + 3.3 / HIT_LIFT * (mag - KNEE)));
            }
            level = level.max(s.abs());
            *out = s;
        }
        self.level = level;
        for ch in output.iter_mut() {
            ch[..frames].copy_from_slice(&block[..frames]);
        }
    }
}

type Coefs = ((f32, f32), f32, (f32, f32), f32, (f32, f32), (f32, f32));

impl Spin {
    /// One sub-block's worth: smooth the controls, then every coefficient
    /// and amplitude the samples use.
    #[allow(clippy::too_many_lines)]
    fn frame(
        &mut self,
        want: [f32; 7],
        (c_acc, c_speed, c_skid, c_spin, c_wob, c_gain): Coefs,
        (size, size_lo, size_purr, mine, approach_gain, approach): (f32, f32, f32, f32, f32, f32),
    ) -> Frame {
        let sr = self.sr;
        let [w_speed, w_along, w_lat, w_skid, w_spin, w_wob, w_gain] = want;
        // A sign flip is an attack too (a reversal's push half).
        let follow = |x: &mut f32, want: f32, (up, down): (f32, f32)| {
            let c = if want.abs() > x.abs() || want * *x < 0.0 {
                up
            } else {
                down
            };
            *x += c * (want - *x);
        };
        self.speed += c_speed * (w_speed - self.speed);
        follow(&mut self.along, w_along, c_acc);
        follow(&mut self.lat, w_lat, c_acc);
        follow(&mut self.skid, w_skid, c_skid);
        self.spin += c_spin * (w_spin - self.spin);
        follow(&mut self.wobble, w_wob, c_wob);
        let c = if w_gain < self.gain {
            c_gain.1
        } else {
            c_gain.0
        };
        self.gain += c * (w_gain - self.gain);

        let v = self.speed;
        let along = self.along;
        let lat = self.lat;
        let skid = self.skid;
        let spin = self.spin;
        let wob = self.wobble;
        let a = if along > 0.0 { along } else { 0.6 * along };
        let g_force = (lat * lat + a * a).sqrt();
        let mut f = Frame {
            v,
            gain: self.gain,
            ..Frame::default()
        };

        // ── Slip: the tip's speed over the board, and what the forces add ──
        let slip = (v + 0.05 * g_force) * (1.0 + 0.3 * skid);
        if slip > 0.05 {
            let fc = (180.0 + 150.0 * slip).min(1_800.0) * size_lo * (1.0 + 0.12 * approach);
            f.slide_on = true;
            f.a_slide = lp_coef(fc, sr);
            let a = f.a_slide;
            let p = 1.0 - a;
            f.n1 = (3.0 * (2.0 - a) / a).sqrt();
            f.n2 = (3.0 * (1.0 - p * p).powi(3) / (a.powi(4) * (1.0 + p * p))).sqrt();
            f.a_tex = lp_coef(1.5 + 4.0 * v, sr);
            f.tex_norm = (3.0 * (2.0 - f.a_tex) / f.a_tex).sqrt();
            let fade = ((slip - 0.05) / 0.2).clamp(0.0, 1.0);
            f.slide_amp = K_SLIDE
                * (slip / 3.0).powf(if slip > 3.0 { 0.7 } else { 1.2 })
                * size.sqrt()
                * fade
                * (1.0 + 0.6 * skid)
                * approach_gain;
            f.mdry = (0.55 + 0.15 * slip).min(1.6);
        }
        let spun = ((spin - 3.0) / 42.0).clamp(0.0, 1.0);
        let idle = mine * (spin.min(4.0) / 1.2).min(1.0) * (1.0 - (v / 0.3).min(1.0));
        if spun > 0.0 || idle > 0.0 {
            f.spin_on = true;
            f.rot_rate = spin / TAU;
            f.a_spinr = lp_coef((200.0 + 6.0 * spin) * size_lo, sr);
            let a = f.a_spinr;
            let p = 1.0 - a;
            f.spinr_norm = (3.0 * (1.0 - p * p).powi(3) / (a.powi(4) * (1.0 + p * p))).sqrt();
            f.spinr_amp = K_SPINR * spun.powf(1.5) * size_purr;
            f.whisper = K_WHISPER * idle;
        }
        let w_scuff = (g_force / 60.0) * (0.5 + 0.5 * (v / 3.0).min(1.0));
        let w_skid = skid * (v / 7.0).min(1.3);
        f.chat_amp = K_CHAT * w_scuff + K_CHAT_SKID * w_skid;
        if f.chat_amp > 1.0e-5 {
            f.chat_rate = ((45.0 + 10.0 * v + 0.8 * g_force) * w_scuff + (28.0 + 6.0 * v) * w_skid)
                / (w_scuff + w_skid)
                * size_lo;
        }
        if wob > 1.0e-3 {
            f.knock_rate = 3.0 + 13.0 * wob * wob;
            f.knock_amp = K_KNOCK * wob.powf(1.2);
        }
        // ── The rub ──
        if self.press > 0.005 {
            let slip = v + 0.2 * size * spin;
            f.rub = SvfCoefs::new(350.0 + 60.0 * slip, 0.8, sr);
        }
        f
    }

    /// A tick into a free slot (or over the quieter one, if quieter itself).
    fn fire(&mut self, len: f32, amp: f32, board: f32, top: f32) {
        let k = if self.ticks[0].left <= 0.0 {
            0
        } else if self.ticks[1].left <= 0.0 {
            1
        } else if self.ticks[0].amp < self.ticks[1].amp {
            0
        } else {
            1
        };
        if self.ticks[k].left > 0.0 && self.ticks[k].amp > amp {
            return;
        }
        self.ticks[k] = Pulse {
            left: len,
            len,
            amp,
            board,
            top,
        };
    }

    fn tune(&mut self, size: f32) {
        self.tuned_size = size;
        let p = size.powf(-0.8);
        let sr = self.sr;
        for (m, (f, tau, _, _)) in self.board.iter_mut().zip(BOARD) {
            m.set(f * self.detune, tau, sr);
        }
        for (m, (f, tau, _)) in self.top.iter_mut().zip(TOP) {
            m.set(f * p * self.detune, tau, sr);
        }
        for (m, (f, tau, _)) in self.body.iter_mut().zip(BODY) {
            m.set(f * p * self.tuned_pitch * self.detune, tau, sr);
        }
        self.board_low
            .set(BOARD_LOW.0 * self.detune, BOARD_LOW.1, sr);
        for (m, (f, tau, _, _)) in self.plank.iter_mut().zip(PLANK) {
            m.set(f * self.detune, tau, sr);
        }
        self.knock
            .set(520.0 * p * self.tuned_pitch * self.detune, 0.005, sr);
    }

    /// A collision: the other party (`hit`: closing speed m/s, the reduced
    /// mass, the guest's kind, size and pitch, the flags, a gain) rings this
    /// body, whatever it is already doing. The live shaping: a run of bumps
    /// gets quieter, longer and duller (habituation, recent energy, the
    /// contact softened by the last one); two within 25 ms are one thud; past
    /// ~6 a second they become the rub.
    fn strike(&mut self, hit: [f32; 7], spin: f32, size: f32) {
        let [v, m, guest, gsize, gpitch, flags, gain] = hit;
        let sr = self.sr;
        let flags = flags as u32;
        let guest = guest.round() as u32;
        let rammed_by_me = flags & 1 != 0;
        let rammed = flags & 2 != 0;
        let perfect = flags & 4 != 0;
        let golden = flags & 8 != 0;
        let shove = flags & 16 != 0;
        let bump = flags & 32 != 0;
        let armoured = guest == 1;

        let j = (m * (v / 6.0).powf(0.95)).min(1.6);
        let a_h = if bump {
            (1.0 + self.hit_habit).powf(-0.5)
        } else {
            1.0
        };
        self.hit_habit = (self.hit_habit + if bump { 1.0 } else { 0.5 }).min(8.0);
        let a_r = 1.0 / (1.0 + self.hit_energy / 0.25).sqrt();
        let mut soft = 1.0
            + (if bump { 0.9 } else { 0.2 }) * (-self.since_hit / 0.06).exp()
            + if bump {
                0.12 * self.hit_habit.min(6.0)
            } else {
                0.0
            };
        if shove {
            soft *= 3.0;
        }
        let mut tau_c = (0.0011 * v.max(0.2).powf(-0.3) * m.powf(0.4) * soft).clamp(0.00045, 0.004);
        if armoured {
            tau_c *= 1.3;
        }
        let r = ((self.hit_rate - 5.0) / 7.0).clamp(0.0, 1.0);
        let mut a = j * a_h * a_r * (1.0 - 0.6 * r) * gain * K_HIT;
        if rammed {
            a *= 1.26; // you, driven into: a little bigger than giving it
        }
        if perfect {
            a *= 0.85; // its fuller tok and tock carry some of it
        }

        let merge = self.since_hit < 0.025;
        let len = if merge {
            (0.003f32).max(3.0 * tau_c)
        } else {
            tau_c
        } * sr;
        self.fire_hit(len, a);
        // How much goes into the board: a giant landing on it, or you
        // driven into it, most; a glancing bump least.
        let board_share = if guest == 4 || rammed {
            1.0
        } else if rammed_by_me {
            0.7
        } else if shove {
            0.5
        } else {
            0.35
        };
        self.low_on = j > 0.5;
        // (The board's share is mostly under the knock; a landing leads with
        // it, a thump.)
        self.fire_board(
            len * 2.5,
            a,
            if guest == 4 { 1.0 } else { 0.35 * board_share },
        );
        // The other party's modes.
        let gp = gsize.powf(-0.8) * gpitch;
        for (k, (gf, gtau, gg)) in guest_modes(guest, golden).iter().enumerate() {
            if *gg > 0.0 {
                self.guest[k].set(gf * gp, *gtau, sr);
            }
            self.guest_gain[k] = *gg;
        }
        // The body's upper modes by where it was struck (±3 dB), and by how
        // soft the contact was (softened by the run before it, it reaches
        // them less; how hard it was is already in the pulse's length);
        // PERFECT's tock and a fuller tok.
        let stiff = (v / 3.0).max(0.1) / (soft * soft);
        let reach = 1.0 / soft;
        self.body_gain = [
            BODY[0].2,
            (if perfect { 1.26 } else { 1.0 }) * stiff.powf(0.25).clamp(0.6, 1.0),
            0.6 * reach.clamp(0.3, 1.8) * 10f32.powf(0.15 * self.rng.bi()),
            0.3 * reach.clamp(0.2, 2.0) * 10f32.powf(0.15 * self.rng.bi()),
        ];
        if perfect {
            let f = 2.0 * BODY[1].0 * size.powf(-0.8) * self.tuned_pitch;
            self.tock.set(f, 0.010, sr);
            self.tock_gain = 0.55;
        } else {
            self.tock_gain = 0.0;
        }
        // The contact's noise: short, low-passed, stronger as it is harder.
        self.noise_len = 3.0 * len;
        self.noise_left = self.noise_len;
        self.noise_a = lp_coef(1_200.0 * v.max(0.2).powf(0.25), sr);
        self.noise_amp = K_NOISE * (v / 6.0).powf(1.5) * gain * if perfect { 0.5 } else { 1.0 };
        // A spinning dreidel's faces scrape past: a charged ram goes "tchak".
        if spin > 4.0 {
            self.scrape_len = (0.008 + 0.007 * self.rng.uni()) * sr;
            self.scrape_left = self.scrape_len;
            self.scrape_c = SvfCoefs::new(700.0 + 800.0 * self.rng.uni(), 1.2, sr);
            self.scrape_amp = K_SCRAPE * (spin * 0.2 * size / 9.0).min(1.0) * a;
        }
        // Recent energy in the hit's own units (J), not the output level.
        let a_j = a / K_HIT;
        self.hit_energy += a_j * a_j;
        self.hit_rate += 1.0 / 0.35;
        self.since_hit = 0.0;
    }

    fn fire_hit(&mut self, len: f32, amp: f32) {
        let k = if self.hit_pulses[0].left <= self.hit_pulses[1].left {
            0
        } else {
            1
        };
        self.hit_pulses[k] = Pulse {
            left: len,
            len,
            amp,
            board: 0.0,
            top: 1.0,
        };
    }

    fn fire_board(&mut self, len: f32, amp: f32, share: f32) {
        let k = if self.board_pulses[0].left <= self.board_pulses[1].left {
            0
        } else {
            1
        };
        self.board_pulses[k] = Pulse {
            left: len,
            len,
            amp,
            board: share,
            top: 0.0,
        };
    }

    /// Back to rest (no denormals, no stale ringing on the next start).
    fn clear(&mut self) {
        for m in self
            .board
            .iter_mut()
            .chain(self.top.iter_mut())
            .chain(self.body.iter_mut())
            .chain(self.guest.iter_mut())
        {
            m.clear();
        }
        self.board_low.clear();
        self.tock.clear();
        for m in self.plank.iter_mut() {
            m.clear();
        }
        self.knock.clear();
        self.sl1 = 0.0;
        self.sl2 = 0.0;
        self.sp1 = 0.0;
        self.sp2 = 0.0;
        self.mlp = [0.0; 2];
        self.mhp = [0.0; 2];
        self.chat = [Pulse::default(); 2];
        self.scrape = Svf::default();
        self.rub = Svf::default();
        self.noise_lp = [0.0; 2];
        self.texture = 0.0;
        self.hp1 = 0.0;
        self.hp2 = 0.0;
        self.hp_x1 = 0.0;
        self.hp_x2 = 0.0;
        self.air_lp = [0.0; 4];
        self.ticks = [Pulse::default(); 2];
    }
}

#[cfg(target_arch = "wasm32")]
awsm_audio_worklet::awsm_worklet!(Spin);
