//! Renders every impact at a few strengths to WAV files (mono, 48 kHz, 16-bit)
//! and prints each one's peak, RMS, length and spectral centroid, so the
//! sounds can be listened to and measured without a browser.
//!
//! cargo run --release --example render --target <host> -- <out dir>

use awsm_audio_worklet::{Params, Processor};
use impact::{Impact, Kind};

const SR: f32 = 48_000.0;

fn main() {
    let out = std::env::args()
        .nth(1)
        .unwrap_or_else(|| "impact-renders".into());
    std::fs::create_dir_all(&out).unwrap();
    let cases: &[(Kind, &str, f32, f32, f32)] = &[
        // kind, name, size_a, size_b, ring
        (Kind::Bump, "bump", 1.0, 1.0, 0.0),
        (Kind::Ram, "ram", 1.0, 1.0, 0.0),
        (Kind::Ram, "ram-perfect", 1.0, 1.0, 1.0),
        (Kind::Ram, "ram-boss", 1.0, 2.2, 0.0),
        (Kind::Rammed, "rammed", 1.0, 1.0, 0.0),
        (Kind::Rammed, "rammed-by-boss", 2.2, 1.0, 0.0),
        (Kind::Rivals, "rivals", 1.0, 1.0, 0.0),
        (Kind::Bumper, "bumper", 1.0, 1.0, 0.0),
        (Kind::Shove, "shove", 1.0, 1.0, 0.0),
        (Kind::Shove, "shove-boss", 2.2, 1.0, 0.0),
        (Kind::Clang, "clang-heavy", 1.0, 1.2, 0.0),
        (Kind::Clang, "clang-golden", 1.0, 2.2, 0.0),
        (Kind::BossLand, "boss-land", 2.2, 1.0, 0.0),
        (Kind::Teeter, "teeter", 2.2, 1.0, 0.0),
        (Kind::Fall, "fall", 1.0, 1.0, 0.0),
        (Kind::Fall, "fall-boss", 2.2, 1.0, 0.0),
        (Kind::Pot, "pot", 1.0, 1.0, 0.0),
    ];
    if std::env::var("BENCH").is_ok() {
        // The worst case: every voice of a desktop pool ringing the heaviest
        // strike at once. Real-time factor = audio seconds / CPU seconds.
        let mut voices: Vec<Impact> = (0..8).map(|_| Impact::new(SR)).collect();
        let values = [1.0, Kind::Ram as u32 as f32, 1.0, 1.0, 1.0, 1.0, 0.3, 1.0];
        let (mut l, mut r) = ([0.0f32; 128], [0.0f32; 128]);
        let zero = [0.0f32; 128];
        let blocks = (SR / 128.0) as usize; // one second
        let start = std::time::Instant::now();
        for _ in 0..blocks {
            for v in voices.iter_mut() {
                let params = Params { values: &values };
                let input: [&[f32]; 2] = [&zero, &zero];
                let mut output: [&mut [f32]; 2] = [&mut l, &mut r];
                v.process(&input, &mut output, &params);
            }
        }
        let secs = start.elapsed().as_secs_f64();
        println!(
            "8 voices × 1 s of PERFECT ram: {:.2} ms CPU ({:.0}× real time)",
            secs * 1e3,
            1.0 / secs
        );
        return;
    }
    if std::env::var("CALIBRATE").is_ok() {
        for &(kind, name, a, b, ring) in cases {
            for st in [0.2f32, 0.55, 1.0] {
                let (mut p, mut r) = (0.0, 0.0);
                for _ in 0..12 {
                    let s = render(kind, st, a, b, ring, 0.0);
                    let (peak, rms) = stats_quick(&s);
                    p += peak / 12.0;
                    r += rms / 12.0;
                }
                let g: f32 = std::env::var("RENDER_GAIN")
                    .ok()
                    .and_then(|g| g.parse().ok())
                    .unwrap_or(1.0);
                println!("{name:<16} {st:.2}  peak {:.3}  rms {:.3}", p / g, r / g);
            }
        }
        return;
    }
    let strengths = [("light", 0.2), ("medium", 0.55), ("hard", 1.0)];
    println!(
        "{:<28} {:>6} {:>6} {:>6} {:>8}",
        "sound", "peak", "rms", "secs", "centroid"
    );
    for &(kind, name, a, b, ring) in cases {
        for (label, st) in strengths {
            let samples = render(kind, st, a, b, ring, 0.0);
            let path = format!("{out}/{name}-{label}.wav");
            write_wav(&path, &samples);
            let (mut peak, mut rms, secs, centroid) = stats(&samples);
            let gain: f32 = std::env::var("RENDER_GAIN")
                .ok()
                .and_then(|g| g.parse().ok())
                .unwrap_or(1.0);
            peak /= gain;
            rms /= gain;
            println!(
                "{:<28} {peak:>6.3} {rms:>6.3} {secs:>6.2} {centroid:>8.0}",
                format!("{name}-{label}")
            );
        }
    }
}

fn render(kind: Kind, strength: f32, a: f32, b: f32, ring: f32, air: f32) -> Vec<f32> {
    let mut p = Impact::new(SR);
    let gain: f32 = std::env::var("RENDER_GAIN")
        .ok()
        .and_then(|g| g.parse().ok())
        .unwrap_or(1.0);
    let mut values = [1.0, kind as u32 as f32, strength, a, b, ring, air, gain];
    let mut out = Vec::new();
    let mut left = [0.0f32; 128];
    let mut right = [0.0f32; 128];
    let input_l = [0.0f32; 128];
    let input_r = [0.0f32; 128];
    for block in 0..(2.5 * SR / 128.0) as usize {
        if block == 1 {
            values[0] = 1.0; // unchanged: no new strike
        }
        let params = Params { values: &values };
        let input: [&[f32]; 2] = [&input_l, &input_r];
        let mut output: [&mut [f32]; 2] = [&mut left, &mut right];
        p.process(&input, &mut output, &params);
        out.extend_from_slice(&left);
    }
    // Trim the silent end.
    let last = out.iter().rposition(|s| s.abs() > 1.0e-4).unwrap_or(0);
    out.truncate((last + 2_400).min(out.len()));
    out
}

fn stats_quick(s: &[f32]) -> (f32, f32) {
    let peak = s.iter().fold(0.0f32, |m, x| m.max(x.abs()));
    // RMS over the loudest 100 ms: how loud it sounds, not how long it is.
    let w = 4_800.min(s.len());
    let mut best = 0.0f32;
    let mut acc: f32 = s[..w].iter().map(|x| x * x).sum();
    best = best.max(acc);
    for i in w..s.len() {
        acc += s[i] * s[i] - s[i - w] * s[i - w];
        best = best.max(acc);
    }
    (peak, (best / w as f32).sqrt())
}

fn stats(s: &[f32]) -> (f32, f32, f32, f32) {
    let peak = s.iter().fold(0.0f32, |m, x| m.max(x.abs()));
    let rms = (s.iter().map(|x| x * x).sum::<f32>() / s.len() as f32).sqrt();
    // Spectral centroid by zero-crossing-free approximation: a naive DFT over
    // the first 4096 samples (enough for a transient's colour).
    let n = s.len().min(4096);
    let mut num = 0.0f64;
    let mut den = 0.0f64;
    for k in 1..(n / 2) {
        let f = k as f64 * SR as f64 / n as f64;
        if f > 16_000.0 {
            break;
        }
        let (mut re, mut im) = (0.0f64, 0.0f64);
        let w = std::f64::consts::TAU * k as f64 / n as f64;
        for (i, x) in s[..n].iter().enumerate() {
            let a = w * i as f64;
            re += *x as f64 * a.cos();
            im -= *x as f64 * a.sin();
        }
        let m = (re * re + im * im).sqrt();
        num += f * m;
        den += m;
    }
    (
        peak,
        rms,
        s.len() as f32 / SR,
        (num / den.max(1e-12)) as f32,
    )
}

fn write_wav(path: &str, s: &[f32]) {
    let mut bytes = Vec::with_capacity(44 + s.len() * 2);
    let data_len = (s.len() * 2) as u32;
    bytes.extend_from_slice(b"RIFF");
    bytes.extend_from_slice(&(36 + data_len).to_le_bytes());
    bytes.extend_from_slice(b"WAVEfmt ");
    bytes.extend_from_slice(&16u32.to_le_bytes());
    bytes.extend_from_slice(&1u16.to_le_bytes());
    bytes.extend_from_slice(&1u16.to_le_bytes());
    bytes.extend_from_slice(&(SR as u32).to_le_bytes());
    bytes.extend_from_slice(&(SR as u32 * 2).to_le_bytes());
    bytes.extend_from_slice(&2u16.to_le_bytes());
    bytes.extend_from_slice(&16u16.to_le_bytes());
    bytes.extend_from_slice(b"data");
    bytes.extend_from_slice(&data_len.to_le_bytes());
    for x in s {
        let v = (x.clamp(-1.0, 1.0) * 32_767.0) as i16;
        bytes.extend_from_slice(&v.to_le_bytes());
    }
    std::fs::write(path, bytes).unwrap();
}
