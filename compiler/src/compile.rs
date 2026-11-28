//! The front-end pipeline: assets directory → [`IrGame`].
//!
//! It reads the project file, the start scene and every object of `objects/` (in
//! alphabetical order: that is the prefab index order), then derives the road graph, the PVS,
//! the palette and the shade table.

use std::collections::{HashMap, HashSet};
use std::path::Path;

use anyhow::{Context, Result, bail};

use crate::color::Rgb;
use crate::ir::{
    DRAW_DISTANCE_M, IrGame, IrGround, IrMesh, IrPrefab, IrSpawn, MaterialKind, to_fx,
};
use crate::library::Library;
use crate::mesh::{self, Lighting};
use crate::object::{self, BOX_LOD_MIN_TRIS, FarMesh, Materials, Object};
use crate::palette;
use crate::project::{self, DEFAULT_PROJECT, Project};
use crate::pvs;
use crate::roads;
use crate::scene::{self, MapContext, Scene, Sphere};

pub struct Compiled {
    pub game: IrGame,
    pub project: Project,
    /// The scene the game starts in (the only one compiled in this version).
    pub scene: Scene,
    pub warnings: Vec<String>,
    /// PVS statistics (all zero when the scene disables the PVS).
    pub pvs: pvs::PvsStats,
}

/// Name of the terrain material whose cells make the road graph.
pub const ROAD_GROUND: &str = "road";

/// Loads, validates and quantizes everything under `assets_dir` (which holds `project.json`).
pub fn compile(assets_dir: &Path) -> Result<Compiled> {
    compile_project(assets_dir, DEFAULT_PROJECT)
}

/// Same as [`compile`] with another project file of `assets_dir` (e.g. `test.project.json`,
/// which `extends` the game's with another start scene).
pub fn compile_project(assets_dir: &Path, project_name: &str) -> Result<Compiled> {
    let project = Project::load(&assets_dir.join(project_name))?;
    let scene_name = &project.start.scene;
    let scene = Scene::load(&assets_dir.join("scenes").join(format!("{scene_name}.scene.json")))?;
    let env = &scene.environment;
    let sky = Rgb::parse_hex(&env.sky).with_context(|| format!("scene {scene_name}: sky"))?;
    let fog_color = match &env.fog.color {
        Some(c) => Rgb::parse_hex(c).with_context(|| format!("scene {scene_name}: fog.color"))?,
        None => sky,
    };
    let (fog_start_m, fog_end_m) = env.fog.range();
    let mut lib = Library::new(assets_dir.join("textures"));
    let mut mats = Materials::new(&project.materials);
    let light = Lighting::new(project.sun.direction, project.sun.ambient);

    // Terrain materials first, so DATA_GROUND_* are the first material indices.
    let mut grounds = Vec::new();
    let mut seen = HashSet::new();
    for name in &scene.terrain.materials {
        if !seen.insert(name.as_str()) {
            bail!("scene {scene_name}: terrain material {name:?} is listed twice");
        }
        let (material, _) =
            mats.get(name, &mut lib).with_context(|| format!("scene {scene_name}: terrain"))?;
        grounds.push(IrGround { name: name.clone(), material });
    }

    // Objects: a full mesh, an impostor colour and maybe a far mesh.
    let mut meshes: Vec<IrMesh> = Vec::new();
    let mut prefabs = Vec::new();
    let mut prefab_volumes = Vec::new();
    for (name, path) in project::scan(&assets_dir.join("objects"), ".object.json")? {
        let obj = Object::load(&path)?;
        let ctx = || format!("object {name:?} ({})", path.display());
        let full = object::full_mesh(&name, &obj, &mut mats, &mut lib, &light).with_context(ctx)?;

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
        let impostor = lib.material(MaterialKind::Flat(mean), 0, &format!("{name} impostor"))?;

        let far = match obj.far().with_context(ctx)? {
            FarMesh::None => None,
            FarMesh::Auto if full.faces.len() > BOX_LOD_MIN_TRIS => {
                mesh::box_mesh(&format!("{name} box"), full.bmin, full.bmax, impostor, &light)?
            }
            FarMesh::Auto => None,
            FarMesh::Mesh(def) => {
                let tris = object::triangles(&[&def], &mut mats, &mut lib).with_context(ctx)?;
                let m = mesh::build_mesh(&format!("{name} far"), &tris, &light, &mut lib.warnings)
                    .with_context(ctx)?;
                if (0..3).any(|k| m.bmin[k] < full.bmin[k] || m.bmax[k] > full.bmax[k]) {
                    bail!(
                        "{}: far_mesh goes outside the full mesh's bounding box (the engine \
                         culls and picks the LOD with the full mesh's bounds)",
                        ctx()
                    );
                }
                Some(m)
            }
        };
        if obj.lod[2] < fog_end_m {
            lib.warnings.push(format!(
                "object {name:?}: its last LOD depth {} m is below the full-fog depth \
                 {fog_end_m} m (fog.end, or the draw distance {DRAW_DISTANCE_M} m without fog), \
                 so it vanishes before full fog (pop-out)",
                obj.lod[2]
            ));
        }
        let volumes =
            obj.volumes.iter().map(|v| v.check()).collect::<Result<Vec<_>>>().with_context(ctx)?;
        prefab_volumes.push(volumes);
        let mesh_full = meshes.len() as u16;
        meshes.push(full);
        let mesh_box = far.map(|m| {
            meshes.push(m);
            (meshes.len() - 1) as u16
        });
        prefabs.push(IrPrefab {
            name,
            mesh_full,
            mesh_box,
            lod_dist: obj.lod.map(to_fx),
            impostor_material: impostor,
        });
    }
    if prefabs.len() > usize::from(u16::MAX) {
        bail!("too many objects");
    }
    let prefab_index: HashMap<String, u16> =
        prefabs.iter().enumerate().map(|(i, p)| (p.name.clone(), i as u16)).collect();
    let player_prefab = *prefab_index.get(&project.player).with_context(|| {
        format!("project: player {:?} is not an object of objects/", project.player)
    })?;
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

    // Terrain and instances.
    let map_ctx = MapContext {
        prefab_index: &prefab_index,
        prefab_spheres: &spheres,
        ground_materials: &ground_materials,
        light: &light,
        prefab_volumes: &prefab_volumes,
    };
    let mut map =
        scene::build_map(&scene, &map_ctx).with_context(|| format!("scene {scene_name}"))?;
    map.scene_name = scene_name.clone();

    // Road graph, from the cells of the terrain material named `road`.
    let road_material = grounds.iter().find(|g| g.name == ROAD_GROUND).map(|g| g.material);
    if let Some(m) = road_material
        && let Some(other) = grounds.iter().find(|g| g.material == m && g.name != ROAD_GROUND)
    {
        bail!(
            "scene {scene_name}: terrain material {:?} is the same as {ROAD_GROUND:?}, so the \
             road graph cannot tell their cells apart; give it another colour or texture",
            other.name
        );
    }
    let roads = if scene.roads {
        roads::build(&map, road_material).with_context(|| format!("scene {scene_name}"))?
    } else {
        roads::IrRoads::default()
    };

    // Potentially visible sets.
    let pvs_stats = if scene.pvs {
        let boxes: Vec<pvs::PrefabBox> = prefabs
            .iter()
            .map(|p| {
                let m = &meshes[usize::from(p.mesh_full)];
                (m.bmin.map(|v| f64::from(v) / 256.0), m.bmax.map(|v| f64::from(v) / 256.0))
            })
            .collect();
        // The PVS sees the cells under a hiding volume as opaque columns (pvs.rs).
        let mut opaque = map.clone();
        pvs::occlude_cells(&mut opaque);
        let stats = pvs::compute(&mut opaque, &boxes);
        for (c, o) in map.chunks.iter_mut().zip(opaque.chunks) {
            c.pvs = o.pvs;
        }
        stats
    } else {
        pvs::PvsStats::default()
    };

    // Palette, texels, material colours, shade LUT.
    let (pal565, used) = palette::palettize(&mut lib.textures, &mut lib.materials, sky)?;
    let shade_lut = palette::build_shade_lut(&pal565, used, fog_color);

    // Unused textures and materials are not emitted; say so.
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
    for name in project.materials.keys().filter(|n| !mats.used.contains(*n)) {
        lib.warnings.push(format!("material {name:?} is not used; not emitted"));
    }

    let (pos, yaw) = scene::spawn(&scene, &map, &project.start.spawn)
        .with_context(|| format!("project start: scene {scene_name}"))?;

    let game = IrGame {
        sky,
        fog_color,
        fog_start: to_fx(fog_start_m),
        fog_end: to_fx(fog_end_m),
        palette: pal565,
        palette_used: used,
        shade_lut,
        sun_dir: light.to_sun.map(to_fx),
        ambient: (project.sun.ambient * 255.0).round() as u8,
        textures: lib.textures,
        materials: lib.materials,
        meshes,
        prefabs,
        grounds,
        map,
        roads,
        spawn: IrSpawn { pos, yaw },
        player_prefab,
    };
    Ok(Compiled { game, project, scene, warnings: lib.warnings, pvs: pvs_stats })
}
