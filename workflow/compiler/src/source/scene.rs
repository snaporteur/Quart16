//! `scenes/<name>.scene.json`: one world, with its environment, terrain, spawns and placed
//! objects (`docs/formats.md` §4). The terrain grids next to it are [`TerrainGrids`].

use std::collections::{BTreeMap, HashSet};
use std::path::Path;

use anyhow::{Context, Result, bail};
use serde::Deserialize;
use serde_json::Value;

use super::file::{check_header, check_name, read_json};
use super::terrain::TerrainGrids;
use crate::ir::{CHUNK_CELLS, DRAW_DISTANCE_M};

/// `format` value of a scene file.
pub const SCENE_FORMAT: &str = "tinyengine.scene";

/// File name suffix of a scene.
pub const SCENE_SUFFIX: &str = ".scene.json";

/// Most chunks of one scene (docs/formats.md §4.1).
pub const MAX_CHUNKS: usize = 1023;

/// Most entries of `terrain.materials` (the ground grid holds bytes).
const MAX_TERRAIN_MATERIALS: usize = 256;

/// The content of a scene file, with its terrain grids.
#[derive(Debug, Clone, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Scene {
    pub format: String,
    pub version: u32,
    /// `[width, depth]` in cells, each a multiple of 16.
    pub size: [usize; 2],
    /// Compute the per-chunk potentially visible sets (default true).
    #[serde(default = "default_true")]
    pub pvs: bool,
    /// Build the road graph from the cells of the material named `road` (default true; see
    /// `roads.rs`). A scene without road cells gets an empty graph either way.
    #[serde(default = "default_true")]
    pub roads: bool,
    #[serde(default)]
    pub environment: Environment,
    /// The follow camera in this scene (a small interior wants it closer).
    #[serde(default)]
    pub camera: Option<Camera>,
    pub terrain: Terrain,
    /// Where the player can appear, by name; at least one.
    #[serde(default)]
    pub spawns: BTreeMap<String, Spawn>,
    #[serde(default)]
    pub instances: Vec<Instance>,
    /// The terrain grids, read from the PGM files by [`Scene::load`].
    #[serde(skip)]
    pub grids: TerrainGrids,
}

/// The follow camera of a scene.
#[derive(Debug, Clone, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Camera {
    /// Distance behind the player, metres (the game's default is 4.5).
    pub distance: f64,
}

/// The sky and the fog of a scene.
#[derive(Debug, Clone, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Environment {
    /// Sky colour `#rrggbb`: band clear colour and default fog colour.
    #[serde(default = "default_sky")]
    pub sky: String,
    #[serde(default)]
    pub fog: Fog,
}

impl Default for Environment {
    fn default() -> Self {
        Self { sky: default_sky(), fog: Fog::default() }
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
    #[serde(default = "default_fog_end")]
    pub end: f64,
    /// Fog colour `#rrggbb` (default: the sky colour). Another colour gives a haze.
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

/// The ground of a scene.
#[derive(Debug, Clone, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Terrain {
    /// Project material names; the ground grid indexes this list.
    pub materials: Vec<String>,
}

/// A place where the player can appear.
#[derive(Debug, Clone, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Spawn {
    /// `[x, z]` (on the ground of the cell) or `[x, y, z]`, metres.
    pub pos: Vec<f64>,
    /// Degrees, counter-clockwise seen from above, 0 = north.
    #[serde(default)]
    pub yaw: f64,
}

/// An object placed in a scene.
#[derive(Debug, Clone, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Instance {
    /// Unique in the scene and stable.
    pub id: String,
    /// Object file name without `.object.json`.
    pub object: String,
    /// The object's origin, absolute metres.
    pub pos: [f64; 3],
    /// Degrees, counter-clockwise seen from above.
    #[serde(default)]
    pub yaw: f64,
    /// Tilt in degrees: R = Ry(yaw) Rx(pitch) Rz(roll), right-handed (pitch > 0 raises the
    /// object's -Z front, roll > 0 its +X side). An object with blocking volumes or zones
    /// cannot be tilted (they are upright prisms).
    #[serde(default)]
    pub pitch: f64,
    #[serde(default)]
    pub roll: f64,
    /// Values the game's code reads, by key: see [`PropValue`].
    #[serde(default)]
    pub props: serde_json::Map<String, Value>,
}

/// The value of an instance prop: a 32-bit integer, or a reference by name that the compiler
/// turns into an index.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum PropValue<'a> {
    Int(i32),
    /// `"text:<name>"`: a text of the project.
    Text(&'a str),
    /// `"scene:<name>"`: a compiled scene.
    Scene(&'a str),
    /// `"spawn:<name>"`: a spawn of the scene the same instance names, else of its own scene.
    Spawn(&'a str),
}

impl<'a> PropValue<'a> {
    /// The value written as `v`, or `None` when it is not a valid prop value.
    pub fn parse(v: &'a Value) -> Option<Self> {
        match v {
            Value::Number(n) => n.as_i64().and_then(|x| i32::try_from(x).ok()).map(Self::Int),
            Value::String(r) => r
                .strip_prefix("text:")
                .map(Self::Text)
                .or_else(|| r.strip_prefix("scene:").map(Self::Scene))
                .or_else(|| r.strip_prefix("spawn:").map(Self::Spawn)),
            _ => None,
        }
    }
}

fn default_true() -> bool {
    true
}
fn default_sky() -> String {
    "#8cb8e0".into()
}
fn default_fog_start() -> f64 {
    12.0
}
fn default_fog_end() -> f64 {
    DRAW_DISTANCE_M
}

impl Scene {
    /// Loads and checks `<name>.scene.json` and the terrain grids next to it.
    pub fn load(path: &Path) -> Result<Self> {
        let mut s: Scene = read_json(path)?;
        s.validate().with_context(|| format!("invalid scene {}", path.display()))?;
        let prefix = path.with_extension(""); // <name>.scene
        s.grids = TerrainGrids::load(&prefix, s.size[0], s.size[1])
            .with_context(|| format!("scene {}: terrain", path.display()))?;
        Ok(s)
    }

    fn validate(&self) -> Result<()> {
        check_header(&self.format, self.version, SCENE_FORMAT)?;
        let [w, h] = self.size;
        if w == 0 || h == 0 || w % CHUNK_CELLS != 0 || h % CHUNK_CELLS != 0 {
            bail!("size {w}x{h}: each side must be a positive multiple of {CHUNK_CELLS} cells");
        }
        if (w / CHUNK_CELLS) * (h / CHUNK_CELLS) > MAX_CHUNKS {
            bail!("size {w}x{h} is more than {MAX_CHUNKS} chunks");
        }
        let f = &self.environment.fog;
        if f.enabled && !(0.0 <= f.start && f.start < f.end && f.end <= DRAW_DISTANCE_M) {
            bail!(
                "fog: need 0 <= start < end <= {DRAW_DISTANCE_M} (the draw distance), got \
                 start {} and end {}",
                f.start,
                f.end
            );
        }
        let t = &self.terrain;
        if t.materials.is_empty() || t.materials.len() > MAX_TERRAIN_MATERIALS {
            bail!("terrain.materials must list 1 to {MAX_TERRAIN_MATERIALS} materials");
        }
        if let Some(c) = &self.camera
            && !(0.5..=20.0).contains(&c.distance)
        {
            bail!("camera.distance must be in 0.5..=20 m, got {}", c.distance);
        }
        if self.spawns.is_empty() {
            bail!("a scene needs at least one spawn");
        }
        for (name, s) in &self.spawns {
            check_name(name).with_context(|| format!("spawn {name:?}"))?;
            if s.pos.len() != 2 && s.pos.len() != 3 {
                bail!("spawn {name:?}: pos must be [x, z] or [x, y, z]");
            }
        }
        self.validate_instances()
    }

    fn validate_instances(&self) -> Result<()> {
        let mut ids = HashSet::new();
        for i in &self.instances {
            check_name(&i.id).with_context(|| format!("instance id {:?}", i.id))?;
            if !ids.insert(i.id.as_str()) {
                bail!("two instances have the id {:?}", i.id);
            }
            for (k, v) in &i.props {
                let ctx = || format!("instance {:?}: prop {k:?}", i.id);
                check_name(k).with_context(ctx)?;
                if PropValue::parse(v).is_none() {
                    bail!("{}: {v} is not a 32-bit integer", ctx());
                }
            }
        }
        Ok(())
    }
}
