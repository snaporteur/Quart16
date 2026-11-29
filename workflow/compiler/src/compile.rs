//! The front-end pipeline: assets directory → [`IrGame`].
//!
//! It reads the project file, its scenes (the `scenes` list, else every file of `scenes/`,
//! in alphabetical order) and every object of `objects/` (in alphabetical order: that is the
//! prefab index order), then derives each scene's road graph and PVS, the palette and one
//! shade table per fog colour.

use std::collections::{HashMap, HashSet};
use std::path::Path;

use anyhow::{Context, Result, bail};

use crate::color::Rgb;
use crate::cutscene;
use crate::font;
use crate::ir::{
    DRAW_DISTANCE_M, IrGame, IrGround, IrLut, IrMap, IrMesh, IrPrefab, IrRoads, IrScene, IrSpawn,
    MaterialKind, to_fx,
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
    /// The source scenes, like `game.scenes`.
    pub scenes: Vec<Scene>,
    pub warnings: Vec<String>,
    /// PVS statistics of each scene (all zero when a scene disables the PVS).
    pub pvs: Vec<pvs::PvsStats>,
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
    let dir = assets_dir.join("scenes");
    let mut names: Vec<String> = match &project.scenes {
        Some(list) => list.clone(),
        None => project::scan(&dir, ".scene.json")?.into_iter().map(|(n, _)| n).collect(),
    };
    names.sort();
    names.dedup();
    let start = names.iter().position(|n| *n == project.start.scene).with_context(|| {
        format!(
            "project: the start scene {:?} is not among the scenes ({})",
            project.start.scene,
            names.join(", ")
        )
    })?;
    if names.len() > 255 {
        bail!("more than 255 scenes");
    }
    let mut scenes = Vec::new();
    for n in &names {
        project::check_name(n).with_context(|| format!("scene {n:?}"))?;
        scenes.push(Scene::load(&dir.join(format!("{n}.scene.json")))?);
    }
    let fog_end_m = scenes[start].environment.fog.range().1;
    let mut lib = Library::new(assets_dir.join("textures"));
    let mut mats = Materials::new(&project.materials);
    let light = Lighting::new(project.sun.direction, project.sun.ambient);

    // Terrain materials first (the start scene's, then the others'), so DATA_GROUND_* are the
    // first material indices.
    let mut grounds: Vec<IrGround> = Vec::new();
    let order: Vec<usize> =
        std::iter::once(start).chain((0..names.len()).filter(|&i| i != start)).collect();
    let mut scene_grounds = vec![Vec::new(); names.len()];
    for &si in &order {
        let mut seen = HashSet::new();
        for name in &scenes[si].terrain.materials {
            let ctx = || format!("scene {}: terrain", names[si]);
            if !seen.insert(name.as_str()) {
                bail!("{}: material {name:?} is listed twice", ctx());
            }
            let (material, _) = mats.get(name, &mut lib).with_context(ctx)?;
            if !grounds.iter().any(|g| g.name == *name) {
                grounds.push(IrGround { name: name.clone(), material });
            }
            scene_grounds[si].push(IrGround { name: name.clone(), material });
        }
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
            FarMesh::Auto if full.faces.len() > BOX_LOD_MIN_TRIS && obj.lod[1] > obj.lod[0] => {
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
        let character = object::character(&name, &obj, &mut mats, &mut lib, &light, &mut meshes)
            .with_context(ctx)?;
        let sprites =
            object::impostor(&name, &obj, &mut mats, &mut lib, &light).with_context(ctx)?;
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
            character,
            impostor: sprites,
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
    let spawn_names: Vec<Vec<String>> =
        scenes.iter().map(|s| s.spawns.keys().cloned().collect()).collect();
    let prop_keys: Vec<String> = scenes
        .iter()
        .flat_map(|s| s.instances.iter().flat_map(|i| i.props.keys().cloned()))
        .collect::<std::collections::BTreeSet<_>>()
        .into_iter()
        .collect();
    if prop_keys.len() > 256 {
        bail!("more than 256 prop keys");
    }
    let boxes: Vec<pvs::PrefabBox> = prefabs
        .iter()
        .map(|p| {
            let m = &meshes[usize::from(p.mesh_full)];
            (m.bmin.map(|v| f64::from(v) / 256.0), m.bmax.map(|v| f64::from(v) / 256.0))
        })
        .collect();

    // The font and the texts (every character must have a glyph).
    let font = match &project.font {
        Some(def) => Some(font::load(&assets_dir.join("fonts"), def)?),
        None => None,
    };
    let texts: Vec<(String, String)> =
        project.texts.iter().map(|(n, t)| (n.clone(), t.clone())).collect();
    for (name, text) in &texts {
        let f = font.as_ref().context("`texts` needs a `font`")?;
        font::check_text(f, text).with_context(|| format!("project: text {name:?}"))?;
    }
    if texts.len() > usize::from(u16::MAX) {
        bail!("too many texts");
    }
    let text_names: Vec<String> = texts.iter().map(|(n, _)| n.clone()).collect();

    // Each scene: terrain and instances, roads, PVS, environment, spawns.
    let mut ir_scenes = Vec::new();
    let mut pvs_stats = Vec::new();
    for (si, scene) in scenes.iter().enumerate() {
        let scene_name = &names[si];
        let ground_materials: Vec<u8> = scene_grounds[si].iter().map(|g| g.material).collect();
        let map_ctx = MapContext {
            prefab_index: &prefab_index,
            prefab_spheres: &spheres,
            ground_materials: &ground_materials,
            light: &light,
            prefab_volumes: &prefab_volumes,
            prop_keys: &prop_keys,
            scene_names: &names,
            spawn_names: &spawn_names,
            scene_index: si,
            text_names: &text_names,
        };
        let mut map =
            scene::build_map(scene, &map_ctx).with_context(|| format!("scene {scene_name}"))?;

        // Road graph, from the cells of the terrain material named `road`.
        let sg = &scene_grounds[si];
        let road_material = sg.iter().find(|g| g.name == ROAD_GROUND).map(|g| g.material);
        if let Some(m) = road_material
            && let Some(other) = sg.iter().find(|g| g.material == m && g.name != ROAD_GROUND)
        {
            bail!(
                "scene {scene_name}: terrain material {:?} is the same as {ROAD_GROUND:?}, so \
                 the road graph cannot tell their cells apart; give it another colour or texture",
                other.name
            );
        }
        let roads = if scene.roads {
            roads::build(&map, road_material).with_context(|| format!("scene {scene_name}"))?
        } else {
            IrRoads::default()
        };

        // Potentially visible sets: the cells under a hiding volume are opaque (pvs.rs).
        pvs_stats.push(if scene.pvs {
            let mut opaque = map.clone();
            pvs::occlude_cells(&mut opaque);
            let stats = pvs::compute(&mut opaque, &boxes);
            for (c, o) in map.chunks.iter_mut().zip(opaque.chunks) {
                c.pvs = o.pvs;
            }
            stats
        } else {
            pvs::PvsStats::default()
        });

        let env = &scene.environment;
        let sky = Rgb::parse_hex(&env.sky).with_context(|| format!("scene {scene_name}: sky"))?;
        let fog_color = match &env.fog.color {
            Some(c) => {
                Rgb::parse_hex(c).with_context(|| format!("scene {scene_name}: fog.color"))?
            }
            None => sky,
        };
        let (fog_start_m, fog_end_m) = env.fog.range();
        let mut spawns = Vec::new();
        for name in &spawn_names[si] {
            let (pos, yaw) =
                scene::spawn(scene, &map, name).with_context(|| format!("scene {scene_name}"))?;
            spawns.push((name.clone(), IrSpawn { pos, yaw }));
        }
        let default = if si == start { project.start.spawn.as_str() } else { "start" };
        let spawn = match spawns.iter().find(|(n, _)| n == default) {
            Some((_, s)) => *s,
            None if si == start => bail!(
                "project start: spawn {default:?} is not in scene {scene_name} (spawns: {})",
                spawn_names[si].join(", ")
            ),
            None => spawns[0].1,
        };
        ir_scenes.push(IrScene {
            name: scene_name.clone(),
            sky,
            fog_color,
            fog_start: to_fx(fog_start_m),
            fog_end: to_fx(fog_end_m),
            lut: 0, // set with the palette below
            map,
            roads,
            spawn,
            spawns,
            camera_dist: scene.camera.as_ref().map_or(0, |c| to_fx(c.distance)),
        });
    }

    // Cutscenes of the compiled scenes, and the one the game starts with.
    let maps: Vec<(&str, &IrMap)> = ir_scenes.iter().map(|s| (s.name.as_str(), &s.map)).collect();
    let known =
        cutscene::Known { prefabs: &prefabs, player_prefab, font: font.as_ref(), scenes: &maps };
    let (cutscenes, events) = cutscene::load_all(assets_dir, &known)?;
    let intro = match &project.start.cutscene {
        None => None,
        Some(n) => {
            let i = cutscenes.iter().position(|c| c.name == *n).with_context(|| {
                format!(
                    "project start: cutscene {n:?} is not a cutscene of the compiled scenes \
                     (cutscenes/<name>.cutscene.json)"
                )
            })?;
            if usize::from(cutscenes[i].scene) != start {
                bail!("project start: cutscene {n:?} does not play in the start scene");
            }
            Some(i)
        }
    };

    // Palette, texels, material colours, and a shade LUT per fog colour. A scene without fog
    // never uses the fog rows, so it shares the start scene's LUT.
    let (pal565, used) =
        palette::palettize(&mut lib.textures, &mut lib.materials, ir_scenes[start].sky)?;
    let mut luts: Vec<IrLut> = Vec::new();
    for &si in &order {
        let fogless = !scenes[si].environment.fog.enabled && !luts.is_empty();
        let sc = &mut ir_scenes[si];
        sc.lut = match luts.iter().position(|l| l.fog == sc.fog_color) {
            _ if fogless => 0,
            Some(i) => i,
            None => {
                luts.push(IrLut {
                    fog: sc.fog_color,
                    lut: palette::build_shade_lut(&pal565, used, sc.fog_color),
                });
                luts.len() - 1
            }
        };
    }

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

    let game = IrGame {
        palette: pal565,
        palette_used: used,
        luts,
        sun_dir: light.to_sun.map(to_fx),
        ambient: (project.sun.ambient * 255.0).round() as u8,
        textures: lib.textures,
        materials: lib.materials,
        meshes,
        prefabs,
        grounds,
        player_prefab,
        font,
        texts,
        cutscenes,
        events,
        intro,
        scenes: ir_scenes,
        start,
    };
    Ok(Compiled { game, project, scenes, warnings: lib.warnings, pvs: pvs_stats })
}
