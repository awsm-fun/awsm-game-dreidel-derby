//! Renders charges: a tap, a half charge, a full charge, a PERFECT one and a
//! charge held past full that is cut off (WAV + level per 0.25 s).
//!
//! cargo run --release --example render --target <host> -- <out dir>

use awsm_audio_worklet::{Params, Processor};
use charge::Charge;

const SR: f32 = 48_000.0;

fn main() {
    let out = std::env::args()
        .nth(1)
        .unwrap_or_else(|| "charge-renders".into());
    std::fs::create_dir_all(&out).unwrap();
    // (name, seconds held, peak charge, let go?, perfect?)
    let cases: &[(&str, f32, f32, bool, bool)] = &[
        ("tap", 0.15, 0.25, true, false),
        ("half", 0.35, 0.6, true, false),
        ("full", 0.75, 1.0, true, false),
        ("perfect", 0.7, 1.0, true, true),
        ("overheld-cut", 1.8, 1.9, false, false),
    ];
    for &(name, held, top, let_go, perfect) in cases {
        let mut p = Charge::new(SR);
        let mut samples = Vec::new();
        let (mut l, mut r) = ([0.0f32; 128], [0.0f32; 128]);
        let zero = [0.0f32; 128];
        let mut release = 0.0;
        for b in 0..(2.6 * SR / 128.0) as usize {
            let t = b as f32 * 128.0 / SR;
            let charge = if t < held {
                // Fills over 0.6 s, then (if held) creeps toward 2.
                let fill = (t / 0.6).min(1.0) * top.min(1.0);
                if t > 0.6 {
                    fill + (top - 1.0).max(0.0) * ((t - 0.6) / (held - 0.6))
                } else {
                    fill
                }
            } else {
                -1.0
            };
            if let_go && t >= held && release == 0.0 {
                release = 1.0;
            }
            let values = [
                charge,
                release,
                top.min(1.0),
                if perfect { 1.0 } else { 0.0 },
                0.0,
                1.0,
            ];
            let params = Params { values: &values };
            let input: [&[f32]; 2] = [&zero, &zero];
            let mut output: [&mut [f32]; 2] = [&mut l, &mut r];
            p.process(&input, &mut output, &params);
            samples.extend_from_slice(&l);
        }
        let levels: Vec<String> = samples
            .chunks(SR as usize / 4)
            .map(|c| {
                let rms = (c.iter().map(|x| x * x).sum::<f32>() / c.len() as f32).sqrt();
                let peak = c.iter().fold(0.0f32, |m, x| m.max(x.abs()));
                format!("{rms:.3}/{peak:.2}")
            })
            .collect();
        println!("{name:<13} rms/peak per 0.25 s: {}", levels.join(" "));
        write_wav(&format!("{out}/charge-{name}.wav"), &samples);
    }
    // Two charges in a row (0.6 s each, let go, 0.5 s apart): the second's
    // hold must sound like the first's (a release once left the hum silent
    // for every later charge).
    let mut p = Charge::new(SR);
    let mut samples = Vec::new();
    let (mut l, mut r) = ([0.0f32; 128], [0.0f32; 128]);
    let zero = [0.0f32; 128];
    let mut release = 0.0f32;
    let mut was = false;
    for b in 0..(2.6 * SR / 128.0) as usize {
        let t = b as f32 * 128.0 / SR;
        let start = if t < 1.1 { 0.0 } else { 1.1 };
        let held = t - start;
        let holding = held < 0.6;
        if was && !holding {
            release += 1.0;
        }
        was = holding;
        let charge = if holding {
            (held / 0.6).min(0.95)
        } else {
            -1.0
        };
        let values = [charge, release, 0.95, 0.0, 0.0, 1.0];
        let params = Params { values: &values };
        let input: [&[f32]; 2] = [&zero, &zero];
        let mut output: [&mut [f32]; 2] = [&mut l, &mut r];
        p.process(&input, &mut output, &params);
        samples.extend_from_slice(&l);
    }
    let rms = |a: f32, b: f32| {
        let c = &samples[(a * SR) as usize..(b * SR) as usize];
        20.0 * ((c.iter().map(|x| x * x).sum::<f32>() / c.len() as f32).sqrt())
            .max(1e-9)
            .log10()
    };
    println!(
        "two-charges   first hold {:.1} dB, second hold {:.1} dB (must match within 1 dB)",
        rms(0.2, 0.55),
        rms(1.3, 1.65)
    );
    write_wav(&format!("{out}/charge-two-charges.wav"), &samples);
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
