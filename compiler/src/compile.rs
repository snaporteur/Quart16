//! The front-end pipeline: assets directory → [`IrGame`].

use std::collections::HashMap;
use std::path::Path;

use anyhow::{Context, Result, bail};

use crate::color::Rgb;
use crate::ir::{
    CELL_SIZE_M, DRAW_DISTANCE_M, HEIGHT_STEP_M, IrGame, IrGround, IrMesh, IrPrefab, IrSpawn,
    MaterialKind, map_degrees_to_angle, to_fx,
};
use crate::library::Library;
use crate::manifest::{Manifest, PivotSetting};
use crate::map::{self, Sphere};
use crate::mesh::{self, Lighting, Pivot};
use crate::palette;
use crate::pvs;
use crate::roads;

/// Full meshes with at most this many triangles get no box LOD by default.
pub const BOX_LOD_MIN_TRIS: usize = 12;

pub struct Compiled {
    pub game: IrGame,
    pub manifest: Manifest,
    pub warnings: Vec<String>,
    /// PVS statistics (all zero when the manifest disables the PVS).
    pub pvs: pvs::PvsStats,
}

/// Name of the ground whose cells make the road graph.
pub const ROAD_GROUND: &str = "road";

/// Default manifest file name in the assets directory.
pub const DEFAULT_MANIFEST: &str = "game.toml";

/// Loads, validates and quantizes everything under `assets_dir` (which holds `game.toml`).
pub fn compile(assets_dir: &Path) -> Result<Compiled> {
    compile_manifest(assets_dir, DEFAULT_MANIFEST)
}

/// Same as [`compile`] with another manifest of `assets_dir` (e.g. one that `extends` the
/// game's with another map).
pub fn compile_manifest(assets_dir: &Path, manifest_name: &str) -> Result<Compiled> {
    let manifest = Manifest::load(&assets_dir.join(manifest_name))?;
    let sky = Rgb::parse_hex(&manifest.sky).context("game.toml: sky")?;
    let fog_color = match &manifest.fog.color {
        Some(c) => Rgb::parse_hex(c).context("game.toml: fog.color")?,
        None => sky,
    };
    let (fog_start_m, fog_end_m) = manifest.fog.range();
    let mut lib = Library::new(assets_dir.join("textures"));
    let light = Lighting::new(manifest.sun.direction, manifest.sun.ambient);

    // Grounds: each one is a material; the `ground` layer indexes this list.
    let mut grounds = Vec::new();
    for g in &manifest.grounds {
        let ctx = || format!("game.toml: ground {:?}", g.name);
        let name = format!("ground {}", g.name);
        let material = match (&g.texture, &g.color) {
            (Some(t), _) => {
                let ti = lib.texture(t).with_context(ctx)?;
                lib.material(MaterialKind::Texture(ti), 0, &name)?
            }
            (None, Some(c)) => {
                let c = Rgb::parse_hex(c).with_context(ctx)?;
                lib.material(MaterialKind::Flat(c), 0, &name)?
            }
            (None, None) => unreachable!("validated by the manifest"),
        };
        grounds.push(IrGround { name: g.name.clone(), material });
    }

    // Prefabs: a full mesh, an impostor colour and maybe a box LOD mesh.
    let mut meshes: Vec<IrMesh> = Vec::new();
    let mut prefabs = Vec::new();
    for p in &manifest.prefabs {
        let file = p.model.clone().unwrap_or_else(|| format!("{}.obj", p.name));
        let path = assets_dir.join("models").join(&file);
        if !path.is_file() {
            bail!("prefab {:?}: model {} not found", p.name, path.display());
        }
        let pivot = match p.pivot {
            PivotSetting::BottomCenter => Pivot::BottomCenter,
            PivotSetting::Origin => Pivot::Origin,
        };
        let full = mesh::load_obj(&path, &p.name, &mut lib, &light, pivot)
            .with_context(|| format!("prefab {:?}", p.name))?;

        // Area-weighted mean colour of the source materials → flat impostor material.
        let (mut s, mut w) = ([0f64; 3], 0f64);
        for f in &full.faces {
            let c = lib.materials[usize::from(f.material)].source_color(&lib.textures);
            let a = f64::from(f.area);
            s[0] += f64::from(c.r) * a;
            s[1] += f64::from(c.g) * a;
            s[2] += f64::from(c.b) * a;
            w += a;
        }
        let q = |v: f64| (v / w).round() as u8;
        let mean = Rgb::new(q(s[0]), q(s[1]), q(s[2]));
        let impostor =
            lib.material(MaterialKind::Flat(mean), 0, &format!("{} impostor", p.name))?;

        let want_box = p.box_lod.unwrap_or(full.faces.len() > BOX_LOD_MIN_TRIS);
        let box_mesh = if let Some(file) = &p.lod_model {
            // An authored box LOD mesh (manifest `lod_model`), placed by its OBJ origin.
            let path = assets_dir.join("models").join(file);
            if !path.is_file() {
                bail!("prefab {:?}: lod_model {} not found", p.name, path.display());
            }
            let m = mesh::load_obj(&path, &format!("{} lod", p.name), &mut lib, &light, pivot)
                .with_context(|| format!("prefab {:?}: lod_model", p.name))?;
            if (0..3).any(|k| m.bmin[k] < full.bmin[k] || m.bmax[k] > full.bmax[k]) {
                bail!(
                    "prefab {:?}: lod_model {file} goes outside the full mesh's bounding box \
                     (the engine culls and picks the LOD with the full mesh's bounds)",
                    p.name
                );
            }
            Some(m)
        } else if want_box {
            mesh::box_mesh(&format!("{} box", p.name), full.bmin, full.bmax, impostor, &light)?
        } else {
            None
        };
        let mesh_full = meshes.len() as u16;
        meshes.push(full);
        let mesh_box = box_mesh.map(|m| {
            meshes.push(m);
            (meshes.len() - 1) as u16
        });
        prefabs.push(IrPrefab {
            name: p.name.clone(),
            mesh_full,
            mesh_box,
            lod_dist: p.lod.map(to_fx),
            impostor_material: impostor,
        });
    }
    let prefab_index: HashMap<String, u16> =
        prefabs.iter().enumerate().map(|(i, p)| (p.name.clone(), i as u16)).collect();
    let spheres: Vec<Sphere> = prefabs
        .iter()
        .map(|p| {
            let m = &meshes[usize::from(p.mesh_full)];
            Sphere {
                center: m.center.map(|v| f64::from(v) / 256.0),
                radius: f64::from(m.radius) / 65536.0,
            }
        })
        .collect();
    let ground_materials: Vec<u8> = grounds.iter().map(|g| g.material).collect();

    // Map.
    let map_ctx = map::MapContext {
        prefab_index: &prefab_index,
        prefab_spheres: &spheres,
        ground_materials: &ground_materials,
    };
    let mut map = map::load_tmx(&assets_dir.join(&manifest.map), &map_ctx, &mut lib.warnings)?;
    for p in &manifest.prefabs {
        if p.lod[2] < fog_end_m {
            lib.warnings.push(format!(
                "prefab {:?}: its last LOD depth {} m is below the full-fog depth {fog_end_m} m \
                 (fog.end, or the draw distance {DRAW_DISTANCE_M} m without fog), so it \
                 vanishes before full fog (pop-out)",
                p.name, p.lod[2]
            ));
        }
    }

    // Road graph, from the cells of the ground named `road`.
    let road_material = grounds.iter().find(|g| g.name == ROAD_GROUND).map(|g| g.material);
    if let Some(m) = road_material
        && let Some(other) = grounds.iter().find(|g| g.material == m && g.name != ROAD_GROUND)
    {
        bail!(
            "game.toml: ground {:?} has the same material as {ROAD_GROUND:?}, so the road \
             graph cannot tell their cells apart; give it another colour or texture",
            other.name
        );
    }
    let roads = if manifest.roads {
        roads::build(&map, road_material).with_context(|| format!("map {}", manifest.map))?
    } else {
        roads::IrRoads::default()
    };

    // Potentially visible sets.
    let pvs_stats = if manifest.pvs {
        let boxes: Vec<pvs::PrefabBox> = prefabs
            .iter()
            .map(|p| {
                let m = &meshes[usize::from(p.mesh_full)];
                (m.bmin.map(|v| f64::from(v) / 256.0), m.bmax.map(|v| f64::from(v) / 256.0))
            })
            .collect();
        pvs::compute(&mut map, &boxes)
    } else {
        pvs::PvsStats::default()
    };

    // Palette, texels, material colours, shade LUT.
    let (pal565, used) = palette::palettize(&mut lib.textures, &mut lib.materials, sky)?;
    let shade_lut = palette::build_shade_lut(&pal565, used, fog_color);

    // Unused textures are not emitted; say so.
    if let Ok(rd) = std::fs::read_dir(assets_dir.join("textures")) {
        let mut unused: Vec<String> = rd
            .filter_map(|e| e.ok())
            .filter_map(|e| {
                let p = e.path();
                (p.extension()? == "png").then(|| p.file_stem()?.to_str().map(String::from))?
            })
            .filter(|n| !lib.textures.iter().any(|t| &t.name == n))
            .collect();
        unused.sort();
        for n in unused {
            lib.warnings.push(format!("texture {n:?} is not used by any material; not emitted"));
        }
    }

    // Spawn.
    let s = &manifest.spawn;
    let (cx, cz) = ((s.x / CELL_SIZE_M).floor() as i64, (s.z / CELL_SIZE_M).floor() as i64);
    let cell = map
        .cell(cx, cz)
        .with_context(|| format!("game.toml: spawn ({}, {}) m is outside the map", s.x, s.z))?;
    let y = s.y.unwrap_or(f64::from(cell.height) * HEIGHT_STEP_M);
    let spawn =
        IrSpawn { pos: [to_fx(s.x), to_fx(y), to_fx(s.z)], yaw: map_degrees_to_angle(s.yaw) };

    let game = IrGame {
        sky,
        fog_color,
        fog_start: to_fx(fog_start_m),
        fog_end: to_fx(fog_end_m),
        palette: pal565,
        palette_used: used,
        shade_lut,
        sun_dir: light.to_sun.map(to_fx),
        ambient: (manifest.sun.ambient * 255.0).round() as u8,
        textures: lib.textures,
        materials: lib.materials,
        meshes,
        prefabs,
        grounds,
        map,
        roads,
        spawn,
        player_prefab: prefab_index[&manifest.player.prefab],
    };
    Ok(Compiled { game, manifest, warnings: lib.warnings, pvs: pvs_stats })
}
