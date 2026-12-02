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
pub const PROJECT_VERSION: u32 = 4;

/// Most objects of one pool.
pub const MAX_POOL: usize = 32;

/// Most an object of a pool can weigh: it is listed that many times.
pub const MAX_WEIGHT: u32 = 16;

/// Most the objects of a pool can weigh together (the lists of types are counted in a
/// `uint8_t`).
pub const MAX_POOL_WEIGHT: u32 = 255;

/// What a role is given: one object, or a pool the game draws from.
#[derive(Debug, Clone, PartialEq, Deserialize, Serialize)]
#[serde(untagged)]
pub enum RoleObjects {
    One(String),
    Pool(Vec<PoolItem>),
}

/// An object of a pool.
#[derive(Debug, Clone, PartialEq, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct PoolItem {
    pub object: String,
    /// How it behaves: the name of a profile of the pool's kind.
    pub profile: String,
    /// How often it is drawn, against the others.
    #[serde(default = "one", skip_serializing_if = "is_one")]
    pub weight: u32,
}

fn one() -> u32 {
    1
}

fn is_one(n: &u32) -> bool {
    *n == 1
}

impl RoleObjects {
    /// The only object, unless it is a pool.
    pub fn object(&self) -> Option<&str> {
        match self {
            Self::One(o) => Some(o),
            Self::Pool(_) => None,
        }
    }

    /// The objects of the pool; none of a single object.
    pub fn items(&self) -> &[PoolItem] {
        match self {
            Self::One(_) => &[],
            Self::Pool(l) => l,
        }
    }

    fn check(&self) -> Result<()> {
        let items = self.items();
        if items.len() > MAX_POOL {
            bail!("{} objects, more than {MAX_POOL}", items.len());
        }
        for (k, i) in items.iter().enumerate() {
            if !(1..=MAX_WEIGHT).contains(&i.weight) {
                bail!("{:?}: weight {} is not in 1..={MAX_WEIGHT}", i.object, i.weight);
            }
            if items[..k].iter().any(|o| o.object == i.object) {
                bail!("{:?} is there twice", i.object);
            }
        }
        let sum: u32 = items.iter().map(|i| i.weight).sum();
        if sum > MAX_POOL_WEIGHT {
            bail!("the weights add up to {sum}, more than {MAX_POOL_WEIGHT}");
        }
        Ok(())
    }
}

/// A checked project.
#[derive(Debug, Clone, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Project {
    pub format: String,
    pub version: u32,
    /// The game's name: the programs built and the calculator app (default "tinyengine").
    pub name: Option<String>,
    /// The scene the game starts in; it says where (`start` of the scene).
    pub start: String,
    /// The scenes of the game (default: every scene file); the start one must be in it.
    pub scenes: Option<Vec<String>>,
    /// The global gamestates: started with the game, side by side, whatever its start scene.
    #[serde(default)]
    pub gamestates: Vec<String>,
    /// The object, or the pool, of each role of `classes.json`.
    #[serde(default)]
    pub objects: Ordered<RoleObjects>,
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
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub name: Option<String>,
    pub start: String,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub scenes: Option<Vec<String>>,
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub gamestates: Vec<String>,
    /// In the order of the file.
    #[serde(default, skip_serializing_if = "Ordered::is_empty")]
    pub objects: Ordered<RoleObjects>,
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
        if let Some(n) = &self.name {
            let ok = (1..=16).contains(&n.len())
                && n.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'_' || b == b'-');
            if !ok {
                bail!("name {n:?}: 1 to 16 letters, digits, '_' or '-'");
            }
        }
        for (role, o) in &self.objects.0 {
            o.check().with_context(|| format!("project objects: {role}"))?;
        }
        for name in self.texts.keys() {
            check_name(name).with_context(|| format!("text {name:?}"))?;
        }
        if self.font.is_none() && !self.texts.is_empty() {
            bail!("`texts` needs a `font`");
        }
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn pools_are_checked() {
        let check = |objects: &str| {
            let text = format!(
                r#"{{"format":"tinyengine.project","version":4,"start":"a","objects":{objects}}}"#
            );
            let f: ProjectFile = serde_json::from_str(&text)?;
            f.check()
        };
        let p = check(r#"{"player":"p","car":[{"object":"c","profile":"s","weight":3}]}"#).unwrap();
        assert_eq!(p.objects.get("player").unwrap().object(), Some("p"));
        assert_eq!(p.objects.get("car").unwrap().items()[0].weight, 3);
        assert!(check(r#"{"car":[]}"#).is_ok(), "a pool may be empty");
        let c = r#"{"object":"c","profile":"s"}"#;
        for (bad, why) in [
            (r#"{"car":[{"object":"c","profile":"s","weight":0}]}"#.to_string(), "weight 0"),
            (r#"{"car":[{"object":"c","profile":"s","weight":17}]}"#.to_string(), "weight 17"),
            (format!(r#"{{"car":[{c},{c}]}}"#), "twice"),
            (r#"{"car":[{"object":"c"}]}"#.to_string(), "RoleObjects"),
            (format!(r#"{{"car":[{}]}}"#, vec![c; 33].join(",")), "more than 32"),
        ] {
            let e = format!("{:#}", check(&bad).unwrap_err());
            assert!(e.contains(why), "{e}");
        }
    }
}
