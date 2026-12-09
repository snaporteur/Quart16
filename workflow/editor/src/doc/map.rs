//! What can be done to the content of a scene: finding, adding, moving, removing its entities,
//! its spawns and its loadgroups.

use std::sync::Arc;

use glam::{EulerRot, Mat4, Quat, Vec2, Vec3};
use quart16_formats::object::Object;
use quart16_formats::scene::{GroupFile, Instance, Spawn, Zone};
use quart16_formats::terrain::{CELL_M, TerrainGrids, surface_at};

use super::content::Scene;

/// What is selected or edited. It keeps its meaning through undo.
#[derive(Debug, Clone, PartialEq, Eq, Hash, PartialOrd, Ord)]
pub enum Key {
    /// An entity, by its identifier, unique in the scene and its loadgroups.
    Entity(String),
    /// A spawn, by its name. The editor shows it as an entity of the class `info_spawn`.
    Spawn(String),
}

/// An entity without a place in the file is shown west of the map, one under the other.
const UNPLACED: Vec3 = Vec3::new(-4.0, 0.0, 0.0);

pub fn vec3(p: [f64; 3]) -> Vec3 {
    Vec3::from(p.map(|v| v as f32))
}

/// Positions are written in 1/256 m, what the engine stores: no noise in the file.
pub fn metres(v: f32) -> f64 {
    (f64::from(v) * 256.0).round() / 256.0
}

pub fn array(v: Vec3) -> [f64; 3] {
    v.to_array().map(metres)
}

/// R = Ry(yaw) Rx(pitch) Rz(roll), degrees (`docs/formats.md` §4.2).
pub fn rotation(yaw: f64, pitch: f64, roll: f64) -> Quat {
    let r = |d: f64| (d as f32).to_radians();
    Quat::from_euler(EulerRot::YXZ, r(yaw), r(pitch), r(roll))
}

fn degrees(d: f64) -> f64 {
    let d = d.rem_euclid(360.0);
    if (d - 360.0).abs() < 1e-9 { 0.0 } else { d }
}

pub fn placed(i: &Instance) -> bool {
    i.pos.iter().all(|v| !v.is_nan())
}

/// Where the `(0, 0)` of the scene's positions is, from the north-west corner of its grids,
/// `[x, z]` in metres: add it to a position to reach the grids, subtract it to go back.
pub fn origin(s: &Scene) -> Vec2 {
    let [x, z] = s.file.offset();
    Vec2::new(x as f32, z as f32)
}

/// Moves the spawns and the entities of a scene, its loadgroups' included, by `[x, z]`
/// metres. Its cutscenes are other files: they stay.
pub fn shift(s: &mut Scene, d: Vec2) {
    if d == Vec2::ZERO {
        return;
    }
    let d64 = [f64::from(d.x), f64::from(d.y)];
    for p in s.file.spawns.values_mut() {
        quart16_formats::scene::shift_xz(&mut p.pos, d64);
    }
    let groups = s.groups.iter_mut().flat_map(|(_, g)| g.entities.iter_mut());
    for i in s.file.entities.iter_mut().chain(groups).filter(|i| placed(i)) {
        (i.pos[0], i.pos[2]) = (i.pos[0] + d64[0], i.pos[2] + d64[1]);
    }
}

/// Height of the ground at a position of the scene, 0 outside the map.
pub fn ground(s: &Scene, x: f32, z: f32) -> f32 {
    let [w, h] = s.file.size;
    let o = origin(s);
    let (u, v) = (f64::from(x + o.x) / CELL_M, f64::from(z + o.y) / CELL_M);
    if u < 0.0 || v < 0.0 || u >= w as f64 || v >= h as f64 {
        return 0.0;
    }
    let (cx, cz) = (u as usize, v as usize);
    surface_at(s.grids.corners[cz * w + cx], u.fract(), v.fract()) as f32
}

/// The entities with the name of their loadgroup, none outside of one.
pub fn entities(s: &Scene) -> impl Iterator<Item = (Option<&str>, &Instance)> {
    let groups =
        s.groups.iter().flat_map(|(n, g)| g.entities.iter().map(|i| (Some(n.as_str()), i)));
    s.file.entities.iter().map(|i| (None, i)).chain(groups)
}

pub fn entity<'a>(s: &'a Scene, id: &str) -> Option<&'a Instance> {
    entities(s).map(|e| e.1).find(|i| i.id == id)
}

pub fn entity_mut<'a>(s: &'a mut Scene, id: &str) -> Option<&'a mut Instance> {
    let groups = s.groups.iter_mut().flat_map(|g| &mut g.1.entities);
    s.file.entities.iter_mut().chain(groups).find(|i| i.id == id)
}

/// The loadgroup of an entity; none for the ones outside and for the spawns.
pub fn group_of(s: &Scene, key: &Key) -> Option<String> {
    let Key::Entity(id) = key else { return None };
    entities(s).find(|e| e.1.id == *id).and_then(|e| e.0).map(str::to_string)
}

fn list_mut<'a>(s: &'a mut Scene, group: Option<&str>) -> &'a mut Vec<Instance> {
    match group.and_then(|g| s.groups.iter().position(|x| x.0 == g)) {
        Some(i) => &mut s.groups[i].1.entities,
        None => &mut s.file.entities,
    }
}

pub fn exists(s: &Scene, key: &Key) -> bool {
    match key {
        Key::Entity(id) => entity(s, id).is_some(),
        Key::Spawn(n) => s.file.spawns.contains_key(n),
    }
}

/// Every key, the entities first.
pub fn keys(s: &Scene) -> Vec<Key> {
    let spawns = s.file.spawns.keys().map(|n| Key::Spawn(n.clone()));
    entities(s).map(|e| Key::Entity(e.1.id.clone())).chain(spawns).collect()
}

/// Where something is shown.
pub fn position(s: &Scene, key: &Key) -> Vec3 {
    match key {
        Key::Entity(id) => match entity(s, id) {
            Some(i) if placed(i) => vec3(i.pos),
            _ => {
                let n = entities(s).filter(|e| !placed(e.1)).position(|e| e.1.id == *id);
                UNPLACED + Vec3::Z * 2.0 * n.unwrap_or(0) as f32
            }
        },
        Key::Spawn(n) => match s.file.spawns.get(n).map(|s| &s.pos[..]) {
            Some(&[x, z]) => {
                let (x, z) = (x as f32, z as f32);
                Vec3::new(x, ground(s, x, z), z)
            }
            Some(&[x, y, z]) => vec3([x, y, z]),
            _ => Vec3::ZERO,
        },
    }
}

pub fn orientation(s: &Scene, key: &Key) -> Quat {
    match key {
        Key::Entity(id) => {
            entity(s, id).map_or(Quat::IDENTITY, |i| rotation(i.yaw, i.pitch, i.roll))
        }
        Key::Spawn(n) => s.file.spawns.get(n).map_or(Quat::IDENTITY, |p| rotation(p.yaw, 0.0, 0.0)),
    }
}

pub fn transform(s: &Scene, key: &Key) -> Mat4 {
    Mat4::from_rotation_translation(orientation(s, key), position(s, key))
}

fn set_position(s: &mut Scene, key: &Key, p: Vec3) {
    match key {
        Key::Entity(id) => {
            if let Some(i) = entity_mut(s, id) {
                i.pos = array(p);
            }
        }
        Key::Spawn(n) => {
            // A spawn that stands on the ground keeps doing so, unless it is moved up or down.
            let up = (p.y - position(s, key).y).abs() > 1e-4;
            if let Some(sp) = s.file.spawns.get_mut(n) {
                let [x, y, z] = array(p);
                sp.pos = if sp.pos.len() == 2 && !up { vec![x, z] } else { vec![x, y, z] };
            }
        }
    }
}

pub fn translate(s: &mut Scene, list: &[Key], d: Vec3) {
    for k in list {
        // Moving sideways must not read the ground of the new place as a move upwards.
        let p = position(s, k) + d;
        if let Key::Spawn(n) = k
            && d.y == 0.0
            && let Some(sp) = s.file.spawns.get_mut(n)
            && sp.pos.len() == 2
        {
            sp.pos = vec![metres(p.x), metres(p.z)];
            continue;
        }
        set_position(s, k, p);
    }
}

/// Turns things around a vertical axis through `pivot`; degrees, counter-clockwise from above.
pub fn rotate(s: &mut Scene, list: &[Key], pivot: Vec3, angle: f64) {
    let q = rotation(angle, 0.0, 0.0);
    for k in list {
        let d = q * (position(s, k) - pivot) + pivot - position(s, k);
        if list.len() > 1 {
            translate(s, std::slice::from_ref(k), Vec3::new(d.x, 0.0, d.z));
        }
        match k {
            Key::Entity(id) => {
                if let Some(i) = entity_mut(s, id) {
                    i.yaw = degrees(i.yaw + angle);
                }
            }
            Key::Spawn(n) => {
                if let Some(sp) = s.file.spawns.get_mut(n) {
                    sp.yaw = degrees(sp.yaw + angle);
                }
            }
        }
    }
}

/// Tilts an object; degrees.
pub fn tilt(s: &mut Scene, key: &Key, pitch: f64, roll: f64) {
    if let Key::Entity(id) = key
        && let Some(i) = entity_mut(s, id)
    {
        i.pitch = degrees(i.pitch + pitch);
        i.roll = degrees(i.roll + roll);
    }
}

/// `<base>_001`, the first number no entity has.
pub fn new_id(s: &Scene, base: &str) -> String {
    (1..).map(|n| format!("{base}_{n:03}")).find(|id| entity(s, id).is_none()).unwrap_or_default()
}

pub fn new_spawn_name(s: &Scene) -> String {
    let free = |n: &String| !s.file.spawns.contains_key(n);
    (1..).map(|n| format!("spawn_{n:03}")).find(free).unwrap_or_default()
}

pub fn new_instance(id: String, object: &str, pos: Vec3) -> Instance {
    let mut i: Instance =
        serde_json::from_value(serde_json::json!({ "id": id })).expect("an entity needs an id");
    i.object = object.into();
    i.pos = array(pos);
    i
}

/// The zone given to an entity whose class needs one: 2 x 2 x 2 m on its position.
pub fn new_zone() -> Zone {
    Zone { base: vec![[-1.0, -1.0], [1.0, -1.0], [1.0, 1.0], [-1.0, 1.0]], bottom: 0.0, top: 2.0 }
}

/// Adds an entity to a loadgroup, or to the scene itself.
pub fn add(s: &mut Scene, group: Option<&str>, i: Instance) {
    list_mut(s, group).push(i);
}

/// Adds a spawn on the ground.
pub fn add_spawn(s: &mut Scene, name: String, p: Vec3) {
    s.file.spawns.insert(name, Spawn { pos: vec![metres(p.x), metres(p.z)], yaw: 0.0 });
}

pub fn remove(s: &mut Scene, list: &[Key]) {
    let gone = |i: &Instance| list.iter().any(|k| matches!(k, Key::Entity(id) if *id == i.id));
    s.file.entities.retain(|i| !gone(i));
    for g in &mut s.groups {
        g.1.entities.retain(|i| !gone(i));
    }
    for k in list {
        if let Key::Spawn(n) = k {
            s.file.spawns.remove(n);
        }
    }
}

/// Moves entities to a loadgroup, or out of the loadgroups. Spawns have none.
pub fn set_group(s: &mut Scene, list: &[Key], group: Option<&str>) {
    for k in list {
        let Key::Entity(id) = k else { continue };
        if group_of(s, k).as_deref() == group {
            continue;
        }
        let Some(i) = entity(s, id).cloned() else { continue };
        remove(s, std::slice::from_ref(k));
        add(s, group, i);
    }
}

/// What is copied: entities with their loadgroup, and spawns.
#[derive(Debug, Clone, Default)]
pub struct Clip {
    /// With the object of those that are blocks: a copy has its own.
    entities: Vec<(Option<String>, Instance, Option<Arc<Object>>)>,
    spawns: Vec<Spawn>,
}

impl Clip {
    pub fn is_empty(&self) -> bool {
        self.entities.is_empty() && self.spawns.is_empty()
    }
}

pub fn copy(s: &Scene, list: &[Key]) -> Clip {
    let mut c = Clip::default();
    for k in list {
        match k {
            Key::Entity(id) => {
                let found = entities(s).find(|e| e.1.id == *id);
                c.entities.extend(found.map(|(g, i)| {
                    let block = s.blocks.iter().find(|b| b.0 == i.object).map(|b| b.1.clone());
                    (g.map(str::to_string), i.clone(), block)
                }));
            }
            Key::Spawn(n) => c.spawns.extend(s.file.spawns.get(n).cloned()),
        }
    }
    c
}

/// The name of an identifier without its number.
fn base(id: &str) -> &str {
    match id.rsplit_once('_') {
        Some((b, n)) if !b.is_empty() && n.bytes().all(|c| c.is_ascii_digit()) => b,
        _ => id,
    }
}

/// Adds copies under new identifiers. Returns them.
pub fn paste(s: &mut Scene, clip: &Clip, d: Vec3) -> Vec<Key> {
    let mut out = Vec::new();
    for (group, i, block) in &clip.entities {
        let id = new_id(s, base(&i.id));
        let mut i = Instance { id: id.clone(), ..i.clone() };
        if placed(&i) {
            i.pos = array(vec3(i.pos) + d);
        }
        if let Some(o) = block {
            i.object = super::shapes::add_block(s, o.clone());
        }
        let group = group.as_deref().filter(|g| s.groups.iter().any(|x| x.0 == *g));
        let group = group.map(str::to_string);
        add(s, group.as_deref(), i);
        out.push(Key::Entity(id));
    }
    for sp in &clip.spawns {
        let name = new_spawn_name(s);
        s.file.spawns.insert(name.clone(), sp.clone());
        let key = Key::Spawn(name);
        translate(s, std::slice::from_ref(&key), d);
        out.push(key);
    }
    out
}

pub fn new_group(s: &mut Scene, name: String) {
    let file = GroupFile {
        format: quart16_formats::scene::GROUP_FORMAT.into(),
        version: quart16_formats::file::FORMAT_VERSION,
        start_loaded: false,
        entities: Vec::new(),
    };
    s.groups.push((name, file));
    s.groups.sort_by(|a, b| a.0.cmp(&b.0));
}

/// Changes the size, in cells: the map grows or is cut on its east and south sides.
pub fn resize(s: &mut Scene, [w, h]: [usize; 2]) {
    let [ow, oh] = s.file.size;
    if [w, h] == [ow, oh] {
        return;
    }
    let old = &s.grids;
    let mut g = TerrainGrids::default();
    for z in 0..h {
        for x in 0..w {
            // The last cells of the old map go on into the new area, flat.
            let (cx, cz) = (x.min(ow - 1), z.min(oh - 1));
            let i = cz * ow + cx;
            let inside = x < ow && z < oh;
            let [_, ne, sw, se] = old.corners[i];
            let edge = if x >= ow && z >= oh {
                se
            } else if x >= ow {
                ne
            } else {
                sw
            };
            g.ground.push(old.ground[i]);
            g.corners.push(if inside { old.corners[i] } else { [edge; 4] });
            g.flags.push(if inside { old.flags[i] } else { 0 });
            g.walk.push(if inside { old.walk[i] } else { 0 });
        }
    }
    s.grids = Arc::new(g);
    s.file.size = [w, h];
    super::traffic::keep_inside(s);
}

/// The plane positions of a zone's base, in the world.
pub fn zone_base(i: &Instance) -> Vec<Vec2> {
    let q = rotation(i.yaw, 0.0, 0.0);
    let p = vec3(i.pos);
    let points = i.zone.iter().flat_map(|z| &z.base);
    points
        .map(|b| {
            let v = p + q * Vec3::new(b[0] as f32, 0.0, b[1] as f32);
            Vec2::new(v.x, v.z)
        })
        .collect()
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::doc::Kind;
    use crate::doc::content::Content;
    use crate::doc::tests::assets;

    fn scene() -> Scene {
        let (_t, dir) = assets();
        match Content::load(Kind::Scene, &dir.join("scenes/test.scene.json")).unwrap() {
            Content::Scene(s) => s,
            _ => panic!(),
        }
    }

    fn e(id: &str) -> Key {
        Key::Entity(id.into())
    }

    #[test]
    fn things_are_moved_where_they_are_shown() {
        let mut s = scene();
        let (a, sp) = (e("building_a_001"), Key::Spawn("start".into()));
        let before = [position(&s, &a), position(&s, &sp)];
        translate(&mut s, &[a.clone(), sp.clone()], Vec3::new(2.0, 0.0, -4.5));
        assert_eq!(position(&s, &a), before[0] + Vec3::new(2.0, 0.0, -4.5));
        assert_eq!(s.file.spawns["start"].pos, [33.0, 19.5], "it stays on the ground");
        translate(&mut s, std::slice::from_ref(&sp), Vec3::Y);
        assert_eq!(s.file.spawns["start"].pos.len(), 3);
        // Without a place: moving gives one.
        let text = e("text_done");
        assert!(!placed(entity(&s, "text_done").unwrap()));
        let p = position(&s, &text);
        translate(&mut s, std::slice::from_ref(&text), Vec3::X);
        assert_eq!(vec3(entity(&s, "text_done").unwrap().pos), p + Vec3::X);
    }

    #[test]
    fn a_rotation_turns_one_thing_in_place_and_several_around_the_pivot() {
        let mut s = scene();
        let (a, b) = (e("building_a_001"), e("building_b_001"));
        let p = position(&s, &a);
        rotate(&mut s, std::slice::from_ref(&a), Vec3::ZERO, 90.0);
        assert_eq!((position(&s, &a), entity(&s, "building_a_001").unwrap().yaw), (p, 90.0));
        let pivot = (position(&s, &a) + position(&s, &b)) * 0.5;
        let (pa, pb) = (position(&s, &a), position(&s, &b));
        rotate(&mut s, &[a.clone(), b.clone()], pivot, 180.0);
        assert!((position(&s, &a) - Vec3::new(pb.x, pa.y, pb.z)).length() < 0.02);
        assert_eq!(entity(&s, "building_a_001").unwrap().yaw, 270.0);
        rotate(&mut s, std::slice::from_ref(&a), pivot, 90.0);
        assert_eq!(entity(&s, "building_a_001").unwrap().yaw, 0.0);
    }

    #[test]
    fn copies_get_new_identifiers_and_keep_their_loadgroup() {
        let mut s = scene();
        let list = [e("building_a_001"), e("guard_1"), Key::Spawn("start".into())];
        let clip = copy(&s, &list);
        let new = paste(&mut s, &clip, Vec3::new(4.0, 0.0, 0.0));
        let want = [e("building_a_004"), e("guard_001"), Key::Spawn("spawn_001".into())];
        assert_eq!(new, want);
        assert_eq!(group_of(&s, &new[1]).as_deref(), Some("mission_01"));
        assert_eq!(position(&s, &new[0]), position(&s, &list[0]) + Vec3::X * 4.0);
        let n = keys(&s).len();
        remove(&mut s, &new);
        assert_eq!(keys(&s).len(), n - 3);
        assert!(new.iter().all(|k| !exists(&s, k)));
    }

    #[test]
    fn entities_change_loadgroup() {
        let mut s = scene();
        new_group(&mut s, "a_new".into());
        let k = e("guard_1");
        set_group(&mut s, std::slice::from_ref(&k), Some("a_new"));
        assert_eq!(group_of(&s, &k).as_deref(), Some("a_new"));
        set_group(&mut s, std::slice::from_ref(&k), None);
        assert_eq!(group_of(&s, &k), None);
        assert_eq!(entities(&s).filter(|x| x.1.id == "guard_1").count(), 1);
    }

    #[test]
    fn the_ground_is_between_the_corners_of_the_cell() {
        let s = scene();
        assert_eq!(ground(&s, -1.0, 3.0), 0.0);
        for (x, z) in [(0.1, 0.1), (31.0, 24.0), (63.9, 63.9), (47.3, 51.2)] {
            let i = (z as usize / 2) * 32 + x as usize / 2;
            let h = ground(&s, x, z);
            let c = s.grids.corners[i].map(|c| f32::from(c) * 0.25);
            let (lo, hi) = c.iter().fold((f32::MAX, 0.0f32), |a, &b| (a.0.min(b), a.1.max(b)));
            assert!((lo - 1e-4..=hi + 1e-4).contains(&h));
        }
    }

    #[test]
    fn resizing_keeps_the_cells_and_continues_the_edges() {
        let mut s = scene();
        let old = s.grids.clone();
        resize(&mut s, [48, 16]);
        assert_eq!((s.grids.ground.len(), s.grids.corners.len()), (48 * 16, 48 * 16));
        assert_eq!(s.grids.corners[5 * 48 + 7], old.corners[5 * 32 + 7]);
        let c = s.grids.corners[5 * 48 + 40];
        assert_eq!(c, [old.corners[5 * 32 + 31][1]; 4]);
    }
}
