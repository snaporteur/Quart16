//! Tests of the map pass, on scenes written to a temporary directory.

use std::collections::HashMap;
use std::path::Path;

use anyhow::Result;
use serde_json::json;

use super::instances::chunk_bounds;
use super::terrain::cell_flags;
use super::{MapContext, Sphere, build_map, spawn};
use crate::ir::{
    CELL_CROSSING, CELL_NO_FLOOR, CELL_SLOPED, CELL_STEEP, CELL_WALK, CELL_WATER, CHUNK_CELLS,
    IrCell, IrChunk, IrInstance, IrMap, IrPlane, IrProp, VOL_BLOCKS, VOL_ZONE, rotate_y,
    rotate_ypr, to_fx,
};
use crate::light::Lighting;
use crate::source::pgm::Pgm;
use crate::source::scene::Scene;
use crate::source::terrain::TerrainGrids;
use crate::source::terrain::surface_at;
use crate::source::volume::Volume;

/// Material i of the terrain is library material 10 + i.
const GROUND_MATERIALS: [u8; 4] = [10, 11, 12, 13];
/// The texts of the test project, for the `"text:"` props.
const TEXT_NAMES: [&str; 2] = ["bakery", "florist"];

/// A `w` x `h` scene: ground = x % 4, height 1 in column 0, flags 1 on cell (1, 0), plus
/// `extra` merged at the top level.
fn scene(w: usize, h: usize, extra: serde_json::Value) -> serde_json::Value {
    let n = w * h;
    let mut s = json!({
        "format": "tinyengine.scene", "version": 5,
        "size": [w, h],
        "terrain": {
            "materials": ["road", "sidewalk", "grass", "concrete"],
            "ground": (0..n).map(|i| (i % w) % 4).collect::<Vec<_>>(),
            "heights": (0..n).map(|i| if i % w == 0 { json!(1) } else { json!(0) })
                .collect::<Vec<_>>(),
            "flags": (0..n).map(|i| if i == 1 { 1 } else { 0 }).collect::<Vec<_>>(),
        },
        "spawns": { "start": { "pos": [3.0, 5.0], "yaw": 90 } },
    });
    for (k, v) in extra.as_object().unwrap() {
        s[k] = v.clone();
    }
    s
}

/// Writes `t.scene.json` and its terrain images into `dir`: the test scenes keep their
/// grids in `terrain.ground` / `heights` (a number or 4 corners) / `flags` for brevity.
fn write(dir: &Path, mut v: serde_json::Value) -> std::path::PathBuf {
    let t = v["terrain"].as_object_mut().unwrap();
    let take = |t: &mut serde_json::Map<String, serde_json::Value>, k: &str| {
        t.remove(k).map(|a| a.as_array().unwrap().clone()).unwrap_or_default()
    };
    let (ground, heights, flags) = (take(t, "ground"), take(t, "heights"), take(t, "flags"));
    let walk = take(t, "walk");
    let byte = |v: &serde_json::Value| v.as_u64().unwrap() as u8;
    let grids = TerrainGrids {
        ground: ground.iter().map(byte).collect(),
        corners: heights
            .iter()
            .map(|h| match h.as_array() {
                Some(c) => [byte(&c[0]), byte(&c[1]), byte(&c[2]), byte(&c[3])],
                None => [byte(h); 4],
            })
            .collect(),
        flags: flags.iter().map(byte).collect(),
        walk: walk.iter().map(byte).collect(),
    };
    let size = v["size"].as_array().unwrap().clone();
    let (w, h) = (size[0].as_u64().unwrap() as usize, size[1].as_u64().unwrap() as usize);
    let path = dir.join("t.scene.json");
    std::fs::write(&path, v.to_string()).unwrap();
    let [g, hs, fl, wk] = grids.to_images(w, h);
    g.save(&dir.join("t.scene.ground.pgm")).unwrap();
    hs.save(&dir.join("t.scene.heights.pgm")).unwrap();
    if !grids.flags.is_empty() {
        fl.save(&dir.join("t.scene.flags.pgm")).unwrap();
    }
    if !grids.walk.is_empty() {
        wk.save(&dir.join("t.scene.walk.pgm")).unwrap();
    }
    path
}

fn build(v: serde_json::Value) -> Result<(Scene, IrMap)> {
    let dir = tempfile::tempdir().unwrap();
    let s = Scene::load(&write(dir.path(), v))?;
    let index: HashMap<String, u16> = [("box".to_string(), 0u16), ("tower".to_string(), 1)].into();
    let spheres = [
        Sphere { center: [0.0, 1.0, 0.0], radius: 1.5 },
        Sphere { center: [2.0, 8.0, 0.0], radius: 9.0 },
    ];
    let light =
        Lighting::new(&crate::source::scene::Sun { direction: [0.0, -1.0, 0.0], ambient: 0.25 });
    // The tower: a 2 x 4 m wall, a zone in front of it and an occluder.
    let vol = |v: serde_json::Value| -> Volume {
        serde_json::from_value::<crate::source::volume::VolumeDef>(v).unwrap().check().unwrap()
    };
    let tower = vec![
        vol(json!({ "role": "collision", "base": [[-1, -2], [1, -2], [1, 2], [-1, 2]],
                    "bottom": 0, "top": [3, 3, 4, 4] })),
        vol(json!({ "role": "zone", "tag": "shop", "base": [[-1, 2], [1, 2], [0, 3]],
                    "bottom": 0, "top": 2 })),
        vol(json!({ "role": "occluder", "base": [[-1, -1], [1, -1], [1, 1]],
                    "bottom": 0, "top": 1 })),
    ];
    let prefab_volumes = vec![Vec::new(), tower];
    // Prop keys of the scene, its name and spawns, and a second scene "shop".
    let keys: Vec<String> = s
        .instances
        .iter()
        .flat_map(|i| i.props.keys().cloned())
        .collect::<std::collections::BTreeSet<_>>()
        .into_iter()
        .collect();
    let names = vec!["t".to_string(), "u_shop".to_string()];
    let spawns = vec![
        s.spawns.keys().cloned().collect::<Vec<_>>(),
        vec!["back".to_string(), "entrance".to_string()],
    ];
    let ctx = MapContext {
        prefab_index: &index,
        prefab_spheres: &spheres,
        ground_materials: &GROUND_MATERIALS,
        light: &light,
        prefab_volumes: &prefab_volumes,
        prop_keys: &keys,
        scene_names: &names,
        spawn_names: &spawns,
        scene_index: 0,
        text_names: &TEXT_NAMES.map(String::from),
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
    // Ground 0 → material 10; flags 1 = no draw.
    assert_eq!(m.cell(0, 0).unwrap(), IrCell { height: 1, ground: 10, flags: 0, slope: 0 });
    assert_eq!(
        m.cell(1, 0).unwrap(),
        IrCell { height: 0, ground: 11, flags: CELL_NO_FLOOR, slope: 0 }
    );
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
    assert!(format!("{:#}", cell_flags(2).unwrap_err()).contains("collision volumes"));
    assert!(format!("{:#}", cell_flags(4).unwrap_err()).contains("four corner heights"));
    assert_eq!(cell_flags(8).unwrap(), CELL_WATER);
    assert_eq!(cell_flags(9).unwrap(), CELL_WATER | CELL_NO_FLOOR);
    assert!(cell_flags(16).is_err());
}

#[test]
fn instances_go_to_their_chunk_in_local_coordinates() {
    let inst = json!({ "entities": [
        { "id": "a", "object": "box", "pos": [10.0, 0.0, 6.0], "yaw": 90 },
        { "id": "b", "object": "tower", "pos": [36.0, 0.5, 4.0] },
        { "id": "c", "object": "box", "pos": [2.0, 0.0, 2.0], "yaw": -180 },
    ]});
    let (_, m) = build(scene(32, 16, inst)).unwrap();
    let c0 = &m.chunks[0].instances;
    let c1 = &m.chunks[1].instances;
    assert_eq!((c0.len(), c1.len()), (2, 1));
    assert_eq!(
        c0[0],
        IrInstance {
            prefab: 0,
            x: 10 * 256,
            y: 0,
            z: 6 * 256,
            yaw: 0x4000,
            pitch: 0,
            roll: 0,
            entity: 0,
            reach: 0
        }
    );
    assert_eq!(
        c1[0],
        IrInstance {
            prefab: 1,
            x: 4 * 256,
            y: 128,
            z: 4 * 256,
            yaw: 0,
            pitch: 0,
            roll: 0,
            entity: 0,
            reach: 0
        }
    );
    assert_eq!(c0[1].yaw, 0x8000);
    // Chunk 1 box: the tower sphere is centred at (4+2, 0.5+8, 4) with radius 9.
    assert_eq!(m.chunks[1].bmin, [-3 * 256, -128, -5 * 256]);
    assert_eq!(m.chunks[1].bmax, [8192, (17.5 * 256.0) as i16, 8192]);
}

#[test]
fn instances_place_their_volumes_props_and_ids() {
    let inst = json!({ "entities": [
        { "id": "a_box", "object": "box", "pos": [10.0, 0.0, 6.0], "props": { "price": 7 } },
        { "id": "tower_1", "object": "tower", "pos": [31.0, 0.5, 4.0], "yaw": 90,
          "props": { "price": -2, "level": 3 } },
    ]});
    let (_, m) = build(scene(48, 16, inst)).unwrap();
    // Instances are numbered chunk after chunk: the box (chunk 0) is 0, the tower 1.
    assert_eq!(m.instance_ids, [("a_box".to_string(), 0), ("tower_1".to_string(), 1)]);
    assert_eq!(m.prop_keys, ["level", "price"]);
    assert_eq!(
        m.props,
        [
            IrProp { instance: 0, key: 1, value: 7 },
            IrProp { instance: 1, key: 0, value: 3 },
            IrProp { instance: 1, key: 1, value: -2 },
        ]
    );
    assert_eq!(m.tags, ["shop"]);
    // The wall and the zone go to the engine; the wall and the occluder hide.
    assert_eq!(m.volumes.len(), 2);
    assert_eq!(m.occluders.len(), 2);
    let wall = &m.volumes[0];
    assert_eq!((wall.instance, wall.flags, wall.tag), (1, VOL_BLOCKS, 0));
    // A quarter turn left takes (x, z) to (z, -x): the wall spans X 29-33, Z 3-5 m.
    let f = |v: f64| to_fx(v);
    let mut pts = wall.pts.clone();
    pts.sort();
    assert_eq!(pts, [[f(29.0), f(3.0)], [f(29.0), f(5.0)], [f(33.0), f(3.0)], [f(33.0), f(5.0)]]);
    // The top rises 1 m towards +Z of the object, now towards +X of the world.
    assert_eq!((wall.top.gx, wall.top.gz), ((1 << 16) / 4, 0));
    assert_eq!(wall.bottom, IrPlane { h0: 1 << 15, gx: 0, gz: 0 });
    let zone = &m.volumes[1];
    assert_eq!((zone.flags, zone.tag), (VOL_ZONE, 1));
    // The wall's cells (14-16, 1-2) are in chunks 0 and 1; the zone (X 33-34, Z 3-5 m)
    // is in chunk 1 only.
    let refs = |c: usize| {
        m.chunks[c].vols.iter().map(|r| (r.volume, r.x0, r.z0, r.x1, r.z1)).collect::<Vec<_>>()
    };
    assert_eq!(refs(0), [(0, 14, 1, 15, 2)]);
    assert_eq!(refs(1), [(0, 0, 1, 0, 2), (1, 0, 1, 0, 2)]);
    // Scene and spawn references become indices; a spawn is looked up in the scene the
    // same instance names, else in its own.
    let refs = json!({ "entities": [
        { "id": "d1", "object": "box", "pos": [1, 0, 1],
          "props": { "to": "scene:u_shop", "at": "spawn:entrance" } },
        { "id": "d2", "object": "box", "pos": [3, 0, 1], "props": { "at": "spawn:start" } },
    ]});
    let (_, m) = build(scene(16, 16, refs)).unwrap();
    let v: Vec<i32> = m.props.iter().map(|p| p.value).collect();
    assert_eq!(v, [1, 1, 0]); // d1: at = entrance (1 in u_shop), to = scene 1; d2: start
    let bad = json!({ "entities": [{ "id": "d", "object": "box", "pos": [1, 0, 1],
                                      "props": { "to": "scene:nowhere" } }] });
    assert!(err(scene(16, 16, bad)).contains("is not compiled"));
    let bad = json!({ "entities": [{ "id": "d", "object": "box", "pos": [1, 0, 1],
                                      "props": { "to": "scene:u_shop", "at": "spawn:start" } }] });
    assert!(err(scene(16, 16, bad)).contains("is not in scene \"u_shop\""));
    // A text reference becomes the index of the text.
    let sign = json!({ "entities": [{ "id": "s", "object": "box", "pos": [1, 0, 1],
                                       "props": { "label": "text:florist" } }] });
    let (_, m) = build(scene(16, 16, sign)).unwrap();
    assert_eq!(m.props[0].value, 1);
    let bad = json!({ "entities": [{ "id": "s", "object": "box", "pos": [1, 0, 1],
                                      "props": { "label": "text:butcher" } }] });
    assert!(err(scene(16, 16, bad)).contains("is not in the project's `texts`"));
}

#[test]
fn instances_can_be_tilted_without_upright_volumes() {
    let inst = json!({ "entities": [
        { "id": "b", "object": "box", "pos": [10.0, 0.0, 6.0], "pitch": 90, "roll": -45 },
    ]});
    let (_, m) = build(scene(32, 16, inst)).unwrap();
    let i = m.chunks[0].instances[0];
    assert_eq!((i.pitch, i.roll), (0x4000, 0xE000));
    // The box's sphere centre (0, 1, 0) turns with the tilt: pitch 90 takes +Y to +Z.
    let c = rotate_ypr([0.0, 1.0, 0.0], 0, 0x4000, 0);
    assert!(c[0].abs() < 1e-9 && c[1].abs() < 1e-9 && (c[2] - 1.0).abs() < 1e-9);
    let bad =
        json!({ "entities": [{ "id": "t", "object": "tower", "pos": [10, 0, 6], "roll": 5 }] });
    assert!(err(scene(32, 16, bad)).contains("cannot have a pitch or a roll"));
}

#[test]
fn rotated_sphere_centres_follow_the_yaw() {
    // A quarter turn counter-clockwise from above takes +X to -Z.
    let (x, z) = rotate_y(1.0, 0.0, 0x4000);
    assert!(x.abs() < 1e-9 && (z + 1.0).abs() < 1e-9);
    let mut chunk = IrChunk {
        cells: vec![IrCell::default(); 256],
        instances: vec![IrInstance {
            prefab: 0,
            x: 2560,
            y: 0,
            z: 2560,
            yaw: 0x4000,
            pitch: 0,
            roll: 0,
            entity: 0,
            reach: 0,
        }],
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
}

#[test]
fn the_terrain_comes_from_pgm_images() {
    let dir = tempfile::tempdir().unwrap();
    let mut v = scene(16, 16, json!({}));
    v["terrain"]["heights"][17] = json!([1, 2, 3, 4]);
    let path = write(dir.path(), v);
    let s = Scene::load(&path).unwrap();
    assert_eq!(s.grids.corners[17], [1, 2, 3, 4]);
    assert_eq!(s.grids.flags[1], 1);
    // The heights image holds the corners as 2 x 2 blocks: cell (1, 1) at pixels 2-3.
    let img = Pgm::load(&dir.path().join("t.scene.heights.pgm")).unwrap();
    assert_eq!((img.width, img.height), (32, 32));
    assert_eq!(&img.pixels[2 * 32 + 2..2 * 32 + 4], &[1, 2]);
    assert_eq!(&img.pixels[3 * 32 + 2..3 * 32 + 4], &[3, 4]);
    // Without the flags image every flag is 0.
    std::fs::remove_file(dir.path().join("t.scene.flags.pgm")).unwrap();
    assert!(Scene::load(&path).unwrap().grids.flags.iter().all(|&f| f == 0));
    // A wrong size or a missing grid is an error.
    Pgm { width: 16, height: 16, pixels: vec![0; 256] }
        .save(&dir.path().join("t.scene.heights.pgm"))
        .unwrap();
    let e = format!("{:#}", Scene::load(&path).unwrap_err());
    assert!(e.contains("heights image is 16x16 pixels, expected 32x32"), "{e}");
    std::fs::remove_file(dir.path().join("t.scene.ground.pgm")).unwrap();
    let e = format!("{:#}", Scene::load(&path).unwrap_err());
    assert!(e.contains("t.scene.ground.pgm"), "{e}");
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
    let bad = json!({ "entities": [{ "id": "bad", "object": "nope", "pos": [1, 0, 1] }] });
    let e = err(scene(16, 16, bad));
    assert!(e.contains("instance \"bad\"") && e.contains("unknown object \"nope\""), "{e}");
    let dup = json!({ "entities": [
        { "id": "a", "object": "box", "pos": [1, 0, 1] },
        { "id": "a", "object": "box", "pos": [2, 0, 1] },
    ]});
    assert!(err(scene(16, 16, dup)).contains("two entities have the id \"a\""));
    assert!(err(scene(20, 16, json!({}))).contains("multiple of 16"));
    let mut s = scene(16, 16, json!({}));
    s["terrain"]["flags"][2] = json!(16);
    assert!(err(s).contains("cell (2, 0)"));
    let mut s = scene(16, 16, json!({}));
    s["terrain"]["ground"][3] = json!(9);
    assert!(err(s).contains("ground 9: terrain.materials has 4 entries"));
    assert!(err(scene(16, 16, json!({ "colour": 1 }))).contains("unknown field"));
    let p = json!({ "entities": [{ "id": "a", "object": "box", "pos": [1, 0, 1],
                                     "props": { "price": 2.5 } }] });
    assert!(err(scene(16, 16, p)).contains("not a 32-bit integer"));
    let fog = json!({ "environment": { "fog": { "start": 20, "end": 10 } } });
    assert!(err(scene(16, 16, fog)).contains("fog"));
}

#[test]
fn walk_becomes_cell_bits_where_one_can_stand() {
    let mut v = scene(16, 16, json!({}));
    v["terrain"]["walk"] = json!([1, 2, 0].into_iter().cycle().take(256).collect::<Vec<u8>>());
    let (_, m) = build(v.clone()).unwrap();
    let flags = |m: &IrMap, x, z| m.cell(x, z).unwrap().flags & (CELL_WALK | CELL_CROSSING);
    assert_eq!(flags(&m, 0, 0), CELL_WALK);
    assert_eq!(flags(&m, 1, 0), CELL_WALK | CELL_CROSSING);
    assert_eq!(flags(&m, 2, 0), 0);
    // The wall of a tower takes the cells whose centre it covers, unless it can disappear.
    v["terrain"]["walk"] = json!(vec![1; 256]);
    v["entities"] = json!([{ "id": "t", "object": "tower", "pos": [9.0, 0.0, 9.0] }]);
    let (_, m) = build(v.clone()).unwrap();
    assert_eq!((flags(&m, 4, 4), flags(&m, 6, 4)), (0, CELL_WALK));
    // Well above the head, it takes nothing.
    v["entities"][0]["pos"][1] = json!(2.0);
    assert_eq!(flags(&build(v.clone()).unwrap().1, 4, 4), CELL_WALK);
    v["terrain"]["walk"][5] = json!(3);
    assert!(format!("{:#}", build(v).unwrap_err()).contains("cell (5, 0)"));
}
