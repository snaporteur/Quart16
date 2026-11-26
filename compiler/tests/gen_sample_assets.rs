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

fn layer_csv(f: impl Fn(u32, u32) -> u32) -> String {
    let rows: Vec<String> = (0..N)
        .map(|z| {
            // Value v is local tile v (gid v + 1); value 0 is an empty tile.
            let row: Vec<String> = (0..N)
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

fn sample_tmx() -> String {
    let mut objects = String::new();
    for (i, p) in PLACED.iter().enumerate() {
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
<map version="1.10" tiledversion="1.10.2" orientation="orthogonal" renderorder="right-down" width="{N}" height="{N}" tilewidth="8" tileheight="8" infinite="0" nextlayerid="5" nextobjectid="{next}">
 <tileset firstgid="1" source="values.tsx"/>
 <layer id="1" name="height" width="{N}" height="{N}">
  <data encoding="csv">
{height}
</data>
 </layer>
 <layer id="2" name="ground" width="{N}" height="{N}">
  <data encoding="csv">
{ground}
</data>
 </layer>
 <layer id="3" name="flags" width="{N}" height="{N}">
  <data encoding="csv">
{flags}
</data>
 </layer>
 <objectgroup id="4" name="instances">
{objects} </objectgroup>
</map>
"#,
        next = PLACED.len() + 1,
        height = layer_csv(|x, z| cell(x, z).0),
        ground = layer_csv(|x, z| cell(x, z).1),
        flags = layer_csv(|x, z| cell(x, z).2),
    )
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
}

#[test]
fn sample_map_is_up_to_date() {
    let a = assets();
    let read = |p: &str| std::fs::read_to_string(a.join(p)).unwrap().replace("\r\n", "\n");
    assert_eq!(read("maps/test.tmx"), sample_tmx(), "regenerate with --ignored");
    assert_eq!(read("maps/values.tsx"), sample_tsx(), "regenerate with --ignored");
}
