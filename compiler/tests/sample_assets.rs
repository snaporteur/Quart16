//! Compiles the committed sample assets (`assets/`) and checks the result: the small test
//! map (`test.toml`) and the city (`game.toml`).

use std::path::PathBuf;

use tinyengine_compiler::compile::{Compiled, compile, compile_manifest};
use tinyengine_compiler::ir::{FACE_HORIZONTAL, IrGame};
use tinyengine_compiler::roads::{NODE_DEAD_END, NODE_JUNCTION, ROAD_DIR_SHIFT, ROAD_POS_ONE};
use tinyengine_compiler::{emit_c, report};

fn assets() -> PathBuf {
    PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("../assets")
}

/// The small test map.
fn sample() -> Compiled {
    compile_manifest(&assets(), "test.toml").expect("the sample assets compile")
}

fn prefab<'a>(g: &'a IrGame, name: &str) -> &'a tinyengine_compiler::ir::IrPrefab {
    g.prefabs.iter().find(|p| p.name == name).unwrap()
}

#[test]
fn sample_compiles_without_warnings() {
    let c = sample();
    assert!(c.warnings.is_empty(), "{:?}", c.warnings);
    let g = &c.game;
    let names: Vec<&str> = g.prefabs.iter().map(|p| p.name.as_str()).collect();
    assert_eq!(
        names,
        [
            "building_a",
            "building_b",
            "ramp",
            "player",
            "block_tall",
            "block_long",
            "block_low",
            "pedestrian",
            "car"
        ]
    );
    assert_eq!((g.map.cw, g.map.ch), (2, 2));
    assert_eq!(g.textures.len(), 2);
    // Only building_a and the car have more than 12 triangles, so only they get a box LOD.
    assert!(prefab(g, "building_a").mesh_box.is_some());
    assert!(prefab(g, "car").mesh_box.is_some());
    assert!(prefab(g, "pedestrian").mesh_box.is_none());
    assert!(prefab(g, "building_b").mesh_box.is_none());
    // building_b's walls are textured.
    assert!(g.meshes[usize::from(prefab(g, "building_b").mesh_full)].has_uvs);
}

#[test]
fn sample_meshes_face_outward_and_sit_on_their_pivot() {
    let g = sample().game;
    for m in &g.meshes {
        assert_eq!(m.bmin[1], 0, "{}: pivot at the bottom", m.name);
        assert!(i32::from(m.bmin[0]) + i32::from(m.bmax[0]) <= 1, "{}: centred in X", m.name);
        assert!(i32::from(m.bmin[2]) + i32::from(m.bmax[2]) <= 1, "{}: centred in Z", m.name);
        // Every part of the sample models is convex around a point a quarter of the way up.
        let c = [0.0, (f64::from(m.bmax[1]) / 4.0), 0.0];
        for f in &m.faces {
            let centroid: [f64; 3] = std::array::from_fn(|k| {
                f.v.iter().map(|&i| f64::from(m.verts[usize::from(i)][k])).sum::<f64>() / 3.0
            });
            let d: f64 = (0..3).map(|k| (centroid[k] - c[k]) * f64::from(f.n[k])).sum();
            assert!(d > 0.0, "{}: face {:?} points inward", m.name, f);
            assert_eq!(f.flags & FACE_HORIZONTAL != 0, f.n[1].abs() == 127, "{}", m.name);
        }
    }
    let player = &g.meshes[usize::from(prefab(&g, "player").mesh_full)];
    assert_eq!(player.bmax, [64, 461, 38]); // 0.25, 1.8, 0.15 m in 8.8
}

#[test]
fn sample_map_has_roads_sidewalks_buildings_and_a_ramp() {
    let g = sample().game;
    let m = &g.map;
    let cell = |x, z| m.cell(x, z).unwrap();
    let road = g.grounds[0].material;
    let sidewalk = g.grounds[1].material;
    // Road crossing at height 0, sidewalks one 0.25 m step up.
    assert_eq!((cell(15, 3).height, cell(15, 3).ground), (0, road));
    assert_eq!((cell(12, 3).height, cell(12, 3).ground), (1, sidewalk));
    // A building footprint: solid, no floor, 9 m above the kerb.
    assert_eq!((cell(5, 5).height, cell(5, 5).flags), (37, 0x05));
    // Ramp: stair cells rising 2 steps (0.5 m) per cell, then the platform.
    let ramp: Vec<u8> = (21..=25).map(|x| cell(x, 24).height).collect();
    assert_eq!(ramp, [3, 5, 7, 9, 9]);
    assert_eq!(cell(22, 25).flags, 0x06);
    // Instances: 6, each in the chunk holding its position.
    let n: usize = m.chunks.iter().map(|c| c.instances.len()).sum();
    assert_eq!(n, 6);
    let r = &m.chunks[3].instances[1];
    assert_eq!((r.prefab, r.x, r.y, r.z), (2, 14 * 256, 64, 18 * 256));
    // Spawn on the road, facing south.
    assert_eq!(g.spawn.pos, [31 << 16, 0, 24 << 16]);
    assert_eq!(g.spawn.yaw, 0x8000);
}

#[test]
fn emitted_c_matches_the_contract_shape() {
    let g = sample().game;
    let c = emit_c::emit_data_c(&g);
    for needle in [
        "#include \"data.h\"",
        "static const e_palette s_palettes[1]",
        "static const uint16_t s_shade_rows[128]",
        "static const uint16_t s_pvs[128]",
        "const e_game_data g_game_data = {",
        ".version=E_ASSETS_VERSION",
        ".impostor_texture=E_NO_TEXTURE",
        ".packed=NULL,.pvs=&s_pvs[0]",
    ] {
        assert!(c.contains(needle), "data.c lacks {needle:?}");
    }
    let h = emit_c::emit_data_h(&g).unwrap();
    assert!(h.contains("#define DATA_PREFAB_BUILDING_A 0"));
    assert!(h.contains("#define DATA_PLAYER_PREFAB 3"));
    assert!(h.contains("extern const e_game_data g_game_data;"));
}

#[test]
fn exceeded_budgets_fail_with_every_reason() {
    let g = sample().game;
    let ok = report::Limits {
        flash_bytes: 512 * 1024,
        max_tris_per_prefab: 256,
        max_verts_per_prefab: 512,
    };
    report::check(&g, &ok).unwrap();
    let tight = report::Limits {
        flash_bytes: 16 * 1024,
        max_tris_per_prefab: 10,
        max_verts_per_prefab: 512,
    };
    let err = report::check(&g, &tight).unwrap_err().to_string();
    assert!(err.contains("flash budget exceeded"), "{err}");
    assert!(err.contains("prefab \"building_a\": 20 triangles > max_tris_per_prefab 10"), "{err}");
    assert!(err.contains("prefab \"player\": 12 triangles"), "{err}");
    assert!(!err.contains("\"building_b\""), "{err}");
}

#[test]
fn city_compiles_with_a_pvs() {
    let c = compile(&assets()).expect("the city compiles");
    assert!(c.warnings.is_empty(), "{:?}", c.warnings);
    let g = &c.game;
    assert_eq!((g.map.cw, g.map.ch), (8, 8));
    // Same prefabs and grounds as the small map, so the same data.h macros.
    assert_eq!(g.prefabs.len(), 9);
    assert_eq!(g.player_prefab, 3);
    // 32 masks per chunk; every mask holds its own chunk, and the PVS culls something.
    let n = tinyengine_compiler::pvs::PVS_MASKS;
    for ch in &g.map.chunks {
        assert_eq!(ch.pvs.len(), n);
        assert!(ch.pvs.iter().all(|&m| m & (1 << 4) != 0));
    }
    for l in 0..2 {
        assert!(c.pvs.visible[l] * 10 < c.pvs.candidates[l] * 9, "{:?}", c.pvs);
    }
    // The low eyes see no more than the high ones.
    assert!(c.pvs.visible[0] <= c.pvs.visible[1]);
    // The packed LUT is far below the 32 KB of a full 8 x 8 x 256 table.
    let lut = &g.shade_lut;
    assert_eq!(lut.ncolors, g.palette_used);
    assert!(lut.shade.len() * 2 < 16 * 1024);
    // Flash: well within the budget.
    let total = emit_c::sizes(g).total();
    assert!(total < 128 * 1024, "{total} bytes");
}

// ---------------------------------------------------------------------------------------------
// Road graph.
// ---------------------------------------------------------------------------------------------

/// Is the point (road position units, 1/16 m) on a cell of the `road` ground?
fn on_road(g: &IrGame, x: i64, z: i64) -> bool {
    let road = g.grounds.iter().find(|gr| gr.name == "road").unwrap().material;
    let cell = 2 * ROAD_POS_ONE;
    g.map.cell(x.div_euclid(cell), z.div_euclid(cell)).is_some_and(|c| c.ground == road)
}

/// Every point of the segment a-b, every 1/16 m, is on a road cell.
fn segment_on_road(g: &IrGame, a: (i64, i64), b: (i64, i64)) -> Result<(), (i64, i64)> {
    let n = (b.0 - a.0).abs().max((b.1 - a.1).abs()).max(1);
    for i in 0..=n {
        let p = (a.0 + (b.0 - a.0) * i / n, a.1 + (b.1 - a.1) * i / n);
        if !on_road(g, p.0, p.1) {
            return Err(p);
        }
    }
    Ok(())
}

/// The invariants of a road graph: indices, sorted outgoing lanes, right-hand offsets, every
/// lane and every junction crossing on road cells, an exit at every node.
fn check_road_graph(g: &IrGame) {
    let r = &g.roads;
    assert!(!r.nodes.is_empty());
    for (i, n) in r.nodes.iter().enumerate() {
        assert!(n.nout >= 1, "node {i} has no exit");
        assert_eq!(n.nout == 1, n.flags & NODE_DEAD_END != 0, "node {i}");
        for k in r.out_lanes(i) {
            assert_eq!(usize::from(r.lanes[k].from), i);
        }
        assert!(on_road(g, n.x.into(), n.z.into()), "node {i} is off the road");
    }
    let total: usize = r.nodes.iter().map(|n| usize::from(n.nout)).sum();
    assert_eq!(total, r.lanes.len());
    let one = 1i64 << ROAD_DIR_SHIFT;
    for (i, l) in r.lanes.iter().enumerate() {
        let a = (i64::from(l.x0), i64::from(l.z0));
        let b = (i64::from(l.x1), i64::from(l.z1));
        segment_on_road(g, a, b).unwrap_or_else(|p| panic!("lane {i} leaves the road at {p:?}"));
        // Direction, length and heading agree (forward is (-sin, -cos) of the heading).
        let len = (b.0 - a.0).abs() + (b.1 - a.1).abs(); // axis-aligned lanes
        assert_eq!(i64::from(l.length), len, "lane {i}");
        assert_eq!(
            (i64::from(l.dx) * len, i64::from(l.dz) * len),
            ((b.0 - a.0) * one, (b.1 - a.1) * one),
            "lane {i}"
        );
        let h = f64::from(l.heading) / 65536.0 * std::f64::consts::TAU;
        assert!((-h.sin() - f64::from(l.dx) / one as f64).abs() < 1e-6, "lane {i}");
        assert!((-h.cos() - f64::from(l.dz) / one as f64).abs() < 1e-6, "lane {i}");
        // The reverse lane: same segment, other way, a lane width to the left.
        let rv = &r.lanes[usize::from(l.reverse)];
        assert_eq!(usize::from(rv.reverse), i);
        assert_eq!((rv.from, rv.to), (l.to, l.from));
        let (rx, rz) = (-i64::from(l.dz), i64::from(l.dx)); // right of the direction, Q14
        let off = (a.0 - i64::from(rv.x1), a.1 - i64::from(rv.z1));
        assert_eq!(
            (off.0 * one, off.1 * one),
            (rx * i64::from(l.width), rz * i64::from(l.width)),
            "lane {i} is not on the right of its road"
        );
        // Every exit is reachable through the end node on road cells.
        let exits = r.exits(i);
        assert!(!exits.is_empty());
        for e in exits {
            let s = &r.lanes[e];
            segment_on_road(g, b, (i64::from(s.x0), i64::from(s.z0)))
                .unwrap_or_else(|p| panic!("lane {i} -> {e} leaves the road at {p:?}"));
        }
    }
}

#[test]
fn sample_road_graph_is_a_cross() {
    let g = sample().game;
    check_road_graph(&g);
    let r = &g.roads;
    assert_eq!((r.nodes.len(), r.lanes.len(), r.dead_ends()), (5, 8, 4));
    assert_eq!(r.components.len(), 1);
    // The junction of the crossing: cells 14-17 both ways, centre (32, 32) m.
    let j = &r.nodes[2];
    assert_eq!((j.x, j.z, j.nout, j.flags), (512, 512, 4, NODE_JUNCTION));
    let h = emit_c::emit_data_h(&g).unwrap();
    assert!(h.contains("#define DATA_PREFAB_PEDESTRIAN 7"), "{h}");
    assert!(h.contains("#define DATA_PREFAB_CAR 8"), "{h}");
    assert!(h.contains("#define DATA_GROUND_SIDEWALK 1"), "{h}");
    assert!(h.contains("#define DATA_ROAD_LANE_COUNT 8"), "{h}");
}

#[test]
fn city_road_graph_is_connected_and_stays_on_the_roads() {
    let c = compile(&assets()).unwrap();
    let g = &c.game;
    check_road_graph(g);
    let r = &g.roads;
    assert_eq!(r.components.len(), 1, "{}", report::roads_line(r));
    // Every road cell of the city lies in a node area or within a lane width of a lane.
    let road = g.grounds[0].material;
    for z in 0..128i64 {
        for x in 0..128i64 {
            if g.map.cell(x, z).unwrap().ground != road {
                continue;
            }
            let (px, pz) = (x * 32 + 16, z * 32 + 16);
            let in_node = r.nodes.iter().any(|n| {
                (px - i64::from(n.x)).abs() <= i64::from(n.hx)
                    && (pz - i64::from(n.z)).abs() <= i64::from(n.hz)
            });
            let near_lane = r.lanes.iter().any(|l| {
                let (x0, x1) = (i64::from(l.x0.min(l.x1)), i64::from(l.x0.max(l.x1)));
                let (z0, z1) = (i64::from(l.z0.min(l.z1)), i64::from(l.z0.max(l.z1)));
                let w = i64::from(l.width);
                px >= x0 - w && px <= x1 + w && pz >= z0 - w && pz <= z1 + w
            });
            assert!(in_node || near_lane, "road cell ({x}, {z}) is covered by no lane or node");
        }
    }
    assert!(report::roads_line(r).contains("connected"));
    assert!(emit_c::sizes(g).roads > 0);
}

#[test]
fn roads_can_be_disabled() {
    // A copy of the assets whose test manifest turns the graph off.
    let dir = tempfile::tempdir().unwrap();
    let (src, tmp) = (assets(), dir.path().to_path_buf());
    for sub in ["models", "textures", "maps"] {
        std::fs::create_dir(tmp.join(sub)).unwrap();
        for e in std::fs::read_dir(src.join(sub)).unwrap() {
            let p = e.unwrap().path();
            std::fs::copy(&p, tmp.join(sub).join(p.file_name().unwrap())).unwrap();
        }
    }
    std::fs::copy(src.join("game.toml"), tmp.join("game.toml")).unwrap();
    let text = std::fs::read_to_string(src.join("test.toml")).unwrap();
    let text = text.replace("extends = \"game.toml\"", "extends = \"game.toml\"\nroads = false");
    std::fs::write(tmp.join("t.toml"), text).unwrap();
    let c = compile_manifest(&tmp, "t.toml").unwrap();
    assert!(c.game.roads.nodes.is_empty());
    let data_c = emit_c::emit_data_c(&c.game);
    assert!(data_c.contains(".roads=NULL"));
    assert!(!data_c.contains("s_road_nodes"));
}

/// A copy of the assets in a temp dir, with `t.toml` = test.toml plus `extra` appended.
fn assets_with(extra: &str) -> (tempfile::TempDir, PathBuf) {
    let dir = tempfile::tempdir().unwrap();
    let (src, tmp) = (assets(), dir.path().to_path_buf());
    for sub in ["models", "textures", "maps"] {
        std::fs::create_dir(tmp.join(sub)).unwrap();
        for e in std::fs::read_dir(src.join(sub)).unwrap() {
            let p = e.unwrap().path();
            std::fs::copy(&p, tmp.join(sub).join(p.file_name().unwrap())).unwrap();
        }
    }
    std::fs::copy(src.join("game.toml"), tmp.join("game.toml")).unwrap();
    let text = std::fs::read_to_string(src.join("test.toml")).unwrap() + extra;
    std::fs::write(tmp.join("t.toml"), text).unwrap();
    (dir, tmp)
}

#[test]
fn fog_defaults_to_12_26_and_the_sky() {
    let g = sample().game;
    assert_eq!(g.fog_start, 12 << 16);
    assert_eq!(g.fog_end, 26 << 16);
    assert_eq!(g.fog_color, g.sky);
}

#[test]
fn fog_is_configurable() {
    let (_d, tmp) = assets_with("\n[fog]\nstart = 4.0\nend = 18.5\ncolor = \"#ff0000\"\n");
    let c = compile_manifest(&tmp, "t.toml").unwrap();
    assert_eq!(c.game.fog_start, 4 << 16);
    assert_eq!(c.game.fog_end, (37 << 16) / 2);
    // The last fog level of the shade LUT is the fog colour, not the sky.
    let lut = &c.game.shade_lut;
    let red = c.game.fog_color.to_rgb565();
    assert_eq!(red, 0xF800);
    assert!(lut.row(15, 0).iter().all(|&p| p == red));
    assert!(lut.row(15, 7).iter().all(|&p| p == red));
    let data_c = emit_c::emit_data_c(&c.game);
    assert!(data_c.contains(".fog_start=262144"), "{}", &data_c[data_c.len() - 600..]);
    assert!(data_c.contains(".fog_color=0xF800"));
}

#[test]
fn fog_can_be_turned_off() {
    let (_d, tmp) = assets_with("\n[fog]\nenabled = false\n");
    let c = compile_manifest(&tmp, "t.toml").unwrap();
    assert_eq!(c.game.fog_start, 26 << 16);
    assert_eq!(c.game.fog_end, 26 << 16);
}

#[test]
fn fog_rejects_a_bad_range() {
    for bad in ["start = 20.0\nend = 10.0", "end = 30.0", "start = -1.0"] {
        let (_d, tmp) = assets_with(&format!("\n[fog]\n{bad}\n"));
        match compile_manifest(&tmp, "t.toml") {
            Ok(_) => panic!("{bad}: accepted"),
            Err(err) => assert!(format!("{err:#}").contains("fog"), "{bad}: {err:#}"),
        }
    }
}
