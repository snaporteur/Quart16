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

/// A square `n` x `n` map: `cell(x, z)` gives (height, ground, flags), `placed` the instances.
fn tmx(n: u32, cell: impl Fn(u32, u32) -> (u32, u32, u32), placed: &[Placed]) -> String {
    let mut objects = String::new();
    for (i, p) in placed.iter().enumerate() {
        // Centre of the footprint in Tiled pixels (4 px per metre).
        let px = (p.x.0 + p.x.1 + 1) * 4;
        let pz = (p.z.0 + p.z.1 + 1) * 4;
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
    tmx(N, cell, &PLACED)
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

fn city_tmx() -> String {
    let c = city();
    tmx(CITY_N, |x, z| c.cells[(z * CITY_N + x) as usize], &c.placed)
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
    for (path, text) in living_models() {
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
    for (path, text) in living_models() {
        assert_eq!(read(path), text, "regenerate with --ignored");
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
