//! `project.json`: the project file, with the start scene, the objects of the roles, the
//! budgets, the font and the texts (`docs/formats.md` §3).

use std::collections::BTreeMap;
use std::path::Path;

use anyhow::{Context, Result, bail};
use serde::{Deserialize, Serialize};

use super::file::{Ordered, check_name, check_version, read_json};

/// `format` value of the project file.
pub const PROJECT_FORMAT: &str = "tinyengine.project";

/// The project file, at the top of the assets directory.
pub const PROJECT_FILE: &str = "project.json";

/// Version of the project format.
pub const PROJECT_VERSION: u32 = 3;

/// A checked project.
#[derive(Debug, Clone, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Project {
    pub format: String,
    pub version: u32,
    /// The scene the game starts in; it says where (`start` of the scene).
    pub start: String,
    /// The scenes of the game (default: every scene file); the start one must be in it.
    pub scenes: Option<Vec<String>>,
    /// The global gamestates: started with the game, side by side, whatever its start scene.
    #[serde(default)]
    pub gamestates: Vec<String>,
    /// The object of each role of `classes.json`.
    #[serde(default)]
    pub objects: Ordered<String>,
    #[serde(default)]
    pub budget: Budget,
    /// The bitmap font of the text the game draws; needed by `texts`.
    pub font: Option<FontDef>,
    /// The game's texts by name: `DATA_TEXT_<NAME>`, and `"text:<name>"` in instance props.
    #[serde(default)]
    pub texts: BTreeMap<String, String>,
}

/// A project file as written.
#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct ProjectFile {
    pub format: String,
    pub version: u32,
    pub start: String,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub scenes: Option<Vec<String>>,
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub gamestates: Vec<String>,
    /// In the order of the file.
    #[serde(default, skip_serializing_if = "Ordered::is_empty")]
    pub objects: Ordered<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub budget: Option<Budget>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub font: Option<FontDef>,
    /// In the order of the file.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub texts: Option<Ordered<String>>,
}

impl ProjectFile {
    /// Reads a project file. [`Project::load`] also checks it.
    pub fn read(path: &Path) -> Result<Self> {
        let p: Self = read_json(path)?;
        check_version(&p.format, p.version, PROJECT_FORMAT, PROJECT_VERSION)
            .with_context(|| format!("invalid project {}", path.display()))?;
        Ok(p)
    }

    /// Same as [`Project::load`], on a file in memory.
    pub fn check(&self) -> Result<Project> {
        let p: Project = serde_json::from_value(serde_json::to_value(self)?)?;
        p.validate()?;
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
    /// Loads and checks a project file.
    pub fn load(path: &Path) -> Result<Self> {
        let p: Self = read_json(path)?;
        p.validate().with_context(|| format!("invalid project {}", path.display()))?;
        Ok(p)
    }

    fn validate(&self) -> Result<()> {
        check_version(&self.format, self.version, PROJECT_FORMAT, PROJECT_VERSION)?;
        check_name(&self.start).context("start")?;
        for name in self.texts.keys() {
            check_name(name).with_context(|| format!("text {name:?}"))?;
        }
        if self.font.is_none() && !self.texts.is_empty() {
            bail!("`texts` needs a `font`");
        }
        Ok(())
    }
}
