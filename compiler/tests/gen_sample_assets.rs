//! Regenerates the procedural sample assets under `assets/`: the PNGs, the Tiled tileset and
//! the sample map `maps/test.tmx`.
//!
//! `cargo test --manifest-path compiler/Cargo.toml --test gen_sample_assets -- --ignored`
//!
//! The map can also be edited in Tiled directly; `sample_map_is_up_to_date` then fails, which
//! is the cue to port the change here (or to delete that test).

use std::path::PathBuf;

use image::{Rgba, RgbaImage};

fn assets() -> PathBuf {
    PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("../assets")
}

/// Small deterministic noise in `-n..=n`.
fn noise(x: u32, y: u32, n: i32) -> i32 {
    let mut h = x.wrapping_mul(0x9E37_79B1) ^ y.wrapping_mul(0x85EB_CA77);
    h ^= h >> 15;
    h = h.wrapping_mul(0xC2B2_AE3D);
    h ^= h >> 13;
    (h % (2 * n as u32 + 1)) as i32 - n
}

fn grey(v: i32) -> Rgba<u8> {
    let v = v.clamp(0, 255) as u8;
    Rgba([v, v, v.saturating_add(3), 255])
}

fn road() -> RgbaImage {
    RgbaImage::from_fn(32, 32, |x, y| {
        // Dashed yellow centre line along v (the texture's columns 15–16, top half).
        if (15..=16).contains(&x) && y < 16 {
            Rgba([220, 190, 40, 255])
        } else {
            grey(70 + noise(x, y, 6))
        }
    })
}

fn sidewalk() -> RgbaImage {
    RgbaImage::from_fn(32, 32, |x, y| {
        // 16×16 slabs with darker joints.
        if x % 16 == 0 || y % 16 == 0 { grey(120) } else { grey(165 + noise(x, y, 5)) }
    })
}

/// 16×16 tiles of 8×8 px: tile id i is drawn in a distinct colour (editor display only).
fn values_tileset() -> RgbaImage {
    RgbaImage::from_fn(128, 128, |x, y| {
        let id = (y / 8) * 16 + x / 8;
        let (tx, ty) = (x % 8, y % 8);
        if tx == 0 || ty == 0 {
            return Rgba([0, 0, 0, 255]);
        }
        // Low ids (heights 0–15, ground and flag values) get well separated hues.
        let hue = (id * 47 % 360) as f32;
        let v = 0.55 + 0.45 * ((id % 16) as f32 / 15.0);
        let (r, g, b) = hsv(hue, 0.6, v);
        // A tick per multiple of 4 (one metre of height) in the corner.
        if id % 4 == 0 && tx >= 5 && ty >= 5 {
            Rgba([255, 255, 255, 255])
        } else {
            Rgba([r, g, b, 255])
        }
    })
}

fn hsv(h: f32, s: f32, v: f32) -> (u8, u8, u8) {
    let c = v * s;
    let x = c * (1.0 - ((h / 60.0) % 2.0 - 1.0).abs());
    let (r, g, b) = match (h / 60.0) as u32 {
        0 => (c, x, 0.0),
        1 => (x, c, 0.0),
        2 => (0.0, c, x),
        3 => (0.0, x, c),
        4 => (x, 0.0, c),
        _ => (c, 0.0, x),
    };
    let m = v - c;
    let q = |f: f32| ((f + m) * 255.0).round() as u8;
    (q(r), q(g), q(b))
}

// ---------------------------------------------------------------------------------------------
// Sample map: 32 x 32 cells (2 x 2 chunks), one cell = one 8 px tile = 2 m.
// ---------------------------------------------------------------------------------------------

/// Ground indices of `game.toml`.
const ROAD: u32 = 0;
const SIDEWALK: u32 = 1;
const GRASS: u32 = 2;
const CONCRETE: u32 = 3;
/// `E_CELL_*` flags.
const SOLID: u32 = 1;
const STAIR: u32 = 2;
const NO_FLOOR: u32 = 4;
/// Height of the blocks (sidewalks, grass): one 0.25 m step above the road.
const KERB: u32 = 1;

const N: u32 = 32;

/// A placed prefab: cell footprint `[x0, x1] x [z0, z1]` (inclusive), the solid top in height
/// steps (0 = not solid), the quarter turns and the elevation.
struct Placed {
    prefab: &'static str,
    x: (u32, u32),
    z: (u32, u32),
    top: u32,
    rot: u32,
}

/// Buildings sit on the kerb: top = 0.25 m + their height.
const PLACED: [Placed; 6] = [
    Placed { prefab: "building_a", x: (4, 7), z: (4, 7), top: KERB + 36, rot: 0 },
    Placed { prefab: "building_b", x: (22, 24), z: (6, 8), top: KERB + 56, rot: 1 },
    Placed { prefab: "building_a", x: (2, 5), z: (22, 25), top: KERB + 36, rot: 2 },
    Placed { prefab: "building_b", x: (8, 10), z: (26, 28), top: KERB + 56, rot: 3 },
    Placed { prefab: "building_a", x: (27, 30), z: (27, 30), top: KERB + 36, rot: 0 },
    Placed { prefab: "ramp", x: (21, 24), z: (24, 25), top: 0, rot: 0 },
];

/// (height, ground, flags) of cell (x, z).
fn cell(x: u32, z: u32) -> (u32, u32, u32) {
    let inside = |r: (u32, u32), v: u32| (r.0..=r.1).contains(&v);
    // A loading platform 2 m above the kerb at the top of the ramp.
    if inside((25, 26), x) && inside((23, 26), z) {
        return (KERB + 8, CONCRETE, 0);
    }
    for p in &PLACED {
        if inside(p.x, x) && inside(p.z, z) {
            return if p.prefab == "ramp" {
                // Stair cells rising 0.5 m (2 steps) per cell along +X, drawn by the ramp mesh.
                (KERB + 2 * (x - p.x.0 + 1), CONCRETE, STAIR | NO_FLOOR)
            } else {
                (p.top, CONCRETE, SOLID | NO_FLOOR)
            };
        }
    }
    let road = |v: u32| (14..=17).contains(&v);
    let near_road = |v: u32| (12..=19).contains(&v);
    if road(x) || road(z) {
        (0, ROAD, 0)
    } else if near_road(x) || near_road(z) {
        (KERB, SIDEWALK, 0)
    } else {
        (KERB, GRASS, 0)
    }
}

fn layer_csv(n: u32, f: impl Fn(u32, u32) -> u32) -> String {
    let rows: Vec<String> = (0..n)
        .map(|z| {
            // Value v is local tile v (gid v + 1); value 0 is an empty tile.
            let row: Vec<String> = (0..n)
                .map(|x| f(x, z))
                .map(|v| if v == 0 { 0 } else { v + 1 }.to_string())
                .collect();
            row.join(",")
        })
        .collect();
    rows.join(",\n")
}

fn sample_tsx() -> String {
    r#"<?xml version="1.0" encoding="UTF-8"?>
<tileset version="1.10" tiledversion="1.10.2" name="values" tilewidth="8" tileheight="8" tilecount="256" columns="16">
 <image source="values.png" width="128" height="128"/>
</tileset>
"#
    .to_string()
}

/// A map object as written to the `instances` layer: prefab name, position in Tiled pixels
/// (4 px per metre, so 8 px per cell), `rot` in quarter turns clockwise on the map view
/// (0 = the model's -Z faces north). Every object gets `y = 0.25` (the kerb height).
struct MapObject {
    prefab: &'static str,
    px: u32,
    pz: u32,
    rot: u32,
}

impl From<&Placed> for MapObject {
    /// A building or ramp stands at the centre of its footprint.
    fn from(p: &Placed) -> Self {
        Self {
            prefab: p.prefab,
            px: (p.x.0 + p.x.1 + 1) * 4,
            pz: (p.z.0 + p.z.1 + 1) * 4,
            rot: p.rot,
        }
    }
}

/// A square `n` x `n` map: `cell(x, z)` gives (height, ground, flags), `placed` the instances.
fn tmx(n: u32, cell: impl Fn(u32, u32) -> (u32, u32, u32), placed: &[MapObject]) -> String {
    let mut objects = String::new();
    for (i, p) in placed.iter().enumerate() {
        let (px, pz) = (p.px, p.pz);
        objects.push_str(&format!(
            "  <object id=\"{}\" name=\"{}\" x=\"{px}\" y=\"{pz}\">\n   <properties>\n    \
             <property name=\"prefab\" value=\"{}\"/>\n    \
             <property name=\"rot\" type=\"int\" value=\"{}\"/>\n    \
             <property name=\"y\" type=\"float\" value=\"0.25\"/>\n   </properties>\n   \
             <point/>\n  </object>\n",
            i + 1,
            p.prefab,
            p.prefab,
            p.rot
        ));
    }
    format!(
        r#"<?xml version="1.0" encoding="UTF-8"?>
<map version="1.10" tiledversion="1.10.2" orientation="orthogonal" renderorder="right-down" width="{n}" height="{n}" tilewidth="8" tileheight="8" infinite="0" nextlayerid="5" nextobjectid="{next}">
 <tileset firstgid="1" source="values.tsx"/>
 <layer id="1" name="height" width="{n}" height="{n}">
  <data encoding="csv">
{height}
</data>
 </layer>
 <layer id="2" name="ground" width="{n}" height="{n}">
  <data encoding="csv">
{ground}
</data>
 </layer>
 <layer id="3" name="flags" width="{n}" height="{n}">
  <data encoding="csv">
{flags}
</data>
 </layer>
 <objectgroup id="4" name="instances">
{objects} </objectgroup>
</map>
"#,
        next = placed.len() + 1,
        height = layer_csv(n, |x, z| cell(x, z).0),
        ground = layer_csv(n, |x, z| cell(x, z).1),
        flags = layer_csv(n, |x, z| cell(x, z).2),
    )
}

fn sample_tmx() -> String {
    let objects: Vec<MapObject> = PLACED.iter().map(MapObject::from).collect();
    tmx(N, cell, &objects)
}

// ---------------------------------------------------------------------------------------------
// City map: 128 x 128 cells (8 x 8 chunks, 256 m), GTA III-like.
//
// Five rows of blocks separated by 4-cell (8 m) east-west roads, with a ring road around the
// map. In each row, four north-south roads cut the row into five blocks; their positions
// change from one row to the next, so north-south roads end in T junctions (a brick bond) and
// never run straight for more than one row. Four east-west roads are built over for the span
// of one block (a strip of buildings between two sidewalks), so they end in T junctions too.
// A block is a 2-cell sidewalk ring around an interior packed with buildings (footprints of 4
// or 6 cells, heights 8 to 20 m) or, for the park blocks, grass with a raised concrete
// platform reached by a ramp.
// ---------------------------------------------------------------------------------------------

const CITY_N: u32 = 128;

/// Block rows: first cell row, depth in cells (sidewalks included), first cell of each of
/// the four north-south roads (each 4 cells wide).
const CITY_ROWS: [(u32, u32, [u32; 4]); 5] = [
    (4, 20, [26, 50, 78, 100]),
    (28, 24, [16, 38, 64, 88]),
    (56, 18, [28, 52, 76, 102]),
    (78, 22, [18, 40, 64, 90]),
    (104, 20, [30, 52, 78, 104]),
];
/// East-west roads built over: (row north of the road, block of that row whose span is built).
const CITY_BREAKS: [(usize, usize); 4] = [(0, 2), (1, 1), (2, 3), (3, 2)];
/// Park blocks (row, block).
const CITY_PARKS: [(usize, usize); 3] = [(2, 0), (1, 4), (4, 2)];

/// Building prefabs of the city: name, height above the kerb in 0.25 m steps.
const BUILDING_A: (&str, u32) = ("building_a", 36); // 4 x 4 cells, 9 m (+ a rooftop box)
const BUILDING_B: (&str, u32) = ("building_b", 56); // 3 x 3 cells, 14 m
const BLOCK_TALL: (&str, u32) = ("block_tall", 80); // 4 x 4 cells, 20 m
const BLOCK_LONG: (&str, u32) = ("block_long", 48); // 4 x 6 cells (X x Z), 12 m
const BLOCK_LOW: (&str, u32) = ("block_low", 32); // 6 x 6 cells, 8 m

struct City {
    cells: Vec<(u32, u32, u32)>,
    placed: Vec<Placed>,
}

impl City {
    fn set(&mut self, x: u32, z: u32, c: (u32, u32, u32)) {
        self.cells[(z * CITY_N + x) as usize] = c;
    }
    fn fill(&mut self, x: (u32, u32), z: (u32, u32), c: (u32, u32, u32)) {
        for zz in z.0..=z.1 {
            for xx in x.0..=x.1 {
                self.set(xx, zz, c);
            }
        }
    }
    /// A building over the inclusive cell footprint, its cells SOLID up to its roof.
    fn building(&mut self, b: (&'static str, u32), x: (u32, u32), z: (u32, u32), rot: u32) {
        self.fill(x, z, (KERB + b.1, CONCRETE, SOLID | NO_FLOOR));
        self.placed.push(Placed { prefab: b.0, x, z, top: KERB + b.1, rot });
    }
    /// Buildings packing the inclusive area, `seed` picks the variants.
    fn pack(&mut self, x: (u32, u32), z: (u32, u32), seed: u32) {
        let xs = partition(x.1 - x.0 + 1, seed);
        let zs = partition(z.1 - z.0 + 1, seed / 3);
        let mut pz = z.0;
        for (j, &d) in zs.iter().enumerate() {
            let mut px = x.0;
            for (i, &w) in xs.iter().enumerate() {
                let h = hash(seed, i as u32, j as u32);
                let (fx, fz) = ((px, px + w - 1), (pz, pz + d - 1));
                match (w, d) {
                    (4, 4) if h.is_multiple_of(3) => self.building(BLOCK_TALL, fx, fz, h % 4),
                    (4, 4) => self.building(BUILDING_A, fx, fz, h % 4),
                    (4, 6) => self.building(BLOCK_LONG, fx, fz, 2 * (h % 2)),
                    (6, 4) => self.building(BLOCK_LONG, fx, fz, 1 + 2 * (h % 2)),
                    (6, 6) if h.is_multiple_of(2) => self.building(BLOCK_LOW, fx, fz, h % 4),
                    _ => {
                        // Four 3 x 3 towers.
                        for (ox, oz) in [(0, 0), (3, 0), (0, 3), (3, 3)] {
                            let (bx, bz) = (px + ox, pz + oz);
                            self.building(BUILDING_B, (bx, bx + 2), (bz, bz + 2), (h + ox) % 4);
                        }
                    }
                }
                px += w;
            }
            pz += d;
        }
    }
    /// A park: grass, a raised platform and the ramp up to it (rising east, like test.tmx).
    fn park(&mut self, x: (u32, u32), z: (u32, u32)) {
        self.fill(x, z, (KERB, GRASS, 0));
        let (x0, z0) = (x.0 + 2, z.0 + 3);
        self.fill((x0 + 4, x0 + 7), (z0 - 1, z0 + 2), (KERB + 8, CONCRETE, 0));
        for i in 0..4 {
            self.fill(
                (x0 + i, x0 + i),
                (z0, z0 + 1),
                (KERB + 2 * (i + 1), CONCRETE, STAIR | NO_FLOOR),
            );
        }
        self.placed.push(Placed {
            prefab: "ramp",
            x: (x0, x0 + 3),
            z: (z0, z0 + 1),
            top: 0,
            rot: 0,
        });
    }
}

/// Small deterministic hash.
fn hash(a: u32, b: u32, c: u32) -> u32 {
    let mut h =
        a.wrapping_mul(0x9E37_79B1) ^ b.wrapping_mul(0x85EB_CA77) ^ c.wrapping_mul(0xC2B2_AE3D);
    h ^= h >> 15;
    h = h.wrapping_mul(0x2C1B_3C6D);
    h ^= h >> 12;
    h
}

/// Splits an even length >= 4 into parts of 4 and 6 cells.
fn partition(mut n: u32, seed: u32) -> Vec<u32> {
    assert!(n >= 4 && n.is_multiple_of(2), "block side {n}");
    let mut parts = Vec::new();
    let mut k = seed;
    while n > 0 {
        let six = n == 6 || (n >= 10 && k.is_multiple_of(2));
        let p = if six { 6 } else { 4 };
        parts.push(p);
        n -= p;
        k = k / 2 + 7;
    }
    parts
}

fn city() -> City {
    let mut c = City { cells: vec![(0, ROAD, 0); (CITY_N * CITY_N) as usize], placed: Vec::new() };
    let blocks = |r: usize| {
        let (_, _, roads) = CITY_ROWS[r];
        let mut xs = vec![(4, roads[0] - 1)];
        for k in 0..3 {
            xs.push((roads[k] + 4, roads[k + 1] - 1));
        }
        xs.push((roads[3] + 4, CITY_N - 5));
        xs
    };
    // Roads built over: sidewalk across the road, a strip of 4-deep buildings in the middle.
    for &(r, b) in &CITY_BREAKS {
        let (z0, d, _) = CITY_ROWS[r];
        let x = blocks(r)[b];
        let z = (z0 + d, z0 + d + 3);
        c.fill(x, z, (KERB, SIDEWALK, 0));
        let mut px = x.0 + 2;
        for w in partition(x.1 - x.0 - 3, r as u32) {
            if w == 4 {
                c.building(BUILDING_A, (px, px + 3), z, r as u32);
            } else {
                c.building(BLOCK_LONG, (px, px + 5), z, 1);
            }
            px += w;
        }
    }
    for (r, &(z0, d, _)) in CITY_ROWS.iter().enumerate() {
        for (b, &x) in blocks(r).iter().enumerate() {
            let z = (z0, z0 + d - 1);
            c.fill(x, z, (KERB, SIDEWALK, 0));
            let inner = ((x.0 + 2, x.1 - 2), (z.0 + 2, z.1 - 2));
            if CITY_PARKS.contains(&(r, b)) {
                c.park(inner.0, inner.1);
            } else {
                c.pack(inner.0, inner.1, hash(r as u32, b as u32, 1));
            }
        }
    }
    c
}

// ---------------------------------------------------------------------------------------------
// Street lamps (prefab `streetlamp`, pole at the model origin, arm towards -Z at rot 0).
//
// Placement rules, applied to every cell of the finished city:
//   - a lamp stands on a kerb cell: a plain sidewalk cell (height KERB, no flags, so never a
//     ramp, a stair, a park lawn or platform, a road or a building) whose neighbour in one
//     direction (the lamp's facing, its arm over the road) is a plain road cell;
//   - the kerb runs straight: the LAMP_CLEAR cells on each side along the kerb are kerb cells
//     facing the same way, which keeps lamps 3 cells (6 m) away from block corners;
//   - the road in front is a plain segment, not a junction mouth or a crossing: crossing it
//     (at most 8 cells) ends on a non-road cell (or the map edge), and so do the LAMP_CLEAR
//     cells on each side of that far kerb (a road joining from the far side would be road);
//   - spacing: along a kerb line lamps stand every LAMP_SPACING cells (16 m) on a global grid,
//     shifted by half a step on the south and east kerbs (lamps facing south or east), so the
//     two sides of a road alternate;
//   - the pole stands LAMP_INSET_PX (0.5 m) from the kerb edge, so the 1.5 m arm reaches 1 m
//     over the road. Lamps are instances: they never collide (collisions come from the grid
//     only), so characters and cars pass through them.
// ---------------------------------------------------------------------------------------------

/// Cells between two lamps along a kerb (16 m).
const LAMP_SPACING: u32 = 8;
/// Straight kerb required on each side of a lamp, and clear far kerb across the road (cells).
const LAMP_CLEAR: u32 = 3;
/// Distance of the pole from the kerb edge, in Tiled pixels (2 px = 0.5 m).
const LAMP_INSET_PX: u32 = 2;
/// Facing directions as (dx, dz), indexed by the Tiled `rot` quarter turn: north (-Z), east,
/// south, west.
const DIRS: [(i32, i32); 4] = [(0, -1), (1, 0), (0, 1), (-1, 0)];

/// The street lamps of a city: one [`MapObject`] per lamp, ordered by (z, x, rot).
fn city_lamps(cells: &[(u32, u32, u32)]) -> Vec<MapObject> {
    let at = |x: i32, z: i32| -> Option<(u32, u32, u32)> {
        let n = CITY_N as i32;
        ((0..n).contains(&x) && (0..n).contains(&z)).then(|| cells[(z * n + x) as usize])
    };
    let is_road = |x: i32, z: i32| at(x, z) == Some((0, ROAD, 0));
    let kerb = |x: i32, z: i32, k: usize| {
        at(x, z) == Some((KERB, SIDEWALK, 0)) && is_road(x + DIRS[k].0, z + DIRS[k].1)
    };
    let mut lamps = Vec::new();
    for z in 0..CITY_N as i32 {
        for x in 0..CITY_N as i32 {
            for (k, &(dx, dz)) in DIRS.iter().enumerate() {
                // Global spacing grid along the kerb, shifted on the south and east kerbs.
                let along = if dx == 0 { x } else { z } as u32;
                let phase = if k == 1 || k == 2 { LAMP_SPACING / 2 } else { 0 };
                if along % LAMP_SPACING != phase || !kerb(x, z, k) {
                    continue;
                }
                let (lx, lz) = (dz, dx); // along the kerb
                let c = LAMP_CLEAR as i32;
                if !(1..=c)
                    .all(|i| kerb(x + lx * i, z + lz * i, k) && kerb(x - lx * i, z - lz * i, k))
                {
                    continue;
                }
                // Across the road: the far kerb, and LAMP_CLEAR cells on each side of it.
                let mut d = 1;
                while d <= 8 && is_road(x + dx * d, z + dz * d) {
                    d += 1;
                }
                let (fx, fz) = (x + dx * d, z + dz * d);
                if d > 8 || (-c..=c).any(|i| is_road(fx + lx * i, fz + lz * i)) {
                    continue;
                }
                // Pole near the kerb edge of the cell (cell centre + 1 m - inset towards the road).
                let shift = 4 - LAMP_INSET_PX;
                let px = (x as u32 * 8 + 4).wrapping_add_signed(dx * shift as i32);
                let pz = (z as u32 * 8 + 4).wrapping_add_signed(dz * shift as i32);
                lamps.push(MapObject { prefab: "streetlamp", px, pz, rot: k as u32 });
            }
        }
    }
    lamps
}

fn city_tmx() -> String {
    let c = city();
    let mut objects: Vec<MapObject> = c.placed.iter().map(MapObject::from).collect();
    objects.extend(city_lamps(&c.cells));
    tmx(CITY_N, |x, z| c.cells[(z * CITY_N + x) as usize], &objects)
}

// ---------------------------------------------------------------------------------------------
// Box models of the city (flat colours).
// ---------------------------------------------------------------------------------------------

/// (name, size x, height, size z in metres, wall colour, roof colour).
type BoxModel = (&'static str, u32, u32, u32, [f32; 3], [f32; 3]);
const BOXES: [BoxModel; 3] = [
    ("block_tall", 8, 20, 8, [0.44, 0.50, 0.58], [0.23, 0.24, 0.27]),
    ("block_long", 8, 12, 12, [0.69, 0.54, 0.42], [0.29, 0.29, 0.31]),
    ("block_low", 12, 8, 12, [0.55, 0.55, 0.48], [0.33, 0.34, 0.36]),
];

fn box_obj(name: &str, sx: u32, h: u32, sz: u32) -> String {
    let (x, z) = (sx / 2, sz / 2);
    format!(
        "# {name}: {sx} x {h} x {sz} m box ({} x {} cells), generated by \
         compiler/tests/gen_sample_assets.rs.\n# Faces counter-clockwise seen from outside.\n\
         mtllib {name}.mtl\no {name}\n\
         v -{x} 0 -{z}\nv {x} 0 -{z}\nv {x} 0 {z}\nv -{x} 0 {z}\n\
         v -{x} {h} -{z}\nv {x} {h} -{z}\nv {x} {h} {z}\nv -{x} {h} {z}\n\
         usemtl wall\nf 3 2 6 7\nf 1 4 8 5\nf 4 3 7 8\nf 2 1 5 6\nusemtl roof\nf 5 8 7 6\n",
        sx / 2,
        sz / 2
    )
}

fn box_mtl(name: &str, wall: [f32; 3], roof: [f32; 3]) -> String {
    format!(
        "# {name}: flat colours.\nnewmtl wall\nKd {:.2} {:.2} {:.2}\n\nnewmtl roof\nKd {:.2} {:.2} {:.2}\n",
        wall[0], wall[1], wall[2], roof[0], roof[1], roof[2]
    )
}

// ---------------------------------------------------------------------------------------------
// Character and vehicle boxes of the living city (plan.md §5.3b). Models face -Z (north).
// ---------------------------------------------------------------------------------------------

/// A pedestrian: the player's 0.5 x 1.8 x 0.3 m red box, with the same lighter front face.
fn pedestrian_obj() -> String {
    "# pedestrian: 0.5 x 1.8 x 0.3 m box, the same as the player. Models face -Z (north): the \
     front face has its own colour.\n# Generated by compiler/tests/gen_sample_assets.rs.\n\
     mtllib pedestrian.mtl\no pedestrian\n\
     v -0.25 0 -0.15\nv 0.25 0 -0.15\nv 0.25 0 0.15\nv -0.25 0 0.15\n\
     v -0.25 1.8 -0.15\nv 0.25 1.8 -0.15\nv 0.25 1.8 0.15\nv -0.25 1.8 0.15\n\
     usemtl body\nf 5 8 7 6\nf 1 2 3 4\nf 3 2 6 7\nf 1 4 8 5\nf 4 3 7 8\n\
     usemtl front\nf 2 1 5 6\n"
        .to_string()
}

fn pedestrian_mtl() -> String {
    "# pedestrian: flat colours, the same as the player.\nnewmtl body\nKd 0.80 0.15 0.12\n\n\
     newmtl front\nKd 0.95 0.80 0.60\n"
        .to_string()
}

/// A car: a 1.8 x 0.7 x 4.2 m blue body and a 1.6 m wide cabin on top (1.4 m in all), whose
/// sloped windscreen faces -Z in a lighter blue so the heading reads from afar. 20 triangles,
/// no bottom face.
fn car_obj() -> String {
    "# car: 1.8 x 1.4 x 4.2 m (X x Y x Z), front towards -Z (north): the sloped windscreen is \
     lighter.\n# Generated by compiler/tests/gen_sample_assets.rs. Faces counter-clockwise seen \
     from outside.\n\
     mtllib car.mtl\no car\n\
     v -0.9 0 -2.1\nv 0.9 0 -2.1\nv 0.9 0 2.1\nv -0.9 0 2.1\n\
     v -0.9 0.7 -2.1\nv 0.9 0.7 -2.1\nv 0.9 0.7 2.1\nv -0.9 0.7 2.1\n\
     v -0.8 0.7 -0.9\nv 0.8 0.7 -0.9\nv 0.8 0.7 1.6\nv -0.8 0.7 1.6\n\
     v -0.8 1.4 -0.1\nv 0.8 1.4 -0.1\nv 0.8 1.4 1.3\nv -0.8 1.4 1.3\n\
     usemtl body\nf 3 2 6 7\nf 1 4 8 5\nf 4 3 7 8\nf 2 1 5 6\nf 5 8 7 6\n\
     f 11 10 14 15\nf 9 12 16 13\nf 12 11 15 16\nf 13 16 15 14\n\
     usemtl windscreen\nf 10 9 13 14\n"
        .to_string()
}

fn car_mtl() -> String {
    "# car: flat colours.\nnewmtl body\nKd 0.15 0.30 0.80\n\nnewmtl windscreen\n\
     Kd 0.62 0.82 0.97\n"
        .to_string()
}

/// (path under assets/, contents) of the generated character and vehicle models.
fn living_models() -> [(&'static str, String); 4] {
    [
        ("models/pedestrian.obj", pedestrian_obj()),
        ("models/pedestrian.mtl", pedestrian_mtl()),
        ("models/car.obj", car_obj()),
        ("models/car.mtl", car_mtl()),
    ]
}

// ---------------------------------------------------------------------------------------------
// M6 props: corpse, weapons, bullet impact, street lamp. Flat-shaded axis-aligned boxes, with
// the pivot at the OBJ origin (`pivot = "origin"` in game.toml) where the game needs it.
// ---------------------------------------------------------------------------------------------

/// Faces of an axis-aligned box, in the vertex order of [`box_obj`].
#[derive(Clone, Copy, PartialEq)]
enum Side {
    PosX,
    NegX,
    PosZ,
    NegZ,
    Top,
    Bottom,
}

const ALL_SIDES: [Side; 6] =
    [Side::PosX, Side::NegX, Side::PosZ, Side::NegZ, Side::Top, Side::Bottom];

/// A small OBJ writer for models made of boxes: each box gets its 8 corners and the chosen
/// faces (counter-clockwise seen from outside) in one material.
struct ObjBuilder {
    name: &'static str,
    header: String,
    verts: String,
    faces: String,
    nverts: u32,
}

impl ObjBuilder {
    fn new(name: &'static str, header: &str) -> Self {
        Self {
            name,
            header: header.to_string(),
            verts: String::new(),
            faces: String::new(),
            nverts: 0,
        }
    }

    /// The box `lo..hi` (metres) with the faces `sides`, in material `mtl`.
    fn cuboid(&mut self, mtl: &str, lo: [f64; 3], hi: [f64; 3], sides: &[Side]) -> &mut Self {
        let b = self.nverts;
        for (y, zs) in
            [(lo[1], [lo[2], lo[2], hi[2], hi[2]]), (hi[1], [lo[2], lo[2], hi[2], hi[2]])]
        {
            for (x, z) in [lo[0], hi[0], hi[0], lo[0]].into_iter().zip(zs) {
                self.verts.push_str(&format!("v {x} {y} {z}\n"));
            }
        }
        self.nverts += 8;
        self.faces.push_str(&format!("usemtl {mtl}\n"));
        for &s in sides {
            let q = match s {
                Side::PosX => [3, 2, 6, 7],
                Side::NegX => [1, 4, 8, 5],
                Side::PosZ => [4, 3, 7, 8],
                Side::NegZ => [2, 1, 5, 6],
                Side::Top => [5, 8, 7, 6],
                Side::Bottom => [1, 2, 3, 4],
            };
            let q = q.map(|i| i + b);
            self.faces.push_str(&format!("f {} {} {} {}\n", q[0], q[1], q[2], q[3]));
        }
        self
    }

    fn build(&self) -> String {
        format!(
            "{}# Generated by compiler/tests/gen_sample_assets.rs. Faces counter-clockwise seen \
             from outside.\nmtllib {n}.mtl\no {n}\n{}{}",
            self.header,
            self.verts,
            self.faces,
            n = self.name
        )
    }
}

/// An MTL file of flat colours: (name, Kd, unlit). Unlit materials get `illum 0`, which the
/// compiler turns into `E_MAT_UNLIT` (always full light, still fogged).
fn flat_mtl(header: &str, mats: &[(&str, [f32; 3], bool)]) -> String {
    let mut s = header.to_string();
    for (i, (name, kd, unlit)) in mats.iter().enumerate() {
        if i > 0 {
            s.push('\n');
        }
        s.push_str(&format!("newmtl {name}\nKd {:.2} {:.2} {:.2}\n", kd[0], kd[1], kd[2]));
        if *unlit {
            s.push_str("illum 0\n");
        }
    }
    s
}

/// The characters' red and the lighter colour of their front (face) side.
const CHAR_RED: [f32; 3] = [0.80, 0.15, 0.12];
const CHAR_FACE: [f32; 3] = [0.95, 0.80, 0.60];
/// Gun metal.
const GUN_GREY: [f32; 3] = [0.20, 0.20, 0.22];
/// Street lamp pole and arm, and the pale warm lamp head.
const LAMP_GREY: [f32; 3] = [0.25, 0.25, 0.27];
const LAMP_LIGHT: [f32; 3] = [1.00, 0.92, 0.70];

/// A corpse: the character's red box (0.5 m wide) lying flat, 0.35 m high and 1.8 m long. The
/// pivot (origin) is the bottom centre of the feet end, and the body lies along -Z: placed at
/// a dead character's position with its yaw, the head lands where it was facing. The head
/// end (the last 0.3 m: top, sides and end face) has the lighter face colour. 16 triangles,
/// no bottom.
fn corpse_obj() -> String {
    use Side::*;
    ObjBuilder::new(
        "corpse",
        "# corpse: 0.5 x 0.35 x 1.8 m (X x Y x Z). Pivot at the bottom centre of the feet end; \
         the body lies along -Z, head end (lighter) at z = -1.8.\n",
    )
    .cuboid("body", [-0.25, 0.0, -1.5], [0.25, 0.35, 0.0], &[PosX, NegX, PosZ, Top])
    .cuboid("head", [-0.25, 0.0, -1.8], [0.25, 0.35, -1.5], &[PosX, NegX, NegZ, Top])
    .build()
}

/// A pistol: a 0.08 x 0.15 x 0.25 m box. The pivot (origin) is the grip, where the hand
/// holds it: centred in X and Y, 0.05 m in front of the rear face; the barrel points to -Z.
fn pistol_obj() -> String {
    ObjBuilder::new(
        "pistol",
        "# pistol: 0.08 x 0.15 x 0.25 m. Pivot at the grip (centred in X and Y, 0.05 m from the \
         back); barrel towards -Z.\n",
    )
    .cuboid("metal", [-0.04, -0.075, -0.2], [0.04, 0.075, 0.05], &ALL_SIDES)
    .build()
}

/// A rifle: a 0.08 x 0.18 x 0.9 m box. The pivot (origin) is the grip, a third of the way
/// from the back (0.3 m), centred in X and Y; the barrel points to -Z.
fn rifle_obj() -> String {
    ObjBuilder::new(
        "rifle",
        "# rifle: 0.08 x 0.18 x 0.9 m. Pivot at the grip (centred in X and Y, 0.3 m from the \
         back); barrel towards -Z.\n",
    )
    .cuboid("metal", [-0.04, -0.09, -0.6], [0.04, 0.09, 0.3], &ALL_SIDES)
    .build()
}

/// A bullet impact marker: a 0.15 m cube centred on the origin (`pivot = "origin"`), bright
/// yellow-orange and unlit so it reads on any wall.
fn impact_obj() -> String {
    ObjBuilder::new("impact", "# impact: 0.15 m cube centred on the origin (the hit point).\n")
        .cuboid("spark", [-0.075, -0.075, -0.075], [0.075, 0.075, 0.075], &ALL_SIDES)
        .build()
}

/// Street lamp, full mesh: a 0.12 m square pole 4.46 m high at the origin (the pivot, on the
/// ground), a 0.08 m arm from the pole towards -Z up to z = -1.5 m, and under its end a
/// 0.3 x 0.14 x 0.4 m lamp head whose sides and bottom are the unlit pale warm light (its top
/// is the grey hood). 32 triangles.
fn streetlamp_obj() -> String {
    use Side::*;
    ObjBuilder::new(
        "streetlamp",
        "# streetlamp: pole 0.12 x 4.46 m at the origin (pivot on the ground), arm towards -Z \
         reaching z = -1.5 m, lamp head under its end.\n",
    )
    .cuboid("pole", [-0.06, 0.0, -0.06], [0.06, 4.46, 0.06], &[PosX, NegX, PosZ, NegZ, Top])
    .cuboid("pole", [-0.04, 4.38, -1.5], [0.04, 4.46, -0.06], &[PosX, NegX, NegZ, Top, Bottom])
    .cuboid("pole", [-0.15, 4.24, -1.5], [0.15, 4.38, -1.1], &[Top])
    .cuboid("light", [-0.15, 4.24, -1.5], [0.15, 4.38, -1.1], &[PosX, NegX, PosZ, NegZ, Bottom])
    .build()
}

/// Street lamp, far mesh (`lod_model`, drawn from 10 m to the draw distance instead of the
/// lamp's bounding box): the pole's four sides, and the arm and head merged into one bar
/// (sides grey, end and bottom light) inside the full mesh's bounds. 16 triangles.
fn streetlamp_far_obj() -> String {
    use Side::*;
    ObjBuilder::new(
        "streetlamp_far",
        "# streetlamp_far: the far LOD of streetlamp (lod_model in game.toml), same origin.\n",
    )
    .cuboid("pole", [-0.06, 0.0, -0.06], [0.06, 4.46, 0.06], &[PosX, NegX, PosZ, NegZ])
    .cuboid("pole", [-0.08, 4.26, -1.5], [0.08, 4.46, -0.06], &[PosX, NegX])
    .cuboid("light", [-0.08, 4.26, -1.5], [0.08, 4.46, -0.06], &[NegZ, Bottom])
    .build()
}

/// (path under assets/, contents) of the generated M6 props.
fn m6_models() -> Vec<(&'static str, String)> {
    let lamp_mtl = |name: &str| {
        flat_mtl(
            &format!("# {name}: flat colours; the light is unlit (illum 0).\n"),
            &[("pole", LAMP_GREY, false), ("light", LAMP_LIGHT, true)],
        )
    };
    vec![
        ("models/corpse.obj", corpse_obj()),
        (
            "models/corpse.mtl",
            flat_mtl(
                "# corpse: flat colours, the characters' red and face colour.\n",
                &[("body", CHAR_RED, false), ("head", CHAR_FACE, false)],
            ),
        ),
        ("models/pistol.obj", pistol_obj()),
        ("models/pistol.mtl", flat_mtl("# pistol: flat colour.\n", &[("metal", GUN_GREY, false)])),
        ("models/rifle.obj", rifle_obj()),
        ("models/rifle.mtl", flat_mtl("# rifle: flat colour.\n", &[("metal", GUN_GREY, false)])),
        ("models/impact.obj", impact_obj()),
        (
            "models/impact.mtl",
            flat_mtl(
                "# impact: unlit (illum 0) flat colour.\n",
                &[("spark", [1.0, 0.7, 0.15], true)],
            ),
        ),
        ("models/streetlamp.obj", streetlamp_obj()),
        ("models/streetlamp.mtl", lamp_mtl("streetlamp")),
        ("models/streetlamp_far.obj", streetlamp_far_obj()),
        ("models/streetlamp_far.mtl", lamp_mtl("streetlamp_far")),
    ]
}

#[test]
#[ignore = "writes into assets/; run explicitly to regenerate the sample assets"]
fn generate_sample_assets() {
    let a = assets();
    road().save(a.join("textures/road.png")).unwrap();
    sidewalk().save(a.join("textures/sidewalk.png")).unwrap();
    values_tileset().save(a.join("maps/values.png")).unwrap();
    std::fs::write(a.join("maps/values.tsx"), sample_tsx()).unwrap();
    std::fs::write(a.join("maps/test.tmx"), sample_tmx()).unwrap();
    std::fs::write(a.join("maps/city.tmx"), city_tmx()).unwrap();
    for (name, sx, h, sz, wall, roof) in BOXES {
        std::fs::write(a.join(format!("models/{name}.obj")), box_obj(name, sx, h, sz)).unwrap();
        std::fs::write(a.join(format!("models/{name}.mtl")), box_mtl(name, wall, roof)).unwrap();
    }
    for (path, text) in living_models().into_iter().chain(m6_models()) {
        std::fs::write(a.join(path), text).unwrap();
    }
}

#[test]
fn sample_map_is_up_to_date() {
    let a = assets();
    let read = |p: &str| std::fs::read_to_string(a.join(p)).unwrap().replace("\r\n", "\n");
    assert_eq!(read("maps/test.tmx"), sample_tmx(), "regenerate with --ignored");
    assert_eq!(read("maps/values.tsx"), sample_tsx(), "regenerate with --ignored");
    assert_eq!(read("maps/city.tmx"), city_tmx(), "regenerate with --ignored");
    for (name, sx, h, sz, wall, roof) in BOXES {
        assert_eq!(read(&format!("models/{name}.obj")), box_obj(name, sx, h, sz));
        assert_eq!(read(&format!("models/{name}.mtl")), box_mtl(name, wall, roof));
    }
    for (path, text) in living_models().into_iter().chain(m6_models()) {
        assert_eq!(read(path), text, "regenerate with --ignored");
    }
}

/// The street lamps of the city follow the placement rules: on a plain kerb cell next to a
/// road cell, arm (rot) towards that road, the kerb straight and the road in front a plain
/// segment (no junction mouth or crossing), at least 12 m from the next lamp on the same
/// kerb line, and the two sides of a road alternate.
#[test]
fn city_lamps_follow_the_placement_rules() {
    let c = city();
    let lamps = city_lamps(&c.cells);
    let at = |x: i32, z: i32| {
        let n = CITY_N as i32;
        ((0..n).contains(&x) && (0..n).contains(&z)).then(|| c.cells[(z * n + x) as usize])
    };
    let road = |x: i32, z: i32| at(x, z) == Some((0, ROAD, 0));
    assert!((100..300).contains(&lamps.len()), "{} lamps", lamps.len());
    for l in &lamps {
        assert_eq!(l.prefab, "streetlamp");
        let (x, z) = ((l.px / 8) as i32, (l.pz / 8) as i32);
        let (dx, dz) = DIRS[l.rot as usize];
        let at_lamp = format!("lamp at cell ({x}, {z}) rot {}", l.rot);
        // On a plain sidewalk cell (not a ramp, stair, park, road or building).
        assert_eq!(at(x, z), Some((KERB, SIDEWALK, 0)), "{at_lamp}");
        // The arm faces the road: the next cell that way is road, and so is the cell under
        // the arm's end (1.5 m from the pole, which stands 0.5 m from the kerb edge).
        assert!(road(x + dx, z + dz), "{at_lamp}: arm towards the road");
        let (tx, tz) = (l.px as i32 + dx * 6, l.pz as i32 + dz * 6); // 1.5 m = 6 px
        assert!(road(tx.div_euclid(8), tz.div_euclid(8)), "{at_lamp}: arm end over the road");
        // Not at a block corner: the kerb cells on both sides are sidewalk with road in front.
        let (lx, lz) = (dz, dx);
        for s in [-1, 1] {
            let (sx, sz) = (x + lx * s, z + lz * s);
            assert_eq!(at(sx, sz), Some((KERB, SIDEWALK, 0)), "{at_lamp}: next to a corner");
            assert!(road(sx + dx, sz + dz), "{at_lamp}: next to a corner");
        }
        // Not facing a junction mouth: across the 4-cell road, the far side is not road.
        assert!((1..=4).all(|d| road(x + dx * d, z + dz * d)), "{at_lamp}: road width");
        for s in -1..=1 {
            let (fx, fz) = (x + dx * 5 + lx * s, z + dz * 5 + lz * s);
            assert!(!road(fx, fz), "{at_lamp}: faces a junction mouth");
        }
    }
    // Same kerb line (same facing and same row or column): at least 12 m (6 cells) apart.
    let line = |l: &MapObject| if l.rot.is_multiple_of(2) { (l.pz, l.px) } else { (l.px, l.pz) };
    for (i, a) in lamps.iter().enumerate() {
        for b in &lamps[i + 1..] {
            let (la, lb) = (line(a), line(b));
            if a.rot == b.rot && la.0 == lb.0 {
                assert!(la.1.abs_diff(lb.1) >= 6 * 8, "lamps too close: {la:?} {lb:?}");
            }
        }
    }
    // Both sides of the roads are lit, and they alternate (the two grids differ by 8 m).
    for rot in 0..4 {
        assert!(lamps.iter().filter(|l| l.rot == rot).count() > 10, "rot {rot}");
    }
    for l in &lamps {
        let phase = if l.rot == 1 || l.rot == 2 { LAMP_SPACING / 2 } else { 0 };
        assert_eq!((line(l).1 / 8) % LAMP_SPACING, phase);
    }
}

/// The city's road network is connected, every block touches it, and the SOLID cells match
/// the building footprints.
#[test]
fn city_roads_are_connected() {
    let c = city();
    let at = |x: u32, z: u32| c.cells[(z * CITY_N + x) as usize];
    // Flood fill over walkable cells (roads, sidewalks, grass, ramps, platforms).
    let walk = |x: u32, z: u32| at(x, z).2 & SOLID == 0;
    let mut seen = vec![false; (CITY_N * CITY_N) as usize];
    let mut stack = vec![(0u32, 0u32)];
    seen[0] = true;
    while let Some((x, z)) = stack.pop() {
        let n = [(x.wrapping_sub(1), z), (x + 1, z), (x, z.wrapping_sub(1)), (x, z + 1)];
        for (nx, nz) in n {
            if nx < CITY_N && nz < CITY_N && walk(nx, nz) && !seen[(nz * CITY_N + nx) as usize] {
                seen[(nz * CITY_N + nx) as usize] = true;
                stack.push((nx, nz));
            }
        }
    }
    for z in 0..CITY_N {
        for x in 0..CITY_N {
            assert!(!walk(x, z) || seen[(z * CITY_N + x) as usize], "cell ({x}, {z}) unreachable");
        }
    }
    let solid = c.cells.iter().filter(|v| v.2 & SOLID != 0).count();
    let covered: u32 = c
        .placed
        .iter()
        .filter(|p| p.top > 0)
        .map(|p| (p.x.1 - p.x.0 + 1) * (p.z.1 - p.z.0 + 1))
        .sum();
    assert_eq!(solid as u32, covered);
    assert!(c.placed.len() > 150, "{} instances", c.placed.len());
}
