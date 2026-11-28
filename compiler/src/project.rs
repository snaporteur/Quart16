//! `assets/project.json`: the project file (start scene, player, sun, materials, budgets), and
//! the helpers every JSON reader shares (`docs/formats.md` §2, §3).

use std::collections::BTreeMap;
use std::path::Path;

use anyhow::{Context, Result, bail};
use serde::Deserialize;
use serde::de::DeserializeOwned;

/// Version 1 of every source format.
pub const FORMAT_VERSION: u32 = 1;

/// `format` value of the project file.
pub const PROJECT_FORMAT: &str = "tinyengine.project";

/// Default project file name in the assets directory.
pub const DEFAULT_PROJECT: &str = "project.json";

#[derive(Debug, Clone, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Project {
    pub format: String,
    pub version: u32,
    /// Where the game starts.
    pub start: Start,
    /// The scenes to compile (default: every file of `scenes/`); the start one must be in it.
    pub scenes: Option<Vec<String>>,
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

/// The project's font: a sheet of glyph cells read left to right, top to bottom.
#[derive(Debug, Clone, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct FontDef {
    /// Image name: `fonts/<image>.png`.
    pub image: String,
    /// Glyph cell in pixels, `[width, height]`.
    pub glyph: [u32; 2],
    /// The character of each cell, in reading order.
    pub chars: String,
}

#[derive(Debug, Clone, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Start {
    /// Scene file name without `.scene.json`.
    pub scene: String,
    /// Name of one of that scene's `spawns`.
    pub spawn: String,
    /// A cutscene of that scene the game plays when it starts (`DATA_INTRO_CUTSCENE`).
    pub cutscene: Option<String>,
}

#[derive(Debug, Clone, Deserialize)]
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
#[derive(Debug, Clone, PartialEq, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Material {
    /// Flat colour `#rrggbb`.
    pub color: Option<String>,
    /// Texture name: `textures/<name>.png`.
    pub texture: Option<String>,
    /// Always full light, ignoring the sun (`E_MAT_UNLIT`).
    #[serde(default)]
    pub unlit: bool,
    /// Never fogged (`E_MAT_NO_FOG`).
    #[serde(default)]
    pub no_fog: bool,
}

#[derive(Debug, Clone, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Budget {
    /// Total flash budget for the generated data, in KiB.
    #[serde(default = "default_flash_kb")]
    pub flash_kb: u32,
    /// Largest full mesh of one object.
    #[serde(default = "default_max_tris")]
    pub max_tris_per_object: u32,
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

/// Most materials of one project (`e_material` indices are a `uint8_t`).
pub const MAX_MATERIALS: usize = 256;

impl Project {
    /// Loads a project file. A project may start from another one with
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

fn load_value(path: &Path, depth: u32) -> Result<serde_json::Map<String, serde_json::Value>> {
    if depth > 8 {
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

/// Reads and parses a JSON file into `T`, with the file name and the line in the error.
pub fn read_json<T: DeserializeOwned>(path: &Path) -> Result<T> {
    let text =
        std::fs::read_to_string(path).with_context(|| format!("cannot read {}", path.display()))?;
    serde_json::from_str(&text).with_context(|| format!("invalid JSON file {}", path.display()))
}

/// Checks the `format` and `version` keys every source file starts with.
pub fn check_header(format: &str, version: u32, expected: &str) -> Result<()> {
    if format != expected {
        bail!("\"format\" is {format:?}, expected {expected:?}");
    }
    if version != FORMAT_VERSION {
        bail!(
            "\"version\" {version} is not supported (this compiler reads version {FORMAT_VERSION})"
        );
    }
    Ok(())
}

/// Resource names (file names, materials, spawns, instance ids): `[a-z0-9_]+`.
pub fn check_name(name: &str) -> Result<()> {
    if name.is_empty()
        || !name.bytes().all(|b| b.is_ascii_lowercase() || b.is_ascii_digit() || b == b'_')
    {
        bail!("{name:?} is not a valid name: use lower-case letters, digits and `_`");
    }
    Ok(())
}

/// The resource files of `dir` with the suffix `suffix` (e.g. `.object.json`), as
/// `(name, path)` sorted by name: the compiler assigns indices in this order.
pub fn scan(dir: &Path, suffix: &str) -> Result<Vec<(String, std::path::PathBuf)>> {
    let mut out = Vec::new();
    let rd = std::fs::read_dir(dir).with_context(|| format!("cannot read {}", dir.display()))?;
    for e in rd {
        let p = e?.path();
        let Some(file) = p.file_name().and_then(|f| f.to_str()) else { continue };
        if let Some(name) = file.strip_suffix(suffix) {
            check_name(name).with_context(|| format!("file {}", p.display()))?;
            out.push((name.to_string(), p));
        }
    }
    out.sort();
    Ok(out)
}

/// Converts authored degrees (counter-clockwise seen from above, 0 = north) to an `e_angle`.
pub fn degrees_to_angle(deg: f64) -> u16 {
    ((deg / 360.0 * 65536.0).round() as i64).rem_euclid(65536) as u16
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn names_and_angles() {
        assert!(check_name("block_tall2").is_ok());
        assert!(check_name("Block").is_err());
        assert!(check_name("a-b").is_err());
        assert!(check_name("").is_err());
        assert_eq!(degrees_to_angle(0.0), 0);
        assert_eq!(degrees_to_angle(90.0), 0x4000);
        assert_eq!(degrees_to_angle(270.0), 0xC000);
        assert_eq!(degrees_to_angle(-90.0), 0xC000);
        assert_eq!(degrees_to_angle(360.0), 0);
    }

    #[test]
    fn headers_are_checked() {
        assert!(check_header("tinyengine.scene", 1, "tinyengine.scene").is_ok());
        assert!(check_header("tinyengine.object", 1, "tinyengine.scene").is_err());
        assert!(check_header("tinyengine.scene", 2, "tinyengine.scene").is_err());
    }
}
