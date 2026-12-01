//! The arrays of one scene and its `e_game_data`. The start scene's arrays keep the plain
//! names (`s_cells`…), the others' carry the scene name (`s_<scene>_cells`…).

use std::fmt::Write as _;

use super::assets::lut_suffix;
use super::layout::{
    E_CHUNK, E_GAME_DATA, E_INSTANCE, E_PROP, E_SLOPE, E_SPAWN, E_VOLREF, E_VOLUME, E_VPLANE, E_VXZ,
};
use super::literals::{comment, fx, list, ptr_or_null, struct_array, vtx};
use super::roads;
use crate::ir::{CHUNK_CELLS, IrGame, IrMap, IrPlane, IrScene, PVS_MASKS};

/// Cells per chunk.
const CHUNK_LEN: usize = CHUNK_CELLS * CHUNK_CELLS;

/// The C object of scene `k`: `g_game_data` for the start scene, else `g_scene_<name>`.
pub(super) fn scene_symbol(g: &IrGame, k: usize) -> String {
    if k == g.start { "g_game_data".into() } else { format!("g_scene_{}", g.scenes[k].name) }
}

/// Emits the arrays and the `e_game_data` of scene `k`.
pub(super) fn scene(o: &mut String, g: &IrGame, k: usize) {
    let sc = &g.scenes[k];
    let p = if k == g.start { String::new() } else { format!("{}_", sc.name) };
    let _ = writeln!(o, "\n/* ===== Scene {k}: {} ===== */", comment(&sc.name));
    cells(o, &p, &sc.map);
    instances(o, g, &p, &sc.map);
    visibility(o, &p, &sc.map);
    slopes(o, &p, &sc.map);
    volumes(o, &p, &sc.map);
    volume_refs(o, &p, &sc.map);
    props(o, &p, &sc.map);
    chunks(o, &p, &sc.map);
    roads::graph(o, &p, &sc.roads);
    spawns(o, &p, sc);
    game_data(o, g, k, &p);
}

/// Instances of every chunk of `m`.
fn instance_count(m: &IrMap) -> usize {
    m.chunks.iter().map(|c| c.instances.len()).sum()
}

fn cells(o: &mut String, p: &str, m: &IrMap) {
    let n = CHUNK_LEN;
    let _ = writeln!(
        o,
        "\n/* Cells, {n} per chunk, chunk after chunk; in a chunk cells[z * {CHUNK_CELLS} + x].\n * \
         height in 0.25 m steps, ground = material, flags E_CELL_*, slope = index into the \
         chunk's slopes. */"
    );
    let _ = writeln!(o, "static const e_cell s_{p}cells[{}] = {{", m.chunks.len() * n);
    let cw = usize::from(m.cw);
    for (ci, c) in m.chunks.iter().enumerate() {
        let _ = writeln!(o, "    /* chunk {ci} ({}, {}) */", ci % cw, ci / cw);
        for row in c.cells.chunks(CHUNK_CELLS) {
            let cells: Vec<String> = row
                .iter()
                .map(|cell| {
                    format!("{{{},{},{},{}}}", cell.height, cell.ground, cell.flags, cell.slope)
                })
                .collect();
            let _ = writeln!(o, "    {},", cells.join(","));
        }
    }
    o.push_str("};\n");
}

fn instances(o: &mut String, g: &IrGame, p: &str, m: &IrMap) {
    let ninst = instance_count(m);
    if ninst > 0 {
        let _ = writeln!(
            o,
            "\n/* Instances: x, y, z relative to the chunk's min corner (8.8 m); yaw: 65536 = one \
             turn, counter-clockwise from above. */"
        );
        let _ = writeln!(o, "static const e_instance s_{p}instances[{ninst}] = {{");
        for (ci, c) in m.chunks.iter().enumerate() {
            for i in &c.instances {
                let v = E_INSTANCE.init(&[
                    ("prefab", i.prefab.to_string()),
                    ("x", i.x.to_string()),
                    ("y", i.y.to_string()),
                    ("z", i.z.to_string()),
                    ("yaw", i.yaw.to_string()),
                    ("pitch", i.pitch.to_string()),
                    ("roll", i.roll.to_string()),
                    ("entity", i.entity.to_string()),
                ]);
                let name = comment(&g.prefabs[usize::from(i.prefab)].name);
                let _ = writeln!(o, "    {v}, /* chunk {ci}: {name} */");
            }
        }
        o.push_str("};\n");
    }
}

/// The PVS masks of the chunks (`pvs.rs`).
fn visibility(o: &mut String, p: &str, m: &IrMap) {
    let npvs: usize = m.chunks.iter().map(|c| c.pvs.len()).sum();
    if npvs > 0 {
        let _ = writeln!(
            o,
            "\n/* Potentially visible sets (workflow/compiler/src/pvs.rs): per chunk, {} masks \
             [eye level][region z][region x];\n * bit (dz + 1) * 3 + dx + 1 is the chunk (cx + \
             dx, cz + dz). */",
            PVS_MASKS
        );
        let _ = writeln!(o, "static const uint16_t s_{p}pvs[{npvs}] = {{");
        for (ci, c) in m.chunks.iter().enumerate() {
            if !c.pvs.is_empty() {
                let items: Vec<String> = c.pvs.iter().map(|v| format!("0x{v:03X}")).collect();
                let _ = writeln!(o, "    /* {ci} */ {},", items.join(","));
            }
        }
        o.push_str("};\n");
        let _ = writeln!(
            o,
            "#if E_FAR_VIEW\n/* The same for the far view: bit (dz + 2) * 5 + dx + 2. */\nstatic \
             const uint32_t s_{p}pvs_far[{npvs}] = {{"
        );
        for (ci, c) in m.chunks.iter().enumerate() {
            if !c.pvs_far.is_empty() {
                let items: Vec<String> = c.pvs_far.iter().map(|v| format!("0x{v:07X}")).collect();
                let _ = writeln!(o, "    /* {ci} */ {},", items.join(","));
            }
        }
        o.push_str("};\n#endif\n");
    }
}

fn slopes(o: &mut String, p: &str, m: &IrMap) {
    let nslopes: usize = m.chunks.iter().map(|c| c.slopes.len()).sum();
    if nslopes > 0 {
        let _ = writeln!(
            o,
            "\n/* Sloped cells: corner heights {{nw, ne, sw, se}} (0.25 m steps) and the light of \
             the triangles\n * NW-NE-SE and NW-SE-SW; grouped by chunk. */"
        );
        let _ = writeln!(o, "static const e_slope s_{p}slopes[{nslopes}] = {{");
        for (ci, c) in m.chunks.iter().enumerate() {
            for sl in &c.slopes {
                let v = E_SLOPE.init(&[("h", list(&sl.h)), ("light", list(&sl.light))]);
                let _ = writeln!(o, "    {v}, /* chunk {ci} */");
            }
        }
        o.push_str("};\n");
    }
}

/// The volumes and their points.
fn volumes(o: &mut String, p: &str, m: &IrMap) {
    if !m.volumes.is_empty() {
        let _ = writeln!(
            o,
            "\n/* Volumes (docs/formats.md 5.1): base points in world metres, counter-clockwise \
             from above. */"
        );
        let npts: usize = m.volumes.iter().map(|v| v.pts.len()).sum();
        let _ = writeln!(o, "static const e_vxz s_{p}vol_pts[{npts}] = {{");
        for (i, v) in m.volumes.iter().enumerate() {
            let pts: Vec<String> =
                v.pts.iter().map(|p| E_VXZ.init(&[("x", fx(p[0])), ("z", fx(p[1]))])).collect();
            let _ = writeln!(o, "    /* {i} */ {},", pts.join(","));
        }
        o.push_str("};\n");
        let plane =
            |p: &IrPlane| E_VPLANE.init(&[("h0", fx(p.h0)), ("gx", fx(p.gx)), ("gz", fx(p.gz))]);
        let mut off = 0usize;
        let rows: Vec<String> = m
            .volumes
            .iter()
            .map(|v| {
                let r = E_VOLUME.init(&[
                    ("pts", format!("&s_{p}vol_pts[{off}]")),
                    ("bottom", plane(&v.bottom)),
                    ("top", plane(&v.top)),
                    ("instance", v.instance.to_string()),
                    ("npts", v.pts.len().to_string()),
                    ("flags", v.flags.to_string()),
                    ("tag", v.tag.to_string()),
                    ("entity", v.entity.to_string()),
                ]);
                off += v.pts.len();
                r
            })
            .collect();
        struct_array(o, &E_VOLUME, &format!("s_{p}volumes"), &rows, |i| {
            let v = &m.volumes[i];
            let id = m.instance_ids.iter().find(|(_, g)| *g == v.instance).map_or("", |x| &x.0);
            format!("instance {} {}", v.instance, comment(id))
        });
    }
}

/// The chunks' volume lists.
fn volume_refs(o: &mut String, p: &str, m: &IrMap) {
    let nrefs: usize = m.chunks.iter().map(|c| c.vols.len()).sum();
    if nrefs > 0 {
        let _ = writeln!(
            o,
            "\n/* Volumes over each chunk, with the local cells (inclusive) of their bounding \
             box; grouped by chunk. */"
        );
        let _ = writeln!(o, "static const e_volref s_{p}volrefs[{nrefs}] = {{");
        for (ci, c) in m.chunks.iter().enumerate() {
            if c.vols.is_empty() {
                continue;
            }
            let items: Vec<String> = c
                .vols
                .iter()
                .map(|r| {
                    E_VOLREF.init(&[
                        ("volume", r.volume.to_string()),
                        ("x0", r.x0.to_string()),
                        ("z0", r.z0.to_string()),
                        ("x1", r.x1.to_string()),
                        ("z1", r.z1.to_string()),
                    ])
                })
                .collect();
            let _ = writeln!(o, "    /* chunk {ci} */ {},", items.join(","));
        }
        o.push_str("};\n");
    }
}

fn props(o: &mut String, p: &str, m: &IrMap) {
    if !m.props.is_empty() {
        let rows: Vec<String> = m
            .props
            .iter()
            .map(|p| {
                E_PROP.init(&[
                    ("instance", p.instance.to_string()),
                    ("key", p.key.to_string()),
                    ("value", format!("{}", p.value)),
                ])
            })
            .collect();
        let _ = writeln!(o, "\n/* Instance props, sorted by instance then key. */");
        struct_array(o, &E_PROP, &format!("s_{p}props"), &rows, |i| {
            comment(&m.prop_keys[usize::from(m.props[i].key)])
        });
    }
}

/// The chunk headers, which point into the arrays above.
fn chunks(o: &mut String, p: &str, m: &IrMap) {
    let n = CHUNK_LEN;
    let cw = usize::from(m.cw);
    let mut off = 0usize;
    let mut vol_off = 0usize;
    let mut pvs_off = 0usize;
    let mut slope_off = 0usize;
    let rows: Vec<String> = m
        .chunks
        .iter()
        .enumerate()
        .map(|(ci, c)| {
            let s = E_CHUNK.init(&[
                ("cells", format!("&s_{p}cells[{}]", ci * n)),
                (
                    "instances",
                    ptr_or_null(!c.instances.is_empty(), format!("&s_{p}instances[{off}]")),
                ),
                ("packed", "NULL".into()),
                ("pvs", ptr_or_null(!c.pvs.is_empty(), format!("&s_{p}pvs[{pvs_off}]"))),
                (
                    "pvs_far",
                    ptr_or_null(
                        !c.pvs_far.is_empty(),
                        format!("E_FAR_PVS(&s_{p}pvs_far[{pvs_off}])"),
                    ),
                ),
                ("slopes", ptr_or_null(!c.slopes.is_empty(), format!("&s_{p}slopes[{slope_off}]"))),
                ("vols", ptr_or_null(!c.vols.is_empty(), format!("&s_{p}volrefs[{vol_off}]"))),
                ("packed_size", "0".into()),
                ("ninstances", c.instances.len().to_string()),
                ("npvs", c.pvs.len().to_string()),
                ("bbox_min", vtx(c.bmin)),
                ("bbox_max", vtx(c.bmax)),
                ("flags", "0".into()),
                ("nslopes", c.slopes.len().to_string()),
                ("nvols", c.vols.len().to_string()),
            ]);
            vol_off += c.vols.len();
            off += c.instances.len();
            pvs_off += c.pvs.len();
            slope_off += c.slopes.len();
            s
        })
        .collect();
    let _ = writeln!(
        o,
        "\n/* Chunks, row-major: chunks[cz * chunks_w + cx]. Boxes in chunk space, 8.8 m. */"
    );
    struct_array(o, &E_CHUNK, &format!("s_{p}chunks"), &rows, |i| {
        format!("({}, {})", i % cw, i / cw)
    });
}

fn spawns(o: &mut String, p: &str, sc: &IrScene) {
    let rows: Vec<String> = sc
        .spawns
        .iter()
        .map(|(_, s)| {
            E_SPAWN.init(&[
                ("pos", format!("{{{}}}", s.pos.map(fx).join(", "))),
                ("yaw", s.yaw.to_string()),
            ])
        })
        .collect();
    let _ = writeln!(o, "\n/* Spawns of the scene, alphabetical. */");
    struct_array(o, &E_SPAWN, &format!("s_{p}spawns"), &rows, |i| comment(&sc.spawns[i].0));
}

/// The root of the scene: `g_game_data` or `g_scene_<name>`.
fn game_data(o: &mut String, g: &IrGame, k: usize, p: &str) {
    let sc = &g.scenes[k];
    let ninst = instance_count(&sc.map);
    let has_roads = !sc.roads.nodes.is_empty();
    let s = &sc.spawn;
    let gd = E_GAME_DATA.init_pretty(&[
        ("version", "E_ASSETS_VERSION".into()),
        ("palettes", format!("s_palettes{}", lut_suffix(sc.lut))),
        ("textures", ptr_or_null(!g.textures.is_empty(), "s_textures".into())),
        ("materials", "s_materials".into()),
        ("meshes", "s_meshes".into()),
        ("prefabs", ptr_or_null(!g.prefabs.is_empty(), "s_prefabs".into())),
        ("chunks", format!("s_{p}chunks")),
        ("npalettes", "1".into()),
        ("ntextures", g.textures.len().to_string()),
        ("nmaterials", g.materials.len().to_string()),
        ("nmeshes", g.meshes.len().to_string()),
        ("nprefabs", g.prefabs.len().to_string()),
        ("chunks_w", sc.map.cw.to_string()),
        ("chunks_h", sc.map.ch.to_string()),
        ("sky_color", format!("0x{:04X} /* {} */", sc.sky.to_rgb565(), sc.sky)),
        ("ambient", sc.ambient.to_string()),
        ("relight", u8::from(sc.relight).to_string()),
        ("sun_dir", format!("{{{}}}", sc.sun_dir.map(fx).join(", "))),
        ("spawn_pos", format!("{{{}}}", s.pos.map(fx).join(", "))),
        ("spawn_yaw", s.yaw.to_string()),
        ("roads", ptr_or_null(has_roads, format!("&s_{p}roads"))),
        ("fog_start", fx(sc.fog_start)),
        ("fog_end", fx(sc.fog_end)),
        ("fog_color", format!("0x{:04X} /* {} */", sc.fog_color.to_rgb565(), sc.fog_color)),
        ("pad3", "0".into()),
        ("volumes", ptr_or_null(!sc.map.volumes.is_empty(), format!("s_{p}volumes"))),
        ("instances", ptr_or_null(ninst > 0, format!("s_{p}instances"))),
        ("props", ptr_or_null(!sc.map.props.is_empty(), format!("s_{p}props"))),
        ("nvolumes", sc.map.volumes.len().to_string()),
        ("ninstances", ninst.to_string()),
        ("nprops", sc.map.props.len().to_string()),
        ("spawns", format!("s_{p}spawns")),
        ("scenes", "g_scenes".into()),
        ("camera_dist", fx(sc.camera_dist)),
        ("nspawns", sc.spawns.len().to_string()),
        ("nscenes", g.scenes.len().to_string()),
        ("scene", k.to_string()),
        ("font", ptr_or_null(g.font.is_some(), "&s_font".into())),
        ("texts", ptr_or_null(!g.texts.is_empty(), "s_texts".into())),
        ("ntexts", g.texts.len().to_string()),
        ("cutscenes", ptr_or_null(!g.cutscenes.is_empty(), "s_cutscenes".into())),
        ("ncutscenes", g.cutscenes.len().to_string()),
        ("logic", ptr_or_null(!g.logic.ents.is_empty(), "&s_logic".into())),
        ("ui", ptr_or_null(!g.ui.panels.is_empty(), "&s_ui".into())),
    ]);
    let _ = writeln!(o, "\nconst e_game_data {} = {gd};", scene_symbol(g, k));
}
