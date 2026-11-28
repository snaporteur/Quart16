//! `scenes/<name>.scene.json` → [`IrMap`] (cells grouped in chunks, plus object instances),
//! the environment and the spawns (`docs/formats.md` §4).
//!
//! An entry of `heights` is one number (a flat cell) or four corners `[nw, ne, sw, se]`.
//! A cell whose corners differ is sloped: its `height` is the highest corner, its corners go
//! to the chunk's slope table (`IrChunk::slopes`, at most 256 per chunk) with the light of
//! its two triangles, and a triangle rising more than 45 degrees makes it `E_CELL_STEEP`.
//! The `flags` bits are:
//! * [`SCENE_FLAG_NO_DRAW`] (1): the cell top is not drawn (`E_CELL_NO_FLOOR`);
//! * [`SCENE_FLAG_SOLID`] (2): **temporary**, the grid collisions of today (`E_CELL_SOLID`),
//!   until object volumes replace them (docs/formats.md §10, step 4).
//!
//! Instance `props` are accepted only empty (they come with the zones, step 4).

use std::collections::{BTreeMap, HashMap, HashSet};
use std::path::Path;

use anyhow::{Context, Result, bail};
use serde::Deserialize;

use crate::ir::{
    CELL_NO_FLOOR, CELL_SIZE_M, CELL_SLOPED, CELL_SOLID, CELL_STEEP, CHUNK_CELLS, CHUNK_SIZE_M,
    DRAW_DISTANCE_M, HEIGHT_STEP_M, IrCell, IrChunk, IrInstance, IrMap, IrSlope, m_to_8_8,
    rotate_y, to_fx,
};
use crate::mesh::Lighting;
use crate::project::{check_header, check_name, degrees_to_angle};

/// `format` value of a scene file.
pub const SCENE_FORMAT: &str = "tinyengine.scene";

/// Scene `flags` bit: do not draw the cell top (an object covers it).
pub const SCENE_FLAG_NO_DRAW: u8 = 1;
/// Scene `flags` bit, temporary: the cell is a wall for the grid collisions.
pub const SCENE_FLAG_SOLID: u8 = 2;

/// Most sloped cells of one chunk (`e_cell.slope` is a byte).
pub const MAX_SLOPES_PER_CHUNK: usize = 256;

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
    /// The sun, for the light of sloped cells.
    pub light: &'a Lighting,
}

/// One cell's corner heights `[nw, ne, sw, se]`: a number is a flat cell.
fn corners(v: &serde_json::Value) -> Result<[u8; 4]> {
    let one = |v: &serde_json::Value| -> Result<u8> {
        v.as_u64()
            .filter(|&h| h <= 255)
            .map(|h| h as u8)
            .with_context(|| format!("height {v} is not an integer in 0..=255 (0.25 m steps)"))
    };
    match v {
        serde_json::Value::Array(c) if c.len() == 4 => {
            Ok([one(&c[0])?, one(&c[1])?, one(&c[2])?, one(&c[3])?])
        }
        serde_json::Value::Array(_) => bail!("corner heights must be [nw, ne, sw, se]"),
        _ => one(v).map(|h| [h; 4]),
    }
}

/// Slopes (dh/dx, dh/dz, metres per metre) of the triangles NW-NE-SE and NW-SE-SW.
pub fn triangle_slopes(h: [u8; 4]) -> [[f64; 2]; 2] {
    let k = HEIGHT_STEP_M / CELL_SIZE_M;
    let d = |a: u8, b: u8| (f64::from(a) - f64::from(b)) * k;
    let [nw, ne, sw, se] = h;
    [[d(ne, nw), d(se, ne)], [d(se, sw), d(sw, nw)]]
}

/// Surface height of corners `h` at (u, v) in [0, 1] across the cell, in metres
/// (e_assets.h: two triangles split along the NW-SE diagonal).
pub fn surface_at(h: [u8; 4], u: f64, v: f64) -> f64 {
    let f = |i: usize| f64::from(h[i]) * HEIGHT_STEP_M;
    let (nw, ne, sw, se) = (f(0), f(1), f(2), f(3));
    if u >= v { nw + (ne - nw) * u + (se - ne) * v } else { nw + (se - sw) * u + (sw - nw) * v }
}

/// The cell of corners `h`, with its slope entry when the corners differ.
fn slope_cell(h: [u8; 4], ground: u8, flags: u8, light: &Lighting) -> (IrCell, Option<IrSlope>) {
    let top = *h.iter().max().unwrap();
    if h.iter().all(|&c| c == h[0]) {
        return (IrCell { height: top, ground, flags, slope: 0 }, None);
    }
    let g = triangle_slopes(h);
    let light = g.map(|[gx, gz]| {
        let n = (gx * gx + gz * gz + 1.0).sqrt();
        light.face_light([-gx / n, 1.0 / n, -gz / n])
    });
    let steep = g.iter().any(|[gx, gz]| gx * gx + gz * gz > 1.0);
    let flags = flags | CELL_SLOPED | if steep { CELL_STEEP } else { 0 };
    (IrCell { height: top, ground, flags, slope: 0 }, Some(IrSlope { h, light }))
}

/// Scene `flags` → `E_CELL_*` bits.
fn cell_flags(f: u8) -> Result<u8> {
    if f & 4 != 0 {
        bail!(
            "flags {f}: 4 (stair) no longer exists; give the cell four corner heights \
             [nw, ne, sw, se] instead"
        );
    }
    if f & !(SCENE_FLAG_NO_DRAW | SCENE_FLAG_SOLID) != 0 {
        bail!("flags {f}: only 1 (do not draw) and 2 (solid) exist");
    }
    let bit = |b: u8, e: u8| if f & b != 0 { e } else { 0 };
    Ok(bit(SCENE_FLAG_NO_DRAW, CELL_NO_FLOOR) | bit(SCENE_FLAG_SOLID, CELL_SOLID))
}

/// Builds the chunks of a scene.
pub fn build_map(scene: &Scene, ctx: &MapContext) -> Result<IrMap> {
    let [w, h] = scene.size;
    let t = &scene.terrain;
    let mut cells = Vec::with_capacity(w * h);
    for i in 0..w * h {
        let (x, z) = (i % w, i / w);
        let cell = (|| -> Result<(IrCell, Option<IrSlope>)> {
            let g = t.ground[i];
            let material = *ctx.ground_materials.get(g).with_context(|| {
                format!("ground {g}: terrain.materials has {} entries", t.materials.len())
            })?;
            let flags = cell_flags(t.flags.as_ref().map_or(0, |f| f[i]))?;
            Ok(slope_cell(corners(&t.heights[i])?, material, flags, ctx.light))
        })()
        .with_context(|| format!("terrain cell ({x}, {z})"))?;
        cells.push(cell);
    }

    let (cw, ch) = (w / CHUNK_CELLS, h / CHUNK_CELLS);
    let mut chunks = vec![IrChunk::default(); cw * ch];
    for (ci, chunk) in chunks.iter_mut().enumerate() {
        let (cx, cz) = (ci % cw, ci / cw);
        for k in 0..CHUNK_CELLS * CHUNK_CELLS {
            let (lx, lz) = (k % CHUNK_CELLS, k / CHUNK_CELLS);
            let (mut cell, slope) = cells[(cz * CHUNK_CELLS + lz) * w + cx * CHUNK_CELLS + lx];
            if let Some(sl) = slope {
                if chunk.slopes.len() >= MAX_SLOPES_PER_CHUNK {
                    bail!("chunk ({cx}, {cz}) has more than {MAX_SLOPES_PER_CHUNK} sloped cells");
                }
                cell.slope = chunk.slopes.len() as u8;
                chunk.slopes.push(sl);
            }
            chunk.cells.push(cell);
        }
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

/// The spawn `name` as a 16.16 position and an `e_angle`; a 2D position stands on the
/// terrain surface.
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
    let ground = match map.slope(cx, cz) {
        Some(sl) => {
            let (u, v) = (x / CELL_SIZE_M - cx as f64, z / CELL_SIZE_M - cz as f64);
            surface_at(sl.h, u, v)
        }
        None => f64::from(cell.height) * HEIGHT_STEP_M,
    };
    let y = if s.pos.len() == 3 { s.pos[1] } else { ground };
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
        let light = Lighting::new([0.0, -1.0, 0.0], 0.25);
        let ctx = MapContext {
            prefab_index: &index,
            prefab_spheres: &spheres,
            ground_materials: &GROUND_MATERIALS,
            light: &light,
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
        assert_eq!(m.cell(0, 0).unwrap(), IrCell { height: 1, ground: 10, flags: 0, slope: 0 });
        assert_eq!(m.cell(1, 0).unwrap(), IrCell { height: 0, ground: 11, flags: 0x05, slope: 0 });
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
        assert_eq!(cell_flags(1).unwrap(), CELL_NO_FLOOR);
        assert_eq!(cell_flags(2).unwrap(), CELL_SOLID);
        assert_eq!(cell_flags(3).unwrap(), 0x05);
        assert!(format!("{:#}", cell_flags(4).unwrap_err()).contains("four corner heights"));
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
    fn corner_heights_make_sloped_cells() {
        let mut s = scene(32, 16, json!({}));
        s["terrain"]["heights"][5] = json!([3, 3, 3, 3]);
        // A ramp rising 1 m east, a steep cell (2.5 m over 2 m), and one in the next chunk.
        s["terrain"]["heights"][6] = json!([0, 4, 0, 4]);
        s["terrain"]["heights"][7] = json!([0, 10, 0, 10]);
        s["terrain"]["heights"][20] = json!([2, 2, 0, 0]);
        s["spawns"]["ramp"] = json!({ "pos": [13.0, 1.0] });
        let (sc, m) = build(s.clone()).unwrap();
        assert_eq!(m.cell(5, 0).unwrap(), IrCell { height: 3, ground: 11, flags: 0, slope: 0 });
        let ramp = m.cell(6, 0).unwrap();
        assert_eq!((ramp.height, ramp.flags, ramp.slope), (4, CELL_SLOPED, 0));
        let steep = m.cell(7, 0).unwrap();
        assert_eq!((steep.flags, steep.slope), (CELL_SLOPED | CELL_STEEP, 1));
        assert_eq!(m.chunks[0].slopes.len(), 2);
        assert_eq!(m.chunks[0].slopes[0].h, [0, 4, 0, 4]);
        // Light: a 26.6 degree slope facing west under a vertical sun, ambient 0.25.
        let n_y = 1.0 / (1.0f64 + 0.25).sqrt();
        let expect = (255.0 * (0.25 + 0.75 * n_y)).round() as u8;
        assert_eq!(m.chunks[0].slopes[0].light, [expect, expect]);
        // The next chunk numbers its own slopes from 0.
        assert_eq!(m.cell(20, 0).unwrap().slope, 0);
        assert_eq!(m.chunks[1].slopes.len(), 1);
        // The spawn stands on the surface: half way up the ramp.
        assert_eq!(spawn(&sc, &m, "ramp").unwrap().0[1], 1 << 15);
        s["terrain"]["heights"][5] = json!([3, 3, 4]);
        assert!(err(s.clone()).contains("[nw, ne, sw, se]"));
        s["terrain"]["heights"][5] = json!(300);
        assert!(err(s).contains("cell (5, 0)"));
    }

    #[test]
    fn the_surface_is_two_triangles() {
        let h = [0, 4, 8, 0]; // nw 0, ne 1 m, sw 2 m, se 0
        assert_eq!(surface_at(h, 0.0, 0.0), 0.0);
        assert_eq!(surface_at(h, 1.0, 0.0), 1.0);
        assert_eq!(surface_at(h, 0.0, 1.0), 2.0);
        assert_eq!(surface_at(h, 1.0, 1.0), 0.0);
        // Both triangles agree on the diagonal.
        assert_eq!(surface_at(h, 0.5, 0.5), 0.0);
        assert_eq!(surface_at(h, 0.75, 0.25), 0.5);
        assert_eq!(surface_at(h, 0.25, 0.75), 1.0);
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
