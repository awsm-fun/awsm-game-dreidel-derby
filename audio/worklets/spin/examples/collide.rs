//! Renders the body's collisions (the `hit*` params of the movement voice)
//! and measures them against the wood design's targets: one onset, a few
//! partials, highs dying in milliseconds, little left after 50 ms; and the
//! live shaping of runs of contacts.
//!
//! cargo run --release --example collide --target <host> -- <out dir>

use awsm_audio_worklet::{Params, Processor};
use spin::Spin;

const SR: f32 = 48_000.0;
const N_PARAMS: usize = 23;

/// One event: (time s, closing m/s, reduced mass, guest, flags, gain).
type Event = (f32, f32, f32, f32, u32, f32);

struct Case {
    name: &'static str,
    secs: f32,
    events: Vec<Event>,
    spin: f32,
    press: f32,
}

const BUMP: u32 = 32;
const RAM: u32 = 1;
const RAMMED: u32 = 2;
const PERFECT: u32 = 4;

fn main() {
    let out = std::env::args()
        .nth(1)
        .unwrap_or_else(|| "collide-renders".into());
    std::fs::create_dir_all(&out).unwrap();
    let one = |v: f32, m: f32, guest: f32, flags: u32| vec![(0.05, v, m, guest, flags, 1.0)];
    let cases = vec![
        Case {
            name: "bump-0.5",
            secs: 0.6,
            events: one(0.5, 1.0, 0.0, BUMP),
            spin: 1.2,
            press: 0.0,
        },
        Case {
            name: "bump-2",
            secs: 0.6,
            events: one(2.0, 1.0, 0.0, BUMP),
            spin: 1.2,
            press: 0.0,
        },
        Case {
            name: "bump-4",
            secs: 0.6,
            events: one(4.0, 1.0, 0.0, BUMP),
            spin: 1.2,
            press: 0.0,
        },
        Case {
            name: "ram-6",
            secs: 0.6,
            events: one(6.0, 1.0, 0.0, RAM),
            spin: 1.2,
            press: 0.0,
        },
        Case {
            name: "ram-6-spinning",
            secs: 0.6,
            events: one(6.0, 1.0, 0.0, RAM),
            spin: 30.0,
            press: 0.0,
        },
        Case {
            name: "rammed-6",
            secs: 0.6,
            events: one(6.0, 1.0, 0.0, RAMMED),
            spin: 1.2,
            press: 0.0,
        },
        Case {
            name: "perfect-9",
            secs: 0.6,
            events: one(9.0, 1.0, 0.0, RAM | PERFECT),
            spin: 1.2,
            press: 0.0,
        },
        Case {
            name: "armoured-6",
            secs: 0.6,
            events: one(6.0, 1.0, 1.0, RAM),
            spin: 1.2,
            press: 0.0,
        },
        Case {
            name: "bumper-3",
            secs: 0.6,
            events: one(3.0, 1.0, 2.0, 0),
            spin: 1.2,
            press: 0.0,
        },
        Case {
            name: "boss-land",
            secs: 0.8,
            events: one(6.0, 2.0, 4.0, 0),
            spin: 1.2,
            press: 0.0,
        },
        Case {
            name: "eight-at-60ms",
            secs: 1.0,
            events: (0..8)
                .map(|k| (0.05 + 0.06 * k as f32, 2.0, 1.0, 0.0, BUMP, 1.0))
                .collect(),
            spin: 1.2,
            press: 0.0,
        },
        Case {
            name: "five-at-250ms",
            secs: 1.6,
            events: (0..5)
                .map(|k| (0.05 + 0.25 * k as f32, 2.0, 1.0, 0.0, BUMP, 1.0))
                .collect(),
            spin: 1.2,
            press: 0.0,
        },
        Case {
            name: "two-10ms-apart",
            secs: 0.6,
            events: vec![
                (0.05, 2.0, 1.0, 0.0, BUMP, 1.0),
                (0.06, 2.0, 1.0, 0.0, BUMP, 1.0),
            ],
            spin: 1.2,
            press: 0.0,
        },
        Case {
            name: "ram-after-bump",
            secs: 0.6,
            events: vec![
                (0.05, 2.0, 1.0, 0.0, BUMP, 1.0),
                (0.08, 6.0, 1.0, 0.0, RAM, 1.0),
            ],
            spin: 1.2,
            press: 0.0,
        },
        Case {
            name: "press-spin-2",
            secs: 1.2,
            events: vec![],
            spin: 2.0,
            press: 1.0,
        },
        Case {
            name: "press-spin-40",
            secs: 1.2,
            events: vec![],
            spin: 40.0,
            press: 1.0,
        },
    ];
    // How a hit's colour follows its strength (1 → 6 m/s): level, centroid,
    // the B2 mode against the tok.
    let probe = |v: f32| {
        let s = render(&Case {
            name: "",
            secs: 0.3,
            events: one(v, 1.0, 0.0, RAM),
            spin: 1.2,
            press: 0.0,
        });
        let seg = &s[(0.05 * SR) as usize..(0.09 * SR) as usize];
        let b2 = band_energy(seg, 1_200.0, 1_550.0);
        let tok = band_energy(seg, 460.0, 590.0);
        (
            db(seg.iter().fold(0.0f32, |m, x| m.max(x.abs()))),
            centroid(&seg[..(0.006 * SR) as usize]),
            10.0 * (b2 / tok).log10(),
        )
    };
    let (l1, c1, r1) = probe(1.0);
    let (l6, c6, r6) = probe(6.0);
    println!(
        "1 → 6 m/s: level {:+.1} dB (15..19), centroid ×{:.2} (≥1.35), B2/tok {:+.1} dB (≥8)",
        l6 - l1,
        c6 / c1,
        r6 - r1
    );
    for case in &cases {
        let s = render(case);
        write_wav(&format!("{out}/hit-{}.wav", case.name), &s);
        let peak = s.iter().fold(0.0f32, |m, x| m.max(x.abs()));
        let mut line = format!("{:<15} peak {:6.1} dBFS", case.name, db(peak));
        if case.events.len() == 1 {
            let t0 = (case.events[0].0 * SR) as usize;
            let seg = &s[t0..];
            let first50 = energy(&seg[..(0.05 * SR) as usize]);
            let after = energy(&seg[(0.05 * SR) as usize..]);
            line.push_str(&format!(
                " | onsets/100ms {} | partials≤15dB {} | -30dB {:3.0} ms | after50/first50 {:5.1} dB | band -30dB 1.4-2.8k {:3.0} ms, 2.8-5.6k {:3.0} ms | centroid 0-6ms {:4.0} Hz, 80ms {:4.0} Hz | 88-354 Hz {:2.0}%",
                onsets(&seg[..(0.1 * SR) as usize]),
                partials(&seg[..(0.2 * SR) as usize]),
                time_to(seg, -30.0) * 1000.0,
                10.0 * (after / first50.max(1e-20)).log10(),
                band_time_to(seg, 1_400.0, 2_800.0, -30.0) * 1000.0,
                band_time_to(seg, 2_800.0, 5_600.0, -30.0) * 1000.0,
                centroid(&seg[..(0.006 * SR) as usize]),
                centroid(&seg[(0.08 * SR) as usize..(0.1 * SR) as usize]),
                100.0 * band_share(&seg[..(0.2 * SR) as usize], 88.0, 354.0),
            ));
        } else if !case.events.is_empty() {
            // Each event's own loudest 10 ms, relative to the first's.
            let peaks: Vec<f32> = case
                .events
                .iter()
                .map(|e| {
                    let a = (e.0 * SR) as usize;
                    let b = (a + (0.012 * SR) as usize).min(s.len());
                    db(s[a..b].iter().fold(0.0f32, |m, x| m.max(x.abs())))
                })
                .collect();
            let rel: Vec<String> = peaks
                .iter()
                .map(|p| format!("{:+.1}", p - peaks[0]))
                .collect();
            line.push_str(&format!(" | each vs first (dB): {}", rel.join(" ")));
            let cents: Vec<f32> = case
                .events
                .iter()
                .map(|e| {
                    let a = (e.0 * SR) as usize;
                    centroid(&s[a..(a + (0.006 * SR) as usize).min(s.len())])
                })
                .collect();
            let rel: Vec<String> = cents
                .iter()
                .map(|c| format!("{:.2}", c / cents[0]))
                .collect();
            line.push_str(&format!(" | onset centroid ×first: {}", rel.join(" ")));
            line.push_str(&format!(" | onsets {}", onsets(&s)));
        } else {
            let a = (0.3 * SR) as usize;
            line.push_str(&format!(
                " | rms {:5.1} dBFS | onsets {} | envelope peak {:4.1} Hz",
                db(rms(&s[a..])),
                onsets(&s[a..]),
                envelope_rate(&s[a..])
            ));
        }
        println!("{line}");
    }
}

fn render(case: &Case) -> Vec<f32> {
    let mut p = Spin::new(SR);
    let mut values = [0.0f32; N_PARAMS];
    values[6] = 1.0; // size
    values[12] = 1.0; // gain
    values[15] = 1.0;
    values[17] = 1.0;
    values[18] = 1.19; // the guest a step off the host, as sound.rs makes it
    values[20] = 1.0;
    values[22] = 1.0; // pitch
    values[4] = case.spin;
    values[21] = case.press;
    let mut out = Vec::new();
    let (mut l, mut r) = ([0.0f32; 128], [0.0f32; 128]);
    let zero = [0.0f32; 128];
    let mut next = 0;
    let mut counter = 0.0;
    for b in 0..(case.secs * SR / 128.0) as usize {
        let t = b as f32 * 128.0 / SR;
        // One event per quantum, as the host sends them.
        if next < case.events.len() && case.events[next].0 <= t {
            let (_, v, m, guest, flags, gain) = case.events[next];
            counter += 1.0;
            values[13] = counter;
            values[14] = v;
            values[15] = m;
            values[16] = guest;
            values[19] = flags as f32;
            values[20] = gain;
            next += 1;
        }
        let params = Params { values: &values };
        let input: [&[f32]; 2] = [&zero, &zero];
        let mut output: [&mut [f32]; 2] = [&mut l, &mut r];
        p.process(&input, &mut output, &params);
        out.extend_from_slice(&l);
    }
    out
}

fn db(x: f32) -> f32 {
    20.0 * x.max(1e-9).log10()
}
fn rms(s: &[f32]) -> f32 {
    (s.iter().map(|x| x * x).sum::<f32>() / s.len().max(1) as f32).sqrt()
}
fn energy(s: &[f32]) -> f32 {
    s.iter().map(|x| x * x).sum()
}

/// RMS envelope, 1 ms hop, 4 ms window (a 1 ms window ripples with the
/// phase of the 250 Hz pock and reads as onsets).
fn envelope(s: &[f32]) -> Vec<f32> {
    let hop = (0.001 * SR) as usize;
    let win = 4 * hop;
    (0..s.len() / hop)
        .map(|k| {
            let a = (k * hop).saturating_sub(win / 2);
            let b = (a + win).min(s.len());
            rms(&s[a..b])
        })
        .collect()
}

/// Onsets: envelope rises of 6 dB within 3 ms to within 20 dB of the loudest.
fn onsets(s: &[f32]) -> usize {
    let e = envelope(s);
    let top = e.iter().fold(0.0f32, |m, &x| m.max(x));
    let mut count = 0;
    let mut i = 3;
    while i < e.len() {
        if e[i] > top * 0.1 && e[i] > 2.0 * e[i - 3].max(1e-9) {
            count += 1;
            i += 15;
        } else {
            i += 1;
        }
    }
    count
}

/// Time (s) from the loudest 1 ms to `thresh` dB under it, for good.
fn time_to(s: &[f32], thresh: f32) -> f32 {
    let e = envelope(s);
    let (imax, top) = e.iter().enumerate().fold(
        (0, 0.0f32),
        |(i, m), (k, &x)| if x > m { (k, x) } else { (i, m) },
    );
    let floor = top * 10f32.powf(thresh / 20.0);
    let last = e.iter().rposition(|&x| x > floor).unwrap_or(imax);
    (last.saturating_sub(imax)) as f32 * 0.001
}

/// The same within a band (two cascaded band-passes).
fn band_time_to(s: &[f32], lo: f32, hi: f32, thresh: f32) -> f32 {
    let fc = (lo * hi).sqrt();
    let q = fc / (hi - lo);
    // Four in cascade: the tok two octaves down must not leak in.
    let mut filtered = s.to_vec();
    for _ in 0..4 {
        filtered = bandpass(&filtered, fc, q);
    }
    time_to(&filtered, thresh)
}

fn bandpass(s: &[f32], fc: f32, q: f32) -> Vec<f32> {
    let w = std::f32::consts::TAU * fc / SR;
    let alpha = w.sin() / (2.0 * q);
    let (b0, b2, a0, a1, a2) = (alpha, -alpha, 1.0 + alpha, -2.0 * w.cos(), 1.0 - alpha);
    let (mut x1, mut x2, mut y1, mut y2) = (0.0f32, 0.0f32, 0.0f32, 0.0f32);
    s.iter()
        .map(|&x| {
            let y = (b0 * x + b2 * x2 - a1 * y1 - a2 * y2) / a0;
            x2 = x1;
            x1 = x;
            y2 = y1;
            y1 = y;
            y
        })
        .collect()
}

fn dft_power(s: &[f32], n: usize) -> Vec<f64> {
    // The window spans the signal, not the zero padding (a short onset
    // segment would otherwise sit on the window's rising edge).
    let mut frame = vec![0.0f64; n];
    let m = s.len().min(n);
    for (i, &x) in s.iter().take(n).enumerate() {
        let w = 0.5 - 0.5 * (std::f64::consts::TAU * i as f64 / m as f64).cos();
        frame[i] = x as f64 * w;
    }
    (0..n / 2)
        .map(|k| {
            let w = std::f64::consts::TAU * k as f64 / n as f64;
            let (mut re, mut im) = (0.0, 0.0);
            for (i, &x) in frame.iter().enumerate() {
                re += x * (w * i as f64).cos();
                im -= x * (w * i as f64).sin();
            }
            re * re + im * im
        })
        .collect()
}

fn centroid(s: &[f32]) -> f32 {
    let n = 512;
    let p = dft_power(s, n);
    let hz = |k: usize| k as f64 * SR as f64 / n as f64;
    let total: f64 = p.iter().sum::<f64>().max(1e-30);
    (p.iter().enumerate().map(|(k, x)| hz(k) * x).sum::<f64>() / total) as f32
}

fn band_energy(s: &[f32], lo: f32, hi: f32) -> f32 {
    let n = 4096;
    let p = dft_power(s, n);
    let hz = |k: usize| k as f32 * SR / n as f32;
    p.iter()
        .enumerate()
        .filter(|(k, _)| (lo..hi).contains(&hz(*k)))
        .map(|(_, x)| *x)
        .sum::<f64>()
        .max(1e-30) as f32
}

fn band_share(s: &[f32], lo: f32, hi: f32) -> f32 {
    let n = 4096;
    let p = dft_power(s, n);
    let hz = |k: usize| k as f32 * SR / n as f32;
    let total: f64 = p.iter().sum::<f64>().max(1e-30);
    let band: f64 = p
        .iter()
        .enumerate()
        .filter(|(k, _)| (lo..hi).contains(&hz(*k)))
        .map(|(_, x)| x)
        .sum();
    (band / total) as f32
}

/// Spectral peaks in 200–4500 Hz within 15 dB of the loudest, at least a
/// sixth of an octave apart.
fn partials(s: &[f32]) -> usize {
    let n = 4096;
    let p = dft_power(s, n);
    let hz = |k: usize| k as f32 * SR / n as f32;
    let range: Vec<usize> = (1..p.len() - 1)
        .filter(|&k| (200.0..4500.0).contains(&hz(k)))
        .collect();
    let top = range.iter().map(|&k| p[k]).fold(0.0f64, f64::max);
    let mut peaks: Vec<f32> = Vec::new();
    for &k in &range {
        if p[k] > p[k - 1] && p[k] >= p[k + 1] && p[k] > top * 10f64.powf(-1.5) {
            let f = hz(k);
            if peaks.iter().all(|&q| (f / q).log2().abs() > 1.0 / 6.0) {
                peaks.push(f);
            }
        }
    }
    peaks.len()
}

/// The strongest amplitude-modulation rate (Hz) in 2–60 Hz.
fn envelope_rate(s: &[f32]) -> f32 {
    let e = envelope(s);
    let mean = e.iter().sum::<f32>() / e.len() as f32;
    let mut best = (0.0f32, 0.0f32);
    for k in 2..60 {
        let f = k as f32;
        let (mut re, mut im) = (0.0f32, 0.0f32);
        for (i, &x) in e.iter().enumerate() {
            let w = std::f32::consts::TAU * f * i as f32 * 0.001;
            re += (x - mean) * w.cos();
            im += (x - mean) * w.sin();
        }
        let p = re * re + im * im;
        if p > best.1 {
            best = (f, p);
        }
    }
    best.0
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
