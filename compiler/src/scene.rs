//! `scenes/<name>.scene.json` → [`IrMap`] (cells grouped in chunks, plus object instances),
//! the environment and the spawns (`docs/formats.md` §4).
//!
//! Version 1 of this compiler reads flat cells only: an entry of `heights` is one number, or
//! four equal corners. The `flags` bits are:
//! * [`SCENE_FLAG_NO_DRAW`] (1): the cell top is not drawn (`E_CELL_NO_FLOOR`);
//! * [`SCENE_FLAG_SOLID`] (2) and [`SCENE_FLAG_STAIR`] (4): **temporary**, the grid
//!   collisions of today (`E_CELL_SOLID`, `E_CELL_STAIR`), until object volumes and sloped
//!   terrain replace them (docs/formats.md §10, steps 3 and 4).
//!
//! Instance `props` are accepted only empty (they come with the zones, step 4).

use std::collections::{BTreeMap, HashMap, HashSet};
use std::path::Path;

use anyhow::{Context, Result, bail};
use serde::Deserialize;

use crate::ir::{
    CELL_SIZE_M, CHUNK_CELLS, CHUNK_SIZE_M, DRAW_DISTANCE_M, HEIGHT_STEP_M, IrCell, IrChunk,
    IrInstance, IrMap, m_to_8_8, rotate_y, to_fx,
};
use crate::project::{check_header, check_name, degrees_to_angle};

/// `format` value of a scene file.
pub const SCENE_FORMAT: &str = "tinyengine.scene";

/// Scene `flags` bit: do not draw the cell top (an object covers it).
pub const SCENE_FLAG_NO_DRAW: u8 = 1;
/// Scene `flags` bit, temporary: the cell is a wall for the grid collisions.
pub const SCENE_FLAG_SOLID: u8 = 2;
/// Scene `flags` bit, temporary: the cell is a stair step for the grid collisions.
pub const SCENE_FLAG_STAIR: u8 = 4;

/// `E_CELL_*` bits of `src/e_assets.h`.
const E_CELL_SOLID: u8 = 0x01;
const E_CELL_STAIR: u8 = 0x02;
const E_CELL_NO_FLOOR: u8 = 0x04;

/// Most chunks of one scene (docs/formats.md §4.1).
pub const MAX_CHUNKS: usize = 1023;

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
    pub terrain: Terrain,
    #[serde(default)]
    pub spawns: BTreeMap<String, Spawn>,
    #[serde(default)]
    pub instances: Vec<Instance>,
}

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

#[derive(Debug, Clone, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Terrain {
    /// Project material names; `ground` indexes this list.
    pub materials: Vec<String>,
    /// One entry per cell, row-major from the north-west corner.
    pub ground: Vec<usize>,
    /// One entry per cell: a height in 0.25 m steps, or `[nw, ne, sw, se]`.
    pub heights: Vec<serde_json::Value>,
    /// One entry per cell: `SCENE_FLAG_*` bits. Default: all 0.
    #[serde(default)]
    pub flags: Option<Vec<u8>>,
}

#[derive(Debug, Clone, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Spawn {
    /// `[x, z]` (on the ground of the cell) or `[x, y, z]`, metres.
    pub pos: Vec<f64>,
    /// Degrees, counter-clockwise seen from above, 0 = north.
    #[serde(default)]
    pub yaw: f64,
}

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
    /// Not in this version yet (docs/formats.md §10, step 4): must be empty.
    #[serde(default)]
    pub props: serde_json::Map<String, serde_json::Value>,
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
    pub fn load(path: &Path) -> Result<Self> {
        let s: Scene = crate::project::read_json(path)?;
        s.validate().with_context(|| format!("invalid scene {}", path.display()))?;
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
        if t.materials.is_empty() || t.materials.len() > 256 {
            bail!("terrain.materials must list 1 to 256 materials");
        }
        let n = w * h;
        for (what, len) in [
            ("ground", t.ground.len()),
            ("heights", t.heights.len()),
            ("flags", t.flags.as_ref().map_or(n, Vec::len)),
        ] {
            if len != n {
                bail!("terrain.{what} has {len} entries, expected {w} x {h} = {n}");
            }
        }
        for (name, s) in &self.spawns {
            check_name(name).with_context(|| format!("spawn {name:?}"))?;
            if s.pos.len() != 2 && s.pos.len() != 3 {
                bail!("spawn {name:?}: pos must be [x, z] or [x, y, z]");
            }
        }
        let mut ids = HashSet::new();
        for i in &self.instances {
            check_name(&i.id).with_context(|| format!("instance id {:?}", i.id))?;
            if !ids.insert(i.id.as_str()) {
                bail!("two instances have the id {:?}", i.id);
            }
            if !i.props.is_empty() {
                bail!(
                    "instance {:?}: \"props\" are not implemented yet (docs/formats.md §10, \
                     step 4)",
                    i.id
                );
            }
        }
        Ok(())
    }
}

#[derive(Debug, Clone, Copy)]
pub struct Sphere {
    pub center: [f64; 3],
    pub radius: f64,
}

/// What the scene loader needs to know about the rest of the game.
pub struct MapContext<'a> {
    pub prefab_index: &'a HashMap<String, u16>,
    /// Bounding sphere of each prefab, indexed like the prefabs.
    pub prefab_spheres: &'a [Sphere],
    /// Library material index of each `terrain.materials` entry.
    pub ground_materials: &'a [u8],
}

/// One cell's height: a number, or four equal corners (the only slopes of version 1 are
/// stair cells).
fn flat_height(v: &serde_json::Value) -> Result<u8> {
    let one = |v: &serde_json::Value| -> Result<u8> {
        v.as_u64()
            .filter(|&h| h <= 255)
            .map(|h| h as u8)
            .with_context(|| format!("height {v} is not an integer in 0..=255 (0.25 m steps)"))
    };
    match v {
        serde_json::Value::Array(c) if c.len() == 4 => {
            let c: Vec<u8> = c.iter().map(one).collect::<Result<_>>()?;
            if c.iter().any(|&h| h != c[0]) {
                bail!(
                    "corner heights {c:?} differ; sloped cells are not implemented yet \
                     (docs/formats.md §10, step 3)"
                );
            }
            Ok(c[0])
        }
        serde_json::Value::Array(_) => bail!("corner heights must be [nw, ne, sw, se]"),
        _ => one(v),
    }
}

/// Scene `flags` → `E_CELL_*` bits.
fn cell_flags(f: u8) -> Result<u8> {
    if f & !(SCENE_FLAG_NO_DRAW | SCENE_FLAG_SOLID | SCENE_FLAG_STAIR) != 0 {
        bail!("flags {f}: only 1 (do not draw), 2 (solid) and 4 (stair) exist");
    }
    let bit = |b: u8, e: u8| if f & b != 0 { e } else { 0 };
    Ok(bit(SCENE_FLAG_NO_DRAW, E_CELL_NO_FLOOR)
        | bit(SCENE_FLAG_SOLID, E_CELL_SOLID)
        | bit(SCENE_FLAG_STAIR, E_CELL_STAIR))
}

/// Builds the chunks of a scene.
pub fn build_map(scene: &Scene, ctx: &MapContext) -> Result<IrMap> {
    let [w, h] = scene.size;
    let t = &scene.terrain;
    let mut cells = Vec::with_capacity(w * h);
    for i in 0..w * h {
        let (x, z) = (i % w, i / w);
        let cell = (|| -> Result<IrCell> {
            let g = t.ground[i];
            let material = *ctx.ground_materials.get(g).with_context(|| {
                format!("ground {g}: terrain.materials has {} entries", t.materials.len())
            })?;
            let flags = cell_flags(t.flags.as_ref().map_or(0, |f| f[i]))?;
            Ok(IrCell { height: flat_height(&t.heights[i])?, ground: material, flags })
        })()
        .with_context(|| format!("terrain cell ({x}, {z})"))?;
        cells.push(cell);
    }

    let (cw, ch) = (w / CHUNK_CELLS, h / CHUNK_CELLS);
    let mut chunks = vec![IrChunk::default(); cw * ch];
    for (ci, chunk) in chunks.iter_mut().enumerate() {
        let (cx, cz) = (ci % cw, ci / cw);
        chunk.cells = (0..CHUNK_CELLS * CHUNK_CELLS)
            .map(|k| {
                let (lx, lz) = (k % CHUNK_CELLS, k / CHUNK_CELLS);
                cells[(cz * CHUNK_CELLS + lz) * w + cx * CHUNK_CELLS + lx]
            })
            .collect();
    }

    let chunk_m = CHUNK_SIZE_M;
    for inst in &scene.instances {
        let r = (|| -> Result<(usize, IrInstance)> {
            let pi = *ctx.prefab_index.get(&inst.object).with_context(|| {
                let mut known: Vec<_> = ctx.prefab_index.keys().cloned().collect();
                known.sort();
                format!("unknown object {:?} (known: {})", inst.object, known.join(", "))
            })?;
            let [wx, y, wz] = inst.pos;
            if wx < 0.0 || wz < 0.0 || wx >= cw as f64 * chunk_m || wz >= ch as f64 * chunk_m {
                bail!("position ({wx:.2}, {wz:.2}) m is outside the scene");
            }
            let (cx, cz) = ((wx / chunk_m).floor() as usize, (wz / chunk_m).floor() as usize);
            let lx = m_to_8_8(wx - cx as f64 * chunk_m).unwrap();
            let lz = m_to_8_8(wz - cz as f64 * chunk_m).unwrap();
            let y = m_to_8_8(y).with_context(|| format!("y = {y} m is out of range"))?;
            let yaw = degrees_to_angle(inst.yaw);
            Ok((cz * cw + cx, IrInstance { prefab: pi, x: lx, y, z: lz, yaw }))
        })()
        .with_context(|| format!("instance {:?}", inst.id))?;
        chunks[r.0].instances.push(r.1);
    }

    for chunk in &mut chunks {
        if chunk.instances.len() > usize::from(u16::MAX) {
            bail!("a chunk has more than 65535 instances");
        }
        chunk_bounds(chunk, ctx.prefab_spheres);
    }

    Ok(IrMap { src_width: w as u32, src_height: h as u32, cw: cw as u16, ch: ch as u16, chunks })
}

/// The spawn `name` as a 16.16 position and an `e_angle`; a 2D position stands on its cell.
pub fn spawn(scene: &Scene, map: &IrMap, name: &str) -> Result<([i32; 3], u16)> {
    let s = scene.spawns.get(name).with_context(|| {
        let known: Vec<&str> = scene.spawns.keys().map(String::as_str).collect();
        format!("spawn {name:?} is not in the scene (spawns: {})", known.join(", "))
    })?;
    let (x, z) = (s.pos[0], s.pos[s.pos.len() - 1]);
    let (cx, cz) = ((x / CELL_SIZE_M).floor() as i64, (z / CELL_SIZE_M).floor() as i64);
    let cell = map
        .cell(cx, cz)
        .with_context(|| format!("spawn {name:?} ({x}, {z}) m is outside the scene"))?;
    let y = if s.pos.len() == 3 { s.pos[1] } else { f64::from(cell.height) * HEIGHT_STEP_M };
    Ok(([to_fx(x), to_fx(y), to_fx(z)], degrees_to_angle(s.yaw)))
}

/// Bounding box of the cells (the whole chunk footprint, from the lowest to the highest cell
/// top) and of the instances' bounding spheres, in chunk space (8.8 m, rounded outward).
fn chunk_bounds(chunk: &mut IrChunk, spheres: &[Sphere]) {
    let mut lo = [0.0, f64::INFINITY, 0.0];
    let mut hi = [CHUNK_SIZE_M, f64::NEG_INFINITY, CHUNK_SIZE_M];
    for c in &chunk.cells {
        let y = f64::from(c.height) * HEIGHT_STEP_M;
        lo[1] = lo[1].min(y);
        hi[1] = hi[1].max(y);
    }
    for i in &chunk.instances {
        let s = spheres[usize::from(i.prefab)];
        let (rx, rz) = rotate_y(s.center[0], s.center[2], i.yaw);
        let c = [
            f64::from(i.x) / 256.0 + rx,
            f64::from(i.y) / 256.0 + s.center[1],
            f64::from(i.z) / 256.0 + rz,
        ];
        for k in 0..3 {
            lo[k] = lo[k].min(c[k] - s.radius);
            hi[k] = hi[k].max(c[k] + s.radius);
        }
    }
    let q = |v: f64| (v * 256.0).clamp(f64::from(i16::MIN), f64::from(i16::MAX));
    chunk.bmin = lo.map(|v| q(v).floor() as i16);
    chunk.bmax = hi.map(|v| q(v).ceil() as i16);
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    /// Material i of the terrain is library material 10 + i.
    const GROUND_MATERIALS: [u8; 4] = [10, 11, 12, 13];

    /// A `w` x `h` scene: ground = x % 4, height 1 in column 0, flags 3 on cell (1, 0), plus
    /// `extra` merged at the top level.
    fn scene(w: usize, h: usize, extra: serde_json::Value) -> serde_json::Value {
        let n = w * h;
        let mut s = json!({
            "format": "tinyengine.scene", "version": 1,
            "size": [w, h],
            "terrain": {
                "materials": ["road", "sidewalk", "grass", "concrete"],
                "ground": (0..n).map(|i| (i % w) % 4).collect::<Vec<_>>(),
                "heights": (0..n).map(|i| if i % w == 0 { json!(1) } else { json!(0) })
                    .collect::<Vec<_>>(),
                "flags": (0..n).map(|i| if i == 1 { 3 } else { 0 }).collect::<Vec<_>>(),
            },
            "spawns": { "start": { "pos": [3.0, 5.0], "yaw": 90 } },
        });
        for (k, v) in extra.as_object().unwrap() {
            s[k] = v.clone();
        }
        s
    }

    fn build(v: serde_json::Value) -> Result<(Scene, IrMap)> {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("t.scene.json");
        std::fs::write(&path, v.to_string()).unwrap();
        let s = Scene::load(&path)?;
        let index: HashMap<String, u16> =
            [("box".to_string(), 0u16), ("tower".to_string(), 1)].into();
        let spheres = [
            Sphere { center: [0.0, 1.0, 0.0], radius: 1.5 },
            Sphere { center: [2.0, 8.0, 0.0], radius: 9.0 },
        ];
        let ctx = MapContext {
            prefab_index: &index,
            prefab_spheres: &spheres,
            ground_materials: &GROUND_MATERIALS,
        };
        let m = build_map(&s, &ctx)?;
        Ok((s, m))
    }

    fn err(v: serde_json::Value) -> String {
        format!("{:#}", build(v).unwrap_err())
    }

    #[test]
    fn cells_are_split_into_chunks() {
        let (s, m) = build(scene(32, 16, json!({}))).unwrap();
        assert_eq!((m.cw, m.ch), (2, 1));
        // Ground 0 → material 10; flags 3 = no draw | solid.
        assert_eq!(m.cell(0, 0).unwrap(), IrCell { height: 1, ground: 10, flags: 0 });
        assert_eq!(m.cell(1, 0).unwrap(), IrCell { height: 0, ground: 11, flags: 0x05 });
        // Cell (17, 3) is in chunk 1 at local (1, 3), ground 17 % 4 = 1.
        assert_eq!(m.chunks[1].cells[3 * CHUNK_CELLS + 1].ground, 11);
        assert_eq!(m.cell(16, 2).unwrap().height, 0);
        // Bounding boxes cover the chunk footprint and the cell heights (1 step = 64).
        assert_eq!(m.chunks[0].bmin, [0, 0, 0]);
        assert_eq!(m.chunks[0].bmax, [8192, 64, 8192]);
        assert!(m.cell(32, 0).is_none());
        // The 2D spawn stands on its cell (1, 2): height 0; yaw 90 = a quarter turn left.
        assert_eq!(spawn(&s, &m, "start").unwrap(), ([3 << 16, 0, 5 << 16], 0x4000));
        assert!(spawn(&s, &m, "nope").is_err());
    }

    #[test]
    fn flags_map_to_the_cell_bits() {
        assert_eq!(cell_flags(0).unwrap(), 0);
        assert_eq!(cell_flags(1).unwrap(), E_CELL_NO_FLOOR);
        assert_eq!(cell_flags(2).unwrap(), E_CELL_SOLID);
        assert_eq!(cell_flags(4).unwrap(), E_CELL_STAIR);
        assert_eq!(cell_flags(7).unwrap(), 0x07);
        assert!(cell_flags(8).is_err());
    }

    #[test]
    fn instances_go_to_their_chunk_in_local_coordinates() {
        let inst = json!({ "instances": [
            { "id": "a", "object": "box", "pos": [10.0, 0.0, 6.0], "yaw": 90 },
            { "id": "b", "object": "tower", "pos": [36.0, 0.5, 4.0] },
            { "id": "c", "object": "box", "pos": [2.0, 0.0, 2.0], "yaw": -180 },
        ]});
        let (_, m) = build(scene(32, 16, inst)).unwrap();
        let c0 = &m.chunks[0].instances;
        let c1 = &m.chunks[1].instances;
        assert_eq!((c0.len(), c1.len()), (2, 1));
        assert_eq!(c0[0], IrInstance { prefab: 0, x: 10 * 256, y: 0, z: 6 * 256, yaw: 0x4000 });
        assert_eq!(c1[0], IrInstance { prefab: 1, x: 4 * 256, y: 128, z: 4 * 256, yaw: 0 });
        assert_eq!(c0[1].yaw, 0x8000);
        // Chunk 1 box: the tower sphere is centred at (4+2, 0.5+8, 4) with radius 9.
        assert_eq!(m.chunks[1].bmin, [-3 * 256, -128, -5 * 256]);
        assert_eq!(m.chunks[1].bmax, [8192, (17.5 * 256.0) as i16, 8192]);
    }

    #[test]
    fn rotated_sphere_centres_follow_the_yaw() {
        // A quarter turn counter-clockwise from above takes +X to -Z.
        let (x, z) = rotate_y(1.0, 0.0, 0x4000);
        assert!(x.abs() < 1e-9 && (z + 1.0).abs() < 1e-9);
        let mut chunk = IrChunk {
            cells: vec![IrCell::default(); 256],
            instances: vec![IrInstance { prefab: 0, x: 2560, y: 0, z: 2560, yaw: 0x4000 }],
            ..Default::default()
        };
        chunk_bounds(&mut chunk, &[Sphere { center: [20.0, 0.0, 0.0], radius: 1.0 }]);
        // Centre (10, 0, 10) + rotated (0, 0, -20) = (10, 0, -10).
        assert_eq!(chunk.bmin[2], -11 * 256);
        assert_eq!(chunk.bmax[2], 8192);
    }

    #[test]
    fn heights_take_flat_corners_only() {
        let mut s = scene(16, 16, json!({}));
        s["terrain"]["heights"][5] = json!([3, 3, 3, 3]);
        let (_, m) = build(s.clone()).unwrap();
        assert_eq!(m.cell(5, 0).unwrap().height, 3);
        s["terrain"]["heights"][5] = json!([3, 3, 4, 4]);
        assert!(err(s.clone()).contains("sloped cells are not implemented yet"));
        s["terrain"]["heights"][5] = json!(300);
        assert!(err(s).contains("cell (5, 0)"));
    }

    #[test]
    fn errors_are_clear() {
        let bad = json!({ "instances": [{ "id": "bad", "object": "nope", "pos": [1, 0, 1] }] });
        let e = err(scene(16, 16, bad));
        assert!(e.contains("instance \"bad\"") && e.contains("unknown object \"nope\""), "{e}");
        let dup = json!({ "instances": [
            { "id": "a", "object": "box", "pos": [1, 0, 1] },
            { "id": "a", "object": "box", "pos": [2, 0, 1] },
        ]});
        assert!(err(scene(16, 16, dup)).contains("two instances have the id \"a\""));
        assert!(err(scene(20, 16, json!({}))).contains("multiple of 16"));
        let mut s = scene(16, 16, json!({}));
        s["terrain"]["flags"][2] = json!(8);
        assert!(err(s).contains("cell (2, 0)"));
        let mut s = scene(16, 16, json!({}));
        s["terrain"]["ground"].as_array_mut().unwrap().pop();
        assert!(err(s).contains("terrain.ground has 255 entries"));
        assert!(err(scene(16, 16, json!({ "colour": 1 }))).contains("unknown field"));
        let p = json!({ "instances": [{ "id": "a", "object": "box", "pos": [1, 0, 1],
                                         "props": { "price": 2 } }] });
        assert!(err(scene(16, 16, p)).contains("not implemented yet"));
        let fog = json!({ "environment": { "fog": { "start": 20, "end": 10 } } });
        assert!(err(scene(16, 16, fog)).contains("fog"));
    }
}
