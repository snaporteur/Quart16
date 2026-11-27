//! `assets/game.toml`: the game manifest (sky, sun, spawn, prefabs, grounds, budgets).

use std::path::Path;

use anyhow::{Context, Result, bail};
use serde::Deserialize;

use crate::ir::DRAW_DISTANCE_M;

#[derive(Debug, Clone, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Manifest {
    /// Tiled map, relative to the assets directory.
    pub map: String,
    /// Compute the per-chunk potentially visible sets (default true).
    #[serde(default = "default_true")]
    pub pvs: bool,
    /// Build the road graph from the cells whose ground is named `road` (default true; see
    /// `roads.rs`). A map without road cells gets an empty graph either way.
    #[serde(default = "default_true")]
    pub roads: bool,
    /// Sky colour `#rrggbb`: band clear colour and fog target.
    pub sky: String,
    #[serde(default)]
    pub sun: Sun,
    /// Distance fog (`[fog]`); every field is optional.
    #[serde(default)]
    pub fog: Fog,
    pub spawn: Spawn,
    pub player: Player,
    #[serde(rename = "prefab", default)]
    pub prefabs: Vec<Prefab>,
    /// Ground types; the `ground` layer of the map indexes this list from 0.
    #[serde(rename = "ground", default)]
    pub grounds: Vec<Ground>,
    #[serde(default)]
    pub budget: Budget,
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

/// Distance fog. Faces blend from their own colour at view depth `start` to `color` at `end`,
/// in `E_FOG_LEVELS` steps (the shade LUT). Depths are metres along the view direction.
#[derive(Debug, Clone, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Fog {
    /// `false` turns the fog off: no blending, geometry is cut at the draw distance.
    #[serde(default = "default_true")]
    pub enabled: bool,
    /// Depth where the fog starts, in metres (default 12).
    #[serde(default = "default_fog_start")]
    pub start: f64,
    /// Depth where the fog is full, in metres (default and maximum: the draw distance, 26).
    /// A shorter `end` with `color` equal to the sky hides everything past it.
    #[serde(default = "default_fog_end")]
    pub end: f64,
    /// Fog colour `#rrggbb` (default: the sky colour). Another colour gives a haze: full-fog
    /// geometry shows in that colour against the sky.
    #[serde(default)]
    pub color: Option<String>,
}

impl Default for Fog {
    fn default() -> Self {
        Self { enabled: true, start: default_fog_start(), end: default_fog_end(), color: None }
    }
}

impl Fog {
    /// The `(start, end)` depths the engine uses: with the fog off, both at the draw distance,
    /// so no on-screen point (depth < draw distance) gets any fog.
    pub fn range(&self) -> (f64, f64) {
        if self.enabled { (self.start, self.end) } else { (DRAW_DISTANCE_M, DRAW_DISTANCE_M) }
    }
}

#[derive(Debug, Clone, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Spawn {
    /// World position in metres. `y` defaults to the height of the cell under (x, z).
    pub x: f64,
    pub z: f64,
    pub y: Option<f64>,
    /// Degrees, clockwise on the map view; 0 faces up the map (-Z, north).
    #[serde(default)]
    pub yaw: f64,
}

#[derive(Debug, Clone, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Player {
    /// Name of the prefab used for the player.
    pub prefab: String,
}

#[derive(Debug, Clone, Copy, Default, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "kebab-case")]
pub enum PivotSetting {
    /// Move the model so the bottom centre of its bounding box is the origin.
    #[default]
    BottomCenter,
    /// Keep the OBJ origin as the pivot.
    Origin,
}

#[derive(Debug, Clone, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Prefab {
    pub name: String,
    /// OBJ file relative to `models/`; defaults to `<name>.obj`.
    pub model: Option<String>,
    /// `[full, box, impostor]` maximum LOD depths in metres (increasing, the last one at most
    /// the draw distance; e_assets.h defines the LOD depth). Beyond the last one the instance
    /// is hidden, so a last value below the draw distance makes it pop out before full fog.
    #[serde(default = "default_lod")]
    pub lod: [f64; 3],
    /// Generate a box LOD mesh. Default: only when the full mesh has more than 12 triangles.
    pub box_lod: Option<bool>,
    /// OBJ file relative to `models/` used as the box LOD mesh (`E_LOD_BOX`) instead of the
    /// generated bounding box, for thin shapes whose bounding box reads badly from afar (a
    /// street lamp's pole and arm would become a 1.5 m wide slab). Needs `pivot = "origin"`
    /// (both models are placed by their OBJ origin, so they stay aligned) and must fit in the
    /// full mesh's bounding box (the engine culls and picks the LOD with the full mesh's
    /// bounds). Excludes `box_lod = false`. Default: none.
    pub lod_model: Option<String>,
    #[serde(default)]
    pub pivot: PivotSetting,
}

#[derive(Debug, Clone, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Ground {
    pub name: String,
    /// Cell top surface: a texture name from `textures/` (without `.png`)…
    pub texture: Option<String>,
    /// …or a flat colour `#rrggbb`.
    pub color: Option<String>,
}

#[derive(Debug, Clone, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Budget {
    /// Total flash budget for the generated data, in KiB.
    #[serde(default = "default_flash_kb")]
    pub flash_kb: u32,
    #[serde(default = "default_max_tris")]
    pub max_tris_per_prefab: u32,
    #[serde(default = "default_max_verts")]
    pub max_verts_per_prefab: u32,
}

impl Default for Budget {
    fn default() -> Self {
        Self {
            flash_kb: default_flash_kb(),
            max_tris_per_prefab: default_max_tris(),
            max_verts_per_prefab: default_max_verts(),
        }
    }
}

fn default_true() -> bool {
    true
}
fn default_sun_dir() -> [f64; 3] {
    [-0.4, -1.0, -0.3]
}
fn default_ambient() -> f64 {
    0.35
}
fn default_fog_start() -> f64 {
    12.0
}
fn default_fog_end() -> f64 {
    DRAW_DISTANCE_M
}
fn default_lod() -> [f64; 3] {
    [16.0, 24.0, DRAW_DISTANCE_M]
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

impl Manifest {
    /// Loads a manifest. A manifest may start from another one with
    /// `extends = "other.toml"` (relative to its directory): its top-level keys then replace
    /// those of the other one (whole tables and arrays, no deep merge).
    pub fn load(path: &Path) -> Result<Self> {
        let table = Self::load_table(path, 0)?;
        let m: Manifest =
            table.try_into().with_context(|| format!("invalid manifest {}", path.display()))?;
        m.validate().with_context(|| format!("invalid manifest {}", path.display()))?;
        Ok(m)
    }

    fn load_table(path: &Path, depth: u32) -> Result<toml::Table> {
        if depth > 8 {
            bail!("manifest {}: `extends` nests too deep", path.display());
        }
        let text = std::fs::read_to_string(path)
            .with_context(|| format!("cannot read {}", path.display()))?;
        let mut table: toml::Table = toml::from_str(&text)
            .with_context(|| format!("invalid manifest {}", path.display()))?;
        match table.remove("extends") {
            None => Ok(table),
            Some(toml::Value::String(base)) => {
                let dir = path.parent().unwrap_or(Path::new("."));
                let mut merged = Self::load_table(&dir.join(&base), depth + 1)
                    .with_context(|| format!("manifest {} extends {base:?}", path.display()))?;
                merged.extend(table);
                Ok(merged)
            }
            Some(_) => bail!("manifest {}: `extends` must be a file name", path.display()),
        }
    }

    fn validate(&self) -> Result<()> {
        if !(0.0..=1.0).contains(&self.sun.ambient) {
            bail!("sun.ambient must be in 0..=1, got {}", self.sun.ambient);
        }
        let d = self.sun.direction;
        if (d[0] * d[0] + d[1] * d[1] + d[2] * d[2]).sqrt() < 1e-6 {
            bail!("sun.direction must not be zero");
        }
        if self.fog.enabled
            && !(0.0 <= self.fog.start
                && self.fog.start < self.fog.end
                && self.fog.end <= DRAW_DISTANCE_M)
        {
            bail!(
                "fog: need 0 <= start < end <= {DRAW_DISTANCE_M} (the draw distance), got \
                 start {} and end {}",
                self.fog.start,
                self.fog.end
            );
        }
        let mut seen = std::collections::HashSet::new();
        for p in &self.prefabs {
            if !seen.insert(p.name.as_str()) {
                bail!("prefab {:?} is listed twice", p.name);
            }
            let l = p.lod;
            if !(0.0 < l[0] && l[0] <= l[1] && l[1] <= l[2] && l[2] <= DRAW_DISTANCE_M) {
                bail!(
                    "prefab {:?}: lod must be [full, box, impostor] with 0 < full <= box <= \
                     impostor <= {DRAW_DISTANCE_M} (the draw distance), got {l:?}",
                    p.name
                );
            }
            if p.lod_model.is_some() {
                if p.pivot != PivotSetting::Origin {
                    bail!("prefab {:?}: lod_model needs pivot = \"origin\"", p.name);
                }
                if p.box_lod == Some(false) {
                    bail!("prefab {:?}: lod_model and box_lod = false exclude each other", p.name);
                }
            }
        }
        if !self.prefabs.iter().any(|p| p.name == self.player.prefab) {
            bail!("player.prefab {:?} is not in the prefab list", self.player.prefab);
        }
        if self.prefabs.len() > usize::from(u16::MAX) {
            bail!("too many prefabs");
        }
        if self.grounds.is_empty() {
            bail!("at least one [[ground]] is needed (ground 0 is the default of empty cells)");
        }
        let mut seen = std::collections::HashSet::new();
        for g in &self.grounds {
            if !seen.insert(g.name.as_str()) {
                bail!("ground {:?} is listed twice", g.name);
            }
            if g.texture.is_some() == g.color.is_some() {
                bail!("ground {:?}: set exactly one of `texture` or `color`", g.name);
            }
        }
        if self.grounds.len() > 256 {
            bail!("too many grounds (max 256)");
        }
        Ok(())
    }
}
