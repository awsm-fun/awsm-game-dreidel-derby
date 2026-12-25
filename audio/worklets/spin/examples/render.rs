//! Renders the movement voice through scenarios driven by a small copy of the
//! game's own motion (steering at gain 24 clamped to 60 m/s² for yours, 7 and
//! 16 for a rival; a dash sets the velocity; a skid drags at 1.3/s), the
//! sound's signals derived as app/src/game/view.c `motion_for_sound` does at
//! 240 Hz and sent at 60 Hz, as the game sends them. Writes a WAV of each
//! and prints its levels against the design's targets.
//!
//! cargo run --release --example render --target <host> -- <out dir>

use awsm_audio_worklet::{Params, Processor};
use spin::Spin;

const SR: f32 = 48_000.0;
const STEP: f32 = 1.0 / 240.0;

#[derive(Clone, Copy, Default)]
struct V2 {
    x: f32,
    z: f32,
}

impl V2 {
    fn new(x: f32, z: f32) -> V2 {
        V2 { x, z }
    }
    fn len(self) -> f32 {
        (self.x * self.x + self.z * self.z).sqrt()
    }
    fn sub(self, o: V2) -> V2 {
        V2::new(self.x - o.x, self.z - o.z)
    }
    fn add(self, o: V2) -> V2 {
        V2::new(self.x + o.x, self.z + o.z)
    }
    fn scale(self, s: f32) -> V2 {
        V2::new(self.x * s, self.z * s)
    }
}

/// What the scenario asks of the top at time t.
#[derive(Clone, Copy, Default)]
struct Ask {
    wish: V2,         // steering wish, unit-ish
    dash: Option<V2>, // a dash this step: velocity set to this
    thrown: bool,     // stagger: drag only
    spin: f32,        // target spin rad/s
    wobble: f32,      // lean swing 0..1
}

struct Sim {
    v: V2,
    pos: V2,
    snd_v: V2,
    along: f32,
    lat: f32,
    skid: f32,
    wobble: f32,
    spin: f32,
    dash_left: f32,
    rival: bool,
}

impl Sim {
    fn step(&mut self, ask: Ask) {
        let dt = STEP;
        if let Some(d) = ask.dash {
            self.v = d;
            self.dash_left = 0.2;
        }
        if self.dash_left > 0.0 {
            self.dash_left -= dt;
        } else if ask.thrown {
            self.v = self.v.scale(1.0 - 1.3 * dt);
        } else {
            let (gain, clamp, top) = if self.rival {
                (7.0, 16.0, 2.2)
            } else {
                (24.0, 60.0, 3.0)
            };
            let want = ask.wish.scale(top);
            let mut acc = want.sub(self.v).scale(gain);
            let l = acc.len();
            if l > clamp {
                acc = acc.scale(clamp / l);
            }
            self.v = self.v.add(acc.scale(dt));
        }
        self.pos = self.pos.add(self.v.scale(dt));
        // spin: up fast, down with a 0.4 s time constant
        let rate = ask.spin.max(1.2 + 0.3 * self.v.len());
        self.spin += (rate - self.spin)
            * if rate > self.spin {
                (16.0 * dt).min(1.0)
            } else {
                2.5 * dt
            };
        // view.c motion_for_sound
        let dv = self.v.sub(self.snd_v);
        let vm = self.v.add(self.snd_v).scale(0.5);
        self.snd_v = self.v;
        let sm = vm.len();
        let along = if sm > 0.2 {
            (dv.x * vm.x + dv.z * vm.z) / (sm * dt)
        } else {
            dv.len() / dt
        };
        let lat = if sm > 0.2 {
            (dv.x * vm.z - dv.z * vm.x).abs() / (sm * dt)
        } else {
            0.0
        };
        let along = along.clamp(-60.0, 60.0);
        let lat = lat.min(60.0);
        let k = (-dt / 0.07f32).exp();
        self.along = if along.abs() > self.along.abs() * k {
            along
        } else {
            self.along * k
        };
        self.lat = lat.max(self.lat * k);
        let skid = if ask.thrown { 1.0 } else { 0.0 };
        let rate = if skid > self.skid { 60.0 } else { 8.0 };
        self.skid += (skid - self.skid).clamp(-rate * dt, rate * dt);
        let rate = if ask.wobble > self.wobble { 40.0 } else { 10.0 };
        self.wobble += (ask.wobble - self.wobble).clamp(-rate * dt, rate * dt);
    }
}

type Script = fn(f32) -> Ask;

struct Scene {
    name: &'static str,
    secs: f32,
    mine: bool,
    rival: bool,
    start_v: V2,
    script: Script,
    /// (label, from s, to s, kind): "rms" steady RMS, "max50" loudest 50 ms.
    checks: &'static [(&'static str, f32, f32, &'static str, f32)],
}

fn fwd() -> V2 {
    V2::new(0.0, -1.0)
}

fn main() {
    let out = std::env::args()
        .nth(1)
        .unwrap_or_else(|| "spin-renders".into());
    std::fs::create_dir_all(&out).unwrap();
    let scenes: &[Scene] = &[
        Scene {
            name: "idle-yours",
            secs: 3.0,
            mine: true,
            rival: false,
            start_v: V2::default(),
            script: |_| Ask {
                spin: 1.2,
                ..Default::default()
            },
            checks: &[("idle whisper ≤ -62", 0.5, 3.0, "max50", -62.0)],
        },
        Scene {
            name: "idle-rival",
            secs: 2.0,
            mine: false,
            rival: true,
            start_v: V2::default(),
            script: |_| Ask {
                spin: 1.2,
                ..Default::default()
            },
            checks: &[("silent", 0.2, 2.0, "max50", -120.0)],
        },
        Scene {
            name: "cruise",
            secs: 4.0,
            mine: true,
            rival: false,
            start_v: V2::default(),
            script: |t| Ask {
                wish: if (0.3..3.3).contains(&t) {
                    fwd()
                } else {
                    V2::default()
                },
                ..Default::default()
            },
            checks: &[
                ("start scuff -36", 0.3, 0.6, "max50", -36.0),
                ("cruise 3 m/s -47", 1.0, 3.0, "rms", -47.0),
                ("brake (below start)", 3.3, 3.6, "max50", -41.0),
            ],
        },
        Scene {
            name: "rival-cruise",
            secs: 4.0,
            mine: false,
            rival: true,
            start_v: V2::default(),
            script: |t| Ask {
                wish: if (0.3..3.3).contains(&t) {
                    fwd()
                } else {
                    V2::default()
                },
                ..Default::default()
            },
            checks: &[("rival cruise 2.2 m/s (pre -4 dB)", 1.5, 3.0, "rms", -49.0)],
        },
        Scene {
            name: "reversal",
            secs: 3.0,
            mine: true,
            rival: false,
            start_v: V2::new(0.0, -3.0),
            script: |t| Ask {
                wish: if t < 1.0 { fwd() } else { fwd().scale(-1.0) },
                ..Default::default()
            },
            checks: &[("reversal -34", 0.95, 1.4, "max50", -34.0)],
        },
        Scene {
            name: "turn",
            secs: 3.0,
            mine: true,
            rival: false,
            start_v: V2::new(0.0, -3.0),
            script: |t| Ask {
                wish: if t < 1.0 { fwd() } else { V2::new(1.0, 0.0) },
                ..Default::default()
            },
            checks: &[("90° turn -35", 0.95, 1.4, "max50", -35.0)],
        },
        Scene {
            name: "taps",
            secs: 4.0,
            mine: true,
            rival: false,
            start_v: V2::default(),
            script: |t| {
                let k = (t * 3.0) as i32;
                let dirs = [
                    V2::new(1.0, 0.0),
                    V2::new(0.0, -1.0),
                    V2::new(-1.0, 0.0),
                    V2::new(0.0, 1.0),
                ];
                let on = (t * 3.0).fract() < 0.45;
                Ask {
                    wish: if on {
                        dirs[(k as usize) % 4]
                    } else {
                        V2::default()
                    },
                    ..Default::default()
                }
            },
            checks: &[("taps (habituated)", 0.0, 4.0, "max50", -36.0)],
        },
        Scene {
            name: "dash",
            secs: 2.5,
            mine: true,
            rival: false,
            start_v: V2::default(),
            script: |t| Ask {
                dash: if (0.5..0.5 + STEP).contains(&t) {
                    Some(V2::new(0.0, -9.0))
                } else {
                    None
                },
                ..Default::default()
            },
            checks: &[("dash zip -31", 0.45, 1.0, "max50", -31.0)],
        },
        Scene {
            name: "skid",
            secs: 3.0,
            mine: true,
            rival: false,
            start_v: V2::new(7.0, 0.0),
            script: |t| Ask {
                thrown: t < 1.5,
                ..Default::default()
            },
            checks: &[("skid at ~7 m/s -30", 0.05, 0.3, "max50", -30.0)],
        },
        Scene {
            name: "charge-purr",
            secs: 4.0,
            mine: true,
            rival: false,
            start_v: V2::default(),
            script: |t| Ask {
                spin: if (0.3..1.8).contains(&t) {
                    1.2 + 44.0 * ((t - 0.3) / 1.2).min(1.0).powi(2)
                } else {
                    0.0
                },
                ..Default::default()
            },
            checks: &[("full purr -44", 1.4, 1.8, "rms", -44.0)],
        },
        Scene {
            name: "dizzy",
            secs: 3.0,
            mine: false,
            rival: true,
            start_v: V2::default(),
            script: |t| Ask {
                wobble: if t < 2.0 { 0.9 } else { 0.0 },
                spin: 0.3,
                ..Default::default()
            },
            checks: &[("dizzy chatter -42", 0.3, 2.0, "rms", -42.0)],
        },
        Scene {
            name: "glide-1",
            secs: 3.0,
            mine: false,
            rival: false,
            start_v: V2::new(0.0, -1.0),
            script: |_| Ask {
                wish: fwd().scale(1.0 / 3.0),
                ..Default::default()
            },
            checks: &[("glide 1 m/s", 1.0, 3.0, "rms", -60.0)],
        },
        Scene {
            name: "glide-9",
            secs: 2.0,
            mine: false,
            rival: false,
            start_v: V2::new(0.0, -9.0),
            script: |_| Ask {
                dash: Some(V2::new(0.0, -9.0)),
                ..Default::default()
            },
            checks: &[("glide 9 m/s", 0.5, 2.0, "rms", -30.0)],
        },
    ];

    for scene in scenes {
        let mut p = Spin::new(SR);
        let mut sim = Sim {
            v: scene.start_v,
            pos: V2::default(),
            snd_v: scene.start_v,
            along: 0.0,
            lat: 0.0,
            skid: 0.0,
            wobble: 0.0,
            spin: 1.2,
            dash_left: 0.0,
            rival: scene.rival,
        };
        let mut samples: Vec<f32> = Vec::new();
        let mut cpu = std::time::Duration::ZERO;
        let mut l = [0.0f32; 128];
        let mut r = [0.0f32; 128];
        let zero = [0.0f32; 128];
        let mut t = 0.0f32;
        let mut next_step = 0.0f32;
        let mut next_send = 0.0f32;
        let mut values = [0.0f32; 13];
        values[6] = 1.0;
        values[12] = 1.0;
        let blocks = (scene.secs * SR / 128.0) as usize;
        for _ in 0..blocks {
            while next_step <= t {
                sim.step((scene.script)(next_step));
                next_step += STEP;
            }
            if next_send <= t {
                next_send += 1.0 / 60.0;
                values = [
                    sim.v.len(),
                    sim.along,
                    sim.lat,
                    sim.skid,
                    sim.spin,
                    sim.wobble,
                    1.0,
                    if scene.mine { 1.0 } else { 0.0 },
                    0.0,
                    sim.pos.x.clamp(-3.0, 3.0) + 0.7,
                    sim.pos.z.clamp(-3.0, 3.0) - 0.4,
                    0.0,
                    1.0,
                ];
            }
            let params = Params { values: &values };
            let input: [&[f32]; 2] = [&zero, &zero];
            let mut output: [&mut [f32]; 2] = [&mut l, &mut r];
            let started = std::time::Instant::now();
            p.process(&input, &mut output, &params);
            cpu += started.elapsed();
            samples.extend_from_slice(&l);
            t += 128.0 / SR;
        }
        write_wav(&format!("{out}/move-{}.wav", scene.name), &samples);
        let mut line = format!("{:<13}", scene.name);
        for &(label, from, to, kind, target) in scene.checks {
            let a = ((from * SR) as usize).min(samples.len());
            let b = ((to * SR) as usize).min(samples.len());
            let seg = &samples[a..b];
            let got = match kind {
                "rms" => db(rms(seg)),
                _ => {
                    seg.chunks((0.05 * SR) as usize)
                        .map(rms)
                        .fold(0.0f32, f32::max)
                        .max(1e-9)
                        .log10()
                        * 20.0
                }
            };
            line.push_str(&format!(" | {label}: {got:.1} dB (target {target:.0})"));
        }
        let (cent, low, high, mid) = spectrum(&samples);
        line.push_str(&format!(
            " | centroid {cent:.0} Hz, <150 Hz {:.0}%, 500-2k {:.0}%, >5 kHz {high:.1} dB | cpu {:.2}%",
            low * 100.0,
            mid * 100.0,
            100.0 * cpu.as_secs_f32() / scene.secs
        ));
        if scene.name == "cruise" {
            let cruise = db(rms(&samples[SR as usize..(3.0 * SR) as usize]));
            let scuff = samples[(0.3 * SR) as usize..(0.6 * SR) as usize]
                .chunks((0.05 * SR) as usize)
                .map(rms)
                .fold(0.0f32, f32::max);
            line.push_str(&format!(
                " | scuff - cruise {:.1} dB (>= 10)",
                db(scuff) - cruise
            ));
        }
        println!("{line}");
        println!("      {}", extra(&samples));
    }
    audition(&out);
}

fn extra(s: &[f32]) -> String {
    let pw = power(s);
    const N: usize = 2048;
    let hz = |k: usize| k as f64 * SR as f64 / N as f64;
    let total: f64 = pw.iter().sum::<f64>().max(1e-30);
    let band = |lo: f64, hi: f64| -> f64 {
        pw.iter()
            .enumerate()
            .filter(|(k, _)| hz(*k) >= lo && hz(*k) < hi)
            .map(|(_, p)| p)
            .sum::<f64>()
            / total
    };
    let aw = |f: f64| -> f64 {
        let f2 = f * f;
        let ra = 12194.0f64.powi(2) * f2 * f2
            / ((f2 + 20.6f64.powi(2))
                * ((f2 + 107.7f64.powi(2)) * (f2 + 737.9f64.powi(2))).sqrt()
                * (f2 + 12194.0f64.powi(2)));
        (ra * 1.2589).powi(2)
    };
    let a: f64 = pw
        .iter()
        .enumerate()
        .skip(1)
        .map(|(k, p)| p * aw(hz(k)))
        .sum::<f64>()
        / total;
    let cent = pw.iter().enumerate().map(|(k, p)| hz(k) * p).sum::<f64>() / total;
    // peak prominence: 1/6-octave vs 1-octave smoothing, 300..3000 Hz
    let smooth = |f: f64, w: f64| -> f64 {
        let (lo, hi) = (f * 2f64.powf(-w / 2.0), f * 2f64.powf(w / 2.0));
        let v: Vec<f64> = pw
            .iter()
            .enumerate()
            .filter(|(k, _)| hz(*k) >= lo && hz(*k) < hi)
            .map(|(_, p)| *p)
            .collect();
        v.iter().sum::<f64>() / v.len().max(1) as f64
    };
    let mut prom = -99.0f64;
    let mut at = 0.0;
    let mut f = 300.0;
    while f < 3000.0 {
        let d = 10.0
            * (smooth(f, 1.0 / 6.0) / smooth(f, 1.0).max(1e-30))
                .max(1e-30)
                .log10();
        if d > prom {
            prom = d;
            at = f;
        }
        f *= 1.03;
    }
    let peak = s.iter().fold(0.0f32, |m, x| m.max(x.abs()));
    format!(
        "peak {:.1} rms {:.1} dBFS, A-Z {:.1} dB | centroid {:.0} | <150 {:.0}% 150-500 {:.0}% 500-2k {:.0}% 2k+ {:.1}% | prominence {:.1} dB @{:.0}",
        db(peak), db(rms(s)), 10.0 * a.log10(), cent,
        band(0.0, 150.0) * 100.0, band(150.0, 500.0) * 100.0, band(500.0, 2000.0) * 100.0, band(2000.0, 24000.0) * 100.0, prom, at
    )
}

fn power(s: &[f32]) -> Vec<f64> {
    const N: usize = 2048;
    let mut power = vec![0.0f64; N / 2];
    for frame in s.as_chunks::<N>().0.iter().step_by(2) {
        for (k, p) in power.iter_mut().enumerate().skip(1).take(400) {
            let w = std::f64::consts::TAU * k as f64 / N as f64;
            let (mut re, mut im) = (0.0f64, 0.0f64);
            for (n, &x) in frame.iter().enumerate() {
                let win = 0.5 - 0.5 * (std::f64::consts::TAU * n as f64 / N as f64).cos();
                re += x as f64 * win * (w * n as f64).cos();
                im -= x as f64 * win * (w * n as f64).sin();
            }
            *p += re * re + im * im;
        }
    }
    power
}

/// dom/game/audio.js auditionMove, fed straight to the params.
fn audition(out: &str) {
    type At = fn(f32) -> (f32, f32, f32, f32, f32); // v, turn, spin, skid, wobble
    let scenes: &[(&str, f32, At)] = &[
        ("idle", 2.5, |_| (0.0, 0.0, 1.2, 0.0, 0.0)),
        ("roll", 3.2, |t| {
            (
                if t < 0.4 {
                    7.5 * t
                } else if t < 2.0 {
                    3.0
                } else {
                    (3.0 - 7.5 * (t - 2.0)).max(0.0)
                },
                0.0,
                2.0,
                0.0,
                0.0,
            )
        }),
        ("weave", 3.5, |t| {
            (
                3.0,
                2.5 * (std::f32::consts::TAU * 0.6 * t).sin(),
                2.0,
                0.0,
                0.0,
            )
        }),
        ("turn", 2.6, |t| {
            (
                3.0,
                if t > 1.0 && t < 1.6 { 5.2 } else { 0.0 },
                2.0,
                0.0,
                0.0,
            )
        }),
        ("spin", 3.5, |t| {
            (0.0, 0.0, (1.0 + 20.0 * t).min(40.0), 0.0, 0.0)
        }),
        ("skid", 2.5, |t| {
            (
                (7.0 - 6.0 * t).max(0.0),
                0.0,
                3.0,
                (1.0 - t / 1.2).max(0.0),
                0.0,
            )
        }),
        ("wobble", 3.0, |_| (0.5, 0.6, 3.0, 0.0, 0.6)),
    ];
    println!("-- auditionMove (worklet out; speakers ~ -9.4 dB) --");
    for &(name, secs, at) in scenes {
        let mut p = Spin::new(SR);
        let mut samples: Vec<f32> = Vec::new();
        let mut l = [0.0f32; 128];
        let mut r = [0.0f32; 128];
        let zero = [0.0f32; 128];
        let mut values = [0.0f32; 23];
        values[6] = 1.0;
        values[7] = 1.0;
        values[12] = 1.0;
        values[15] = 1.0;
        values[17] = 1.0;
        values[18] = 1.0;
        values[20] = 1.0;
        values[22] = 1.0;
        values[4] = 1.2;
        let (mut x, mut z, mut heading) = (0.0f32, 0.0f32, 0.0f32);
        let mut last_v = at(0.0).0;
        let dt = 1.0 / 60.0;
        let mut t = 0.0f32;
        let mut tf = 0.0f32;
        let mut next = 0.0f32;
        let blocks = ((secs + 0.5) * SR / 128.0) as usize;
        for _ in 0..blocks {
            if next <= t {
                next += dt;
                tf += dt;
                if tf < secs {
                    let (v, turn, spin, skid, wob) = at(tf);
                    heading += turn * dt;
                    let (vx, vz) = (v * heading.sin(), -v * heading.cos());
                    x = (x + vx * dt).clamp(-2.5, 2.5);
                    z = (z + vz * dt).clamp(-2.5, 2.5);
                    let along = ((v - last_v) / dt).clamp(-60.0, 60.0);
                    let lat = (v * turn).abs().min(60.0);
                    last_v = v;
                    values[0] = v;
                    values[1] = along;
                    values[2] = lat;
                    values[3] = skid;
                    values[4] = spin;
                    values[5] = wob;
                    values[9] = x;
                    values[10] = z;
                } else {
                    values[0] = 0.0;
                    values[1] = 0.0;
                    values[2] = 0.0;
                    values[3] = 0.0;
                    values[4] = 1.2;
                    values[5] = 0.0;
                }
            }
            let params = Params { values: &values };
            let input: [&[f32]; 2] = [&zero, &zero];
            let mut output: [&mut [f32]; 2] = [&mut l, &mut r];
            p.process(&input, &mut output, &params);
            samples.extend_from_slice(&l);
            t += 128.0 / SR;
        }
        write_wav(&format!("{out}/aud-{name}.wav"), &samples);
        let n = (secs * SR) as usize;
        println!("{name:<7} {}", extra(&samples[..n.min(samples.len())]));
    }
}

fn rms(s: &[f32]) -> f32 {
    if s.is_empty() {
        return 0.0;
    }
    (s.iter().map(|x| x * x).sum::<f32>() / s.len() as f32).sqrt()
}

fn db(x: f32) -> f32 {
    20.0 * x.max(1e-9).log10()
}

/// Spectral centroid, the energy share below 150 Hz, and the energy above
/// 5 kHz relative to all (dB), over the whole render (a DFT of 2048-sample
/// frames, summed).
fn spectrum(s: &[f32]) -> (f32, f32, f32, f32) {
    const N: usize = 2048;
    let mut power = vec![0.0f64; N / 2];
    for frame in s.as_chunks::<N>().0.iter().step_by(4) {
        for (k, p) in power.iter_mut().enumerate().skip(1) {
            let w = std::f64::consts::TAU * k as f64 / N as f64;
            let (mut re, mut im) = (0.0f64, 0.0f64);
            for (n, &x) in frame.iter().enumerate() {
                let win = 0.5 - 0.5 * (std::f64::consts::TAU * n as f64 / N as f64).cos();
                re += x as f64 * win * (w * n as f64).cos();
                im -= x as f64 * win * (w * n as f64).sin();
            }
            *p += re * re + im * im;
        }
    }
    let hz = |k: usize| k as f64 * SR as f64 / N as f64;
    let total: f64 = power.iter().sum::<f64>().max(1e-30);
    let cent = power
        .iter()
        .enumerate()
        .map(|(k, p)| hz(k) * p)
        .sum::<f64>()
        / total;
    let low: f64 = power
        .iter()
        .enumerate()
        .filter(|(k, _)| hz(*k) < 150.0)
        .map(|(_, p)| p)
        .sum();
    let high: f64 = power
        .iter()
        .enumerate()
        .filter(|(k, _)| hz(*k) > 5000.0)
        .map(|(_, p)| p)
        .sum();
    let mid: f64 = power
        .iter()
        .enumerate()
        .filter(|(k, _)| (500.0..2000.0).contains(&hz(*k)))
        .map(|(_, p)| p)
        .sum();
    (
        cent as f32,
        (low / total) as f32,
        (10.0 * (high / total).max(1e-12).log10()) as f32,
        (mid / total) as f32,
    )
}

fn write_wav(path: &str, s: &[f32]) {
    let data_len = (s.len() * 2) as u32;
    let mut b = Vec::with_capacity(44 + s.len() * 2);
    b.extend_from_slice(b"RIFF");
    b.extend_from_slice(&(36 + data_len).to_le_bytes());
    b.extend_from_slice(b"WAVEfmt ");
    b.extend_from_slice(&16u32.to_le_bytes());
    b.extend_from_slice(&1u16.to_le_bytes());
    b.extend_from_slice(&1u16.to_le_bytes());
    b.extend_from_slice(&(SR as u32).to_le_bytes());
    b.extend_from_slice(&(SR as u32 * 2).to_le_bytes());
    b.extend_from_slice(&2u16.to_le_bytes());
    b.extend_from_slice(&16u16.to_le_bytes());
    b.extend_from_slice(b"data");
    b.extend_from_slice(&data_len.to_le_bytes());
    for x in s {
        b.extend_from_slice(&((x.clamp(-1.0, 1.0) * 32_767.0) as i16).to_le_bytes());
    }
    std::fs::write(path, b).unwrap();
}
