//! `data.h`: the declarations of the scenes and the `DATA_*` names of the assets.

use std::collections::HashSet;
use std::fmt::Write as _;

use anyhow::{Result, bail};

use super::literals::macro_name;
use super::scene::scene_symbol;
use super::{ASSETS_INCLUDE, HEADER};
use crate::ir::{CELL_SIZE_M, CHUNK_CELLS, HEIGHT_STEP_M, IrGame, NO_PREFAB};

/// FNV-1a (32 bits) of a `data.c`: what changes when any of the game's data does.
pub fn data_hash(data_c: &str) -> u32 {
    data_c.bytes().fold(0x811C_9DC5u32, |h, b| (h ^ u32::from(b)).wrapping_mul(0x0100_0193))
}

/// Emits `data.h`. Fails when two names map to the same macro.
pub fn emit_data_h(g: &IrGame) -> Result<String> {
    emit_data_h_with(g, data_hash(&super::emit_data_c(g)))
}

/// [`emit_data_h`] for the `data.c` whose [`data_hash`] is `hash`.
pub fn emit_data_h_with(g: &IrGame, hash: u32) -> Result<String> {
    let mut o = String::new();
    let st = g.start();
    o.push_str(HEADER);
    let _ = writeln!(o, "#ifndef DATA_H\n#define DATA_H\n\n#include \"{ASSETS_INCLUDE}\"\n");
    let _ = writeln!(
        o,
        "/* Root of all game content, in flash: the start scene. Pass it to e_init. */"
    );
    let _ = writeln!(o, "extern const e_game_data g_game_data;");
    let _ =
        writeln!(o, "/* The other scenes (e_set_scene), and every scene in DATA_SCENE_* order. */");
    for k in (0..g.scenes.len()).filter(|&k| k != g.start) {
        let _ = writeln!(o, "extern const e_game_data {};", scene_symbol(g, k));
    }
    let _ = writeln!(o, "extern const e_game_data *const g_scenes[{}];\n", g.scenes.len());
    let _ = writeln!(
        o,
        "/* Start scene size in cells ({} m and {} m per cell and height step; scene {}x{}). */",
        CELL_SIZE_M, HEIGHT_STEP_M, st.map.src_width, st.map.src_height
    );
    let _ = writeln!(
        o,
        "/* FNV-1a of data.c: a saved game (e_save.h) of other data is refused. */\n\
         #define DATA_HASH 0x{:08X}u\n",
        hash
    );
    let _ = writeln!(o, "#define DATA_MAP_CELLS_W {}", usize::from(st.map.cw) * CHUNK_CELLS);
    let _ = writeln!(o, "#define DATA_MAP_CELLS_H {}\n", usize::from(st.map.ch) * CHUNK_CELLS);

    let mut seen = HashSet::new();
    let mut define = |o: &mut String, m: String, v: String| -> Result<()> {
        if !seen.insert(m.clone()) {
            bail!("two asset names map to the same C macro {m}");
        }
        let _ = writeln!(o, "#define {m} {v}");
        Ok(())
    };
    let _ = writeln!(
        o,
        "/* Prefab indices (e_game_data.prefabs): one per object file, in alphabetical order. */"
    );
    for (i, p) in g.prefabs.iter().enumerate() {
        define(&mut o, format!("DATA_PREFAB_{}", macro_name(&p.name)), i.to_string())?;
    }
    define(&mut o, "DATA_PREFAB_COUNT".into(), g.prefabs.len().to_string())?;
    define(&mut o, "DATA_PLAYER_PREFAB".into(), g.player_prefab.to_string())?;
    let _ = writeln!(
        o,
        "\n/* The prefab of each role of classes.json; 0x{NO_PREFAB:X} (E_NO_PREFAB): the project \
         gives it none. */"
    );
    for (role, prefab) in &g.roles {
        let v = match prefab {
            Some(p) => p.to_string(),
            None => format!("0x{NO_PREFAB:X}u"),
        };
        define(&mut o, format!("DATA_OBJECT_{}", macro_name(role)), v)?;
    }
    let _ = writeln!(
        o,
        "\n/* The pools of classes.json. DATA_POOL_<ROLE>(X) is X(OBJECT, prefab, PROFILE) for each \
         of\n * its objects; DATA_POOL_<ROLE>_PICKS(X) is X(index of the object), as many times \
         as it weighs. */"
    );
    for p in &g.pools {
        let name = macro_name(&p.name);
        define(&mut o, format!("DATA_POOL_{name}_COUNT"), p.items.len().to_string())?;
        let rows: String = p
            .items
            .iter()
            .map(|i| {
                let (object, profile) = (macro_name(&i.object), macro_name(&i.profile));
                format!(" \\\n    X({object}, {}, {profile})", i.prefab)
            })
            .collect();
        define(&mut o, format!("DATA_POOL_{name}(X)"), rows)?;
        let picks: String = p
            .items
            .iter()
            .enumerate()
            .map(|(k, i)| format!(" \\\n   {}", format!(" X({k})").repeat(i.weight as usize)))
            .collect();
        define(&mut o, format!("DATA_POOL_{name}_PICKS(X)"), picks)?;
    }
    let _ = writeln!(
        o,
        "\n/* The profiles: e_fx, but the turns and angles (angle units, per second, per metre for \
         TURN_RADIUS),\n * the integers, PERIOD (1/64 s), the prefabs CORPSE and IMPACT (E_NO_PREFAB: \
         none) and TEXT\n * (DATA_TEXT_*, -1: none). */"
    );
    for p in &g.profiles {
        for (field, v) in &p.values {
            let (name, field) = (macro_name(&p.name), macro_name(field));
            define(&mut o, format!("DATA_{}_PROFILE_{name}_{field}", p.kind), v.to_string())?;
        }
    }
    let _ = writeln!(o, "\n/* Animations of the limbed characters (e_draw_prefab_anim). */");
    for p in &g.prefabs {
        for (i, a) in p.character.iter().flat_map(|c| c.anims.iter()).enumerate() {
            define(
                &mut o,
                format!("DATA_ANIM_{}_{}", macro_name(&p.name), macro_name(&a.name)),
                i.to_string(),
            )?;
        }
    }
    let _ = writeln!(
        o,
        "\n/* Ground types: the e_cell.ground value (a material index) of the cells of each \
         terrain\n * material of the scenes, e.g. cell->ground == DATA_GROUND_GRASS. */"
    );
    for gr in &g.grounds {
        define(&mut o, format!("DATA_GROUND_{}", macro_name(&gr.name)), gr.material.to_string())?;
    }
    let _ = writeln!(
        o,
        "\n/* Road graph size of the start scene (g_game_data.roads, NULL when both are 0). */"
    );
    define(&mut o, "DATA_ROAD_NODE_COUNT".into(), st.roads.nodes.len().to_string())?;
    define(&mut o, "DATA_ROAD_LANE_COUNT".into(), st.roads.lanes.len().to_string())?;
    let _ = writeln!(o, "\n/* Zone tags (e_volume.tag, e_world_zone.tag), from 1. */");
    for (i, t) in st.map.tags.iter().enumerate() {
        define(&mut o, format!("DATA_TAG_{}", macro_name(t)), (i + 1).to_string())?;
    }
    let _ = writeln!(o, "\n/* Prop keys (e_prop.key, e_world_prop). */");
    for (i, k) in st.map.prop_keys.iter().enumerate() {
        define(&mut o, format!("DATA_PROP_{}", macro_name(k)), i.to_string())?;
    }
    let _ = writeln!(o, "\n/* Texts of the project (e_text, instance props). */");
    define(&mut o, "DATA_TEXT_COUNT".into(), g.texts.len().to_string())?;
    for (i, (name, _)) in g.texts.iter().enumerate().filter(|t| !t.1.0.is_empty()) {
        define(&mut o, format!("DATA_TEXT_{}", macro_name(name)), i.to_string())?;
    }
    let _ = writeln!(o, "\n/* Cutscenes (e_cutscene_play) and their events (e_cutscene_event). */");
    define(&mut o, "DATA_CUTSCENE_COUNT".into(), g.cutscenes.len().to_string())?;
    for (i, c) in g.cutscenes.iter().enumerate() {
        define(&mut o, format!("DATA_CUTSCENE_{}", macro_name(&c.name)), i.to_string())?;
    }
    define(&mut o, "DATA_EVENT_COUNT".into(), g.events.len().to_string())?;
    for (i, name) in g.events.iter().enumerate() {
        define(&mut o, format!("DATA_EVENT_{}", macro_name(name)), i.to_string())?;
    }
    let _ =
        writeln!(o, "\n/* Scenes (index into g_scenes, e_game_data.scene) and their spawns. */");
    define(&mut o, "DATA_SCENE_COUNT".into(), g.scenes.len().to_string())?;
    for (k, sc) in g.scenes.iter().enumerate() {
        define(&mut o, format!("DATA_SCENE_{}", macro_name(&sc.name)), k.to_string())?;
    }
    for sc in &g.scenes {
        for (i, (name, _)) in sc.spawns.iter().enumerate() {
            define(
                &mut o,
                format!("DATA_SPAWN_{}_{}", macro_name(&sc.name), macro_name(name)),
                i.to_string(),
            )?;
        }
    }
    let _ = writeln!(
        o,
        "\n/* Instances by id (index into the scene's instances, e_world_instance). */"
    );
    let ninst: usize = st.map.chunks.iter().map(|c| c.instances.len()).sum();
    define(&mut o, "DATA_INSTANCE_COUNT".into(), ninst.to_string())?;
    for sc in &g.scenes {
        let mut ids = sc.map.instance_ids.clone();
        ids.sort();
        for (id, i) in ids {
            define(
                &mut o,
                format!("DATA_INSTANCE_{}_{}", macro_name(&sc.name), macro_name(&id)),
                i.to_string(),
            )?;
        }
    }
    let logic = super::logic::names(g);
    if !logic.is_empty() {
        let _ = writeln!(o, "\n/* Entities and gamestates (e_logic.h). */");
    }
    for (name, v) in logic {
        define(&mut o, name, v.to_string())?;
    }
    let _ = writeln!(o, "\n/* Panels (e_ui_show) and their values (e_ui_set). */");
    for (i, p) in g.ui.panels.iter().enumerate() {
        define(&mut o, format!("DATA_UI_PANEL_{}", macro_name(&p.name)), i.to_string())?;
    }
    for (i, v) in g.ui.values.iter().enumerate() {
        define(&mut o, format!("DATA_UI_VALUE_{}", macro_name(v)), i.to_string())?;
    }
    let _ = writeln!(o, "\n#endif /* DATA_H */");
    Ok(o)
}
