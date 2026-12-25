//! The game's impacts, its dreidels' spin and scrape, and your charge,
//! placed around a listener that follows the camera.
//!
//! WebAudio exists only on the main thread, so this crate is a plain
//! wasm-bindgen module the page imports (`dom/game/audio.js`). It knows
//! nothing about the bridge: the page drains the app's cues and calls the
//! methods of [`Audio`]; this module turns them into strikes of the Rust
//! worklets in the awsm-audio project (media/audio/, built from
//! audio/worklets/) with `awsm-audio-player`.
//!
//! The rest of the game's sound (the stingers, the charge hum, the boss
//! fanfares) is `dom/game/sfx.js`, on the same AudioContext: this module's
//! output goes into that file's bus, so its mute and its limiter cover both.
//!
//! # Map
//!
//! * this file: the JavaScript API ([`AudioProject`], [`Audio`]) and logging.
//! * [`sound`]: the voices, the listener, the strikes.
//!
//! # From JavaScript
//!
//! ```js
//! import init, { Audio, AudioProject } from './audio/audio.js';
//! await init();
//! const project = await AudioProject.load(baseUrl); // fetch + compile, no context
//! // later, in a gesture, once the page's AudioContext exists:
//! const audio = await Audio.create(project, ctx, bus, hrtf);
//! audio.camera(ex, ey, ez, tx, ty, tz);              // every few frames
//! audio.impact(kind, strength, x, y, z, sizeA, sizeB, ring, level); // floor, Pot, teeter
//! audio.collide(kind, v, winner, loser, sizeW, sizeL, flags, x, y, z);
//! audio.knock(slot, v, size, guest, gsize, flags, x, y, z); // bumper, shove, armour, landing
//! audio.beds(float32Array);                        // every dreidel, live
//! audio.charge(level, x, y, z);                     // your charge, live
//! audio.release(power, perfect, x, y, z);           // let go
//! ```

mod sound;

use wasm_bindgen::prelude::*;

/// Runs once when the wasm module is instantiated.
#[wasm_bindgen(start)]
pub fn boot() {
    // A panic aborts the module and every later call throws; this says why.
    std::panic::set_hook(Box::new(|info| {
        web_sys::console::error_1(&format!("audio panicked: {info}").into());
    }));
    install_tracing();
}

/// The awsm-audio project, fetched and its worklets compiled: everything that
/// can be done before the page has an AudioContext.
#[wasm_bindgen]
pub struct AudioProject {
    project: sound::Project,
}

#[wasm_bindgen]
impl AudioProject {
    /// Fetches `<baseUrl>/audio-project/project.toml` and its worklet modules.
    pub async fn load(base_url: String) -> Result<AudioProject, JsValue> {
        Ok(AudioProject {
            project: sound::Project::load(&base_url).await?,
        })
    }
}

/// The voices, on the page's AudioContext. Positions are world coordinates
/// (metres, y up), strengths 0..1.
#[wasm_bindgen]
pub struct Audio {
    sound: sound::Sound,
}

#[wasm_bindgen]
impl Audio {
    /// Starts the voices on `ctx`, their output into `output` (the page's bus).
    /// `hrtf`: a desktop (more voices, HRTF for the spin); else a phone.
    /// Consumes the project.
    pub async fn create(
        project: AudioProject,
        ctx: web_sys::AudioContext,
        output: web_sys::AudioNode,
        hrtf: bool,
    ) -> Result<Audio, JsValue> {
        Ok(Audio {
            sound: sound::Sound::create(project.project, ctx, output, hrtf).await?,
        })
    }

    /// The camera: its eye and the point it looks at. The listener follows.
    pub fn camera(&mut self, ex: f32, ey: f32, ez: f32, tx: f32, ty: f32, tz: f32) {
        self.sound.camera([ex, ey, ez], [tx, ty, tz]);
    }

    /// A strike of the impact worklet: `kind` (its `Kind`: 0 bump, 1 ram,
    /// 2 rammed, 3 rivals, 4 bumper, 5 shove, 6 clang, 7 boss landing,
    /// 8 teeter, 9 fall, 10 the Pot), how hard, where, the sizes of what met
    /// (× a dreidel), the tin ring 0..1 and its level in the mix.
    #[allow(clippy::too_many_arguments)]
    pub fn impact(
        &mut self,
        kind: u32,
        strength: f32,
        x: f32,
        y: f32,
        z: f32,
        size_a: f32,
        size_b: f32,
        ring: f32,
        level: f32,
    ) {
        if let Some(kind) = sound::Kind::from_u32(kind) {
            self.sound
                .impact(kind, strength, [x, y, z], size_a, size_b, ring, level);
        }
    }

    /// Two dreidels met: `kind` (HIT_*: 0 a bump, else a ram), the closing
    /// speed (m/s), winner and loser (track slots) and their sizes, the
    /// SOUND_* flags, where. Their wooden bodies ring (the bed voices).
    #[allow(clippy::too_many_arguments)]
    pub fn collide(
        &mut self,
        kind: u32,
        v: f32,
        winner: u32,
        loser: u32,
        winner_size: f32,
        loser_size: f32,
        flags: u32,
        x: f32,
        y: f32,
        z: f32,
    ) {
        self.sound.collide(&sound::Collision {
            kind,
            v,
            winner,
            loser,
            winner_size,
            loser_size,
            flags,
            at: [x, y, z],
        });
    }

    /// A dreidel's body knocked by something that is not a dreidel's body:
    /// `slot`, the closing speed (m/s), its size, `guest` (2 a bumper post,
    /// 4 the board: a giant landing; 0 with `flags` 16 a shove; 1 armour,
    /// `flags` 8 golden) and the guest's size, the flags (1 it rammed), where.
    #[allow(clippy::too_many_arguments)]
    pub fn knock(
        &mut self,
        slot: u32,
        v: f32,
        size: f32,
        guest: u32,
        gsize: f32,
        flags: u32,
        x: f32,
        y: f32,
        z: f32,
    ) {
        self.sound
            .knock(slot, v, size, guest, gsize, flags, [x, y, z]);
    }

    /// The beds (each dreidel's movement, panned with it): every dreidel on
    /// the board, 14 numbers each: slot, x, y, z, vx, vz, spin (rad/s), size,
    /// 1 if it is yours, along and lat (m/s²), skid, wobble, press. Yours
    /// always has a voice; the rivals with most to say get the rest.
    pub fn beds(&mut self, data: &[f32]) {
        self.sound.beds(data);
    }

    /// Your charge, live: -1 none, 0..1 filling, 1..2 held past full.
    pub fn charge(&mut self, level: f32, x: f32, y: f32, z: f32) {
        self.sound.charge(level, [x, y, z]);
    }

    /// You let go of a charge: how full it was, and whether PERFECT.
    pub fn release(&mut self, power: f32, perfect: bool, x: f32, y: f32, z: f32) {
        self.sound.release(power, perfect, [x, y, z]);
    }

    /// Strikes by kind, dropped strikes, voices, the listener and the last
    /// few strikes, as JSON.
    pub fn stats(&self) -> String {
        self.sound.stats()
    }
}

/// Sends `tracing` output (this crate's and the player's) to the console.
fn install_tracing() {
    use tracing_subscriber::filter::LevelFilter;
    use tracing_subscriber::prelude::*;

    let console = tracing_subscriber::fmt::layer()
        // The console is not a terminal and timestamps lines itself (and wasm
        // has no system clock for the default timer).
        .with_ansi(false)
        .without_time()
        .with_target(false)
        .with_writer(tracing_web::MakeWebConsoleWriter::new());

    // INFO and up. Each strike also logs at DEBUG ("audio strike: …").
    let _ = tracing_subscriber::registry()
        .with(LevelFilter::INFO)
        .with(console)
        .try_init();
}
