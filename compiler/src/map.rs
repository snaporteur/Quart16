//! Tiled `.tmx` → [`IrMap`] (cells grouped in chunks, plus model instances).
//!
//! # Map conventions
//!
//! * Orthogonal, finite map. One Tiled tile is one cell ([`CELL_SIZE_M`] metres). Tiled x is
//!   world +X, Tiled y (rows, downward) is world +Z.
//! * The size does not need to be a multiple of [`CHUNK_CELLS`]: the map is padded on the
//!   right and bottom with empty cells (height 0, ground 0, flags 0), with a warning.
//! * Tile layers (by name):
//!   - `height` (required): cell height in steps of [`HEIGHT_STEP_M`] (0–255);
//!   - `ground` (required): ground type, an index into the manifest's `[[ground]]` list
//!     (0 = the first one, also used by empty tiles). The emitted `e_cell.ground` is that
//!     ground's material index;
//!   - `flags` (optional): `E_CELL_*` bits passed through (1 solid, 2 stair, 4 no floor,
//!     8 water); other bits are an error.
//! * A tile's value is its integer custom property `value` when it has one, otherwise its
//!   local tile id. An empty cell (gid 0) has value 0. Flip bits are ignored.
//! * Object layer `instances`: one object per model instance.
//!   - property `prefab` (string, required): a prefab name from the manifest;
//!   - property `rot` (int or float, optional): 0–3 are quarter turns, other values are
//!     degrees; both clockwise on the map view like Tiled. Without it, the object's own
//!     rotation is used;
//!   - property `y` (float, optional): elevation of the model origin in metres (default 0);
//!   - position: a point object's position, or the centre of a rectangle/ellipse/tile object.
//!     It is the model origin.
//! * Other layers are ignored with a warning.

use std::collections::HashMap;
use std::path::Path;

use anyhow::{Context, Result, bail};
use tiled::{LayerType, ObjectShape, PropertyValue, TileLayer};

use crate::ir::{
    CELL_FLAGS_MASK, CELL_SIZE_M, CHUNK_CELLS, CHUNK_SIZE_M, HEIGHT_STEP_M, IrCell, IrChunk,
    IrInstance, IrMap, m_to_8_8, map_degrees_to_angle, rotate_y,
};

/// Bounding sphere of a prefab's full mesh, in mesh space (metres).
#[derive(Debug, Clone, Copy)]
pub struct Sphere {
    pub center: [f64; 3],
    pub radius: f64,
}

/// What the map loader needs to know about the rest of the game.
pub struct MapContext<'a> {
    pub prefab_index: &'a HashMap<String, u16>,
    /// Bounding sphere of each prefab, indexed like the prefabs.
    pub prefab_spheres: &'a [Sphere],
    /// Material index of each ground type (the `ground` layer indexes this).
    pub ground_materials: &'a [u8],
}

pub fn load_tmx(path: &Path, ctx: &MapContext, warnings: &mut Vec<String>) -> Result<IrMap> {
    let mut loader = tiled::Loader::new();
    let map = loader
        .load_tmx_map(path)
        .with_context(|| format!("cannot load Tiled map {}", path.display()))?;
    convert(&map, ctx, warnings).with_context(|| format!("map {}", path.display()))
}

fn convert(map: &tiled::Map, ctx: &MapContext, warnings: &mut Vec<String>) -> Result<IrMap> {
    if map.orientation != tiled::Orientation::Orthogonal {
        bail!("only orthogonal maps are supported");
    }
    if map.infinite() {
        bail!("infinite maps are not supported; resize the map to a fixed size");
    }
    let (w, h) = (map.width as usize, map.height as usize);
    if w == 0 || h == 0 {
        bail!("empty map");
    }
    let mut height: Option<Vec<u8>> = None;
    let mut ground: Option<Vec<u8>> = None;
    let mut flags: Option<Vec<u8>> = None;
    let mut objects = Vec::new();
    for layer in map.layers() {
        match (layer.name.as_str(), layer.layer_type()) {
            (name @ ("height" | "ground" | "flags"), LayerType::Tiles(t)) => {
                let grid = read_values(&t, w, h, name, warnings)?;
                let slot = match name {
                    "height" => &mut height,
                    "ground" => &mut ground,
                    _ => &mut flags,
                };
                if slot.replace(grid).is_some() {
                    bail!("two layers are named {name:?}");
                }
            }
            ("height" | "ground" | "flags", _) => {
                bail!("layer {:?} must be a tile layer", layer.name)
            }
            ("instances", LayerType::Objects(o)) => objects.extend(o.objects()),
            ("instances", _) => bail!("layer \"instances\" must be an object layer"),
            (name, _) => warnings.push(format!("map: layer {name:?} ignored")),
        }
    }
    let height = height.context("missing tile layer \"height\"")?;
    let ground = ground.context("missing tile layer \"ground\"")?;
    let flags = flags.unwrap_or_else(|| vec![0; w * h]);
    let ngrounds = ctx.ground_materials.len();
    for (i, &g) in ground.iter().enumerate() {
        if usize::from(g) >= ngrounds {
            bail!(
                "ground layer: cell ({}, {}) has ground {g} but the manifest lists {ngrounds} \
                 [[ground]] entries (0..={})",
                i % w,
                i / w,
                ngrounds - 1
            );
        }
    }
    for (i, &f) in flags.iter().enumerate() {
        if f & !CELL_FLAGS_MASK != 0 {
            bail!(
                "flags layer: cell ({}, {}) has flags {f:#04x}; only E_CELL_* bits \
                 {CELL_FLAGS_MASK:#04x} exist (1 solid, 2 stair, 4 no floor, 8 water)",
                i % w,
                i / w
            );
        }
    }
    let default_cell = IrCell { height: 0, ground: ctx.ground_materials[0], flags: 0 };

    let cw = w.div_ceil(CHUNK_CELLS);
    let ch = h.div_ceil(CHUNK_CELLS);
    if cw > usize::from(u16::MAX) || ch > usize::from(u16::MAX) {
        bail!("map too large");
    }
    if w % CHUNK_CELLS != 0 || h % CHUNK_CELLS != 0 {
        warnings.push(format!(
            "map: {w}x{h} cells is not a multiple of {CHUNK_CELLS}; padded to {}x{} with empty cells",
            cw * CHUNK_CELLS,
            ch * CHUNK_CELLS
        ));
    }
    let mut chunks = vec![IrChunk::default(); cw * ch];
    for (ci, chunk) in chunks.iter_mut().enumerate() {
        let (cx, cz) = (ci % cw, ci / cw);
        chunk.cells = vec![default_cell; CHUNK_CELLS * CHUNK_CELLS];
        for lz in 0..CHUNK_CELLS {
            for lx in 0..CHUNK_CELLS {
                let (x, z) = (cx * CHUNK_CELLS + lx, cz * CHUNK_CELLS + lz);
                if x < w && z < h {
                    let i = z * w + x;
                    chunk.cells[lz * CHUNK_CELLS + lx] = IrCell {
                        height: height[i],
                        ground: ctx.ground_materials[usize::from(ground[i])],
                        flags: flags[i],
                    };
                }
            }
        }
    }

    let chunk_m = CHUNK_SIZE_M;
    for obj in &objects {
        let label = if obj.name.is_empty() {
            format!("object {}", obj.id())
        } else {
            format!("object {} ({:?})", obj.id(), obj.name)
        };
        let inst = (|| -> Result<(usize, IrInstance)> {
            let prefab = match obj.properties.get("prefab") {
                Some(PropertyValue::StringValue(s)) => s.clone(),
                Some(_) => bail!("property `prefab` must be a string"),
                None => bail!("missing string property `prefab`"),
            };
            let pi = *ctx.prefab_index.get(&prefab).with_context(|| {
                let mut known: Vec<_> = ctx.prefab_index.keys().cloned().collect();
                known.sort();
                format!("unknown prefab {prefab:?} (known: {})", known.join(", "))
            })?;
            let deg = match obj.properties.get("rot") {
                Some(PropertyValue::IntValue(q @ 0..=3)) => f64::from(*q) * 90.0,
                Some(PropertyValue::IntValue(d)) => f64::from(*d),
                Some(PropertyValue::FloatValue(d)) => f64::from(*d),
                Some(_) => bail!("property `rot` must be an int or a float"),
                None => f64::from(obj.rotation),
            };
            let y = match obj.properties.get("y") {
                Some(PropertyValue::FloatValue(v)) => f64::from(*v),
                Some(PropertyValue::IntValue(v)) => f64::from(*v),
                Some(_) => bail!("property `y` must be a number (metres)"),
                None => 0.0,
            };
            let (px, py) = object_origin(obj);
            let wx = px / f64::from(map.tile_width) * CELL_SIZE_M;
            let wz = py / f64::from(map.tile_height) * CELL_SIZE_M;
            if wx < 0.0 || wz < 0.0 || wx >= cw as f64 * chunk_m || wz >= ch as f64 * chunk_m {
                bail!("position ({wx:.2}, {wz:.2}) m is outside the map");
            }
            let (cx, cz) = ((wx / chunk_m).floor() as usize, (wz / chunk_m).floor() as usize);
            let lx = m_to_8_8(wx - cx as f64 * chunk_m).unwrap();
            let lz = m_to_8_8(wz - cz as f64 * chunk_m).unwrap();
            let y = m_to_8_8(y).with_context(|| format!("y = {y} m is out of range"))?;
            let yaw = map_degrees_to_angle(deg);
            Ok((cz * cw + cx, IrInstance { prefab: pi, x: lx, y, z: lz, yaw }))
        })()
        .with_context(|| format!("layer \"instances\", {label}"))?;
        chunks[inst.0].instances.push(inst.1);
    }

    for chunk in &mut chunks {
        if chunk.instances.len() > usize::from(u16::MAX) {
            bail!("a chunk has more than 65535 instances");
        }
        chunk_bounds(chunk, ctx.prefab_spheres);
    }

    Ok(IrMap { src_width: w as u32, src_height: h as u32, cw: cw as u16, ch: ch as u16, chunks })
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

fn read_values(
    layer: &TileLayer,
    w: usize,
    h: usize,
    name: &str,
    warnings: &mut Vec<String>,
) -> Result<Vec<u8>> {
    let mut out = vec![0u8; w * h];
    let mut flipped = false;
    for y in 0..h {
        for x in 0..w {
            let Some(t) = layer.get_tile(x as i32, y as i32) else { continue };
            flipped |= t.flip_h || t.flip_v || t.flip_d;
            let value = match t.get_tile().and_then(|d| d.properties.get("value").cloned()) {
                Some(PropertyValue::IntValue(v)) => i64::from(v),
                Some(_) => bail!("layer {name:?}: tile property `value` must be an int"),
                None => i64::from(t.id()),
            };
            if !(0..=255).contains(&value) {
                bail!("layer {name:?}: cell ({x}, {y}) has value {value}, expected 0..=255");
            }
            out[y * w + x] = value as u8;
        }
    }
    if flipped {
        warnings.push(format!("map: layer {name:?} has flipped tiles; the flips are ignored"));
    }
    Ok(out)
}

/// Model origin of an object in Tiled pixels: a point, or the centre of a shape.
fn object_origin(obj: &tiled::Object) -> (f64, f64) {
    let (x, y) = (f64::from(obj.x), f64::from(obj.y));
    let (ox, oy) = match obj.shape {
        ObjectShape::Rect { width, height } | ObjectShape::Ellipse { width, height } => {
            let (w, h) = (f64::from(width), f64::from(height));
            // Tile objects are anchored at their bottom-left corner, shapes at the top-left.
            if obj.tile_data().is_some() { (w / 2.0, -h / 2.0) } else { (w / 2.0, h / 2.0) }
        }
        _ => (0.0, 0.0),
    };
    // Tiled rotates clockwise on screen (y down) around the anchor.
    let a = f64::from(obj.rotation).to_radians();
    (x + ox * a.cos() - oy * a.sin(), y + ox * a.sin() + oy * a.cos())
}

#[cfg(test)]
mod tests {
    use super::*;

    const TSX: &str = r#"<?xml version="1.0" encoding="UTF-8"?>
<tileset version="1.10" tiledversion="1.10.2" name="v" tilewidth="8" tileheight="8" tilecount="256" columns="16">
 <image source="v.png" width="128" height="128"/>
 <tile id="200"><properties><property name="value" type="int" value="7"/></properties></tile>
</tileset>
"#;

    /// Ground i is material 10 + i.
    const GROUND_MATERIALS: [u8; 8] = [10, 11, 12, 13, 14, 15, 16, 17];

    fn csv(w: usize, h: usize, f: impl Fn(usize, usize) -> u32) -> String {
        let mut s = String::new();
        for y in 0..h {
            let row: Vec<String> = (0..w).map(|x| f(x, y).to_string()).collect();
            s.push_str(&row.join(","));
            if y + 1 < h {
                s.push_str(",\n");
            }
        }
        s
    }

    fn tmx(w: usize, h: usize, objects: &str, bad_flag: u32) -> String {
        // gid = local id + 1 (firstgid 1).
        let height = csv(w, h, |x, y| {
            if x == 17 && y == 3 {
                9
            } else if x < 2 {
                2
            } else {
                0
            }
        });
        let ground = csv(w, h, |x, _| {
            if x == 0 {
                2
            } else if x == 1 {
                201
            } else {
                0
            }
        });
        let flags = csv(w, h, |x, y| {
            if x == 0 && y == 0 {
                7
            } else if x == 2 && y == 2 {
                bad_flag + 1
            } else {
                0
            }
        });
        format!(
            r#"<?xml version="1.0" encoding="UTF-8"?>
<map version="1.10" tiledversion="1.10.2" orientation="orthogonal" renderorder="right-down" width="{w}" height="{h}" tilewidth="8" tileheight="8" infinite="0" nextlayerid="5" nextobjectid="9">
 <tileset firstgid="1" source="v.tsx"/>
 <layer id="1" name="height" width="{w}" height="{h}"><data encoding="csv">
{height}
</data></layer>
 <layer id="2" name="ground" width="{w}" height="{h}"><data encoding="csv">
{ground}
</data></layer>
 <layer id="4" name="flags" width="{w}" height="{h}"><data encoding="csv">
{flags}
</data></layer>
 <objectgroup id="3" name="instances">{objects}</objectgroup>
</map>
"#
        )
    }

    fn load_with(w: usize, h: usize, objects: &str, bad_flag: u32) -> Result<(IrMap, Vec<String>)> {
        let dir = tempfile::tempdir().unwrap();
        std::fs::write(dir.path().join("v.tsx"), TSX).unwrap();
        let path = dir.path().join("m.tmx");
        std::fs::write(&path, tmx(w, h, objects, bad_flag)).unwrap();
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
        let mut warnings = Vec::new();
        let m = load_tmx(&path, &ctx, &mut warnings)?;
        Ok((m, warnings))
    }

    fn load(w: usize, h: usize, objects: &str) -> Result<(IrMap, Vec<String>)> {
        load_with(w, h, objects, 0)
    }

    #[test]
    fn cells_are_split_into_chunks() {
        let (m, w) = load(32, 16, "").unwrap();
        assert!(w.is_empty(), "{w:?}");
        assert_eq!((m.cw, m.ch), (2, 1));
        assert_eq!(m.chunks.len(), 2);
        // Ground 1 → material 11; flags pass through (stair | no floor).
        assert_eq!(m.cell(0, 0).unwrap(), IrCell { height: 1, ground: 11, flags: 6 });
        // Tile 200 carries the custom property value = 7 → material 17.
        assert_eq!(m.cell(1, 5).unwrap(), IrCell { height: 1, ground: 17, flags: 0 });
        assert_eq!(m.cell(5, 5).unwrap(), IrCell { height: 0, ground: 10, flags: 0 });
        // Cell (17, 3) is in chunk 1 at local (1, 3).
        assert_eq!(m.chunks[1].cells[3 * CHUNK_CELLS + 1].height, 8);
        assert_eq!(m.cell(17, 3).unwrap().height, 8);
        // Bounding boxes cover the chunk footprint and the cell heights (1 step = 64).
        assert_eq!(m.chunks[0].bmin, [0, 0, 0]);
        assert_eq!(m.chunks[0].bmax, [8192, 64, 8192]);
        assert_eq!(m.chunks[1].bmax, [8192, 8 * 64, 8192]);
        assert!(m.cell(32, 0).is_none());
    }

    #[test]
    fn odd_sizes_are_padded() {
        let (m, w) = load(20, 18, "").unwrap();
        assert_eq!((m.cw, m.ch), (2, 2));
        assert_eq!((m.src_width, m.src_height), (20, 18));
        assert!(w.iter().any(|s| s.contains("padded to 32x32")), "{w:?}");
        // Padding uses ground 0.
        assert_eq!(m.cell(25, 20).unwrap(), IrCell { height: 0, ground: 10, flags: 0 });
        assert_eq!(m.cell(0, 17).unwrap().ground, 11);
    }

    #[test]
    fn instances_go_to_their_chunk_in_local_coordinates() {
        let objs = r#"
  <object id="1" x="40" y="24"><properties><property name="prefab" value="box"/><property name="rot" type="int" value="1"/></properties><point/></object>
  <object id="2" x="136" y="8" width="16" height="16"><properties><property name="prefab" value="tower"/><property name="y" type="float" value="0.5"/></properties></object>
  <object id="3" x="8" y="8" rotation="45"><properties><property name="prefab" value="box"/><property name="rot" type="float" value="180"/></properties><point/></object>
  <object id="4" x="8" y="8" rotation="270"><properties><property name="prefab" value="box"/></properties><point/></object>"#;
        let (m, _) = load(32, 16, objs).unwrap();
        let c0 = &m.chunks[0].instances;
        let c1 = &m.chunks[1].instances;
        assert_eq!(c0.len(), 3);
        assert_eq!(c1.len(), 1);
        // 40 px / 8 px * 2 m = 10 m; 24 px → 6 m. A clockwise quarter turn is -0x4000 = 0xC000.
        assert_eq!(c0[0], IrInstance { prefab: 0, x: 10 * 256, y: 0, z: 6 * 256, yaw: 0xC000 });
        // Rectangle centre (144, 16) px → (36, 4) m → chunk 1 at local x = 4 m.
        assert_eq!(c1[0], IrInstance { prefab: 1, x: 4 * 256, y: 128, z: 4 * 256, yaw: 0 });
        // `rot` wins over the object rotation; 180° is half a turn either way.
        assert_eq!(c0[1].yaw, 0x8000);
        // Object rotation 270° clockwise = 90° counter-clockwise.
        assert_eq!(c0[2].yaw, 0x4000);
        // Chunk 1 box: the tower sphere is centred at (4+2, 0.5+8, 4) with radius 9.
        assert_eq!(m.chunks[1].bmin, [-3 * 256, -128, -5 * 256]);
        assert_eq!(m.chunks[1].bmax, [8192, (17.5 * 256.0) as i16, 8192]);
        // Chunk 0: the box spheres reach y = 2.5 m and dip to -0.5 m.
        assert_eq!(m.chunks[0].bmin[1], -128);
        assert_eq!(m.chunks[0].bmax[1], 640);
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
    fn errors_are_clear() {
        let objs = r#"<object id="5" name="bad" x="8" y="8"><properties><property name="prefab" value="nope"/></properties><point/></object>"#;
        let err = format!("{:#}", load(16, 16, objs).unwrap_err());
        assert!(
            err.contains("object 5 (\"bad\")") && err.contains("unknown prefab \"nope\""),
            "{err}"
        );
        let objs = r#"<object id="6" x="8" y="8"><point/></object>"#;
        let err = format!("{:#}", load(16, 16, objs).unwrap_err());
        assert!(err.contains("missing string property `prefab`"), "{err}");
        let err = format!("{:#}", load_with(16, 16, "", 0x10).unwrap_err());
        assert!(err.contains("cell (2, 2) has flags 0x10"), "{err}");
    }
}
