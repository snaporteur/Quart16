//! `project.json`: the project file, with the start scene, the player, the sun, the materials,
//! the budgets, the font and the texts (`docs/formats.md` §3).

use std::collections::BTreeMap;
use std::path::Path;

use anyhow::{Context, Result, bail};
use serde::{Deserialize, Serialize};

use super::file::{Ordered, check_header, check_name, read_json};

/// `format` value of the project file.
pub const PROJECT_FORMAT: &str = "tinyengine.project";

/// Default project file name in the assets directory.
pub const DEFAULT_PROJECT: &str = "project.json";

/// Most materials of one project (`e_material` indices are a `uint8_t`).
pub const MAX_MATERIALS: usize = 256;

/// Most files in a chain of `extends`.
const MAX_EXTENDS_DEPTH: u32 = 8;

/// A checked project, with the keys of the files it extends.
#[derive(Debug, Clone, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Project {
    pub format: String,
    pub version: u32,
    /// Where the game starts.
    pub start: Start,
    /// The scenes to compile (default: every file of `scenes/`); the start one must be in it.
    pub scenes: Option<Vec<String>>,
    /// The gamestates started with the game, side by side: files of `gamestates/`.
    #[serde(default)]
    pub gamestates: Vec<String>,
    /// Name of the object used for the player.
    pub player: String,
    #[serde(default)]
    pub sun: Sun,
    /// Materials by name: the `materials` of the terrain and every face name one.
    #[serde(default)]
    pub materials: BTreeMap<String, Material>,
    #[serde(default)]
    pub budget: Budget,
    /// The bitmap font of the text the game draws; needed by `texts`.
    pub font: Option<FontDef>,
    /// The game's texts by name: `DATA_TEXT_<NAME>`, and `"text:<name>"` in instance props.
    #[serde(default)]
    pub texts: BTreeMap<String, String>,
}

/// A project file as written, before `extends` is followed: every key may be missing.
#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct ProjectFile {
    pub format: String,
    pub version: u32,
    /// The project file this one starts from.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub extends: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub scenes: Option<Vec<String>>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub start: Option<Start>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub gamestates: Option<Vec<String>>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub player: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub sun: Option<Sun>,
    /// In the order of the file.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub materials: Option<Ordered<Material>>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub budget: Option<Budget>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub font: Option<FontDef>,
    /// In the order of the file.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub texts: Option<Ordered<String>>,
}

impl ProjectFile {
    /// Reads a project file alone. [`Project::load`] follows `extends` and checks the result.
    pub fn read(path: &Path) -> Result<Self> {
        let p: Self = read_json(path)?;
        check_header(&p.format, p.version, PROJECT_FORMAT)
            .with_context(|| format!("invalid project {}", path.display()))?;
        Ok(p)
    }
}

/// The project's font: a sheet of glyph cells read left to right, top to bottom.
#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct FontDef {
    /// Image name: `fonts/<image>.png`.
    pub image: String,
    /// Glyph cell in pixels, `[width, height]`.
    pub glyph: [u32; 2],
    /// The character of each cell, in reading order.
    pub chars: String,
}

/// Where the game starts.
#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct Start {
    /// Scene file name without `.scene.json`.
    pub scene: String,
    /// Name of one of that scene's `spawns`.
    pub spawn: String,
    /// A cutscene of that scene the game plays when it starts (`DATA_INTRO_CUTSCENE`).
    #[serde(skip_serializing_if = "Option::is_none")]
    pub cutscene: Option<String>,
}

/// The light of the whole game.
#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct Sun {
    /// Direction the light travels (from the sun toward the ground); normalised by the compiler.
    #[serde(default = "default_sun_dir")]
    pub direction: [f64; 3],
    /// Ambient light in `0.0..=1.0`: the light of faces turned away from the sun.
    #[serde(default = "default_ambient")]
    pub ambient: f64,
}

impl Default for Sun {
    fn default() -> Self {
        Self { direction: default_sun_dir(), ambient: default_ambient() }
    }
}

/// A material: exactly one of `color` or `texture`.
#[derive(Debug, Clone, PartialEq, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct Material {
    /// Flat colour `#rrggbb`.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub color: Option<String>,
    /// Texture name: `textures/<name>.png`.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub texture: Option<String>,
    /// Always full light, ignoring the sun (`E_MAT_UNLIT`).
    #[serde(default, skip_serializing_if = "crate::file::is_false")]
    pub unlit: bool,
    /// Never fogged (`E_MAT_NO_FOG`).
    #[serde(default, skip_serializing_if = "crate::file::is_false")]
    pub no_fog: bool,
}

/// The limits the compiled game must respect.
#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct Budget {
    /// Total flash budget for the generated data, in KiB.
    #[serde(default = "default_flash_kb")]
    pub flash_kb: u32,
    /// Most triangles of one object's full mesh.
    #[serde(default = "default_max_tris")]
    pub max_tris_per_object: u32,
    /// Most vertices of one object's full mesh.
    #[serde(default = "default_max_verts")]
    pub max_verts_per_object: u32,
}

impl Default for Budget {
    fn default() -> Self {
        Self {
            flash_kb: default_flash_kb(),
            max_tris_per_object: default_max_tris(),
            max_verts_per_object: default_max_verts(),
        }
    }
}

fn default_sun_dir() -> [f64; 3] {
    [-0.4, -1.0, -0.3]
}
fn default_ambient() -> f64 {
    0.35
}
fn default_flash_kb() -> u32 {
    512
}
fn default_max_tris() -> u32 {
    256
}
fn default_max_verts() -> u32 {
    512
}

impl Project {
    /// Loads and checks a project file. A project may start from another one with
    /// `"extends": "other.project.json"` (relative to its directory): its top-level keys then
    /// replace those of the other one (whole values, no deep merge).
    pub fn load(path: &Path) -> Result<Self> {
        let value = load_value(path, 0)?;
        let p: Project = serde_json::from_value(serde_json::Value::Object(value))
            .with_context(|| format!("invalid project {}", path.display()))?;
        p.validate().with_context(|| format!("invalid project {}", path.display()))?;
        Ok(p)
    }

    fn validate(&self) -> Result<()> {
        check_header(&self.format, self.version, PROJECT_FORMAT)?;
        if !(0.0..=1.0).contains(&self.sun.ambient) {
            bail!("sun.ambient must be in 0..=1, got {}", self.sun.ambient);
        }
        let d = self.sun.direction;
        if (d[0] * d[0] + d[1] * d[1] + d[2] * d[2]).sqrt() < 1e-6 {
            bail!("sun.direction must not be zero");
        }
        if self.materials.len() > MAX_MATERIALS {
            bail!("too many materials ({}, max {MAX_MATERIALS})", self.materials.len());
        }
        for (name, m) in &self.materials {
            check_name(name).with_context(|| format!("material {name:?}"))?;
            if name == "none" {
                bail!("\"none\" is reserved (it hides a volume face) and cannot name a material");
            }
            if m.color.is_some() == m.texture.is_some() {
                bail!("material {name:?}: set exactly one of `color` or `texture`");
            }
        }
        check_name(&self.start.scene).context("start.scene")?;
        for name in self.texts.keys() {
            check_name(name).with_context(|| format!("text {name:?}"))?;
        }
        if self.font.is_none() && !self.texts.is_empty() {
            bail!("`texts` needs a `font`");
        }
        Ok(())
    }
}

/// The keys of a project file merged over those of the file it extends.
fn load_value(path: &Path, depth: u32) -> Result<serde_json::Map<String, serde_json::Value>> {
    if depth > MAX_EXTENDS_DEPTH {
        bail!("project {}: `extends` nests too deep", path.display());
    }
    let mut map: serde_json::Map<String, serde_json::Value> = read_json(path)?;
    match map.remove("extends") {
        None => Ok(map),
        Some(serde_json::Value::String(base)) => {
            let dir = path.parent().unwrap_or(Path::new("."));
            let mut merged = load_value(&dir.join(&base), depth + 1)
                .with_context(|| format!("project {} extends {base:?}", path.display()))?;
            merged.extend(map);
            Ok(merged)
        }
        Some(_) => bail!("project {}: `extends` must be a file name", path.display()),
    }
}
