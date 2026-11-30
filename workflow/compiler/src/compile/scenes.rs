//! The scenes of a compilation: their terrain materials, then for each one its map, road
//! graph, PVS, environment and spawns.

use std::collections::{HashMap, HashSet};

use anyhow::{Context, Result, bail};

use crate::color::Rgb;
use crate::ir::{IrGround, IrScene, IrSpawn, to_fx};
use crate::light::Lighting;
use crate::map::{self, MapContext, Sphere};
use crate::prefab::{Prefabs, Resources};
use crate::pvs::{self, PrefabBox, PvsStats};
use crate::roads;
use crate::source::scene::{Scene, Spawn};
use crate::source::volume::Volume;

/// The default spawn of a scene other than the start one, when it has it.
const DEFAULT_SPAWN: &str = "start";

/// The terrain materials of the game.
pub struct Grounds {
    /// Each name once, in the order of first use.
    pub all: Vec<IrGround>,
    /// The `terrain.materials` of each scene, in scene order.
    pub scenes: Vec<Vec<IrGround>>,
}

/// Adds the terrain materials of every scene to the library, the scenes taken in `order`.
pub fn grounds(
    names: &[String],
    scenes: &[Scene],
    order: &[usize],
    res: &mut Resources,
) -> Result<Grounds> {
    let mut all: Vec<IrGround> = Vec::new();
    let mut per_scene = vec![Vec::new(); names.len()];
    for &si in order {
        let mut seen = HashSet::new();
        for name in &scenes[si].terrain.materials {
            let ctx = || format!("scene {}: terrain", names[si]);
            if !seen.insert(name.as_str()) {
                bail!("{}: material {name:?} is listed twice", ctx());
            }
            let (material, _) = res.material(name).with_context(ctx)?;
            if !all.iter().any(|g| g.name == *name) {
                all.push(IrGround { name: name.clone(), material });
            }
            per_scene[si].push(IrGround { name: name.clone(), material });
        }
    }
    Ok(Grounds { all, scenes: per_scene })
}

/// What every scene is built against: the rest of the game.
pub struct Inputs<'a> {
    names: &'a [String],
    spawn_names: Vec<Vec<String>>,
    prefab_index: HashMap<String, u16>,
    spheres: Vec<Sphere>,
    boxes: Vec<PrefabBox>,
    prefab_volumes: &'a [Vec<Volume>],
    prop_keys: &'a [String],
    text_names: Vec<String>,
}

impl<'a> Inputs<'a> {
    pub fn new(
        names: &'a [String],
        scenes: &[Scene],
        prefabs: &'a Prefabs,
        prop_keys: &'a [String],
        texts: &[(String, String)],
    ) -> Self {
        Self {
            names,
            spawn_names: scenes.iter().map(|s| s.spawns.keys().cloned().collect()).collect(),
            prefab_index: prefabs.index(),
            spheres: prefabs.spheres(),
            boxes: prefabs.boxes(),
            prefab_volumes: &prefabs.volumes,
            prop_keys,
            text_names: texts.iter().map(|(n, _)| n.clone()).collect(),
        }
    }

    /// Builds scene `si`, whose terrain materials are `grounds`. Its default spawn
    /// (`e_game_data.spawn_pos`) is `at`, else its `start.spawn`, else `start`, else the first
    /// one. `baked` is the light of the faces of the meshes. The shade table (`IrScene::lut`) is left for the palette pass.
    pub fn build(
        &self,
        si: usize,
        scene: &Scene,
        grounds: &[IrGround],
        at: Option<&Spawn>,
        baked: &Lighting,
    ) -> Result<(IrScene, PvsStats)> {
        let name = &self.names[si];
        let ctx = || format!("scene {name}");
        let light = Lighting::new(&scene.environment.sun);
        let ground_materials: Vec<u8> = grounds.iter().map(|g| g.material).collect();
        let map_ctx = MapContext {
            prefab_index: &self.prefab_index,
            prefab_spheres: &self.spheres,
            ground_materials: &ground_materials,
            light: &light,
            prefab_volumes: self.prefab_volumes,
            prop_keys: self.prop_keys,
            scene_names: self.names,
            spawn_names: &self.spawn_names,
            scene_index: si,
            text_names: &self.text_names,
        };
        let mut map = map::build_map(scene, &map_ctx).with_context(ctx)?;
        let roads =
            roads::build(&scene.traffic, &map).with_context(|| format!("scene {name}: traffic"))?;
        let stats = if scene.pvs {
            pvs::compute_visibility(&mut map, &self.boxes)
        } else {
            PvsStats::default()
        };

        let env = &scene.environment;
        let sky = Rgb::parse_hex(&env.sky).with_context(|| format!("scene {name}: sky"))?;
        let fog_color = match &env.fog.color {
            Some(c) => Rgb::parse_hex(c).with_context(|| format!("scene {name}: fog.color"))?,
            None => sky,
        };
        let (fog_start_m, fog_end_m) = env.fog.range();

        let mut spawns = Vec::new();
        for spawn in &self.spawn_names[si] {
            let (pos, yaw) = map::spawn(scene, &map, spawn).with_context(ctx)?;
            spawns.push((spawn.clone(), IrSpawn { pos, yaw }));
        }
        let wanted = scene.start.spawn.as_deref();
        let default = wanted.unwrap_or(DEFAULT_SPAWN);
        let spawn = match spawns.iter().find(|(n, _)| n == default) {
            Some((_, s)) => *s,
            None if wanted.is_some() => bail!(
                "scene {name}: start: spawn {default:?} is not in it (spawns: {})",
                self.spawn_names[si].join(", ")
            ),
            None => spawns[0].1,
        };
        let spawn = match at {
            Some(s) => {
                let (pos, yaw) = map::place(s, &map).with_context(ctx)?;
                IrSpawn { pos, yaw }
            }
            None => spawn,
        };

        let ir = IrScene {
            name: name.clone(),
            sky,
            fog_color,
            fog_start: to_fx(fog_start_m),
            fog_end: to_fx(fog_end_m),
            lut: 0,
            map,
            roads,
            sun_dir: light.to_sun.map(to_fx),
            ambient: (light.ambient * 255.0).round() as u8,
            relight: light != *baked,
            spawn,
            spawns,
            camera_dist: scene.camera.as_ref().map_or(0, |c| to_fx(c.distance)),
        };
        Ok((ir, stats))
    }
}
