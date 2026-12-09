//! `scenes/<name>.scene.json`: one world, with its environment, terrain, spawns and placed
//! objects (`docs/formats.md` §4). The terrain grids next to it are [`TerrainGrids`].

use std::collections::{BTreeMap, HashSet};
use std::path::Path;

use anyhow::{Context, Result, bail};
use serde::{Deserialize, Serialize};
use serde_json::Value;

use super::file::{check_header, check_name, check_version, read_json};
use super::terrain::TerrainGrids;
use super::traffic::Traffic;
use super::volume::{Volume, VolumeDef};
use crate::{CHUNK_CELLS, DRAW_DISTANCE_M};

/// `format` value of a scene file.
pub const SCENE_FORMAT: &str = "quart16.scene";

/// File name suffix of a scene.
pub const SCENE_SUFFIX: &str = ".scene.json";

/// Version of the scene format.
pub const SCENE_VERSION: u32 = 5;

/// `format` value and file name suffix (after `<scene>.<name>`) of a loadgroup file.
pub const GROUP_FORMAT: &str = "quart16.group";
pub const GROUP_SUFFIX: &str = ".group.json";

/// Most chunks of one scene (docs/formats.md §4.1).
pub const MAX_CHUNKS: usize = 1023;

/// Most entries of `terrain.materials` (the ground grid holds bytes).
const MAX_TERRAIN_MATERIALS: usize = 256;

/// A scene file as written: read, edited and written back without loss.
#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct SceneFile {
    pub format: String,
    pub version: u32,
    /// `[width, depth]` in cells, each a multiple of 16.
    pub size: [usize; 2],
    /// Where the positions of the scene's files are measured from (default: the corner).
    #[serde(default, skip_serializing_if = "Origin::is_corner")]
    pub origin: Origin,
    /// Compute the per-chunk potentially visible sets (default true).
    #[serde(default = "default_true")]
    pub pvs: bool,
    #[serde(default)]
    pub environment: Environment,
    /// What happens when the game starts here.
    #[serde(default, skip_serializing_if = "SceneStart::is_default")]
    pub start: SceneStart,
    /// The follow camera in this scene (a small interior wants it closer).
    #[serde(skip_serializing_if = "Option::is_none")]
    pub camera: Option<Camera>,
    pub terrain: Terrain,
    /// Where the player can appear, by name; at least one.
    #[serde(default, skip_serializing_if = "BTreeMap::is_empty")]
    pub spawns: BTreeMap<String, Spawn>,
    /// In the order of the file, with or without an object.
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub entities: Vec<Instance>,
}

impl SceneFile {
    /// Reads a scene file alone. [`Scene::load`] also checks it.
    pub fn read(path: &Path) -> Result<Self> {
        let s: Self = read_json(path)?;
        check_version(&s.format, s.version, SCENE_FORMAT, SCENE_VERSION)
            .with_context(|| format!("invalid scene {}", path.display()))?;
        Ok(s)
    }

    /// See [`Origin::offset`].
    pub fn offset(&self) -> [f64; 2] {
        self.origin.offset(self.size)
    }
}

/// Where the positions written in the files of a scene (its spawns and entities, its
/// loadgroups, its cutscenes) are measured from. The terrain grids always start at the
/// north-west corner; the engine always measures from there.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq, Deserialize, Serialize)]
#[serde(rename_all = "lowercase")]
pub enum Origin {
    /// The north-west corner of the map: positions go from 0 to the size.
    #[default]
    Corner,
    /// The middle of the map: positions go from minus half the size to plus half.
    Center,
}

impl Origin {
    pub fn is_corner(&self) -> bool {
        *self == Origin::Corner
    }

    /// Where the `(0, 0)` of the files is, measured from the north-west corner, `[x, z]` in
    /// metres: what the compiler adds to a position of the files. A map of `size` cells is
    /// `2 * size` metres, so the centre is `size` metres from the corner.
    pub fn offset(self, size: [usize; 2]) -> [f64; 2] {
        match self {
            Origin::Corner => [0.0; 2],
            Origin::Center => size.map(|n| n as f64 * crate::terrain::CELL_M / 2.0),
        }
    }
}

/// A scene as the compiler uses it: the scene file, its loadgroups and its terrain grids. The
/// fields of the file have the same meaning as in [`SceneFile`].
#[derive(Debug, Clone)]
pub struct Scene {
    pub size: [usize; 2],
    /// Positions here are measured from the corner, whatever the file's origin: the loader
    /// moved them by [`Origin::offset`].
    pub origin: Origin,
    pub pvs: bool,
    pub environment: Environment,
    pub start: SceneStart,
    pub camera: Option<Camera>,
    pub terrain: Terrain,
    pub spawns: BTreeMap<String, Spawn>,
    /// The entities that have an object, those of the loadgroups last.
    pub instances: Vec<Instance>,
    /// The entities without an object.
    pub points: Vec<Instance>,
    /// The loadgroups, alphabetical.
    pub groups: Vec<Group>,
    pub grids: TerrainGrids,
    /// Where the cars drive.
    pub traffic: Traffic,
}

/// The follow camera of a scene.
#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct Camera {
    /// Distance behind the player, metres (the game's default is 4.5).
    pub distance: f64,
}

/// What a scene has to say of a game that starts in it.
#[derive(Debug, Clone, Default, PartialEq, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct SceneStart {
    /// The default spawn of the scene (default: `start`, else the first one).
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub spawn: Option<String>,
    /// The gamestates started when the game starts here, with the global ones.
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub gamestates: Vec<String>,
}

impl SceneStart {
    fn is_default(&self) -> bool {
        *self == Self::default()
    }
}

/// The light of a scene.
#[derive(Debug, Clone, PartialEq, Deserialize, Serialize)]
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

impl Sun {
    pub fn check(&self) -> Result<()> {
        if !(0.0..=1.0).contains(&self.ambient) {
            bail!("sun.ambient must be in 0..=1, got {}", self.ambient);
        }
        let d = self.direction;
        if (d[0] * d[0] + d[1] * d[1] + d[2] * d[2]).sqrt() < 1e-6 {
            bail!("sun.direction must not be zero");
        }
        Ok(())
    }
}

/// The sky, the fog and the light of a scene.
#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct Environment {
    /// Sky colour `#rrggbb`: band clear colour and default fog colour.
    #[serde(default = "default_sky")]
    pub sky: String,
    #[serde(default)]
    pub fog: Fog,
    #[serde(default)]
    pub sun: Sun,
}

impl Default for Environment {
    fn default() -> Self {
        Self { sky: default_sky(), fog: Fog::default(), sun: Sun::default() }
    }
}

/// Distance fog. Faces blend from their own colour at view depth `start` to `color` at `end`,
/// in `E_FOG_LEVELS` steps (the shade LUT). Depths are metres along the view direction.
#[derive(Debug, Clone, Deserialize, Serialize)]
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
    #[serde(default, skip_serializing_if = "Option::is_none")]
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
#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct Terrain {
    /// Project material names; the ground grid indexes this list.
    pub materials: Vec<String>,
}

/// A place where the player can appear.
#[derive(Debug, Clone, PartialEq, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct Spawn {
    /// `[x, z]` (on the ground of the cell) or `[x, y, z]`, metres.
    pub pos: Vec<f64>,
    /// Degrees, counter-clockwise seen from above, 0 = north.
    #[serde(default, skip_serializing_if = "crate::file::is_zero")]
    pub yaw: f64,
}

/// A loadgroup file as written, `<scene>.<name>.group.json`.
#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct GroupFile {
    pub format: String,
    pub version: u32,
    #[serde(default, skip_serializing_if = "crate::file::is_false")]
    pub start_loaded: bool,
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub entities: Vec<Instance>,
}

impl GroupFile {
    /// Reads a loadgroup file alone.
    pub fn read(path: &Path) -> Result<Self> {
        let g: Self = read_json(path)?;
        check_header(&g.format, g.version, GROUP_FORMAT)
            .with_context(|| format!("loadgroup {}", path.display()))?;
        Ok(g)
    }
}

/// A loadgroup of a loaded scene; its entities are in the scene.
#[derive(Debug, Clone)]
pub struct Group {
    pub name: String,
    pub start_loaded: bool,
}

/// A message an entity sends when one of its outputs fires.
#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct Output {
    pub on: String,
    pub target: String,
    pub input: String,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub param: Option<Value>,
    /// Seconds.
    #[serde(default, skip_serializing_if = "crate::file::is_zero")]
    pub delay: f64,
    #[serde(default, skip_serializing_if = "crate::file::is_false")]
    pub once: bool,
}

/// The zone of an entity without an object: a prism around its position.
#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct Zone {
    pub base: Vec<[f64; 2]>,
    pub bottom: f64,
    pub top: f64,
}

impl Zone {
    /// The zone as a volume around the origin.
    pub fn volume(&self) -> Result<Volume> {
        VolumeDef {
            role: "zone".into(),
            tag: Some("entity".into()),
            base: self.base.clone(),
            bottom: self.bottom.into(),
            top: self.top.into(),
            material: None,
            uv_scale: None,
        }
        .check()
    }
}

/// An entity: an object placed in a scene, or a point of logic without one.
#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct Instance {
    /// Unique in the scene and stable.
    pub id: String,
    /// What the messages are addressed to (default: the id); several entities may share it.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub name: Option<String>,
    /// Its class; none is `prop_static`, scenery without state.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub class: Option<String>,
    /// Object file name without `.object.json`; empty without an object.
    #[serde(default, skip_serializing_if = "String::is_empty")]
    pub object: String,
    /// The object's origin, absolute metres.
    #[serde(default = "no_pos", skip_serializing_if = "has_no_pos")]
    pub pos: [f64; 3],
    /// Degrees, counter-clockwise seen from above.
    #[serde(default, skip_serializing_if = "crate::file::is_zero")]
    pub yaw: f64,
    /// Tilt in degrees: R = Ry(yaw) Rx(pitch) Rz(roll), right-handed (pitch > 0 raises the
    /// object's -Z front, roll > 0 its +X side). An object with blocking volumes or zones
    /// cannot be tilted (they are upright prisms).
    #[serde(default, skip_serializing_if = "crate::file::is_zero")]
    pub pitch: f64,
    #[serde(default, skip_serializing_if = "crate::file::is_zero")]
    pub roll: f64,
    /// Without an object only.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub zone: Option<Zone>,
    /// The values of its class's keys.
    #[serde(default, skip_serializing_if = "serde_json::Map::is_empty")]
    pub keys: serde_json::Map<String, Value>,
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub outputs: Vec<Output>,
    #[serde(default, skip_serializing_if = "crate::file::is_false")]
    pub disabled: bool,
    /// Starts again whenever its scene is entered.
    #[serde(default, skip_serializing_if = "crate::file::is_false")]
    pub reset: bool,
    /// Values the game's code reads, by key: see [`PropValue`].
    #[serde(default, skip_serializing_if = "serde_json::Map::is_empty")]
    pub props: serde_json::Map<String, Value>,
    /// Index into [`Scene::groups`].
    #[serde(skip)]
    pub group: Option<usize>,
    /// 1 + its entity index, 0 for scenery (see [`super::assign_entities`]).
    #[serde(skip)]
    pub entity: u16,
}

impl Instance {
    /// Scenery: no class, or `prop_static`.
    pub fn is_static(&self) -> bool {
        self.class.as_deref().is_none_or(|c| c == "prop_static")
    }
    /// It has a state: a class, or a loadgroup.
    pub fn is_live(&self) -> bool {
        !self.is_static() || self.group.is_some()
    }
    /// What the messages are addressed to.
    pub fn target_name(&self) -> &str {
        self.name.as_deref().unwrap_or(&self.id)
    }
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

/// The position of an entity that gives none: only one that is nowhere may.
/// Adds `[x, z]` to a position written `[x, z]` or `[x, y, z]`.
pub fn shift_xz(pos: &mut [f64], [x, z]: [f64; 2]) {
    if let (Some(first), Some(last)) = (pos.first().copied(), pos.last().copied())
        && pos.len() >= 2
    {
        let n = pos.len();
        (pos[0], pos[n - 1]) = (first + x, last + z);
    }
}

fn no_pos() -> [f64; 3] {
    [f64::NAN; 3]
}

fn default_true() -> bool {
    true
}
fn default_sky() -> String {
    "#8cb8e0".into()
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

/// No `pos` in the file: an entity without an object nor a zone.
fn has_no_pos(p: &[f64; 3]) -> bool {
    p.iter().any(|v| v.is_nan())
}

impl Scene {
    /// Loads and checks `<name>.scene.json`, and the terrain grids and traffic next to it.
    pub fn load(path: &Path) -> Result<Self> {
        let f = SceneFile::read(path)?;
        let mut s = Self {
            size: f.size,
            origin: f.origin,
            pvs: f.pvs,
            environment: f.environment,
            start: f.start,
            camera: f.camera,
            terrain: f.terrain,
            spawns: f.spawns,
            instances: f.entities,
            points: Vec::new(),
            groups: Vec::new(),
            grids: TerrainGrids::default(),
            traffic: Traffic::default(),
        };
        s.load_groups(path)?;
        s.measure_from_corner();
        s.validate().with_context(|| format!("invalid scene {}", path.display()))?;
        let (instances, points) =
            std::mem::take(&mut s.instances).into_iter().partition(|i| !i.object.is_empty());
        (s.instances, s.points) = (instances, points);
        let prefix = path.with_extension(""); // <name>.scene
        s.grids = TerrainGrids::load(&prefix, s.size[0], s.size[1])
            .with_context(|| format!("scene {}: terrain", path.display()))?;
        s.traffic = Traffic::load(&prefix)?;
        s.traffic
            .check(s.size)
            .with_context(|| format!("invalid traffic {}", Traffic::path(&prefix).display()))?;
        Ok(s)
    }

    /// Moves the positions of the file to the corner of the map (see [`Origin`]).
    fn measure_from_corner(&mut self) {
        let [x, z] = self.origin.offset(self.size);
        for s in self.spawns.values_mut() {
            shift_xz(&mut s.pos, [x, z]);
        }
        for i in &mut self.instances {
            (i.pos[0], i.pos[2]) = (i.pos[0] + x, i.pos[2] + z);
        }
    }

    /// Adds the entities of the scene's loadgroup files, group after group.
    fn load_groups(&mut self, path: &Path) -> Result<()> {
        let file = path.file_name().and_then(|f| f.to_str()).unwrap_or_default();
        let prefix = format!("{}.", file.trim_end_matches(SCENE_SUFFIX));
        let dir = path.parent().unwrap_or(Path::new("."));
        let mut found = Vec::new();
        for e in std::fs::read_dir(dir).with_context(|| format!("cannot read {}", dir.display()))? {
            let p = e?.path();
            let name = p
                .file_name()
                .and_then(|f| f.to_str())
                .and_then(|f| f.strip_prefix(&prefix)?.strip_suffix(GROUP_SUFFIX));
            if let Some(name) = name.map(str::to_string) {
                found.push((name, p));
            }
        }
        found.sort();
        for (name, p) in found {
            let err = || format!("loadgroup {}", p.display());
            check_name(&name).with_context(err)?;
            let g = GroupFile::read(&p)?;
            let index = self.groups.len();
            self.instances
                .extend(g.entities.into_iter().map(|i| Instance { group: Some(index), ..i }));
            self.groups.push(Group { name, start_loaded: g.start_loaded });
        }
        Ok(())
    }

    fn validate(&self) -> Result<()> {
        self.environment.sun.check()?;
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
                bail!("two entities have the id {:?}", i.id);
            }
            let err = || format!("entity {:?}", i.id);
            if let Some(n) = &i.name {
                check_name(n).with_context(err)?;
            }
            let placed = !i.object.is_empty() || i.zone.is_some();
            if placed && i.pos.iter().any(|v| v.is_nan()) {
                bail!("{}: it needs a `pos`", err());
            }
            if i.zone.is_some() && !i.object.is_empty() {
                bail!("{}: `zone` is for entities without an object", err());
            }
            if i.object.is_empty() && (i.is_static() || !i.props.is_empty()) {
                bail!("{}: without an object it needs a `class`, and no `props`", err());
            }
            if i.is_static()
                && (i.name.is_some()
                    || !i.outputs.is_empty()
                    || !i.keys.is_empty()
                    || i.disabled
                    || i.reset)
            {
                bail!(
                    "{}: scenery (prop_static) has no name, keys, outputs, disabled or reset; \
                     give it a class such as prop_dynamic",
                    err()
                );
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

#[cfg(test)]
mod tests {
    use serde_json::json;

    use super::*;
    use crate::write;

    /// The editor gives a place to the points of logic, which need none.
    #[test]
    fn a_point_of_logic_keeps_its_place_or_its_absence_of_place() {
        for pos in [None, Some([1.5, 0.0, 2.0])] {
            let mut v = json!({ "id": "relay", "class": "logic_relay" });
            if let Some(p) = pos {
                v["pos"] = json!(p);
            }
            let i: Instance = serde_json::from_value(v).unwrap();
            let back: Instance = serde_json::from_str(&write::to_text(&i).unwrap()).unwrap();
            assert_eq!(format!("{back:?}"), format!("{i:?}"));
            assert_eq!(has_no_pos(&back.pos), pos.is_none());
        }
    }

    /// A scene measured from its centre is moved to its corner, what it was before not at all.
    #[test]
    fn a_centred_scene_is_measured_from_its_corner_once_loaded() {
        assert_eq!(Origin::Center.offset([64, 32]), [64.0, 32.0]);
        assert_eq!(Origin::Corner.offset([64, 32]), [0.0, 0.0]);
        let mut f: SceneFile = serde_json::from_value(json!({
            "format": SCENE_FORMAT, "version": SCENE_VERSION, "size": [64, 32],
            "origin": "center", "terrain": { "materials": ["a"] },
            "spawns": { "start": { "pos": [-10.0, 4.0] }, "high": { "pos": [1.0, 2.0, 3.0] } },
            "entities": [{ "id": "box", "object": "box", "pos": [-64.0, 0.5, 31.0] }]
        }))
        .unwrap();
        let mut s = Scene {
            size: f.size,
            origin: f.origin,
            pvs: f.pvs,
            environment: f.environment.clone(),
            start: f.start.clone(),
            camera: None,
            terrain: f.terrain.clone(),
            spawns: std::mem::take(&mut f.spawns),
            instances: std::mem::take(&mut f.entities),
            points: Vec::new(),
            groups: Vec::new(),
            grids: TerrainGrids::default(),
            traffic: Traffic::default(),
        };
        s.measure_from_corner();
        assert_eq!(s.spawns["start"].pos, [54.0, 36.0]);
        assert_eq!(s.spawns["high"].pos, [65.0, 2.0, 35.0]);
        assert_eq!(s.instances[0].pos, [0.0, 0.5, 63.0]);
        // Written back, the default origin is left out.
        let corner = SceneFile { origin: Origin::Corner, ..f };
        assert!(!write::to_text(&corner).unwrap().contains("origin"));
    }
}
