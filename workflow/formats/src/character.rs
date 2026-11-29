//! The `character` of an object file, its parts and animations (`docs/formats.md` §5.5), and
//! its `impostor` sprites (§5.3), which any object may have.

use std::collections::{BTreeMap, HashSet};

use anyhow::{Context, Result, bail};
use serde::{Deserialize, Serialize};

use super::file::check_name;
use super::object::MeshDef;
use crate::PART_ROOT;

/// Most parts of a character (`E_CHARACTER_MAX_PARTS`).
pub const MAX_PARTS: usize = 16;

/// Longest animation, in seconds: key times are milliseconds in 16 bits.
const MAX_ANIM_S: f64 = 65.0;

/// A limbed character: the object's meshes as rigid parts around joints.
#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct CharacterDef {
    /// Parents before their children.
    pub parts: Vec<PartDef>,
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub animations: Vec<AnimDef>,
}

/// A rigid part of a character.
#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct PartDef {
    pub name: String,
    /// The part it follows, or none for a root.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub parent: Option<String>,
    /// The point it turns around, metres from the character's origin.
    pub joint: [f64; 3],
    /// Name of one of the object's meshes (measured from the character's origin).
    pub mesh: String,
}

/// An animation of a character.
#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct AnimDef {
    pub name: String,
    /// Seconds (at most 65).
    pub duration: f64,
    #[serde(default, rename = "loop", skip_serializing_if = "crate::file::is_false")]
    pub looping: bool,
    pub keys: Vec<KeyDef>,
}

/// A pose of an animation.
#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct KeyDef {
    /// Seconds from the start, increasing.
    pub t: f64,
    /// `[pitch, yaw, roll]` in degrees per part name; a part left out is at rest (0, 0, 0).
    #[serde(default, skip_serializing_if = "BTreeMap::is_empty")]
    pub angles: BTreeMap<String, [f64; 3]>,
}

impl KeyDef {
    /// `[pitch, yaw, roll]` of the part `part` in this pose, degrees.
    pub fn angles_of(&self, part: &str) -> [f64; 3] {
        self.angles.get(part).copied().unwrap_or([0.0; 3])
    }
}

/// Sprites that replace an object at its impostor level.
#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct ImpostorDef {
    /// Sprite size in texels: powers of two, 8 to 64 wide, 8 to 128 high (default 16 x 32).
    #[serde(default = "default_sprite")]
    pub size: [u32; 2],
    /// Directions around the character: 4, 8 or 16 (default 8).
    #[serde(default = "default_dirs")]
    pub directions: u32,
    /// Store half the directions and mirror the others (a symmetric character).
    #[serde(default, skip_serializing_if = "crate::file::is_false")]
    pub mirror: bool,
    /// The poses; default: the rest pose only.
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub frames: Vec<FrameDef>,
}

/// A pose the sprites show.
#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct FrameDef {
    /// An animation of the object's character, or none for the rest pose.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub animation: Option<String>,
    /// Seconds into it.
    #[serde(default, skip_serializing_if = "crate::file::is_zero")]
    pub t: f64,
}

fn default_sprite() -> [u32; 2] {
    [16, 32]
}
fn default_dirs() -> u32 {
    8
}

impl ImpostorDef {
    /// Checks the sprite settings; `animations` are the object's character animations
    /// (empty without a character).
    pub fn check(&self, animations: &[AnimDef]) -> Result<()> {
        let [w, h] = self.size;
        if !w.is_power_of_two()
            || !h.is_power_of_two()
            || !(8..=64).contains(&w)
            || !(8..=128).contains(&h)
        {
            bail!("size {w}x{h}: powers of two, 8 to 64 wide and 8 to 128 high");
        }
        if ![4, 8, 16].contains(&self.directions) {
            bail!("directions must be 4, 8 or 16");
        }
        for f in &self.frames {
            if let Some(a) = &f.animation {
                let anim = animations.iter().find(|x| &x.name == a).with_context(|| {
                    format!("frame: no animation is named {a:?} (only a character has animations)")
                })?;
                if !(0.0..=anim.duration).contains(&f.t) {
                    bail!("frame {a:?}: t must be within its duration");
                }
            }
        }
        Ok(())
    }
}

impl CharacterDef {
    /// Checks the skeleton and the animations against the object's meshes; returns the
    /// parent index of each part ([`PART_ROOT`] for a root).
    pub fn check(&self, meshes: &[MeshDef]) -> Result<Vec<u8>> {
        let parents = self.check_parts(meshes)?;
        self.check_animations()?;
        Ok(parents)
    }

    fn check_parts(&self, meshes: &[MeshDef]) -> Result<Vec<u8>> {
        let n = self.parts.len();
        if n == 0 || n > MAX_PARTS {
            bail!("a character has 1 to {MAX_PARTS} parts, got {n}");
        }
        let mut parents = Vec::new();
        let mut used = HashSet::new();
        for (i, p) in self.parts.iter().enumerate() {
            check_name(&p.name).with_context(|| format!("part {i}"))?;
            if self.parts[..i].iter().any(|q| q.name == p.name) {
                bail!("two parts are named {:?}", p.name);
            }
            parents.push(match &p.parent {
                None => PART_ROOT,
                Some(q) => self.parts[..i].iter().position(|x| x.name == *q).with_context(|| {
                    format!("part {:?}: its parent {q:?} must be a part listed before it", p.name)
                })? as u8,
            });
            if !meshes.iter().any(|m| m.name == p.mesh) {
                bail!("part {:?}: mesh {:?} is not in \"meshes\"", p.name, p.mesh);
            }
            if !used.insert(p.mesh.as_str()) {
                bail!("mesh {:?} belongs to two parts", p.mesh);
            }
        }
        if let Some(m) = meshes.iter().find(|m| !used.contains(m.name.as_str())) {
            bail!("mesh {:?} belongs to no part (every mesh of a character is a part)", m.name);
        }
        Ok(parents)
    }

    fn check_animations(&self) -> Result<()> {
        let mut names = HashSet::new();
        for a in &self.animations {
            let ctx = || format!("animation {:?}", a.name);
            check_name(&a.name).with_context(ctx)?;
            if !names.insert(a.name.as_str()) {
                bail!("two animations are named {:?}", a.name);
            }
            if !(a.duration > 0.0 && a.duration <= MAX_ANIM_S) {
                bail!("{}: duration must be in (0, {MAX_ANIM_S}] seconds", ctx());
            }
            if a.keys.is_empty() {
                bail!("{}: needs at least one key", ctx());
            }
            for (k, key) in a.keys.iter().enumerate() {
                if !(0.0..=a.duration).contains(&key.t) || (k > 0 && key.t <= a.keys[k - 1].t) {
                    bail!("{}: key times must increase within 0..=duration", ctx());
                }
                if let Some(p) =
                    key.angles.keys().find(|p| !self.parts.iter().any(|q| &q.name == *p))
                {
                    bail!("{}: no part is named {p:?}", ctx());
                }
            }
        }
        Ok(())
    }
}
