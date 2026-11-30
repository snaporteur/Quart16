//! The blocks drawn in a scene, and its zones, seen as the meshes of one object in the world: the
//! tools of the object editor work on it, and [`store`] writes what they changed back.

use std::sync::Arc;

use anyhow::{Context, Result, bail};
use glam::{DVec2, DVec3, Vec3};
use serde_json::json;
use tinyengine_formats::object::{FaceDef, MeshDef, Object};
use tinyengine_formats::scene::{Instance, Zone};

use super::content::Scene;
use super::map::{self, Key};
use super::object::{self as ops, Keep, Part};

/// What the identifiers of blocks start with.
pub const BASE: &str = "block";

/// What owns meshes of the object of [`Shapes`].
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Owner {
    /// The entity.
    pub id: String,
    /// It is a zone: one prism, without a material.
    pub zone: bool,
}

/// The blocks and the zones of a scene.
#[derive(Debug, Clone)]
pub struct Shapes {
    /// Their meshes, in the world. The name of each starts with the number of its owner.
    pub object: Object,
    pub owners: Vec<Owner>,
}

pub fn empty() -> Object {
    let o = json!({ "format": "tinyengine.object", "version": 1 });
    serde_json::from_value(o).expect("an object needs nothing else")
}

/// The number of the owner, and the name in its own object.
fn split(name: &str) -> Option<(usize, &str)> {
    let (n, rest) = name.split_once('/')?;
    Some((n.parse().ok()?, rest))
}

impl Shapes {
    /// Those of the loadgroups that are shown.
    pub fn new(s: &Scene, hidden: &[Option<String>]) -> Self {
        let (mut object, mut owners) = (empty(), Vec::new());
        for (group, i) in map::entities(s) {
            if hidden.iter().any(|h| h.as_deref() == group) || !map::placed(i) {
                continue;
            }
            let n = owners.len();
            let q = map::rotation(i.yaw, i.pitch, i.roll).as_dquat();
            let p = DVec3::from(i.pos);
            let world = |v: DVec3| q * v + p;
            let first = object.meshes.len();
            if let Some(b) = s.blocks.iter().find(|b| b.0 == i.object) {
                for m in &b.1.meshes {
                    object.meshes.push(MeshDef { name: format!("{n}/{}", m.name), ..m.clone() });
                }
            } else if let Some(z) = i.zone.as_ref().filter(|_| i.object.is_empty()) {
                object.meshes.push(prism(format!("{n}/zone"), z));
            } else {
                continue;
            }
            let new: Vec<Part> = (first..object.meshes.len()).map(Part::Mesh).collect();
            ops::transform(&mut object, &new, world);
            owners.push(Owner { id: i.id.clone(), zone: i.zone.is_some() });
        }
        Self { object, owners }
    }

    /// The owner of a mesh.
    pub fn owner(&self, part: Part) -> Option<&Owner> {
        let Part::Mesh(i) = part else { return None };
        self.owners.get(split(&self.object.meshes.get(i)?.name)?.0)
    }

    /// The meshes of some entities.
    pub fn parts(&self, list: &[Key]) -> Vec<Part> {
        let of = |p: &Part| {
            self.owner(*p).is_some_and(|o| list.iter().any(|k| *k == Key::Entity(o.id.clone())))
        };
        ops::parts(&self.object).into_iter().filter(of).collect()
    }

    pub fn has(&self, key: &Key) -> bool {
        self.owners.iter().any(|o| *key == Key::Entity(o.id.clone()))
    }
}

/// The mesh that shows a zone, around its position.
fn prism(name: String, z: &Zone) -> MeshDef {
    let n = z.base.len();
    let at = |y: f64| z.base.iter().map(move |b| [b[0], y, b[1]]);
    let face =
        |v: Vec<usize>| FaceDef { v, material: String::new(), uv: None, double_sided: false };
    let mut faces = vec![face((0..n).collect()), face((n..2 * n).rev().collect())];
    faces.extend((0..n).map(|i| face(vec![i, n + i, n + (i + 1) % n, (i + 1) % n])));
    MeshDef { name, vertices: at(z.bottom).chain(at(z.top)).collect(), faces }
}

fn meshes(o: &Object, owner: usize) -> Vec<MeshDef> {
    let own = |m: &&MeshDef| split(&m.name).is_some_and(|x| x.0 == owner);
    o.meshes.iter().filter(own).cloned().collect()
}

/// The zone, seen from the position of its entity, around meshes in the world.
fn zone_around(i: &Instance, list: &[MeshDef]) -> Result<Zone> {
    let pts = || list.iter().flat_map(|m| &m.vertices).map(|&v| DVec3::from(v));
    let base = ops::outline(pts().map(|p| DVec2::new(p.x, p.z)).collect());
    let back = map::rotation(-i.yaw, 0.0, 0.0).as_dquat();
    let round = |v: f64| (v * 1e4).round() / 1e4;
    let local = |b: &DVec2| {
        let v = back * (DVec3::new(b.x, 0.0, b.y) - DVec3::from(i.pos));
        [round(v.x), round(v.z)]
    };
    let y = |f: fn(f64, f64) -> f64| round(pts().map(|p| p.y).reduce(f).unwrap_or(0.0) - i.pos[1]);
    let z = Zone { base: base.iter().map(local).collect(), bottom: y(f64::min), top: y(f64::max) };
    z.volume().context("a zone is an upright prism")?;
    Ok(z)
}

/// Gives a block its collisions: one for each of its meshes.
fn collide(o: &mut Object) {
    o.volumes.clear();
    (0..o.meshes.len()).for_each(|i| ops::collision_of(o, i));
}

/// Meshes in the world as a block: its origin is the bottom centre. Returns it with its place.
fn block_of(list: Vec<MeshDef>, solid: bool) -> (Object, Vec3) {
    let mut o = empty();
    for mut m in list {
        let name = split(&m.name).map_or(m.name.as_str(), |x| x.1).to_string();
        let free = |n: &String| o.meshes.iter().all(|x| x.name != *n);
        let more = (2..).map(|k| format!("{BASE}_{k}"));
        m.name = std::iter::once(name).chain(more).find(free).unwrap_or_default();
        o.meshes.push(m);
    }
    let all = ops::parts(&o);
    let (a, b) = ops::bounds(&o, &all).unwrap_or_default();
    let pos = DVec3::new((a.x + b.x) * 0.5, a.y, (a.z + b.z) * 0.5).as_vec3();
    // Where the file can say it is.
    let pos = DVec3::from(map::array(pos));
    ops::transform(&mut o, &all, |p| p - pos);
    // Textures repeat: a whole number of times less is the same, and fits far from the origin.
    for uv in o.meshes.iter_mut().flat_map(|m| &mut m.faces).filter_map(|f| f.uv.as_mut()) {
        for k in 0..2 {
            let least = uv.iter().map(|u| u[k]).fold(f64::MAX, f64::min).floor();
            uv.iter_mut().for_each(|u| u[k] -= least);
        }
    }
    if solid {
        collide(&mut o);
    }
    (o, pos.as_vec3())
}

/// Adds the object of a block. Returns its name.
pub fn add_block(s: &mut Scene, o: Arc<Object>) -> String {
    let free = |n: &String| s.blocks.iter().all(|b| b.0 != *n);
    let name = (1..).map(|k| format!("{}_{BASE}_{k:03}", s.name)).find(free).unwrap_or_default();
    s.blocks.push((name.clone(), o));
    s.blocks.sort_by(|a, b| a.0.cmp(&b.0));
    name
}

/// Adds an entity made of meshes in the world. Returns its identifier.
pub fn add(s: &mut Scene, group: Option<&str>, list: Vec<MeshDef>, solid: bool) -> String {
    let (o, pos) = block_of(list, solid);
    let name = add_block(s, Arc::new(o));
    let id = map::new_id(s, BASE);
    map::add(s, group, map::new_instance(id.clone(), &name, pos));
    id
}

/// Forgets the blocks nothing uses any more.
pub fn prune(s: &mut Scene) {
    if s.blocks.is_empty() {
        return;
    }
    let used: std::collections::HashSet<String> =
        map::entities(s).map(|e| e.1.object.clone()).collect();
    s.blocks.retain(|b| used.contains(&b.0));
}

pub fn block<'a>(s: &'a Scene, id: &str) -> Option<&'a Arc<Object>> {
    let i = map::entity(s, id)?;
    s.blocks.iter().find(|b| b.0 == i.object).map(|b| &b.1)
}

fn set_meshes(s: &mut Scene, owner: &Owner, list: Vec<MeshDef>) -> Result<()> {
    if list.is_empty() {
        map::remove(s, &[Key::Entity(owner.id.clone())]);
        return Ok(());
    }
    if owner.zone {
        let i = map::entity_mut(s, &owner.id).context("the entity is gone")?;
        i.zone = Some(zone_around(i, &list)?);
        return Ok(());
    }
    let old = block(s, &owner.id).context("the block is gone")?.clone();
    let (o, pos) = block_of(list, !old.volumes.is_empty());
    let o = Object { lod: old.lod, far_mesh: old.far_mesh.clone(), ..o };
    let i = map::entity_mut(s, &owner.id).context("the entity is gone")?;
    i.pos = map::array(pos);
    // The turn is in the meshes now, as for the blocks of Hammer.
    (i.yaw, i.pitch, i.roll) = (0.0, 0.0, 0.0);
    let name = i.object.clone();
    if let Some(b) = s.blocks.iter_mut().find(|b| b.0 == name) {
        b.1 = Arc::new(o);
    }
    Ok(())
}

/// Writes back what differs between the meshes of `old` and `new`. An entity that has none any
/// more goes away.
pub fn store(s: &mut Scene, old: &Shapes, new: &Object) -> Result<()> {
    for (n, owner) in old.owners.iter().enumerate() {
        let (a, b) = (meshes(&old.object, n), meshes(new, n));
        if format!("{a:?}") != format!("{b:?}") {
            set_meshes(s, owner, b)?;
        }
    }
    Ok(())
}

/// Cuts entities by the plane `n . p = d`. With both sides kept, the back is another entity.
/// Returns the identifiers of what results.
pub fn cut(
    s: &mut Scene,
    all: &Shapes,
    list: &[Part],
    n: DVec3,
    d: f64,
    keep: Keep,
) -> Result<Vec<String>> {
    let mut out = Vec::new();
    for (k, owner) in all.owners.iter().enumerate() {
        let mine = |p: &Part| all.owner(*p).is_some_and(|o| o.id == owner.id);
        let parts: Vec<Part> = list.iter().copied().filter(mine).collect();
        if parts.is_empty() {
            continue;
        }
        let side = |keep: Keep| {
            let mut o = all.object.clone();
            match ops::cut(&mut o, &parts, n, d, keep) {
                Ok(_) => meshes(&o, k),
                // Nothing on that side.
                Err(_) => Vec::new(),
            }
        };
        let (front, back) = match keep {
            Keep::Front => (side(Keep::Front), Vec::new()),
            Keep::Back => (side(Keep::Back), Vec::new()),
            Keep::Both => (side(Keep::Front), side(Keep::Back)),
        };
        let (first, second) = if front.is_empty() { (back, front) } else { (front, back) };
        if first.is_empty() {
            map::remove(s, &[Key::Entity(owner.id.clone())]);
            continue;
        }
        if keep == Keep::Both && second.is_empty() {
            // It is on one side of the line.
            out.push(owner.id.clone());
            continue;
        }
        let original = map::copy(s, &[Key::Entity(owner.id.clone())]);
        set_meshes(s, owner, first)?;
        out.push(owner.id.clone());
        if !second.is_empty()
            && let Some(Key::Entity(id)) = map::paste(s, &original, Vec3::ZERO).pop()
        {
            set_meshes(s, &Owner { id: id.clone(), zone: owner.zone }, second)?;
            out.push(id);
        }
    }
    if out.is_empty() {
        bail!("nothing would be left");
    }
    Ok(out)
}

/// Merges blocks into the first one: they are one object to draw. Returns its identifier.
pub fn group(s: &mut Scene, list: &[Key]) -> Result<String> {
    let all = Shapes::new(s, &[]);
    let ids: Vec<String> = list
        .iter()
        .filter_map(|k| match k {
            Key::Entity(id) if block(s, id).is_some() => Some(id.clone()),
            _ => None,
        })
        .collect();
    if ids.len() < 2 || ids.len() != list.len() {
        bail!("select several blocks drawn in the map, and nothing else");
    }
    if ids[1..].iter().any(|id| map::entity(s, id).is_some_and(|i| !i.is_static())) {
        bail!("only the first selected block may have a class: the others would lose theirs");
    }
    let solid = block(s, &ids[0]).is_some_and(|o| !o.volumes.is_empty());
    if ids.iter().any(|id| block(s, id).is_some_and(|o| o.volumes.is_empty() == solid)) {
        bail!("some of these blocks collide and others do not");
    }
    let meshes: Vec<MeshDef> = list
        .iter()
        .flat_map(|k| all.parts(std::slice::from_ref(k)))
        .filter_map(|p| match p {
            Part::Mesh(i) => Some(all.object.meshes[i].clone()),
            Part::Volume(_) => None,
        })
        .collect();
    set_meshes(s, &Owner { id: ids[0].clone(), zone: false }, meshes)?;
    map::remove(s, &list[1..]);
    Ok(ids[0].clone())
}

/// Gives the blocks of a selection collisions, or takes them.
pub fn set_solid(s: &mut Scene, list: &[Key], solid: bool) {
    for k in list {
        let Key::Entity(id) = k else { continue };
        let Some(name) = map::entity(s, id).map(|i| i.object.clone()) else { continue };
        if let Some(b) = s.blocks.iter_mut().find(|b| b.0 == name) {
            let mut o = (*b.1).clone();
            o.volumes.clear();
            if solid {
                collide(&mut o);
            }
            b.1 = Arc::new(o);
        }
    }
}

/// Makes a zone of an entity that is a block: it loses its object.
pub fn to_zone(s: &Scene, i: &mut Instance) {
    let Some((_, o)) = s.blocks.iter().find(|b| b.0 == i.object) else { return };
    let mut o = (**o).clone();
    let q = map::rotation(i.yaw, i.pitch, i.roll).as_dquat();
    let p = DVec3::from(i.pos);
    let all: Vec<Part> = (0..o.meshes.len()).map(Part::Mesh).collect();
    ops::transform(&mut o, &all, |v| q * v + p);
    (i.yaw, i.pitch, i.roll) = (0.0, 0.0, 0.0);
    if let Ok(z) = zone_around(i, &o.meshes) {
        i.zone = Some(z);
        i.object.clear();
        i.props.clear();
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::doc::content::Content;
    use crate::doc::object::Shape;
    use crate::doc::tests::assets;
    use crate::doc::{Documents, Kind};

    fn scene() -> Scene {
        let (_t, dir) = assets();
        match Content::load(Kind::Scene, &dir.join("scenes/test.scene.json")).unwrap() {
            Content::Scene(s) => s,
            _ => panic!(),
        }
    }

    fn made(s: &mut Scene, shape: Shape, a: [f64; 3], b: [f64; 3]) -> String {
        let mut o = empty();
        ops::add_mesh(&mut o, shape, a.into(), b.into(), "concrete");
        add(s, None, o.meshes, true)
    }

    fn key(id: &str) -> Key {
        Key::Entity(id.into())
    }

    /// The box of entities in the world.
    fn size(s: &Scene, id: &str) -> (DVec3, DVec3) {
        let all = Shapes::new(s, &[]);
        ops::bounds(&all.object, &all.parts(&[key(id)])).unwrap()
    }

    #[test]
    fn a_block_is_an_entity_with_its_own_object_and_collisions() {
        let mut s = scene();
        let id = made(&mut s, Shape::Box, [10.0, 4.0, 10.0], [13.0, 6.0, 11.0]);
        assert_eq!(id, "block_001");
        let i = map::entity(&s, &id).unwrap();
        assert_eq!((i.object.as_str(), i.pos), ("test_block_001", [11.5, 4.0, 10.5]));
        assert!(i.is_static());
        let o = block(&s, &id).unwrap();
        assert_eq!(o.volumes[0].check().unwrap().top, [2.0; 4]);
        // The collision of a wedge slopes, the one of a cylinder has its sides.
        let w = made(&mut s, Shape::Wedge, [0.0; 3], [2.0, 1.0, 2.0]);
        let top = block(&s, &w).unwrap().volumes[0].check().unwrap().top;
        assert!(top.contains(&0.0) && top.contains(&1.0), "{top:?}");
        let c = made(&mut s, Shape::Cylinder, [0.0; 3], [2.0, 1.0, 2.0]);
        assert_eq!(block(&s, &c).unwrap().volumes[0].base.len(), 8);
    }

    #[test]
    fn what_is_edited_in_the_world_goes_back_to_the_block() {
        let mut s = scene();
        let id = made(&mut s, Shape::Box, [10.0, 4.0, 10.0], [14.0, 6.0, 12.0]);
        map::entity_mut(&mut s, &id).unwrap().yaw = 90.0;
        let (a, b) = size(&s, &id);
        assert!((a - DVec3::new(11.0, 4.0, 9.0)).length() < 1e-3, "{a}");
        let all = Shapes::new(&s, &[]);
        let before = format!("{s:?}");
        store(&mut s, &all, &all.object).unwrap();
        assert_eq!(format!("{s:?}"), before, "nothing changed");
        let mut o = all.object.clone();
        ops::resize(&mut o, &all.parts(&[key(&id)]), (a, b), (a, b + DVec3::Y));
        store(&mut s, &all, &o).unwrap();
        let (c, d) = size(&s, &id);
        assert!((c - a).length() < 1e-3 && (d - b - DVec3::Y).length() < 1e-3);
        assert_eq!(map::entity(&s, &id).unwrap().yaw, 0.0);
        let v = block(&s, &id).unwrap().volumes[0].check().unwrap();
        assert_eq!(v.top, [3.0; 4]);
        // Without collisions it stays so.
        set_solid(&mut s, &[key(&id)], false);
        let all = Shapes::new(&s, &[]);
        let mut o = all.object.clone();
        ops::transform(&mut o, &all.parts(&[key(&id)]), |p| p * 2.0);
        store(&mut s, &all, &o).unwrap();
        assert!(block(&s, &id).unwrap().volumes.is_empty());
        // Without meshes it goes away.
        let all = Shapes::new(&s, &[]);
        let mut o = all.object.clone();
        ops::remove(&mut o, &all.parts(&[key(&id)]));
        store(&mut s, &all, &o).unwrap();
        prune(&mut s);
        assert!(map::entity(&s, &id).is_none() && s.blocks.is_empty());
    }

    #[test]
    fn a_copy_has_its_own_object() {
        let mut s = scene();
        let id = made(&mut s, Shape::Box, [10.0, 4.0, 10.0], [14.0, 6.0, 12.0]);
        let clip = map::copy(&s, &[key(&id)]);
        let new = map::paste(&mut s, &clip, Vec3::X);
        assert_eq!(new, [key("block_002")]);
        assert_eq!(map::entity(&s, "block_002").unwrap().object, "test_block_002");
        map::remove(&mut s, &[key(&id)]);
        prune(&mut s);
        assert_eq!(s.blocks.len(), 1);
        assert!(block(&s, "block_002").is_some());
        // In another scene it belongs to that one.
        let mut other = Scene { name: "other".into(), blocks: Vec::new(), ..s.clone() };
        other.file.entities.clear();
        map::paste(&mut other, &clip, Vec3::ZERO);
        assert_eq!(other.blocks[0].0, "other_block_001");
    }

    #[test]
    fn both_halves_of_a_cut_are_entities() {
        let mut s = scene();
        let id = made(&mut s, Shape::Box, [10.0, 4.0, 10.0], [14.0, 6.0, 12.0]);
        let far = made(&mut s, Shape::Box, [20.0, 4.0, 10.0], [21.0, 6.0, 12.0]);
        let all = Shapes::new(&s, &[]);
        let list = all.parts(&[key(&id), key(&far)]);
        let new = cut(&mut s, &all, &list, DVec3::X, 11.0, Keep::Both).unwrap();
        assert_eq!(new.len(), 3);
        let mut x: Vec<(f64, f64)> =
            new.iter().map(|i| size(&s, i)).map(|(a, b)| (a.x, b.x)).collect();
        x.sort_by(|a, b| a.0.total_cmp(&b.0));
        assert_eq!(x, [(10.0, 11.0), (11.0, 14.0), (20.0, 21.0)]);
        assert!(new.iter().all(|i| block(&s, i).unwrap().volumes.len() == 1));
        let all = Shapes::new(&s, &[]);
        let list = all.parts(&[key(&far)]);
        assert!(cut(&mut s, &all, &list, DVec3::X, 11.0, Keep::Front).is_err(), "nothing left");
    }

    #[test]
    fn blocks_are_grouped_and_become_zones() {
        let mut s = scene();
        let a = made(&mut s, Shape::Box, [10.0, 4.0, 10.0], [12.0, 6.0, 12.0]);
        let b = made(&mut s, Shape::Wedge, [12.0, 4.0, 10.0], [14.0, 7.0, 12.0]);
        assert!(group(&mut s.clone(), &[key(&a)]).is_err());
        assert!(group(&mut s.clone(), &[key(&a), key("building_a_001")]).is_err());
        map::entity_mut(&mut s, &b).unwrap().class = Some("func_door".into());
        assert!(group(&mut s.clone(), &[key(&a), key(&b)]).is_err(), "its class would be lost");
        map::entity_mut(&mut s, &b).unwrap().class = None;
        let id = group(&mut s, &[key(&a), key(&b)]).unwrap();
        prune(&mut s);
        assert_eq!((s.blocks.len(), id.as_str()), (1, a.as_str()));
        let o = block(&s, &id).unwrap();
        assert_eq!((o.meshes.len(), o.volumes.len()), (2, 2));
        assert_ne!(o.meshes[0].name, o.meshes[1].name);
        let all = size(&s, &id);
        assert_eq!(all, (DVec3::new(10.0, 4.0, 10.0), DVec3::new(14.0, 7.0, 12.0)));

        let mut i = map::entity(&s, &id).unwrap().clone();
        to_zone(&s, &mut i);
        assert!(i.object.is_empty());
        i.class = Some("trigger_once".into());
        *map::entity_mut(&mut s, &id).unwrap() = i;
        prune(&mut s);
        assert!(s.blocks.is_empty());
        assert_eq!(size(&s, &id), all);
        // The base of a zone is edited like a block, its position stays.
        let before = map::entity(&s, &id).unwrap().pos;
        let sh = Shapes::new(&s, &[]);
        let mut o = sh.object.clone();
        ops::resize(&mut o, &sh.parts(&[key(&id)]), all, (all.0, all.1 + DVec3::X * 2.0));
        store(&mut s, &sh, &o).unwrap();
        assert_eq!(size(&s, &id).1.x, 16.0);
        let i = map::entity(&s, &id).unwrap();
        assert!(i.pos == before && i.yaw == 0.0);
        // A turned zone keeps its turn.
        map::entity_mut(&mut s, &id).unwrap().yaw = 90.0;
        let (a, b) = size(&s, &id);
        let sh = Shapes::new(&s, &[]);
        let mut o = sh.object.clone();
        ops::transform(&mut o, &sh.parts(&[key(&id)]), |p| p + DVec3::Z);
        store(&mut s, &sh, &o).unwrap();
        assert_eq!(map::entity(&s, &id).unwrap().yaw, 90.0);
        let (c, d) = size(&s, &id);
        assert!((c - a - DVec3::Z).length() < 2e-3 && (d - b - DVec3::Z).length() < 2e-3);
    }

    #[test]
    fn the_files_of_blocks_come_and_go_with_the_scene() {
        use crate::doc::files;
        use crate::doc::project::{Asset, AssetKind, Project};
        let (_t, dir) = assets();
        let path = dir.join("scenes/test.scene.json");
        let mut docs = Documents::default();
        let id = docs.open(&path, true).unwrap();
        let d = docs.get_mut(id).unwrap();
        let edit = |d: &mut crate::doc::Document, f: &mut dyn FnMut(&mut Scene)| {
            d.history.edit(|c| {
                let Content::Scene(s) = c else { panic!() };
                f(s);
                prune(s);
            });
            d.save().unwrap();
        };
        edit(d, &mut |s| {
            made(s, Shape::Box, [30.0, 4.0, 30.0], [32.0, 6.0, 32.0]);
            made(s, Shape::Wedge, [34.0, 4.0, 30.0], [36.0, 6.0, 32.0]);
        });
        assert!(!d.changed_on_disk());
        let file = |scene: &str, n: usize| {
            dir.join(format!("objects/maps/{scene}/{scene}_block_00{n}.object.json"))
        };
        assert!(file("test", 1).is_file() && file("test", 2).is_file());
        let compile = |scene: &str| {
            let mut o = crate::doc::tests::small();
            match scene {
                "city" => o = Default::default(),
                s => o.start = Some(s.parse().unwrap()),
            }
            if scene == "testx" {
                o.scenes = Some(vec!["testx".into(), "test_room".into()]);
            }
            let c = tinyengine_compiler::compile::compile_with(&dir, &o).unwrap();
            c.game.prefabs.len()
        };
        let with = compile("test");
        assert_eq!(compile("city"), with - 2, "the city has not these blocks");
        edit(d, &mut |s| map::remove(s, &[key("block_001")]));
        assert!(!file("test", 1).exists() && file("test", 2).is_file());

        let p = Project::open(&dir.join("project.json")).unwrap();
        let asset = |kind, n: &str| Asset { kind, name: n.into() };
        assert!(p.assets.iter().all(|a| !a.name.contains("block_0")), "not in the browser");
        let taken = asset(AssetKind::Object, "test_block_002");
        assert!(files::create(&p, &taken, "concrete").is_err(), "a block has this name");
        files::rename(&p, &asset(AssetKind::Material, "concrete"), "stone").unwrap();
        let text = std::fs::read_to_string(file("test", 2)).unwrap();
        assert!(text.contains("stone") && !text.contains("concrete"));
        let p = Project::open(&dir.join("project.json")).unwrap();
        files::duplicate(&p, &asset(AssetKind::Scene, "test"), "copy").unwrap();
        assert!(file("copy", 2).is_file() && file("test", 2).is_file());
        let text = std::fs::read_to_string(dir.join("scenes/copy.scene.json")).unwrap();
        assert!(text.contains("copy_block_002") && !text.contains("test_block_002"));
        files::rename(&p, &asset(AssetKind::Scene, "test"), "testx").unwrap();
        assert!(file("testx", 2).is_file() && !dir.join("objects/maps/test").exists());
        compile("testx");
        let p = Project::open(&dir.join("project.json")).unwrap();
        files::delete(&p, &asset(AssetKind::Scene, "copy")).unwrap();
        assert!(!dir.join("objects/maps/copy").exists());
    }
}
