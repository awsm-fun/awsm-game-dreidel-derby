//! Plays the awsm-audio project (media/audio/) and drives it from the game.
//!
//! WebAudio is main-thread only, so this runs on the page. The app decides
//! *what* happened, how hard and where (it owns the contacts); the page drains
//! its cues and calls [`Sound`] through the `Audio` class in `lib.rs`.
//!
//! ## Three sounds, all Rust worklets (audio/worklets/)
//!
//! * **`sfx_impact`**: `impact_WORKLET → impact_PANNER → out`. Every knock,
//!   ram, kick, clang, landing and fall, all wood. The character is in the
//!   worklet (modal synthesis; strength moves the spectrum, not just the
//!   level); the built-in panner only places it.
//! * **`sfx_spin`**: `spin_WORKLET → spin_PANNER → out`. A dreidel's bed: its
//!   tip humming on the board as it spins up, the scrape of it sliding. The
//!   loudest few dreidels get one each ([`Sound::beds`]).
//! * **`sfx_charge`**: `charge_WORKLET → charge_PANNER → out`. Your ram's
//!   charge, the one magical thing: a shimmering spin-up, a bloom at full, a
//!   whoosh with a glittering tail when you let go.
//!
//! ## No graph is built per hit
//!
//! [`POOL_DESKTOP`] (or [`POOL_PHONE`]) impact voices are started once, as
//! persistent `play_voice_with` instances, and stay idle (a worklet with
//! nothing ringing costs one early return per render quantum). A strike picks
//! a voice ([`Sound::pick`]: a free one, else the one with the least left to
//! say), sets its worklet's `kind`, `strength`, sizes, `ring`, `air` and
//! `gain` and its panner's position with `set_voice_param_live`, and LAST
//! bumps the worklet's `trigger`: the worklet's params are k-rate, so by the
//! quantum that sees the new trigger the rest is already in place.
//!
//! ## Where it is heard from
//!
//! The listener follows the camera the app draws from (GAME_CUE_LISTENER:
//! eye and target), in all four camera modes, the title's and the cut-ins'.
//! It looks where the camera looks, but sits no further than
//! [`LISTEN_DISTANCE`] from the camera's target: from the overview's 12 m
//! the whole board would subtend a narrow cone and everything would pan to
//! the middle. In the chase camera that puts it just behind you; in the
//! dreidel's-eye view it is the eye itself.
//!
//! The impacts use the **equal-power** panner, not HRTF: Chrome's HRTF panner
//! crossfades over ~43 ms whenever a source's direction jumps, so a pooled
//! voice moved to a new hit would sound its transient from where the last one
//! was. Equal-power places it exactly from the first sample (and is cheap on a
//! phone). Distance is the panner's inverse rolloff (full up to
//! `ref_distance` 2.5 m, about −8 dB at the far corner from the overview)
//! plus the worklet's `air`: far hits are duller, and hits behind the
//! listener duller still (equal-power cannot tell front from back; the
//! dreidel's-eye view needs to). The spin voice moves smoothly, so it uses
//! HRTF on a desktop.

use awsm_audio_player::{Player, VoiceHandle};
use awsm_audio_schema::{Graph, NodeId, NodeKind, PanningModelType, SampleLibrary};
use wasm_bindgen::prelude::*;
use wasm_bindgen::JsCast;
use wasm_bindgen_futures::JsFuture;

/// Impact voices on a desktop, and on a phone.
/// (The collisions ring the bodies, the bed voices; these are only for the
/// floor, the Pot and the teeter.)
pub const POOL_DESKTOP: usize = 3;
pub const POOL_PHONE: usize = 2;
/// Bed voices (spin and scrape) on a desktop, and on a phone.
pub const BEDS_DESKTOP: usize = 8;
pub const BEDS_PHONE: usize = 5;
/// Each track slot's pitch identity: no two dreidels' bodies sound alike, and
/// two that meet never beat (see [`Sound::collide`]).
const PITCHES: [f32; 8] = [0.84, 0.89, 0.94, 1.0, 1.06, 1.12, 1.19, 1.26];
fn pitch_of(slot: u32) -> f32 {
    PITCHES[(slot as usize * 3 + 3) % PITCHES.len()]
}

/// A collision between two dreidels, for [`Sound::collide`].
pub struct Collision {
    /// HIT_* (game.h): 0 a bump, else a ram.
    pub kind: u32,
    /// Closing speed, m/s.
    pub v: f32,
    pub winner: u32,
    pub loser: u32,
    pub winner_size: f32,
    pub loser_size: f32,
    /// SOUND_* (game.h): 1 PERFECT, 2 Miracle, 4 armoured, 8 boss, 16 mine.
    pub flags: u32,
    pub at: [f32; 3],
}
/// A bed's numbers per dreidel in [`Sound::beds`]: slot, x, y, z, vx, vz,
/// spin (rad/s), size, 1 if it is the player's, along and lat (m/s²), skid,
/// wobble, press (game.js sendBeds; the app's view.c motion_for_sound).
pub const BED_STRIDE: usize = 14;
/// A rival's movement under yours (−2 dB: enough that rivals crossing the
/// board are heard travelling).
const RIVAL_BED_GAIN: f32 = 0.8;
/// The beds' panner positions are spread this much about the camera's target:
/// on a 6 m board seen from 3 m, plain geometry pans too little.
const AUDIO_LENS: f32 = 1.7;
/// Each position update leads by this much of the velocity, which the
/// panner's glide (the same time constant) then lags by: no lag at a steady
/// speed, and no steps at 60 updates a second.
const POSITION_LEAD: f32 = 0.025;

/// How far from the camera's target the listener sits, at most (metres).
pub const LISTEN_DISTANCE: f32 = 3.0;

/// The impact worklet's kinds (audio/worklets/impact: `Kind`), and how long
/// each rings at most (seconds): until then a voice is busy.
#[derive(Clone, Copy, Debug)]
pub enum Kind {
    Bump = 0,
    Ram = 1,
    Rammed = 2,
    Rivals = 3,
    Bumper = 4,
    Shove = 5,
    Clang = 6,
    BossLand = 7,
    Teeter = 8,
    Fall = 9,
    Pot = 10,
}

impl Kind {
    pub fn from_u32(k: u32) -> Option<Kind> {
        Some(match k {
            0 => Kind::Bump,
            1 => Kind::Ram,
            2 => Kind::Rammed,
            3 => Kind::Rivals,
            4 => Kind::Bumper,
            5 => Kind::Shove,
            6 => Kind::Clang,
            7 => Kind::BossLand,
            8 => Kind::Teeter,
            9 => Kind::Fall,
            10 => Kind::Pot,
            _ => return None,
        })
    }

    fn ring_secs(self) -> f64 {
        match self {
            Kind::Bump => 0.45,
            Kind::Ram | Kind::Rammed | Kind::Rivals => 1.2,
            Kind::Bumper => 1.4,
            Kind::Shove => 1.4,
            Kind::Clang => 2.6,
            Kind::BossLand => 2.5,
            Kind::Teeter => 1.0,
            Kind::Fall => 1.4,
            Kind::Pot => 1.7,
        }
    }
}

/// The game's project, fetched and compiled, before there is an AudioContext
/// (that waits for a user gesture).
pub struct Project {
    lib: SampleLibrary,
    modules: Vec<(awsm_audio_schema::AssetId, js_sys::WebAssembly::Module)>,
}

impl Project {
    /// Fetches `<base>/audio-project/project.toml` and every worklet module it
    /// names, and compiles the modules.
    pub async fn load(base_url: &str) -> Result<Project, JsValue> {
        let base = base_url.trim_end_matches('/');
        let text = http_text(&format!("{base}/audio-project/project.toml")).await?;
        let lib = parse_library(&text)?;
        let fetched = futures::future::try_join_all(lib.assets.wasm_modules.iter().map(|wasm| {
            let url = format!("{base}/audio-project/assets/{}.wasm", wasm.id);
            async move { Ok::<_, JsValue>((wasm.id, http_bytes(&url).await?)) }
        }))
        .await?;
        let mut modules = Vec::with_capacity(fetched.len());
        for (id, bytes) in fetched {
            let arr = js_sys::Uint8Array::from(bytes.as_slice());
            let module = JsFuture::from(Player::compile_module(&arr)).await?;
            modules.push((id, module.unchecked_into::<js_sys::WebAssembly::Module>()));
        }
        Ok(Project { lib, modules })
    }
}

/// A sound's graph and the nodes the game drives.
struct Spec {
    graph: Graph,
    worklet: NodeId,
    panner: NodeId,
}

struct Voice {
    handle: VoiceHandle,
    /// When it was struck, how loud, and until when it rings.
    struck: f64,
    loudness: f32,
    until: f64,
}

/// The listener's pose, kept to place and colour each strike.
#[derive(Clone, Copy)]
struct Pose {
    at: [f32; 3],
    forward: [f32; 3],
    /// The point the camera looks at.
    target: [f32; 3],
}

/// A bed voice and the dreidel it follows.
struct Bed {
    handle: VoiceHandle,
    /// The track slot it voices, if any.
    slot: Option<u32>,
    /// What was last sent ([`BED_PARAMS`]): only changes go.
    sent: [f32; BED_PARAMS.len()],
    /// Ducked under a nearby impact: how deep (0..1) and when.
    duck: f32,
    duck_at: f64,
    /// Its collisions: the counter, and the last one's time and speed (two in
    /// one render quantum merge: params are k-rate).
    hits: f32,
    hit_at: f64,
    hit_v: f32,
}

/// A bed's params, in the order [`Sound::send_bed`] takes them: the worklet's
/// (audio/worklets/spin) then the panner's; with each the change worth
/// sending and the glide (seconds) to it.
const BED_PARAMS: [(&str, bool, f32, f64); 18] = [
    ("speed", false, 0.03, 0.03),
    ("along", false, 0.5, 0.012),
    ("lat", false, 0.5, 0.012),
    ("skid", false, 0.02, 0.012),
    ("spin", false, 0.1, 0.03),
    ("wobble", false, 0.02, 0.03),
    ("size", false, 0.02, 0.0),
    ("mine", false, 0.5, 0.0),
    ("approach", false, 0.05, 0.05),
    ("px", false, 0.05, 0.05),
    ("pz", false, 0.05, 0.05),
    ("air", false, 0.02, 0.05),
    ("gain", false, 0.01, 0.05),
    ("positionX", true, 0.005, 3.0 * POSITION_LEAD as f64),
    ("positionY", true, 0.005, 3.0 * POSITION_LEAD as f64),
    ("positionZ", true, 0.005, 3.0 * POSITION_LEAD as f64),
    ("press", false, 0.02, 0.0),
    ("pitch", false, 0.005, 0.0),
];

/// How much a dreidel's movement has to say (the bed voices go to the most),
/// before distance.
fn bed_score(d: &[f32]) -> f32 {
    let v = (d[4] * d[4] + d[5] * d[5]).sqrt();
    let a = if d[9] > 0.0 { d[9] } else { 0.6 * d[9] };
    let g = (d[10] * d[10] + a * a).sqrt();
    0.25 * (v / 3.0).powf(1.5)
        + (g / 60.0).powf(0.8)
        + d[11] * v / 7.0
        + 0.5 * ((d[6] - 4.0) / 40.0).clamp(0.0, 1.0).powf(1.3)
        + 0.3 * d[12]
}

pub struct Sound {
    player: Player,
    impact: Spec,
    voices: Vec<Voice>,
    trigger: f32,
    bed_spec: Spec,
    beds: Vec<Bed>,
    /// Each track slot's held bed score, and when the beds were last sent.
    bed_hold: [f32; 16],
    bed_time: f64,
    /// Recent knocks without you in them (a crowd steps back), and when.
    knocks: f32,
    knock_at: f64,
    charge: Option<(VoiceHandle, NodeId, NodeId)>,
    release: f32,
    pose: Pose,
    /// For the page's tests and the console: strikes by kind, dropped ones,
    /// and the last few strikes.
    strikes: [u32; 11],
    dropped: u32,
    recent: Vec<String>,
}

impl Sound {
    /// Builds the player on the page's context, its output into `output` (the
    /// page's bus: its mute and limiter), and starts the voices.
    pub async fn create(
        project: Project,
        ctx: web_sys::AudioContext,
        output: web_sys::AudioNode,
        hrtf: bool,
    ) -> Result<Sound, JsValue> {
        let mut player = Player::with_context_and_output(ctx, &output)
            .map_err(|e| JsValue::from_str(&format!("audio: player: {e:#}")))?;
        let shim = player
            .add_worklet_shim()
            .map_err(|e| JsValue::from_str(&format!("audio: worklet shim: {e:#}")))?;
        JsFuture::from(shim).await?;
        player.mark_worklet_ready();
        for (id, module) in project.modules {
            player.store_module(id, module);
        }

        let impact = spec(
            &project.lib,
            "sfx_impact",
            "impact_WORKLET",
            "impact_PANNER",
            None,
        )?;
        let model = if hrtf {
            PanningModelType::Hrtf
        } else {
            PanningModelType::EqualPower
        };
        // The bodies carry the collisions now, which jump: equal-power, so a
        // knock is where it is from its first sample.
        let bed_spec = spec(
            &project.lib,
            "sfx_spin",
            "spin_WORKLET",
            "spin_PANNER",
            Some(PanningModelType::EqualPower),
        )?;
        let charge = spec(
            &project.lib,
            "sfx_charge",
            "charge_WORKLET",
            "charge_PANNER",
            Some(model),
        )?;

        let pose = Pose {
            at: [0.0, 4.0, 3.0],
            forward: normalize([0.0, -0.8, -0.6]),
            target: [0.0, 0.0, 0.0],
        };
        let mut sound = Sound {
            player,
            impact,
            voices: Vec::new(),
            trigger: 0.0,
            bed_spec,
            beds: Vec::new(),
            bed_hold: [0.0; 16],
            bed_time: 0.0,
            knocks: 0.0,
            knock_at: 0.0,
            charge: None,
            release: 0.0,
            pose,
            strikes: [0; 11],
            dropped: 0,
            recent: Vec::new(),
        };
        sound.apply_listener();

        let pool = if hrtf { POOL_DESKTOP } else { POOL_PHONE };
        for _ in 0..pool {
            let handle = sound
                .player
                .play_voice_with(
                    &sound.impact.graph,
                    true,
                    &[(sound.impact.worklet, "trigger", 0.0)],
                )
                .map_err(|e| JsValue::from_str(&format!("audio: impact voice: {e:#}")))?;
            sound.voices.push(Voice {
                handle,
                struck: -1.0,
                loudness: 0.0,
                until: 0.0,
            });
        }
        let beds = if hrtf { BEDS_DESKTOP } else { BEDS_PHONE };
        for _ in 0..beds {
            let handle = sound
                .player
                .play_voice_with(
                    &sound.bed_spec.graph,
                    true,
                    &[
                        (sound.bed_spec.worklet, "speed", 0.0),
                        (sound.bed_spec.worklet, "gain", 0.0),
                    ],
                )
                .map_err(|e| JsValue::from_str(&format!("audio: bed voice: {e:#}")))?;
            sound.beds.push(Bed {
                handle,
                slot: None,
                sent: [0.0; BED_PARAMS.len()],
                duck: 0.0,
                duck_at: -1.0,
                hits: 0.0,
                hit_at: -1.0,
                hit_v: 0.0,
            });
        }
        let handle = sound
            .player
            .play_voice_with(&charge.graph, true, &[(charge.worklet, "charge", -1.0)])
            .map_err(|e| JsValue::from_str(&format!("audio: charge voice: {e:#}")))?;
        sound.charge = Some((handle, charge.worklet, charge.panner));
        tracing::info!(
            "audio: {pool} impact voices, {beds} beds and the charge ({})",
            if hrtf { "HRTF" } else { "equal-power" }
        );
        Ok(sound)
    }

    /// The camera: its eye and the point it looks at.
    pub fn camera(&mut self, eye: [f32; 3], target: [f32; 3]) {
        let d = sub(target, eye);
        let dist = length(d);
        if dist < 1.0e-3 {
            return;
        }
        let forward = scale(d, 1.0 / dist);
        let back = dist.min(LISTEN_DISTANCE);
        self.pose = Pose {
            at: sub(target, scale(forward, back)),
            forward,
            target,
        };
        self.apply_listener();
    }

    fn apply_listener(&mut self) {
        let f = self.pose.forward;
        // No roll: right is level, up is square to both.
        let mut right = cross(f, [0.0, 1.0, 0.0]);
        if length(right) < 1.0e-3 {
            right = [1.0, 0.0, 0.0];
        }
        let up = cross(normalize(right), f);
        let mut l = awsm_audio_schema::Listener::default();
        l.position_x.value = self.pose.at[0];
        l.position_y.value = self.pose.at[1];
        l.position_z.value = self.pose.at[2];
        l.forward_x.value = f[0];
        l.forward_y.value = f[1];
        l.forward_z.value = f[2];
        l.up_x.value = up[0];
        l.up_y.value = up[1];
        l.up_z.value = up[2];
        self.player.set_listener_live(&l);
    }

    /// How far a point is, and how dull it should be: distance, and more so
    /// behind the listener.
    fn air(&self, at: [f32; 3]) -> (f32, f32) {
        let d = sub(at, self.pose.at);
        let dist = length(d);
        let far = ((dist - 3.0) / 9.0).clamp(0.0, 1.0);
        let behind = if dist > 1.0e-3 {
            (-dot(scale(d, 1.0 / dist), self.pose.forward)).clamp(0.0, 1.0)
        } else {
            0.0
        };
        (dist, (far * 0.6 + behind * 0.45).min(1.0))
    }

    /// Strike: `kind` at world `at`, `strength` 0..1, the sizes of what met
    /// (× a dreidel), the tin `ring` 0..1 and a `level` for the mix.
    #[allow(clippy::too_many_arguments)]
    pub fn impact(
        &mut self,
        kind: Kind,
        strength: f32,
        at: [f32; 3],
        size_a: f32,
        size_b: f32,
        ring: f32,
        level: f32,
    ) {
        let now = self.player.current_time();
        let loudness = level * (0.3 + 0.7 * strength.clamp(0.0, 1.0));
        let Some(index) = self.pick(now, loudness) else {
            self.dropped += 1;
            return;
        };
        let (_, air) = self.air(at);
        let worklet = self.impact.worklet;
        let panner = self.impact.panner;
        let handle = self.voices[index].handle;
        let p = &self.player;
        p.set_voice_param_live(handle, panner, "positionX", at[0], 0.0);
        p.set_voice_param_live(handle, panner, "positionY", at[1], 0.0);
        p.set_voice_param_live(handle, panner, "positionZ", at[2], 0.0);
        p.set_voice_param_live(handle, worklet, "kind", kind as u32 as f32, 0.0);
        p.set_voice_param_live(handle, worklet, "strength", strength.clamp(0.0, 1.0), 0.0);
        p.set_voice_param_live(handle, worklet, "size_a", size_a.clamp(0.4, 3.0), 0.0);
        p.set_voice_param_live(handle, worklet, "size_b", size_b.clamp(0.4, 3.0), 0.0);
        p.set_voice_param_live(handle, worklet, "ring", ring.clamp(0.0, 1.0), 0.0);
        p.set_voice_param_live(handle, worklet, "air", air, 0.0);
        p.set_voice_param_live(handle, worklet, "gain", level.clamp(0.0, 2.0), 0.0);
        // Last: the strike itself.
        self.trigger += 1.0;
        p.set_voice_param_live(handle, worklet, "trigger", self.trigger, 0.0);

        self.duck_beds(at, loudness);
        let voice = &mut self.voices[index];
        voice.struck = now;
        voice.loudness = loudness;
        voice.until = now + kind.ring_secs();
        self.strikes[kind as usize] += 1;
        let line = format!(
            "{kind:?} s={strength:.2} at=({:.1},{:.1},{:.1}) air={air:.2} level={level:.2} voice={index}",
            at[0], at[1], at[2]
        );
        tracing::debug!("audio strike: {line}");
        self.recent.push(line);
        if self.recent.len() > 24 {
            self.recent.remove(0);
        }
    }

    /// A voice for a new strike of `loudness`: a free one, else the one with
    /// the least left to say, if that is less than the new strike has.
    fn pick(&self, now: f64, loudness: f32) -> Option<usize> {
        let mut best = None;
        let mut best_left = f32::INFINITY;
        for (i, v) in self.voices.iter().enumerate() {
            if v.until <= now {
                return Some(i);
            }
            // What it still has: its loudness, fading over its ring.
            let span = (v.until - v.struck).max(1.0e-3);
            let left = v.loudness * ((v.until - now) / span) as f32;
            if left < best_left {
                best_left = left;
                best = Some(i);
            }
        }
        (best_left < loudness).then_some(best).flatten()
    }

    /// The beds: every dreidel on the board, [`BED_STRIDE`] numbers each,
    /// about every frame. Yours always has a voice (still, it whispers);
    /// the rest go to the rivals with most to say (moving, pushing, turning,
    /// thrown, spinning up, wobbling: [`bed_score`], held half a second so a
    /// short burst does not lose its voice), nearer first. One that keeps its
    /// dreidel keeps its voice; one that loses it falls silent and is free.
    pub fn beds(&mut self, data: &[f32]) {
        let now = self.player.current_time();
        let dt = (now - self.bed_time).clamp(0.0, 0.5) as f32;
        self.bed_time = now;
        let fall = (-dt / 0.5).exp();
        for h in self.bed_hold.iter_mut() {
            *h *= fall;
        }
        // (score, offset into data) of every dreidel worth hearing.
        let mut wanted: Vec<(f32, usize)> = Vec::new();
        for (i, d) in data.as_chunks::<BED_STRIDE>().0.iter().enumerate() {
            let slot = d[0] as usize;
            let mine = d[8] > 0.5;
            let raw = bed_score(d);
            if slot < self.bed_hold.len() {
                self.bed_hold[slot] = self.bed_hold[slot].max(raw);
            }
            let held = self.bed_hold.get(slot).copied().unwrap_or(raw);
            if !mine && held < 0.01 {
                continue;
            }
            let (dist, _) = self.air([d[1], d[2], d[3]]);
            let mut score = held / (1.0 + 0.35 * dist);
            if mine {
                score = f32::INFINITY; // yours, always
            } else if self.beds.iter().any(|b| b.slot == Some(slot as u32)) {
                score *= 1.5; // keep what is playing
            }
            wanted.push((score, i * BED_STRIDE));
        }
        wanted.sort_by(|a, b| b.0.total_cmp(&a.0));
        wanted.truncate(self.beds.len());

        // Let go of what is no longer wanted: its drives go to zero below.
        for b in self.beds.iter_mut() {
            if let Some(slot) = b.slot {
                if !wanted.iter().any(|&(_, o)| data[o] as u32 == slot) {
                    b.slot = None;
                }
            }
        }
        for &(_, o) in &wanted {
            let d = &data[o..o + BED_STRIDE];
            let slot = d[0] as u32;
            let index = match self.beds.iter().position(|b| b.slot == Some(slot)) {
                Some(k) => k,
                // A free voice: the one that was freed longest ago.
                None => {
                    let free = self
                        .beds
                        .iter()
                        .enumerate()
                        .filter(|(_, b)| b.slot.is_none())
                        .min_by(|a, b| {
                            (a.1.sent[0] + a.1.sent[4]).total_cmp(&(b.1.sent[0] + b.1.sent[4]))
                        })
                        .map(|(k, _)| k);
                    let Some(k) = free else { continue };
                    self.beds[k].slot = Some(slot);
                    // Jump to it, rather than slide across the board.
                    self.beds[k].sent[13] = f32::NAN;
                    k
                }
            };
            let at = [d[1], d[2], d[3]];
            let (_, air) = self.air(at);
            let v = [d[4], 0.0, d[5]];
            // Coming toward the listener, or going away.
            let to_ear = normalize(sub(self.pose.at, at));
            let approach = (dot(v, to_ear) / 3.0).clamp(-1.0, 1.0);
            // The panner: spread about the camera's target, led by the
            // velocity (see POSITION_LEAD).
            let t = self.pose.target;
            let lead = [
                at[0] + v[0] * POSITION_LEAD,
                at[1],
                at[2] + v[2] * POSITION_LEAD,
            ];
            let pos = [
                t[0] + AUDIO_LENS * (lead[0] - t[0]),
                lead[1],
                t[2] + AUDIO_LENS * (lead[2] - t[2]),
            ];
            let mine = d[8] > 0.5;
            let bed = &self.beds[index];
            // Ducked under an impact near it: held 60 ms, back over ~180.
            let since = (now - bed.duck_at) as f32;
            let duck = if since < 0.06 {
                bed.duck
            } else {
                bed.duck * (-(since - 0.06) / 0.06).exp()
            };
            let gain = if mine { 1.0 } else { RIVAL_BED_GAIN } * (1.0 - duck);
            let speed = (d[4] * d[4] + d[5] * d[5]).sqrt();
            self.send_bed(
                index,
                [
                    speed,
                    d[9],
                    d[10],
                    d[11],
                    d[6],
                    d[12],
                    d[7],
                    if mine { 1.0 } else { 0.0 },
                    approach,
                    d[1],
                    d[3],
                    air,
                    gain,
                    pos[0],
                    pos[1],
                    pos[2],
                    d[13],
                    pitch_of(slot),
                ],
            );
        }
        for k in 0..self.beds.len() {
            if self.beds[k].slot.is_none() {
                let mut v = self.beds[k].sent;
                for (i, value) in v.iter_mut().enumerate().take(8) {
                    // speed, along, lat, skid, spin, wobble → 0; mine off
                    if i != 6 {
                        *value = 0.0;
                    }
                }
                v[16] = 0.0; // press
                if v.iter().any(|x| x.is_nan()) {
                    continue;
                }
                self.send_bed(k, v);
            }
        }
    }

    /// A collision rings the bodies (audio/worklets/spin, its `hit*`
    /// params): one voice renders both, its own body and the other party's
    /// modes. The host is yours if you are in it, else the one already voiced
    /// (the one with more to say if both are), else the quietest rival's voice
    /// is taken for it.
    pub fn collide(&mut self, c: &Collision) {
        let mine = c.flags & 16 != 0;
        let hold = |s: &Self, slot: u32| s.bed_hold.get(slot as usize).copied().unwrap_or(0.0);
        let voiced = |s: &Self, slot: u32| s.beds.iter().any(|b| b.slot == Some(slot));
        let winner_hosts = if mine {
            c.winner == 0
        } else {
            match (voiced(self, c.winner), voiced(self, c.loser)) {
                (true, false) => true,
                (false, true) => false,
                _ => hold(self, c.winner) >= hold(self, c.loser),
            }
        };
        let (host, other, host_size, other_size) = if winner_hosts {
            (c.winner, c.loser, c.winner_size, c.loser_size)
        } else {
            (c.loser, c.winner, c.loser_size, c.winner_size)
        };
        let Some(index) = self.body_for(host, host_size, c.at) else {
            self.dropped += 1;
            return;
        };
        let now = self.player.current_time();
        // Mass goes with size cubed; the collision's is the pair's reduced
        // mass, 1 for two equal dreidels.
        let (ma, mb) = (host_size.powi(3), other_size.powi(3));
        let m = 2.0 * ma * mb / (ma + mb);
        // An armoured giant is the other party when it is the one rammed.
        let armoured = c.flags & 4 != 0 && other == c.loser;
        let golden = armoured && c.flags & 8 != 0;
        let mut flags = if c.kind == 0 {
            32
        } else if host == c.winner {
            1
        } else {
            2
        };
        if c.flags & 1 != 0 && host == c.winner {
            flags |= 4;
        }
        if golden {
            flags |= 8;
        }
        // The other party a step off this body's pitch, never in unison.
        let mut gpitch = pitch_of(other) / pitch_of(host);
        if (gpitch - 1.0).abs() < 0.1 {
            gpitch *= 1.19;
        }
        let gain = if mine { 1.0 } else { self.crowd(now) * 0.6 };
        let guest = if armoured { 1.0 } else { 0.0 };
        self.strike_body(
            index,
            now,
            [c.v, m, guest, other_size, gpitch, flags as f32, gain],
        );
        self.strikes[if mine { 1 } else { 3 }] += 1;
        self.log(format!(
            "Collide kind={} v={:.2} host={host} other={other} flags={flags} gain={gain:.2} voice={index}",
            c.kind, c.v
        ));
    }

    /// A body struck by something that is not a dreidel's body: a bumper
    /// post (`guest` 2), the board itself (4: a giant landing), a shove (0
    /// with flags 16), armour (1, `gsize` its size; flags 8 the Golden
    /// Giant's). `slot` is whose body; `v` the closing speed, m/s.
    #[allow(clippy::too_many_arguments)]
    pub fn knock(
        &mut self,
        slot: u32,
        v: f32,
        size: f32,
        guest: u32,
        gsize: f32,
        flags: u32,
        at: [f32; 3],
    ) {
        let Some(index) = self.body_for(slot, size, at) else {
            self.dropped += 1;
            return;
        };
        let now = self.player.current_time();
        let mine = slot == 0;
        let (ma, mb) = (size.powi(3), gsize.powi(3));
        let m = match guest {
            4 => 2.0,
            0 | 1 => 2.0 * ma * mb / (ma + mb),
            _ => ma,
        };
        let gain = if mine { 1.0 } else { self.crowd(now) * 0.6 };
        self.strike_body(
            index,
            now,
            [v, m, guest as f32, gsize, 1.19, flags as f32, gain],
        );
        self.strikes[if guest == 2 {
            4
        } else if guest == 4 {
            7
        } else {
            5
        }] += 1;
        self.log(format!(
            "Knock slot={slot} v={v:.2} guest={guest} flags={flags} gain={gain:.2} voice={index}"
        ));
    }

    /// Rivals' knocks step back as more come (a crowd is a texture, yours is
    /// an event): 1 / (1 + 0.5 G), G the knocks of the last half second.
    fn crowd(&mut self, now: f64) -> f32 {
        let since = (now - self.knock_at).max(0.0) as f32;
        let g = self.knocks * (-since / 0.5).exp();
        self.knocks = g + 1.0;
        self.knock_at = now;
        1.0 / (1.0 + 0.5 * g)
    }

    /// The bed voice of `slot`'s body: its own, else the quietest rival's
    /// (it jumps to where the knock is, takes the body's size and pitch at
    /// once, and keeps it half a second).
    fn body_for(&mut self, slot: u32, size: f32, at: [f32; 3]) -> Option<usize> {
        if let Some(k) = self.beds.iter().position(|b| b.slot == Some(slot)) {
            return Some(k);
        }
        let score = |s: &Self, b: &Bed| match b.slot {
            None => -1.0,
            Some(s0) => s.bed_hold.get(s0 as usize).copied().unwrap_or(0.0),
        };
        let k = (0..self.beds.len())
            .filter(|&k| self.beds[k].slot != Some(0))
            .min_by(|&a, &b| score(self, &self.beds[a]).total_cmp(&score(self, &self.beds[b])))?;
        self.beds[k].slot = Some(slot);
        if let Some(h) = self.bed_hold.get_mut(slot as usize) {
            *h = h.max(0.6);
        }
        let t = self.pose.target;
        let pos = [
            t[0] + AUDIO_LENS * (at[0] - t[0]),
            0.1,
            t[2] + AUDIO_LENS * (at[2] - t[2]),
        ];
        let panner = self.bed_spec.panner;
        let handle = self.beds[k].handle;
        for (i, (name, value)) in [
            ("positionX", pos[0]),
            ("positionY", pos[1]),
            ("positionZ", pos[2]),
        ]
        .into_iter()
        .enumerate()
        {
            self.player
                .set_voice_param_live(handle, panner, name, value, 0.0);
            self.beds[k].sent[13 + i] = value;
        }
        self.beds[k].sent[9] = at[0];
        self.beds[k].sent[10] = at[2];
        let worklet = self.bed_spec.worklet;
        for (i, name, value) in [
            (6, "size", size.clamp(0.4, 3.0)),
            (17, "pitch", pitch_of(slot)),
        ] {
            self.player
                .set_voice_param_live(handle, worklet, name, value, 0.0);
            self.beds[k].sent[i] = value;
        }
        Some(k)
    }

    /// The hit params ([`BED_PARAMS`] do not carry them): closing speed,
    /// reduced mass, guest kind, guest size, guest pitch, flags, gain; then
    /// the counter. Two in one render quantum (~3 ms) are one hit, their
    /// energies summed.
    fn strike_body(&mut self, index: usize, now: f64, hit: [f32; 7]) {
        let worklet = self.bed_spec.worklet;
        let bed = &mut self.beds[index];
        let mut hit = hit;
        if now - bed.hit_at < 0.003 {
            hit[0] = (bed.hit_v * bed.hit_v + hit[0] * hit[0]).sqrt();
        }
        bed.hit_at = now;
        bed.hit_v = hit[0];
        bed.hits += 1.0;
        let (handle, hits) = (bed.handle, bed.hits);
        const NAMES: [(&str, f32, f32); 7] = [
            ("hit_v", 0.0, 12.0),
            ("hit_m", 0.2, 2.0),
            ("hit_guest", 0.0, 4.0),
            ("hit_gsize", 0.4, 3.0),
            ("hit_gpitch", 0.7, 1.4),
            ("hit_flags", 0.0, 255.0),
            ("hit_gain", 0.0, 1.0),
        ];
        for ((name, lo, hi), value) in NAMES.into_iter().zip(hit) {
            self.player
                .set_voice_param_live(handle, worklet, name, value.clamp(lo, hi), 0.0);
        }
        // Last: the hit itself.
        self.player
            .set_voice_param_live(handle, worklet, "hit", hits, 0.0);
    }

    fn log(&mut self, line: String) {
        tracing::debug!("audio strike: {line}");
        self.recent.push(line);
        if self.recent.len() > 24 {
            self.recent.remove(0);
        }
    }

    /// Send what changed of a bed's [`BED_PARAMS`].
    fn send_bed(&mut self, index: usize, values: [f32; BED_PARAMS.len()]) {
        let worklet = self.bed_spec.worklet;
        let panner = self.bed_spec.panner;
        let bed = &mut self.beds[index];
        let jump = bed.sent[13].is_nan();
        for (k, &value) in values.iter().enumerate() {
            let (name, placing, step, glide) = BED_PARAMS[k];
            if !jump && (value - bed.sent[k]).abs() < step {
                continue;
            }
            let node = if placing { panner } else { worklet };
            let glide = if jump && placing { 0.0 } else { glide };
            self.player
                .set_voice_param_live(bed.handle, node, name, value, glide);
            bed.sent[k] = value;
        }
    }

    /// An impact near a bed ducks it a little, so the hit reads as the hit
    /// and the movement as what follows.
    fn duck_beds(&mut self, at: [f32; 3], loudness: f32) {
        let now = self.player.current_time();
        let worklet = self.bed_spec.worklet;
        for bed in self.beds.iter_mut() {
            if bed.slot.is_none() {
                continue;
            }
            let d = ((bed.sent[9] - at[0]).powi(2) + (bed.sent[10] - at[2]).powi(2)).sqrt();
            if d < 1.5 {
                // A weaker hit never cuts a deeper duck short.
                let since = (now - bed.duck_at) as f32;
                let still = if since < 0.06 {
                    bed.duck
                } else {
                    bed.duck * (-(since - 0.06) / 0.06).exp()
                };
                bed.duck = (0.6 * loudness).clamp(0.0, 0.6).max(still);
                bed.duck_at = now;
                // At once, not with the next frame's beds: the worklet's
                // gain comes down in ~3 ms.
                let base = if bed.sent[7] > 0.5 {
                    1.0
                } else {
                    RIVAL_BED_GAIN
                };
                let gain = base * (1.0 - bed.duck);
                self.player
                    .set_voice_param_live(bed.handle, worklet, "gain", gain, 0.0);
                bed.sent[12] = gain;
            }
        }
    }

    /// Your charge: `level` -1 (none) or 0..2 (1 full, past it toward the
    /// fizzle), at your dreidel.
    pub fn charge(&mut self, level: f32, at: [f32; 3]) {
        let Some((handle, worklet, panner)) = self.charge else {
            return;
        };
        let (_, air) = self.air(at);
        let p = &self.player;
        p.set_voice_param_live(handle, panner, "positionX", at[0], 0.03);
        p.set_voice_param_live(handle, panner, "positionY", at[1], 0.03);
        p.set_voice_param_live(handle, panner, "positionZ", at[2], 0.03);
        p.set_voice_param_live(handle, worklet, "air", air, 0.05);
        p.set_voice_param_live(handle, worklet, "charge", level.clamp(-1.0, 2.0), 0.0);
    }

    /// You let go: `power` 0..1, `perfect` in the window.
    pub fn release(&mut self, power: f32, perfect: bool, at: [f32; 3]) {
        let Some((handle, worklet, panner)) = self.charge else {
            return;
        };
        let p = &self.player;
        p.set_voice_param_live(handle, panner, "positionX", at[0], 0.0);
        p.set_voice_param_live(handle, panner, "positionY", at[1], 0.0);
        p.set_voice_param_live(handle, panner, "positionZ", at[2], 0.0);
        p.set_voice_param_live(handle, worklet, "power", power.clamp(0.0, 1.0), 0.0);
        let perfect_value = if perfect { 1.0 } else { 0.0 };
        p.set_voice_param_live(handle, worklet, "perfect", perfect_value, 0.0);
        p.set_voice_param_live(handle, worklet, "charge", -1.0, 0.0);
        self.release += 1.0;
        p.set_voice_param_live(handle, worklet, "release", self.release, 0.0);
        self.recent
            .push(format!("Release power={power:.2} perfect={perfect}"));
        if self.recent.len() > 24 {
            self.recent.remove(0);
        }
    }

    /// For the console and the page's checks.
    pub fn stats(&self) -> String {
        let now = self.player.current_time();
        let busy = self.voices.iter().filter(|v| v.until > now).count();
        let beds: Vec<i64> = self
            .beds
            .iter()
            .map(|b| b.slot.map(|s| s as i64).unwrap_or(-1))
            .collect();
        format!(
            "{{\"strikes\":{:?},\"dropped\":{},\"voices\":{},\"busy\":{},\"beds\":{beds:?},\"listener\":[{:.2},{:.2},{:.2}],\"forward\":[{:.2},{:.2},{:.2}],\"recent\":{:?}}}",
            self.strikes,
            self.dropped,
            self.voices.len(),
            busy,
            self.pose.at[0],
            self.pose.at[1],
            self.pose.at[2],
            self.pose.forward[0],
            self.pose.forward[1],
            self.pose.forward[2],
            self.recent
        )
    }
}

/// A sound's graph (cloned out of the library) and its two driven nodes,
/// found by label; `model` overrides the panner's panning model.
fn spec(
    lib: &SampleLibrary,
    name: &str,
    worklet: &str,
    panner: &str,
    model: Option<PanningModelType>,
) -> Result<Spec, JsValue> {
    let sample = lib
        .samples
        .iter()
        .find(|s| s.name == name)
        .ok_or_else(|| JsValue::from_str(&format!("audio: no sample '{name}'")))?;
    let mut graph = sample.graph.clone();
    let find = |label: &str| {
        graph
            .nodes
            .iter()
            .find(|n| n.label.as_deref() == Some(label))
            .map(|n| n.id)
            .ok_or_else(|| JsValue::from_str(&format!("audio: no node '{label}' in {name}")))
    };
    let worklet = find(worklet)?;
    let panner = find(panner)?;
    if let Some(model) = model {
        for node in graph.nodes.iter_mut() {
            if node.id == panner {
                if let NodeKind::Panner(p) = &mut node.kind {
                    p.panning_model = model;
                }
            }
        }
    }
    Ok(Spec {
        graph,
        worklet,
        panner,
    })
}

/// Parse `project.toml` (the library sits under `[library]`, beside the
/// editor's own view settings).
fn parse_library(text: &str) -> Result<SampleLibrary, JsValue> {
    #[derive(serde::Deserialize)]
    struct Doc {
        library: SampleLibrary,
    }
    let doc: Doc = toml::from_str(text)
        .map_err(|e| JsValue::from_str(&format!("audio: parse project.toml: {e}")))?;
    Ok(doc.library)
}

// ── Vectors ────────────────────────────────────────────────────────────────

fn sub(a: [f32; 3], b: [f32; 3]) -> [f32; 3] {
    [a[0] - b[0], a[1] - b[1], a[2] - b[2]]
}
fn scale(a: [f32; 3], s: f32) -> [f32; 3] {
    [a[0] * s, a[1] * s, a[2] * s]
}
fn dot(a: [f32; 3], b: [f32; 3]) -> f32 {
    a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
}
fn cross(a: [f32; 3], b: [f32; 3]) -> [f32; 3] {
    [
        a[1] * b[2] - a[2] * b[1],
        a[2] * b[0] - a[0] * b[2],
        a[0] * b[1] - a[1] * b[0],
    ]
}
fn length(a: [f32; 3]) -> f32 {
    dot(a, a).sqrt()
}
fn normalize(a: [f32; 3]) -> [f32; 3] {
    let l = length(a).max(1.0e-6);
    scale(a, 1.0 / l)
}

// ── Fetching ───────────────────────────────────────────────────────────────

// `no-cache`: revalidate with the server, so a re-exported project is never
// played from the browser's stale copy.

async fn http_text(url: &str) -> Result<String, JsValue> {
    http_get(url)
        .await?
        .text()
        .await
        .map_err(|e| JsValue::from_str(&format!("audio: read {url}: {e}")))
}

async fn http_bytes(url: &str) -> Result<Vec<u8>, JsValue> {
    http_get(url)
        .await?
        .binary()
        .await
        .map_err(|e| JsValue::from_str(&format!("audio: read {url}: {e}")))
}

/// A `no-cache` GET that fails on an HTTP error status (a missing file would
/// otherwise surface as a confusing parse or compile error).
async fn http_get(url: &str) -> Result<gloo_net::http::Response, JsValue> {
    let response = gloo_net::http::Request::get(url)
        .cache(web_sys::RequestCache::NoCache)
        .send()
        .await
        .map_err(|e| JsValue::from_str(&format!("audio: fetch {url}: {e}")))?;
    if !response.ok() {
        return Err(JsValue::from_str(&format!(
            "audio: fetch {url}: HTTP {}",
            response.status()
        )));
    }
    Ok(response)
}
