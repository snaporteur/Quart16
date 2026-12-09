//! What can be done to the traffic of a scene: its nodes and the roads between them.

use std::sync::Arc;

use glam::{Vec2, Vec3};
use quart16_formats::traffic::{LANE_WIDTH, Link, MAX_LINKS, MAX_NODES, Node, Traffic, units};

use super::content::Scene;
use super::map;

/// A node, or a road by its two nodes in the order of the file.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Pick {
    Node(u16),
    Road(u16, u16),
}

/// What a new road is.
#[derive(Debug, Clone, Copy)]
pub struct NewRoad {
    pub ab: u8,
    pub ba: u8,
    pub width: u8,
    pub speed: u8,
}

impl Default for NewRoad {
    fn default() -> Self {
        Self { ab: 1, ba: 1, width: LANE_WIDTH, speed: 0 }
    }
}

/// Where a node is in the scene; `origin` is [`map::origin`] (the file keeps positions from
/// the corner of the map, like the engine).
pub fn point(origin: Vec2, n: &Node) -> Vec3 {
    map::vec3(n.pos()) - Vec3::new(origin.x, 0.0, origin.y)
}

pub fn exists(t: &Traffic, p: Pick) -> bool {
    match p {
        Pick::Node(id) => t.node(id).is_some(),
        Pick::Road(a, b) => road(t, a, b).is_some(),
    }
}

pub fn road(t: &Traffic, a: u16, b: u16) -> Option<&Link> {
    t.links.iter().find(|l| (l.a, l.b) == (a, b))
}

/// Half the width of a road, metres.
pub fn half_width(l: &Link) -> f32 {
    let one_way = l.ab == 0 || l.ba == 0;
    let n = if one_way { f32::from(l.ab + l.ba) / 2.0 } else { f32::from(l.ab.max(l.ba)) };
    n * f32::from(l.width) / 16.0
}

/// The node within `grab` metres of a point seen from above, else the road under it.
pub fn pick(t: &Traffic, origin: Vec2, at: Vec2, grab: f32) -> Option<Pick> {
    let flat = |n: &Node| {
        let p = point(origin, n);
        Vec2::new(p.x, p.z)
    };
    let nodes = t.nodes.iter().map(|n| (flat(n).distance(at), n.id));
    if let Some((_, id)) = nodes.filter(|n| n.0 <= grab).min_by(|a, b| a.0.total_cmp(&b.0)) {
        return Some(Pick::Node(id));
    }
    let roads = t.links.iter().filter_map(|l| {
        let (a, b) = (flat(t.node(l.a)?), flat(t.node(l.b)?));
        let d = b - a;
        let k = ((at - a).dot(d) / d.length_squared().max(1e-6)).clamp(0.0, 1.0);
        let off = (a + d * k).distance(at);
        (off <= half_width(l).max(grab)).then_some((off, Pick::Road(l.a, l.b)))
    });
    roads.min_by(|a, b| a.0.total_cmp(&b.0)).map(|r| r.1)
}

/// Adds a node on the ground. None outside the map, or when there are too many.
pub fn add_node(s: &mut Scene, at: Vec2) -> Option<u16> {
    let size = Vec2::new(s.file.size[0] as f32, s.file.size[1] as f32) * 2.0;
    let y = units(f64::from(map::ground(s, at.x, at.y)));
    let at = at + map::origin(s);
    if at.cmplt(Vec2::ZERO).any() || at.cmpge(size).any() || s.traffic.nodes.len() >= MAX_NODES {
        return None;
    }
    let t = Arc::make_mut(&mut s.traffic);
    let id = t.new_id();
    let (x, z) = (units(f64::from(at.x)), units(f64::from(at.y)));
    t.nodes.push(Node { id, flags: 0, x, y, z, radius: 0 });
    Some(id)
}

/// Joins two nodes, unless they are joined already.
pub fn connect(s: &mut Scene, a: u16, b: u16, r: NewRoad) -> bool {
    let t = &s.traffic;
    let joined = t.links.iter().any(|l| (l.a, l.b) == (a, b) || (l.a, l.b) == (b, a));
    let known = t.node(a).is_some() && t.node(b).is_some();
    if a == b || joined || !known || t.links.len() >= MAX_LINKS || r.ab + r.ba == 0 {
        return false;
    }
    let NewRoad { ab, ba, width, speed } = r;
    Arc::make_mut(&mut s.traffic).links.push(Link { a, b, ab, ba, width, speed });
    true
}

/// Moves a node; a node that is on the ground stays on it.
pub fn move_node(s: &mut Scene, id: u16, at: Vec2) {
    let o = map::origin(s);
    let Some(old) = s.traffic.node(id).map(|n| point(o, n)) else { return };
    let size = Vec2::new(s.file.size[0] as f32, s.file.size[1] as f32) * 2.0;
    let at = (at + o).clamp(Vec2::ZERO, size - 1.0 / 16.0) - o;
    let on_ground = (old.y - map::ground(s, old.x, old.z)).abs() < 0.1;
    let y = if on_ground { map::ground(s, at.x, at.y) } else { old.y };
    let at = at + o;
    if let Some(n) = node_mut(s, id) {
        (n.x, n.y, n.z) = (units(f64::from(at.x)), units(f64::from(y)), units(f64::from(at.y)));
    }
}

pub fn node_mut(s: &mut Scene, id: u16) -> Option<&mut Node> {
    Arc::make_mut(&mut s.traffic).nodes.iter_mut().find(|n| n.id == id)
}

/// Puts a node on the ground.
pub fn drop_node(s: &mut Scene, id: u16) {
    let o = map::origin(s);
    let Some(p) = s.traffic.node(id).map(|n| point(o, n)) else { return };
    let y = units(f64::from(map::ground(s, p.x, p.z)));
    if let Some(n) = node_mut(s, id) {
        n.y = y;
    }
}

/// Removes a road, or a node with its roads.
pub fn remove(s: &mut Scene, p: Pick) {
    let t = Arc::make_mut(&mut s.traffic);
    match p {
        Pick::Node(id) => {
            t.nodes.retain(|n| n.id != id);
            t.links.retain(|l| l.a != id && l.b != id);
        }
        Pick::Road(a, b) => t.links.retain(|l| (l.a, l.b) != (a, b)),
    }
}

/// Puts a node in the middle of a road. Returns it.
pub fn split(s: &mut Scene, a: u16, b: u16) -> Option<u16> {
    let old = *road(&s.traffic, a, b)?;
    let o = map::origin(s);
    let [p, q] = [s.traffic.node(a)?, s.traffic.node(b)?].map(|n| point(o, n));
    let middle = (p + q) * 0.5;
    let id = add_node(s, Vec2::new(middle.x, middle.z))?;
    if let Some(n) = node_mut(s, id) {
        n.y = units(f64::from(middle.y));
    }
    remove(s, Pick::Road(a, b));
    let links = &mut Arc::make_mut(&mut s.traffic).links;
    links.push(Link { b: id, ..old });
    links.push(Link { a: id, ..old });
    Some(id)
}

/// Removes the nodes a smaller map leaves outside.
pub fn keep_inside(s: &mut Scene) {
    let size = s.file.size.map(|n| n as f64 * 2.0);
    let out = |n: &Node| n.pos()[0] >= size[0] || n.pos()[2] >= size[1];
    let gone: Vec<u16> = s.traffic.nodes.iter().filter(|n| out(n)).map(|n| n.id).collect();
    gone.into_iter().for_each(|id| remove(s, Pick::Node(id)));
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
            Content::Scene(s) => Scene { traffic: Arc::default(), ..s },
            _ => panic!(),
        }
    }

    #[test]
    fn roads_are_drawn_split_and_removed() {
        let mut s = scene();
        let a = add_node(&mut s, Vec2::new(10.0, 31.0)).unwrap();
        let b = add_node(&mut s, Vec2::new(50.0, 31.0)).unwrap();
        assert_eq!(add_node(&mut s, Vec2::new(64.0, 31.0)), None);
        assert!(connect(&mut s, a, b, NewRoad::default()));
        assert!(!connect(&mut s, b, a, NewRoad::default()), "joined already");
        let m = split(&mut s, a, b).unwrap();
        assert_eq!((s.traffic.nodes.len(), s.traffic.links.len()), (3, 2));
        s.traffic.check(s.file.size).unwrap();
        assert_eq!(pick(&s.traffic, Vec2::ZERO, Vec2::new(30.5, 31.0), 1.0), Some(Pick::Node(m)));
        assert_eq!(
            pick(&s.traffic, Vec2::ZERO, Vec2::new(20.0, 33.0), 1.0),
            Some(Pick::Road(a, m))
        );
        assert_eq!(pick(&s.traffic, Vec2::ZERO, Vec2::new(20.0, 40.0), 1.0), None);
        move_node(&mut s, m, Vec2::new(30.0, 8.0));
        let p = point(Vec2::ZERO, s.traffic.node(m).unwrap());
        assert_eq!(p, Vec3::new(30.0, map::ground(&s, 30.0, 8.0), 8.0));
        remove(&mut s, Pick::Node(m));
        assert!(s.traffic.links.is_empty() && !exists(&s.traffic, Pick::Road(a, m)));
        s.file.size = [16, 32];
        keep_inside(&mut s);
        assert_eq!(s.traffic.nodes.len(), 1);
    }
}
