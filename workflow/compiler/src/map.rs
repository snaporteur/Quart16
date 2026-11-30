//! A scene's terrain and instances → [`IrMap`] (cells grouped in chunks, plus object
//! instances) and its spawns.
//!
//! Each instance places its object's volumes in the world: the blocking ones and the zones
//! become `IrMap::volumes` (with an `e_volref` in every chunk under their bounding box), and
//! the hiding ones `IrMap::occluders` for the PVS. Instance `props` become integers.
//!
//! One file per step: [`terrain`] (cells, slopes, surface height), [`instances`], [`props`]
//! and [`volumes`].

mod instances;
mod props;
mod terrain;
#[cfg(test)]
mod tests;
mod volumes;

use std::collections::{BTreeSet, HashMap};

use anyhow::{Context, Result, bail};

use crate::ir::{CHUNK_CELLS, IrMap, degrees_to_angle, to_fx};
use crate::light::Lighting;
use crate::source::scene::{Scene, Spawn};
use crate::source::volume::Volume;

pub use self::terrain::ground_height;

/// Most zone tags of a scene (`e_volume.tag` is a byte, 0 meaning none).
const MAX_ZONE_TAGS: usize = 255;

/// A bounding sphere in mesh space, metres.
#[derive(Debug, Clone, Copy)]
pub struct Sphere {
    pub center: [f64; 3],
    pub radius: f64,
}

/// What the map pass needs to know about the rest of the game.
pub struct MapContext<'a> {
    pub prefab_index: &'a HashMap<String, u16>,
    /// Bounding sphere of each prefab, indexed like the prefabs.
    pub prefab_spheres: &'a [Sphere],
    /// Library material index of each `terrain.materials` entry.
    pub ground_materials: &'a [u8],
    /// The sun, for the light of sloped cells.
    pub light: &'a Lighting,
    /// The checked volumes of each prefab's object, indexed like the prefabs.
    pub prefab_volumes: &'a [Vec<Volume>],
    /// Prop keys of every scene, alphabetical (`DATA_PROP_<KEY>`).
    pub prop_keys: &'a [String],
    /// The compiled scenes, alphabetical, and the spawn names of each (alphabetical): what
    /// `"scene:<name>"` and `"spawn:<name>"` props become.
    pub scene_names: &'a [String],
    pub spawn_names: &'a [Vec<String>],
    /// Index of this scene in `scene_names`.
    pub scene_index: usize,
    /// Names of the project's texts, alphabetical: what `"text:<name>"` props become.
    pub text_names: &'a [String],
}

/// Builds the world of a scene.
pub fn build_map(scene: &Scene, ctx: &MapContext) -> Result<IrMap> {
    let [w, h] = scene.size;
    let (cw, ch) = (w / CHUNK_CELLS, h / CHUNK_CELLS);
    let mut chunks = terrain::chunks(scene, ctx.ground_materials, ctx.light)?;
    let placed = instances::place(scene, &mut chunks, (cw, ch), ctx)?;
    let mut map = IrMap {
        src_width: w as u32,
        src_height: h as u32,
        cw: cw as u16,
        ch: ch as u16,
        chunks,
        scene_name: ctx.scene_names.get(ctx.scene_index).cloned().unwrap_or_default(),
        instance_ids: scene
            .instances
            .iter()
            .zip(&placed.index)
            .map(|(i, &g)| (i.id.clone(), g))
            .collect(),
        prop_keys: ctx.prop_keys.to_vec(),
        tags: zone_tags(ctx.prefab_volumes)?,
        ..Default::default()
    };
    map.props = props::build(scene, &placed.index, ctx)?;
    volumes::place(&mut map, scene, &placed, ctx)?;
    terrain::clear_walk(&mut map);
    Ok(map)
}

/// The zone tags of every object, alphabetical (`DATA_TAG_<TAG>` is the index + 1).
fn zone_tags(prefab_volumes: &[Vec<Volume>]) -> Result<Vec<String>> {
    let tags: BTreeSet<String> =
        prefab_volumes.iter().flatten().filter_map(|v| v.tag.clone()).collect();
    if tags.len() > MAX_ZONE_TAGS {
        bail!("more than {MAX_ZONE_TAGS} zone tags");
    }
    Ok(tags.into_iter().collect())
}

/// The spawn `name` as a 16.16 position and an `e_angle`; a 2D position stands on the
/// terrain surface.
pub fn spawn(scene: &Scene, map: &IrMap, name: &str) -> Result<([i32; 3], u16)> {
    let s = scene.spawns.get(name).with_context(|| {
        let known: Vec<&str> = scene.spawns.keys().map(String::as_str).collect();
        format!("spawn {name:?} is not in the scene (spawns: {})", known.join(", "))
    })?;
    place(s, map).with_context(|| format!("spawn {name:?}"))
}

/// A position and a heading in the scene.
pub fn place(s: &Spawn, map: &IrMap) -> Result<([i32; 3], u16)> {
    let (x, z) = (s.pos[0], s.pos[s.pos.len() - 1]);
    let ground =
        ground_height(map, x, z).with_context(|| format!("({x}, {z}) m is outside the scene"))?;
    let y = if s.pos.len() == 3 { s.pos[1] } else { ground };
    Ok(([to_fx(x), to_fx(y), to_fx(z)], degrees_to_angle(s.yaw)))
}
