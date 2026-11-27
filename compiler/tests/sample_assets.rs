//! Compiles the committed sample assets (`assets/`) and checks the result: the small test
//! map (`test.toml`) and the city (`game.toml`).

use std::path::PathBuf;

use tinyengine_compiler::compile::{Compiled, compile, compile_manifest};
use tinyengine_compiler::ir::{FACE_HORIZONTAL, IrGame};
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
        ["building_a", "building_b", "ramp", "player", "block_tall", "block_long", "block_low"]
    );
    assert_eq!((g.map.cw, g.map.ch), (2, 2));
    assert_eq!(g.textures.len(), 2);
    // Only building_a has more than 12 triangles, so only it gets a box LOD.
    assert!(prefab(g, "building_a").mesh_box.is_some());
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
    assert_eq!(g.prefabs.len(), 7);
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
