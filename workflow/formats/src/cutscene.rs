//! `cutscenes/<name>.cutscene.json`: camera, actors, events and subtitles over time
//! (`docs/formats.md` §6). Times are seconds, positions metres, angles degrees.

use std::collections::BTreeMap;
use std::path::Path;

use anyhow::{Context, Result, anyhow};
use serde::{Deserialize, Serialize};

use super::errors::Errors;
use super::file::{check_header, check_name, read_json};
use super::scene::SCENE_SUFFIX;
use super::tree::{find, scan_all};
use super::{CutsceneSource, SceneSource};

/// `format` value of a cutscene file.
pub const CUTSCENE_FORMAT: &str = "quart16.cutscene";

/// File name suffix of a cutscene.
pub const CUTSCENE_SUFFIX: &str = ".cutscene.json";

/// The content of a cutscene file.
#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct Cutscene {
    pub format: String,
    pub version: u32,
    /// The scene it plays in.
    pub scene: String,
    /// Seconds, waits not counted.
    pub duration: f64,
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub camera: Vec<CameraKey>,
    /// The actors by name; `player` is the player's character.
    #[serde(default, skip_serializing_if = "BTreeMap::is_empty")]
    pub actors: BTreeMap<String, Actor>,
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub events: Vec<Event>,
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub subtitles: Vec<Subtitle>,
}

impl Cutscene {
    /// Reads a cutscene file alone; its references are checked by the compiler.
    pub fn read(path: &Path) -> Result<Self> {
        let c: Self = read_json(path)?;
        check_header(&c.format, c.version, CUTSCENE_FORMAT)
            .with_context(|| format!("invalid cutscene {}", path.display()))?;
        Ok(c)
    }
}

/// Moves the positions of a cutscene by the offset of its scene's origin
/// ([`crate::scene::Origin::offset`]): from then on they are measured from the map's corner.
pub fn measure_from_corner(c: &mut Cutscene, [x, z]: [f64; 2]) {
    for k in &mut c.camera {
        for p in [&mut k.pos, &mut k.target] {
            (p[0], p[2]) = (p[0] + x, p[2] + z);
        }
    }
    for k in c.actors.values_mut().flat_map(|a| a.keys.iter_mut()) {
        crate::scene::shift_xz(&mut k.pos, [x, z]);
    }
}

/// A position of the camera.
#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct CameraKey {
    pub t: f64,
    pub pos: [f64; 3],
    /// The point looked at.
    pub target: [f64; 3],
    /// How to get here from the key before: `linear` (default), `smooth` or `cut`.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub ease: Option<String>,
}

/// An object moved by the cutscene.
#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct Actor {
    /// The object drawn; none for the reserved actor `player`.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub object: Option<String>,
    pub keys: Vec<ActorKey>,
}

/// A pose of an actor.
#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct ActorKey {
    pub t: f64,
    /// `[x, z]` (on the terrain) or `[x, y, z]`, metres.
    pub pos: Vec<f64>,
    #[serde(default, skip_serializing_if = "crate::file::is_zero")]
    pub yaw: f64,
    /// An animation of the actor's character, from this key on; absent: as before.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub animation: Option<String>,
}

/// A named moment the game's code reacts to.
#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct Event {
    pub t: f64,
    pub name: String,
}

/// A line of dialogue.
#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct Subtitle {
    pub t: f64,
    /// Seconds on screen; give this or `wait`.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub duration: Option<f64>,
    /// `true`: the cutscene waits for the player.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub wait: Option<bool>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub speaker: Option<String>,
    pub text: String,
}

/// Every cutscene of `assets_dir` that plays in one of `scenes`, alphabetical. A
/// cutscene of a scene that exists but is not compiled is left out; one of a scene that does
/// not exist is an error.
pub(crate) fn load_all(assets_dir: &Path, scenes: &[SceneSource]) -> Result<Vec<CutsceneSource>> {
    let mut kept = Vec::new();
    let mut errors = Errors::default();
    for (name, path) in scan_all(assets_dir, CUTSCENE_SUFFIX)? {
        let Some(cutscene) = errors.take(Cutscene::read(&path)) else { continue };
        let err = || format!("cutscene {name:?} ({})", path.display());
        match scenes.iter().position(|s| s.name == cutscene.scene) {
            Some(scene) => kept.push(CutsceneSource { name, path, scene, cutscene }),
            None => {
                if errors.take(check_name(&cutscene.scene).with_context(err)).is_none() {
                    continue;
                }
                if find(assets_dir, &cutscene.scene, SCENE_SUFFIX).is_none() {
                    let e = anyhow!("{}: there is no scene {:?}", err(), cutscene.scene);
                    errors.take::<()>(Err(e));
                }
            }
        }
    }
    errors.finish()?;
    Ok(kept)
}
