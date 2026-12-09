//! The map editor: what the views show of a scene, the selection and the tools.

use std::collections::HashMap;
use std::sync::Arc;

use glam::{DVec3, Mat4, Quat, Vec2, Vec3, Vec4};
use imgui::{Key as K, MouseCursor, Ui};
use quart16_formats::material::Material;
use quart16_formats::object::Object;
use quart16_formats::scene::{SceneFile, Sun};

use quart16_formats::terrain::TerrainGrids;

use super::dialogs::{Dialog, color_of, parse_color};
use super::object::{
    ObjState, dragged_box, find, part_of, resize_cursor, role_color, side, triangles,
};
use super::terrain::Work;
use super::traffic::TrafficState;
use super::views::PaneInput;
use super::{Editor, Output};
use crate::doc::Kind as DocKind;
use crate::doc::content::{Content, Image, Scene};
use crate::doc::map::{self, Clip, Key};
use crate::doc::object::{self as ops, Face};
use crate::doc::project::{Asset, AssetKind};
use crate::doc::shapes::{self, Shapes};
use crate::doc::traffic;
use crate::geom::camera::Kind;
use crate::geom::grid::snap;
use crate::geom::mesh::{Ground, Model, Tri, chunks, prism_edges, same_chunk};
use crate::geom::pick::{Ray, bounds};
use crate::view::{Layer, Lines, Request, Vertex, line};

pub(super) const WHITE: [f32; 3] = [0.91; 3];
const MAGENTA: [f32; 3] = [1.0, 0.48, 0.85];
pub(super) const YELLOW: [f32; 3] = [0.9, 0.75, 0.2];
const GREEN: [f32; 3] = [0.19, 0.82, 0.35];
pub(super) const RED: [f32; 3] = [1.0, 0.23, 0.19];
const GROUND: [f32; 3] = [0.40; 3];
const STEEP: [f32; 3] = [1.0, 0.35, 0.1];

/// Pixels the mouse moves before a press becomes a drag.
pub(super) const DRAG_START: f32 = 4.0;
/// Pixels around a thing that still select it in a 2D view.
pub(super) const GRAB: f32 = 4.0;
/// Half the side of the cube that shows a point of logic.
const POINT: f32 = 0.25;
/// Steps of a rotation, degrees.
pub(super) const ANGLE_STEP: f32 = 15.0;
/// Half the width, and the height, of the box that shows a spawn.
const SPAWN: (f32, f32) = (0.25, 1.75);
/// The class of scenery, and the editor's own class for the spawns.
pub const PROP_STATIC: &str = "prop_static";
pub const INFO_SPAWN: &str = "info_spawn";

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum Tool {
    #[default]
    Select,
    Magnify,
    Camera,
    Entity,
    Block,
    Texture,
    Clip,
    Vertex,
    Displacement,
    Traffic,
    Walk,
}

impl Tool {
    pub const ALL: [(Tool, &str, K); 11] = [
        (Tool::Select, "Selection (Shift+S)", K::S),
        (Tool::Magnify, "Magnify (Shift+G)", K::G),
        (Tool::Camera, "Camera (Shift+C)", K::C),
        (Tool::Entity, "Entity (Shift+E)", K::E),
        (Tool::Block, "Block (Shift+B)", K::B),
        (Tool::Texture, "Texture application (Shift+A)", K::A),
        (Tool::Clip, "Clipping (Shift+X)", K::X),
        (Tool::Vertex, "Vertex (Shift+V)", K::V),
        (Tool::Displacement, "Displacement (Shift+D)", K::D),
        (Tool::Traffic, "Traffic (Shift+T)", K::T),
        (Tool::Walk, "Walk (Shift+W)", K::W),
    ];

    /// The tool exists in the editor of a type of document.
    pub fn fits(self, kind: DocKind) -> bool {
        match self {
            Tool::Select | Tool::Magnify | Tool::Camera | Tool::Texture => true,
            Tool::Block | Tool::Clip | Tool::Vertex => true,
            Tool::Entity | Tool::Displacement | Tool::Traffic | Tool::Walk => {
                kind == DocKind::Scene
            }
        }
    }
}

/// See [`Editor::object_use`].
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ObjectUse {
    Always,
    Maybe,
    Never,
}

/// Something shown in the views.
struct Item {
    key: Key,
    m: Mat4,
    model: Option<Arc<Model>>,
    /// Its edges, in the world.
    edges: Vec<[Vec3; 2]>,
    min: Vec3,
    max: Vec3,
}

/// What the left button is doing, since it was pressed in the view `slot`.
#[derive(Clone)]
struct Drag {
    slot: usize,
    /// Where it was pressed, in the view and in its plane.
    mouse: Vec2,
    from: Vec2,
    /// The mouse has moved enough.
    moving: bool,
    what: What,
}

#[derive(Clone, PartialEq)]
enum What {
    /// A press that may become a click.
    Press,
    Move {
        d: Vec3,
        copy: bool,
    },
    Rotate {
        angle: f32,
    },
    Marquee,
    /// Stretching blocks and zones: the sides that move, and the box before and after.
    Resize {
        side: [i8; 2],
        from: (DVec3, DVec3),
        to: (DVec3, DVec3),
    },
}

/// The map editor of a document.
#[derive(Default)]
pub struct MapState {
    pub selection: Vec<Key>,
    /// Loadgroups that are not shown; none is the scene itself.
    pub hidden: Vec<Option<String>>,
    /// The loadgroup that receives what is placed.
    pub group: Option<String>,
    drag: Option<Drag>,
    camera_slot: Option<usize>,
    /// The handles rotate the selection.
    rotating: bool,
    /// What the layers were built from. The content is kept, so that its address stays its own.
    stamp: Vec<usize>,
    shown: Option<Arc<Content>>,
    shown_hidden: Vec<Option<String>>,
    shown_collisions: bool,
    items: Vec<Item>,
    /// The terrain, chunk by chunk (what the mouse meets), the blocks it is drawn in, and what
    /// it was built from.
    ground: Vec<Ground>,
    blocks: Vec<GroundBlock>,
    ground_of: Option<(Arc<TerrainGrids>, Vec<String>, Vec<usize>)>,
    ground_size: [usize; 2],
    ground_origin: Vec2,
    /// The terrain while the brush is down, not in the document yet.
    pub(super) work: Option<Work>,
    /// The view the brush is down in.
    pub(super) work_slot: usize,
    layer: Arc<Layer>,
    pub(super) traffic: TrafficState,
    started: bool,
}

/// The side of a block of terrain, in chunks: drawing 4 x 4 chunks together makes 16 times
/// fewer draw calls, and painting a cell builds 16 chunks again (about 0.3 ms).
const BLOCK_CHUNKS: usize = 4;

/// Chunks of terrain drawn together, with the box around them.
#[derive(Default)]
struct GroundBlock {
    layer: Arc<Layer>,
    min: Vec3,
    max: Vec3,
}

/// Whether a box may be seen in a view: in its rectangle (2D views), or in front of the camera
/// and within `distance` metres of it. An empty box (min above max) is never seen.
pub(super) fn in_view(r: &Request, min: Vec3, max: Vec3, distance: f32) -> bool {
    if min.cmpgt(max).any() {
        return false;
    }
    let camera = r.kind == Kind::Camera;
    if camera && r.free.pos.clamp(min, max).distance(r.free.pos) > distance {
        return false;
    }
    let m = r.matrix();
    let clip: Vec<Vec4> = (0..8)
        .map(|i| {
            let pick = |bit: usize, a: f32, b: f32| if i & bit == 0 { a } else { b };
            let p = Vec3::new(pick(1, min.x, max.x), pick(2, min.y, max.y), pick(4, min.z, max.z));
            m * p.extend(1.0)
        })
        .collect();
    // Unseen when all its corners are beyond the same side of the view.
    let beyond = |f: fn(Vec4) -> bool| clip.iter().all(|c| f(*c));
    let sides: [fn(Vec4) -> bool; 4] =
        [|c| c.x < -c.w, |c| c.x > c.w, |c| c.y < -c.w, |c| c.y > c.w];
    let depth: [fn(Vec4) -> bool; 2] = [|c| c.z < 0.0, |c| c.z > c.w];
    !(sides.into_iter().any(beyond) || (camera && depth.into_iter().any(beyond)))
}

/// The shapes of a scene, with what they were made from.
pub type ShapesOf = (Arc<Content>, Vec<Option<String>>, Arc<Shapes>);
pub type BlockModel = (Arc<Object>, Arc<Model>);

/// The models of the objects, each with what it was read from.
pub type Models = HashMap<String, (usize, Option<Arc<Model>>)>;

/// What drawing a triangle needs to know of the project.
pub(super) struct Look<'a> {
    materials: HashMap<String, Material>,
    images: HashMap<&'a str, &'a Image>,
    to_sun: Vec3,
    ambient: f32,
}

impl Look<'_> {
    /// Adds triangles to a layer, lit like the compiler does.
    pub(super) fn add(&self, layer: &mut Layer, tris: &[Tri], names: &[String], m: Mat4) {
        let q = Quat::from_mat4(&m);
        for t in tris {
            let material = names.get(t.material).and_then(|n| self.materials.get(n));
            let image = material
                .and_then(|m| m.texture.as_deref())
                .and_then(|t| self.images.get(t).copied());
            let color = match (material, image) {
                (_, Some(_)) => [1.0; 3],
                (Some(m), None) => color_of(m),
                // A material that does not exist cannot be missed.
                (None, None) => [1.0, 0.0, 1.0],
            };
            let light = match material {
                Some(m) if m.unlit => 1.0,
                _ => {
                    let d = (q * t.normal()).dot(self.to_sun).max(0.0);
                    self.ambient + (1.0 - self.ambient) * d
                }
            };
            let color = color.map(|c| c * light);
            layer.faces(image).extend((0..3).map(|k| Vertex {
                pos: m.transform_point3(t.p[k]).to_array(),
                color,
                uv: t.uv[k].to_array(),
            }));
        }
    }
}

fn cube(c: Vec3, r: f32) -> Vec<[Vec3; 2]> {
    let base = [[-r, -r], [r, -r], [r, r], [-r, r]].map(|[x, z]| Vec2::new(c.x + x, c.z + z));
    prism_edges(&base, &[c.y - r; 4], &[c.y + r; 4])
}

fn item(s: &Scene, key: Key, model: Option<Arc<Model>>) -> Item {
    let m = map::transform(s, &key);
    let p = m.transform_point3(Vec3::ZERO);
    let edges = match &key {
        Key::Spawn(_) => {
            let (r, h) = SPAWN;
            let local = |x, y, z| m.transform_point3(Vec3::new(x, y, z));
            let base = [[-r, -r], [r, -r], [r, r], [-r, r]].map(Vec2::from);
            let mut e: Vec<_> = prism_edges(&base, &[0.0; 4], &[h; 4])
                .into_iter()
                .map(|e| e.map(|p| m.transform_point3(p)))
                .collect();
            // An arrow towards its front, -Z.
            let tip = local(0.0, h * 0.5, -1.0);
            e.push([local(0.0, h * 0.5, 0.0), tip]);
            e.push([tip, local(0.2, h * 0.5, -0.7)]);
            e.push([tip, local(-0.2, h * 0.5, -0.7)]);
            e
        }
        Key::Entity(id) => {
            let i = map::entity(s, id);
            let zone = i.and_then(|i| i.zone.as_ref().map(|z| (i, z)));
            match (&model, zone) {
                (Some(model), _) => {
                    let hidden = model.hidden.iter().map(|h| &h.0);
                    let hidden = hidden.filter(|_| model.edges.is_empty());
                    model
                        .edges
                        .iter()
                        .chain(hidden)
                        .map(|e| e.map(|p| m.transform_point3(p)))
                        .collect()
                }
                (None, Some((i, z))) => {
                    let base = map::zone_base(i);
                    let n = base.len();
                    let h = |y: f64| vec![p.y + y as f32; n];
                    prism_edges(&base, &h(z.bottom), &h(z.top))
                }
                (None, None) => cube(p, POINT),
            }
        }
    };
    let (min, max) = match &model {
        Some(x) => bounds(m, x.min, x.max),
        None => {
            let all = || edges.iter().flatten().copied();
            (all().reduce(Vec3::min).unwrap_or(p), all().reduce(Vec3::max).unwrap_or(p))
        }
    };
    Item { key, m, model, edges, min, max }
}

impl MapState {
    fn find(&self, key: &Key) -> Option<&Item> {
        self.items.iter().find(|i| i.key == *key)
    }

    fn selected(&self) -> impl Iterator<Item = &Item> {
        self.selection.iter().filter_map(|k| self.find(k))
    }

    /// The box around the selection.
    fn selection_box(&self) -> Option<(Vec3, Vec3)> {
        self.selected().map(|i| (i.min, i.max)).reduce(|a, b| (a.0.min(b.0), a.1.max(b.1)))
    }

    /// The point the selection turns around.
    fn pivot(&self) -> Vec3 {
        match &self.selection[..] {
            [k] => self.find(k).map_or(Vec3::ZERO, |i| i.m.transform_point3(Vec3::ZERO)),
            _ => self.selection_box().map_or(Vec3::ZERO, |(a, b)| (a + b) * 0.5),
        }
    }

    /// Where a ray meets the terrain: the chunks it goes through, nearest first, until a hit is
    /// nearer than the next chunk.
    pub(super) fn ground_hit(&self, r: &Ray) -> Option<f32> {
        let mut near: Vec<(f32, &Ground)> = (self.ground.iter())
            .filter(|g| g.min.cmple(g.max).all())
            .filter_map(|g| Some((r.aabb(g.min, g.max)?, g)))
            .collect();
        near.sort_by(|a, b| a.0.total_cmp(&b.0));
        let mut best: Option<f32> = None;
        for (enter, g) in near {
            if best.is_some_and(|b| b < enter) {
                break;
            }
            if let Some(d) = r.triangles(&g.tris) {
                best = Some(best.map_or(d, |b| b.min(d)));
            }
        }
        best
    }

    /// What a ray meets first: the key, none for the ground, and where.
    fn hit(&self, r: &Ray) -> Option<(Option<Key>, Vec3)> {
        let mut best: Option<(f32, Option<Key>)> = self.ground_hit(r).map(|d| (d, None));
        let mut see = |d: f32, k: &Key| {
            if best.as_ref().is_none_or(|b| d < b.0) {
                best = Some((d, Some(k.clone())));
            }
        };
        for i in &self.items {
            if r.aabb(i.min, i.max).is_none() {
                continue;
            }
            match &i.model {
                Some(m) => {
                    if let Some(d) = r.local(i.m).triangles(&m.tris) {
                        see(d, &i.key);
                    }
                }
                // Zones and points are seen through: only their box counts, and only when
                // it is entered from outside.
                None => {
                    if let Some(d) = r.aabb(i.min, i.max).filter(|&d| d > 0.0) {
                        see(d, &i.key);
                    }
                }
            }
        }
        best.map(|(d, k)| (k, r.at(d)))
    }

    /// The smallest thing under a point of a 2D view.
    fn pick_2d(&self, p: &PaneInput) -> Option<Key> {
        let (u, v) = p.kind.axes();
        let at = p.plane();
        let grab = GRAB / p.ortho.zoom;
        let area = |i: &Item| {
            let (a, b) = rect(i.min, i.max, u, v);
            let inside = at.cmpge(a - grab).all() && at.cmple(b + grab).all();
            inside.then(|| (b - a).max(Vec2::splat(grab)).element_product())
        };
        let found = self.items.iter().filter_map(|i| Some((area(i)?, &i.key)));
        found.min_by(|a, b| a.0.total_cmp(&b.0)).map(|f| f.1.clone())
    }

    pub fn select(&mut self, key: Option<Key>, add: bool) {
        if !add {
            self.selection.clear();
            self.rotating = false;
        }
        if let Some(k) = key {
            match self.selection.iter().position(|s| *s == k) {
                Some(i) => drop(self.selection.remove(i)),
                None => self.selection.push(k),
            }
        }
    }
}

/// The projection of a box in a 2D view.
pub(super) fn rect(min: Vec3, max: Vec3, u: Vec3, v: Vec3) -> (Vec2, Vec2) {
    let (a, b) = (Vec2::new(min.dot(u), min.dot(v)), Vec2::new(max.dot(u), max.dot(v)));
    (a.min(b), a.max(b))
}

/// A rectangle of a 2D view, as lines.
pub(super) fn outline(out: &mut Lines, kind: Kind, a: Vec2, b: Vec2, color: [f32; 3]) {
    let (u, v) = kind.axes();
    let p = |x: f32, y: f32| u * x + v * y;
    let c = [p(a.x, a.y), p(b.x, a.y), p(b.x, b.y), p(a.x, b.y)];
    (0..4).for_each(|i| line(out, c[i], c[(i + 1) % 4], color));
}

/// The key axis of a 2D view's depth.
pub(super) fn depth(kind: Kind) -> Vec3 {
    let (u, v) = kind.axes();
    u.cross(v).abs()
}

impl Editor {
    pub(super) fn scene(&self, id: usize) -> Option<Scene> {
        match &*self.docs.get(id)?.history.now {
            Content::Scene(s) => Some(s.clone()),
            _ => None,
        }
    }

    pub(super) fn edit_scene<T>(
        &mut self,
        id: usize,
        f: impl FnOnce(&mut Scene) -> T,
    ) -> Option<T> {
        let mut out = None;
        self.docs.get_mut(id)?.history.edit(|c| {
            if let Content::Scene(s) = c {
                out = Some(f(s));
                shapes::prune(s);
            }
        });
        out
    }

    /// Reads the objects that changed. Returns a number that changes with them.
    pub(super) fn refresh_models(&mut self) -> Vec<usize> {
        let Some(p) = &self.project else { return Vec::new() };
        let mut stamp = vec![p.revision as usize];
        let objects = self.docs.list.iter().filter_map(|d| match &*d.history.now {
            Content::Object(o) => Some((d, o)),
            _ => None,
        });
        let open: HashMap<String, (usize, &Object)> = objects
            .map(|(d, o)| {
                let name = d.title.trim_end_matches(".object").to_string();
                (name, (Arc::as_ptr(&d.history.now) as *const u8 as usize, o))
            })
            .collect();
        let mut names: Vec<&String> = open.keys().collect();
        names.sort();
        stamp.extend(names.iter().map(|n| open[*n].0));
        let materials = self.docs.list.iter().find(|d| d.path == p.path);
        stamp.extend(materials.map(|d| Arc::as_ptr(&d.history.now) as *const u8 as usize));
        if self.models_stamp == stamp {
            return stamp;
        }
        let objects = p.assets.iter().filter(|a| a.kind == crate::doc::project::AssetKind::Object);
        for a in objects {
            // The address of an open document is even, and a revision is made odd.
            let from = open.get(&a.name).map_or(p.revision as usize * 2 + 1, |o| o.0);
            if self.models.get(&a.name).is_some_and(|m| m.0 == from) {
                continue;
            }
            let model = match open.get(&a.name) {
                Some((_, o)) => Some(Model::new(o)),
                None => Object::read(&p.file(a)).ok().map(|o| Model::new(&o)),
            };
            self.models.insert(a.name.clone(), (from, model.map(Arc::new)));
        }
        self.models_stamp = stamp.clone();
        stamp
    }

    pub(super) fn model(&self, name: &str) -> Option<Arc<Model>> {
        let model = self.models.get(name).and_then(|m| m.1.clone());
        model.or_else(|| self.block_models.get(name).map(|b| b.1.clone()))
    }

    /// Makes the models of the blocks that changed.
    fn refresh_blocks(&mut self, s: &Scene) {
        for (name, o) in &s.blocks {
            if self.block_models.get(name).is_none_or(|b| !Arc::ptr_eq(&b.0, o)) {
                let model = Arc::new(Model::new(o));
                self.block_models.insert(name.clone(), (o.clone(), model));
            }
        }
    }

    /// The blocks and the zones of a scene; none for another document.
    pub(super) fn shapes(&self, id: usize) -> Option<Arc<Shapes>> {
        let now = &self.docs.get(id)?.history.now;
        let Content::Scene(s) = &**now else { return None };
        let known = self.shapes_of.get(&id);
        Some(match known.filter(|k| Arc::ptr_eq(&k.0, now)) {
            Some(k) => k.2.clone(),
            None => Arc::new(Shapes::new(s, known.map_or(&[], |k| &k.1))),
        })
    }

    fn refresh_shapes(&mut self, id: usize, hidden: &[Option<String>]) -> Option<Arc<Shapes>> {
        let now = self.docs.get(id)?.history.now.clone();
        let Content::Scene(s) = &*now else { return None };
        let known = self.shapes_of.get(&id);
        if let Some(k) = known.filter(|k| Arc::ptr_eq(&k.0, &now) && k.1 == hidden) {
            return Some(k.2.clone());
        }
        let new = Arc::new(Shapes::new(s, hidden));
        self.shapes_of.insert(id, (now.clone(), hidden.to_vec(), new.clone()));
        Some(new)
    }

    /// The state the tools of objects have on a scene, made to fit what it is now.
    fn tool_state(&mut self, id: usize, s: &Scene, state: &mut MapState) -> ObjState {
        let mut t = self.objects.remove(&id).unwrap_or_default();
        if let Some(list) = t.select.take() {
            state.selection = list.into_iter().filter(|k| map::exists(s, k)).collect();
            state.rotating = false;
        }
        (t.scene, t.group) = (true, state.group.clone());
        let Some(all) = self.refresh_shapes(id, &state.hidden) else { return t };
        if t.owners != all.owners {
            t.owners = all.owners.clone();
            t.faces.clear();
            t.verts.clear();
        }
        t.selection = all.parts(&state.selection);
        t.keep_existing(&all.object);
        if self.tool != Tool::Texture {
            t.faces.clear();
        } else if t.tris_of.as_ref().is_none_or(|o| !Arc::ptr_eq(o, &all)) {
            let seen = |f: &Face| all.owner(part_of(*f)).is_some_and(|o| !o.zone);
            let tris = triangles(&all.object).into_iter().map(|(f, t, _)| (f, t));
            t.tris = tris.filter(|x| seen(&x.0)).collect();
            t.tris_of = Some(all.clone());
        }
        if self.tool != Tool::Vertex {
            t.verts.clear();
        }
        t
    }

    /// Merges the selected blocks into one object.
    pub(super) fn group_blocks(&mut self, id: usize) {
        let Some(mut s) = self.scene(id) else { return };
        let list = self.maps.get(&id).map(|m| m.selection.clone()).unwrap_or_default();
        let r = shapes::group(&mut s, &list);
        if let Some(new) = self.report(r) {
            self.edit_scene(id, |x| *x = s);
            self.maps.entry(id).or_default().selection = vec![Key::Entity(new)];
        }
    }

    /// Builds the layers again when something they show changed.
    fn refresh_layers(&mut self, id: usize) {
        let stamp = self.refresh_models();
        let Some(d) = self.docs.get(id) else { return };
        let content = d.history.now.clone();
        let mut state = self.maps.remove(&id).unwrap_or_default();
        let same = state.shown.as_ref().is_some_and(|c| Arc::ptr_eq(c, &content));
        if !same
            || state.stamp != stamp
            || state.shown_hidden != state.hidden
            || state.shown_collisions != self.show_collisions
        {
            state.stamp = stamp;
            state.shown = Some(content.clone());
            state.shown_hidden = state.hidden.clone();
            state.shown_collisions = self.show_collisions;
            if let Content::Scene(s) = &*content {
                self.refresh_blocks(s);
            }
            self.build_layers(id, &mut state, &content);
        }
        self.maps.insert(id, state);
    }

    /// The light of a scene; an object is shown in the one of the start scene.
    fn sun(&self, id: usize) -> Sun {
        if let Some(s) = self.scene(id) {
            return s.file.environment.sun;
        }
        let start = self.settings_file().map(|f| f.start).unwrap_or_default();
        let asset = Asset { kind: AssetKind::Scene, name: start };
        let file = self.project.as_ref().and_then(|p| SceneFile::read(&p.file(&asset)).ok());
        file.map(|f| f.environment.sun).unwrap_or_default()
    }

    /// What drawing needs to know of the project, in a document.
    pub(super) fn look(&self, id: usize) -> Option<Look<'_>> {
        let p = self.project.as_ref()?;
        let sun = self.sun(id);
        Some(Look {
            materials: self.materials().into_iter().collect(),
            images: p.images.iter().map(|(n, i)| (n.as_str(), i)).collect(),
            to_sun: -map::vec3(sun.direction).normalize_or_zero(),
            ambient: sun.ambient as f32,
        })
    }

    /// Builds again the chunks of the terrain that changed, the brush included.
    fn refresh_ground(&mut self, id: usize, s: &Scene) {
        let Some(mut state) = self.maps.remove(&id) else { return };
        let (grids, names) = match &state.work {
            Some(w) => (w.grids().clone(), w.materials(s)),
            None => (s.grids.clone(), s.file.terrain.materials.clone()),
        };
        let size = s.file.size;
        let origin = map::origin(s);
        let [cw, ch] = chunks(size);
        let old = state.ground_of.take();
        let kept = old.filter(|(g, n, stamp)| {
            // Names are only added at the end: the ones before keep their meaning.
            let same = names.starts_with(n) && *stamp == state.stamp;
            same && g.ground.len() == grids.ground.len()
                && state.ground.len() == cw * ch
                && state.ground_size == size
                && state.ground_origin == origin
        });
        let unchanged = kept.as_ref().is_some_and(|k| Arc::ptr_eq(&k.0, &grids));
        if !unchanged && let Some(look) = self.look(id) {
            let bw = cw.div_ceil(BLOCK_CHUNKS);
            let block_of = |c: usize| (c / cw / BLOCK_CHUNKS) * bw + (c % cw) / BLOCK_CHUNKS;
            let mut blocks = std::mem::take(&mut state.blocks);
            let count = bw * ch.div_ceil(BLOCK_CHUNKS);
            let mut dirty = vec![kept.is_none() || blocks.len() != count; count];
            let mut ground = std::mem::take(&mut state.ground).into_iter();
            let mut all = Vec::with_capacity(cw * ch);
            for c in 0..cw * ch {
                let old = ground.next();
                let keep = kept.as_ref().is_some_and(|k| same_chunk(&k.0, &grids, size, c));
                all.push(match old {
                    Some(g) if keep => g,
                    _ => {
                        dirty[block_of(c)] = true;
                        Ground::new(&grids, size, c, origin)
                    }
                });
            }
            state.ground = all;
            blocks.resize_with(count, GroundBlock::default);
            for (b, block) in blocks.iter_mut().enumerate().filter(|(b, _)| dirty[*b]) {
                let (x0, z0) = (b % bw * BLOCK_CHUNKS, b / bw * BLOCK_CHUNKS);
                let mut layer = Layer::new();
                let (mut min, mut max) = (Vec3::MAX, Vec3::MIN);
                for z in z0..(z0 + BLOCK_CHUNKS).min(ch) {
                    for g in &state.ground[z * cw + x0..z * cw + (x0 + BLOCK_CHUNKS).min(cw)] {
                        look.add(&mut layer, &g.tris, &names, Mat4::IDENTITY);
                        g.edges.iter().for_each(|e| line(&mut layer.edges, e[0], e[1], GROUND));
                        (min, max) = (min.min(g.min), max.max(g.max));
                    }
                }
                *block = GroundBlock { layer: Arc::new(layer), min, max };
            }
            state.blocks = blocks;
        }
        state.ground_of = Some((grids, names, state.stamp.clone()));
        state.ground_size = size;
        state.ground_origin = origin;
        self.maps.insert(id, state);
    }

    fn build_layers(&self, id: usize, state: &mut MapState, content: &Content) {
        let Some(look) = self.look(id) else { return };
        let mut layer = Layer::new();
        if let Content::Scene(s) = content {
            let shown = |k: &Key| !state.hidden.contains(&map::group_of(s, k));
            let keys = map::keys(s).into_iter().filter(shown);
            state.items = keys
                .map(|k| {
                    let object = match &k {
                        Key::Entity(id) => map::entity(s, id).map(|i| i.object.clone()),
                        Key::Spawn(_) => None,
                    };
                    item(s, k, object.and_then(|o| self.model(&o)))
                })
                .collect();
            for i in &state.items {
                let e = match &i.key {
                    Key::Entity(id) => map::entity(s, id),
                    Key::Spawn(_) => None,
                };
                let color = match (&i.key, e) {
                    (Key::Spawn(_), _) => GREEN,
                    (_, Some(e)) if e.zone.is_some() => YELLOW,
                    (_, Some(e)) if e.is_static() => WHITE,
                    _ => MAGENTA,
                };
                i.edges.iter().for_each(|e| line(&mut layer.edges, e[0], e[1], color));
                if let Some(m) = i.model.as_ref().filter(|_| self.show_collisions) {
                    for (e, role) in &m.hidden {
                        let [a, b] = e.map(|p| i.m.transform_point3(p));
                        line(&mut layer.edges, a, b, role_color(*role));
                        line(&mut layer.marks, a, b, role_color(*role));
                    }
                }
                if let Some(m) = &i.model {
                    look.add(&mut layer, &m.tris, &m.materials, i.m);
                } else {
                    i.edges.iter().for_each(|e| line(&mut layer.marks, e[0], e[1], color));
                }
            }
        }
        state.layer = Arc::new(layer);
    }

    /// The document area of a scene or an object, after its views. Returns the status text.
    pub(super) fn map_tools(
        &mut self,
        ui: &Ui,
        id: usize,
        panes: &[PaneInput],
        first: usize,
        out: &mut Output,
    ) -> String {
        let Some(scene) = self.scene(id) else { return String::new() };
        self.refresh_layers(id);
        self.refresh_ground(id, &scene);
        let mut state = self.maps.remove(&id).unwrap_or_default();
        state.selection.retain(|k| map::exists(&scene, k));
        if !state.started {
            state.started = true;
            let first = scene.file.spawns.keys().next().cloned();
            if let (Some(n), Some(v)) = (first, self.views.iter_mut().find(|v| v.0 == id)) {
                v.1.look_at(map::position(&scene, &Key::Spawn(n)));
                out.animating = true;
            }
        }
        let mut tools = self.tool_state(id, &scene, &mut state);
        let stage = self.stage(ui, id);
        // Through the camera of the cutscene, what is clicked is what it sees.
        let mut panes = panes.to_vec();
        if let Some(eye) = stage.as_ref().and_then(|s| s.eye) {
            panes.iter_mut().for_each(|p| p.free = eye);
        }
        let panes = &panes[..];
        if self.dialog.is_none() {
            for p in panes {
                let cine = stage.is_some() && self.tool == Tool::Select;
                if cine && self.cine_drag(ui, id, &scene, p) {
                    continue;
                }
                self.pane_tool(ui, id, &scene, &mut state, &mut tools, p);
            }
            if self.tool == Tool::Traffic {
                let held = panes.iter().any(|p| p.held);
                self.traffic_keys(ui, id, &mut state, held);
            } else {
                self.map_keys(ui, id, &mut state, &mut tools, panes);
            }
        }
        // The tools may have changed the blocks.
        let shapes = self.shapes(id);
        let drawn = matches!(self.tool, Tool::Block | Tool::Clip | Tool::Vertex | Tool::Texture);
        if let Some(s) = &shapes {
            tools.keep_existing(&s.object);
        }
        // What the tools have just made.
        let now = self.scene(id).unwrap_or_else(|| scene.clone());
        if state.traffic.chosen.is_some_and(|p| !traffic::exists(&now.traffic, p)) {
            state.traffic.chosen = None;
        }
        let mut brush = self.brush_ring(&scene, &state, panes);
        let mut walk = None;
        if self.is_traffic_tool() {
            brush.extend(self.traffic_lines(&now, &state));
        }
        if self.tool == Tool::Walk {
            walk = Some(self.walk_layer(&now, &mut state));
        }
        if let Some(([x, z], _)) = self.look_at_cell.take_if(|c| c.1 == id)
            && let Some(v) = self.views.iter_mut().find(|v| v.0 == id)
        {
            let o = map::origin(&scene);
            let (x, z) = (x as f32 * 2.0 + 1.0 - o.x, z as f32 * 2.0 + 1.0 - o.y);
            v.1.look_at(Vec3::new(x, map::ground(&scene, x, z), z));
            out.animating = true;
        }
        let stretch = self.stretch(id, &state).is_some();
        let actors = stage.as_ref().map(|s| Arc::new(self.actors_layer(&scene, s)));
        out.animating |= self.cine_playing(id) && stage.is_some();
        let sky = parse_color(&scene.file.environment.sky).unwrap_or([0.5; 3]);
        for r in &mut out.views[first..] {
            r.floor = false;
            r.sky = sky;
            if let Some(s) = &stage {
                Self::cine_overlay(&scene, s, r.kind, r.ortho.zoom, &mut r.overlay);
                if let Some(eye) = s.eye {
                    r.free = eye;
                }
            }
            let far = self.draw_distance;
            let seen = state.blocks.iter().filter(|b| in_view(r, b.min, b.max, far));
            r.layers = seen.map(|b| b.layer.clone()).collect();
            r.layers.push(state.layer.clone());
            r.layers.extend(actors.clone());
            r.layers.extend(walk.clone());
            if self.tool == Tool::Displacement {
                let seen: Vec<&Ground> =
                    state.ground.iter().filter(|g| in_view(r, g.min, g.max, far)).collect();
                for e in seen.into_iter().flat_map(|g| &g.steep) {
                    line(&mut r.overlay, e[0], e[1], STEEP);
                }
            }
            r.overlay.extend(brush.iter().copied());
            overlay(
                &state,
                self.tool,
                stretch,
                r.kind,
                r.ortho.zoom,
                r.slot,
                panes,
                &mut r.overlay,
            );
            if let Some(s) = shapes.as_ref().filter(|_| drawn) {
                let (kind, zoom, slot) = (r.kind, r.ortho.zoom, r.slot);
                self.object_overlay(&s.object, &tools, kind, zoom, slot, panes, &mut r.overlay);
            }
        }
        out.animating |= state.work.is_some();
        let mut status = self.status(panes, Some(&state));
        if let Some((a, b)) = tools.block {
            let d = b - a;
            status = format!("Block {:.2} x {:.2} x {:.2} m    {status}", d.x, d.y, d.z);
        }
        out.animating |= tools.select.is_some();
        self.objects.insert(id, tools);
        self.maps.insert(id, state);
        status
    }

    fn status(&self, panes: &[PaneInput], state: Option<&MapState>) -> String {
        let over = panes.iter().find(|p| p.hovered && p.kind != Kind::Camera);
        let at = over.map(|p| snap(p.plane(), self.grid));
        let at = at.map_or(String::new(), |p| format!("{:.2}  {:.2}    ", p.x, p.y));
        let selection = match state.map(|s| &s.selection[..]) {
            None | Some([]) => String::new(),
            Some([Key::Entity(id)]) => format!("{id}    "),
            Some([Key::Spawn(n)]) => format!("info_spawn {n}    "),
            Some(list) => format!("{} selected    ", list.len()),
        };
        let size = state.and_then(MapState::selection_box).map_or(String::new(), |(a, b)| {
            let d = b - a;
            format!("{:.2} x {:.2} x {:.2} m    ", d.x, d.y, d.z)
        });
        format!("{selection}{size}{at}Grid: {} m", self.grid)
    }

    fn pane_tool(
        &mut self,
        ui: &Ui,
        id: usize,
        s: &Scene,
        state: &mut MapState,
        tools: &mut ObjState,
        p: &PaneInput,
    ) {
        if p.over && self.dragged.is_some() && ui.is_mouse_released(imgui::MouseButton::Left) {
            if let Some(object) = self.dragged.take() {
                self.place_at(id, s, state, p, PROP_STATIC, &object);
            }
            return;
        }
        match self.tool {
            Tool::Select => self.select_tool(ui, id, s, state, p),
            Tool::Magnify => self.magnify(ui, id, p),
            Tool::Camera => self.camera_tool(id, &mut state.camera_slot, p),
            Tool::Block if p.kind != Kind::Camera => {
                self.block_tool(ui, tools, p);
                self.stand_block(id, s, tools, p);
            }
            Tool::Clip if p.kind != Kind::Camera => self.clip_tool(tools, p),
            Tool::Vertex if p.kind != Kind::Camera => {
                if let Some(all) = self.shapes(id) {
                    tools.keep_existing(&all.object);
                    self.vertex_tool(ui, id, &all.object, tools, p);
                }
            }
            Tool::Block | Tool::Clip | Tool::Vertex => {}
            Tool::Texture if p.pressed => self.texture_tool(ui, id, s, state, tools, p),
            Tool::Displacement | Tool::Texture | Tool::Walk => {
                self.brush_tool(ui, id, s, state, p);
            }
            Tool::Traffic => self.traffic_tool(id, s, state, p),
            Tool::Entity => {
                if p.pressed {
                    let class = self.placing.clone();
                    self.place_at(id, s, state, p, &class, "");
                }
            }
        }
    }

    /// A press of the texture tool: a block's face, else the ground.
    fn texture_tool(
        &mut self,
        ui: &Ui,
        id: usize,
        s: &Scene,
        state: &mut MapState,
        tools: &mut ObjState,
        p: &PaneInput,
    ) {
        let ray = p.ray();
        // From the side the terrain and the objects hide nothing: only lines are seen.
        let side = !matches!(p.kind, Kind::Camera | Kind::Top);
        let ground = state.ground_hit(&ray).filter(|_| !side).unwrap_or(f32::MAX);
        let object = state.items.iter().filter_map(|i| {
            let Key::Entity(e) = &i.key else { return None };
            let name = map::entity(s, e)?.object.clone();
            if side || s.blocks.iter().any(|b| b.0 == name) {
                return None;
            }
            Some((ray.local(i.m).triangles(&i.model.as_ref()?.tris)?, name))
        });
        let object = object.min_by(|a, b| a.0.total_cmp(&b.0));
        let before = ground.min(object.as_ref().map_or(f32::MAX, |o| o.0));
        self.texture_hint = None;
        match self.nearest_face(tools, p).filter(|f| f.0 <= before) {
            Some((_, f)) if !self.select_faces && !ui.io().key_alt => self.paint_face(id, f),
            Some(_) => self.face_tool(ui, id, tools, p),
            None => {
                tools.faces.clear();
                match object.filter(|o| o.0 < ground) {
                    // It is not edited in the map: the window says where it is.
                    Some((_, name)) => self.texture_hint = Some(name),
                    None if self.select_faces => {}
                    None => self.brush_tool(ui, id, s, state, p),
                }
            }
        }
    }

    /// Gives a face of a block the current material, or the whole block.
    fn paint_face(&mut self, id: usize, f: Face) {
        let Some(all) = self.shapes(id) else { return };
        let owner = all.owner(part_of(f));
        let list: Vec<Face> = if self.whole_block {
            let mine = |p: &ops::Part| all.owner(*p) == owner;
            let faces = |p: ops::Part| match p {
                ops::Part::Mesh(i) => {
                    let n = all.object.meshes[i].faces.len();
                    (0..n).map(|k| Face::Mesh(i, k)).collect()
                }
                ops::Part::Volume(_) => Vec::new(),
            };
            ops::parts(&all.object).into_iter().filter(mine).flat_map(faces).collect()
        } else {
            vec![f]
        };
        let m = self.some_material();
        // The window shows what was used, even when none was chosen.
        self.material.clone_from(&m);
        if list.iter().all(|f| ops::material(&all.object, *f).as_ref() == Some(&m)) {
            return;
        }
        self.edit_object(id, |o| {
            list.iter().for_each(|f| ops::set_material(o, *f, &m));
            Ok(())
        });
    }

    /// Puts a block that is being drawn on the ground, or at the depth of the selected
    /// blocks, else where the view is.
    fn stand_block(&mut self, id: usize, s: &Scene, tools: &mut ObjState, p: &PaneInput) {
        if !tools.drawing(p.slot) {
            return;
        }
        let selected = self.shapes(id).and_then(|s| ops::bounds(&s.object, &tools.selection));
        let Some((a, b)) = &mut tools.block else { return };
        let size = *b - *a;
        if p.kind == Kind::Top {
            a.y = f64::from(map::ground(s, a.x as f32, a.z as f32));
            b.y = a.y + size.y;
        } else {
            let k = depth(p.kind).as_dvec3();
            let middle = (p.ortho.center * depth(p.kind)).element_sum();
            let low = middle - size.dot(k) as f32 * 0.5;
            let low = f64::from(snap(Vec2::splat(low), self.grid).x);
            let range = selected.unwrap_or((DVec3::splat(low), DVec3::splat(low) + size));
            *a = *a * (DVec3::ONE - k) + range.0 * k;
            *b = *b * (DVec3::ONE - k) + range.1 * k;
        }
    }

    pub(super) fn magnify(&mut self, ui: &Ui, id: usize, p: &PaneInput) {
        if p.pressed && p.kind != Kind::Camera {
            let factor = if ui.io().key_alt { 0.5 } else { 2.0 };
            if let Some(v) = self.views.iter_mut().find(|v| v.0 == id) {
                v.1.ortho_mut(p.slot).zoom_at(p.kind, p.size, p.mouse, factor);
            }
        }
    }

    /// Pressing puts the free camera there; dragging turns it. `slot` is the view it started in.
    pub(super) fn camera_tool(&mut self, id: usize, slot: &mut Option<usize>, p: &PaneInput) {
        if p.kind == Kind::Camera {
            return;
        }
        let (u, v) = p.kind.axes();
        let at = p.plane();
        let Some(views) = self.views.iter_mut().find(|v| v.0 == id) else { return };
        let free = views.1.free_mut();
        if p.pressed {
            let keep = free.pos * depth(p.kind);
            free.pos = u * at.x + v * at.y + keep;
            *slot = Some(p.slot);
        }
        if *slot == Some(p.slot) && p.held {
            let d = u * (at.x - free.pos.dot(u)) + v * (at.y - free.pos.dot(v));
            if d.length() * p.ortho.zoom > DRAG_START {
                if p.kind == Kind::Top {
                    free.yaw = (-d.x).atan2(-d.z);
                } else {
                    let flat = Vec2::new(d.x, d.z).length();
                    free.pitch = d.y.atan2(flat.max(1e-3)).clamp(-1.5, 1.5);
                }
            }
        }
        if *slot == Some(p.slot) && p.released {
            *slot = None;
        }
    }

    fn select_tool(&mut self, ui: &Ui, id: usize, s: &Scene, state: &mut MapState, p: &PaneInput) {
        let io = ui.io();
        let add = if cfg!(target_os = "macos") { io.key_super } else { io.key_ctrl };
        if p.kind == Kind::Camera {
            if p.pressed {
                let ray = Ray::through(p.free.matrix(p.size), p.size, p.mouse);
                let hit = state.hit(&ray).and_then(|h| h.0);
                if !(p.double && hit.is_some() && state.selection.contains(hit.as_ref().unwrap())) {
                    state.select(hit, add);
                }
            }
            if p.double && !state.selection.is_empty() {
                self.open_properties(id, s, state);
            }
            return;
        }
        let (u, v) = p.kind.axes();
        let at = p.plane();
        let in_selection = || {
            let (a, b) = state.selection_box().map(|(a, b)| rect(a, b, u, v))?;
            let grab = GRAB / p.ortho.zoom;
            (at.cmpge(a - grab).all() && at.cmple(b + grab).all()).then_some((a, b))
        };
        let stretch = self.stretch(id, state);
        let handle = stretch.and_then(|(a, b)| {
            let (a, b) = rect(a.as_vec3(), b.as_vec3(), u, v);
            side(a, b, at, p.ortho.zoom)
        });
        if p.hovered && self.on_handle(state, p) {
            ui.set_mouse_cursor(Some(MouseCursor::Hand));
        } else if let Some(h) = handle.filter(|_| p.hovered) {
            ui.set_mouse_cursor(Some(resize_cursor(h)));
        } else if p.hovered && in_selection().is_some() {
            ui.set_mouse_cursor(Some(MouseCursor::ResizeAll));
        }
        if p.double && state.pick_2d(p).is_some_and(|k| state.selection.contains(&k)) {
            state.drag = None;
            self.open_properties(id, s, state);
            return;
        }
        if p.pressed {
            let what = match (self.on_handle(state, p), handle, stretch) {
                (true, ..) => What::Rotate { angle: 0.0 },
                (_, Some(side), Some(from)) => What::Resize { side, from, to: from },
                _ => What::Press,
            };
            let moving = what != What::Press;
            state.drag = Some(Drag { slot: p.slot, mouse: p.mouse, from: at, moving, what });
        }
        let Some(mut d) = state.drag.take() else { return };
        if d.slot != p.slot {
            state.drag = Some(d);
            return;
        }
        if p.held && !d.moving && (p.mouse - d.mouse).length() > DRAG_START {
            d.moving = true;
            // Dragging starts on the selection, or on what it would select.
            let grab = GRAB / p.ortho.zoom;
            let on_selection = state.selection_box().is_some_and(|(a, b)| {
                let (a, b) = rect(a, b, u, v);
                d.from.cmpge(a - grab).all() && d.from.cmple(b + grab).all()
            });
            d.what = if on_selection {
                What::Move { d: Vec3::ZERO, copy: io.key_shift }
            } else {
                What::Marquee
            };
        }
        match &mut d.what {
            What::Move { d: delta, .. } if p.held => {
                // The first selected thing lands on the grid: the corner of a block or a zone,
                // the origin of anything else.
                let shapes = self.shapes(id);
                let first = state.selected().next().map(|i| {
                    let shape = shapes.as_ref().is_some_and(|s| s.has(&i.key));
                    if shape { i.min } else { i.m.transform_point3(Vec3::ZERO) }
                });
                let o = first.unwrap_or_default();
                let o = Vec2::new(o.dot(u), o.dot(v));
                let to = snap(o + at - d.from, self.grid) - o;
                *delta = u * to.x + v * to.y;
            }
            What::Resize { side, from, to } if p.held => {
                *to = dragged_box(*from, *side, snap(at, self.grid), u, v, self.grid);
            }
            What::Rotate { angle } if p.held => {
                let c = state.pivot();
                let c = Vec2::new(c.dot(u), c.dot(v));
                let a = (at - c).to_angle() - (d.from - c).to_angle();
                *angle = (a.to_degrees() / ANGLE_STEP).round() * ANGLE_STEP;
            }
            _ => {}
        }
        if p.held || !p.released {
            state.drag = Some(d);
            return;
        }
        let list = state.selection.clone();
        match d.what {
            What::Press => {
                let hit = state.pick_2d(p);
                let again = state.selection.len() == 1 && hit.as_ref() == state.selection.first();
                if again && !add {
                    // A second click changes what the handles do, as in Hammer.
                    state.rotating = !state.rotating;
                } else {
                    state.select(hit, add);
                }
            }
            What::Marquee => {
                let (a, b) = (d.from.min(at), d.from.max(at));
                if !add {
                    state.selection.clear();
                }
                let inside = state.items.iter().filter(|i| {
                    let (lo, hi) = rect(i.min, i.max, u, v);
                    lo.cmpge(a).all() && hi.cmple(b).all()
                });
                let new: Vec<Key> = inside
                    .map(|i| i.key.clone())
                    .filter(|k| !state.selection.contains(k))
                    .collect();
                state.selection.extend(new);
            }
            What::Resize { from, to, .. } if from != to => {
                if let Some(parts) = self.shapes(id).map(|s| s.parts(&list)) {
                    self.edit_object(id, |o| {
                        ops::resize(o, &parts, from, to);
                        Ok(())
                    });
                }
            }
            What::Move { d, copy } if d != Vec3::ZERO => {
                if copy {
                    let clip = map::copy(s, &list);
                    if let Some(new) = self.edit_scene(id, |s| map::paste(s, &clip, d)) {
                        state.selection = new;
                    }
                } else {
                    self.edit_scene(id, |s| map::translate(s, &list, d));
                }
            }
            What::Rotate { angle } if angle != 0.0 => {
                let pivot = state.pivot();
                let angle = f64::from(angle);
                let one = list.first().cloned().filter(|_| list.len() == 1);
                let tilts = one
                    .as_ref()
                    .and_then(|k| state.find(k))
                    .is_some_and(|i| i.model.as_ref().is_some_and(|m| !m.upright));
                match (p.kind, one) {
                    (Kind::Top, _) => {
                        self.edit_scene(id, |s| map::rotate(s, &list, pivot, angle));
                    }
                    // Seen from the west a counter-clockwise turn is around -X, from the east
                    // around +X, from the south around +Z.
                    (Kind::Left, Some(k)) if tilts => {
                        self.edit_scene(id, |s| map::tilt(s, &k, -angle, 0.0));
                    }
                    (Kind::Right, Some(k)) if tilts => {
                        self.edit_scene(id, |s| map::tilt(s, &k, angle, 0.0));
                    }
                    (Kind::Front, Some(k)) if tilts => {
                        self.edit_scene(id, |s| map::tilt(s, &k, 0.0, angle));
                    }
                    _ => {}
                }
            }
            _ => {}
        }
    }

    /// The box the handles stretch: the selection has blocks and zones only.
    fn stretch(&self, id: usize, state: &MapState) -> Option<(DVec3, DVec3)> {
        let all = self.shapes(id)?;
        let can = !state.rotating && state.selection.iter().all(|k| all.has(k));
        ops::bounds(&all.object, &all.parts(&state.selection)).filter(|_| can)
    }

    /// The mouse is on a handle that rotates the selection.
    fn on_handle(&self, state: &MapState, p: &PaneInput) -> bool {
        let upright = || state.selected().any(|i| i.model.as_ref().is_none_or(|m| m.upright));
        let can = p.kind == Kind::Top || (state.selection.len() == 1 && !upright());
        if !state.rotating || !can {
            return false;
        }
        let (u, v) = p.kind.axes();
        let Some((a, b)) = state.selection_box().map(|(a, b)| rect(a, b, u, v)) else {
            return false;
        };
        let r = (GRAB + 4.0) / p.ortho.zoom;
        corners(a, b).into_iter().any(|c| (p.plane() - c).length() < r)
    }

    /// Whether what is placed with a class has an object: it must, it cannot, or it may.
    pub(super) fn object_use(&self, class: &str) -> ObjectUse {
        if class == INFO_SPAWN {
            return ObjectUse::Never;
        }
        let found = self.project.as_ref().and_then(|p| p.classes.find(class).ok());
        if class == PROP_STATIC || found.is_some_and(|c| c.1.object) {
            ObjectUse::Always
        } else {
            ObjectUse::Maybe
        }
    }

    /// The object of what is placed, until another one is chosen in the properties: the first
    /// of the project.
    fn default_object(&self) -> String {
        let mut all = self.project.iter().flat_map(|p| &p.assets);
        let first = all.find(|a| a.kind == crate::doc::project::AssetKind::Object);
        first.map(|a| a.name.clone()).unwrap_or_default()
    }

    /// Adds something of the class `class` where the mouse is. `object` is empty for none.
    #[allow(clippy::too_many_arguments)]
    fn place_at(
        &mut self,
        id: usize,
        s: &Scene,
        state: &mut MapState,
        p: &PaneInput,
        class: &str,
        object: &str,
    ) {
        let need = self.object_use(class);
        let default = self.default_object();
        let object = if object.is_empty() && need == ObjectUse::Always { &default } else { object };
        if need == ObjectUse::Always && object.is_empty() {
            self.dialog = Some(Dialog::Error("The project has no object yet".into()));
            return;
        }
        let at = if p.kind == Kind::Camera {
            let ray = Ray::through(p.free.matrix(p.size), p.size, p.mouse);
            let Some((_, at)) = state.hit(&ray) else { return };
            let flat = snap(Vec2::new(at.x, at.z), self.grid);
            Vec3::new(flat.x, at.y, flat.y)
        } else {
            let (u, v) = p.kind.axes();
            let c = snap(p.plane(), self.grid);
            let mut at = u * c.x + v * c.y + p.ortho.center * depth(p.kind);
            if p.kind == Kind::Top {
                at.y = map::ground(s, at.x, at.z);
            }
            at
        };
        let group = state.group.clone().filter(|g| s.groups.iter().any(|x| x.0 == *g));
        let found = self.project.as_ref().and_then(|p| p.classes.find(class).ok());
        let def = found.map(|c| c.1.clone()).unwrap_or_default();
        // A key without a default cannot be left out: the first value of an enum, else the
        // properties ask for it.
        let required: Vec<_> = def.keys.0.iter().filter(|k| k.1.default.is_none()).collect();
        let first = |ty: &str| {
            let list = self.project.as_ref()?.classes.enums.get(ty.strip_prefix("enum:")?)?;
            list.first().cloned()
        };
        let values: Vec<_> =
            required.iter().filter_map(|(n, k)| Some((n.clone(), first(&k.ty)?.into()))).collect();
        let ask = values.len() < required.len();
        let key = self.edit_scene(id, |s| {
            if class == INFO_SPAWN {
                let name = map::new_spawn_name(s);
                map::add_spawn(s, name.clone(), at);
                return Key::Spawn(name);
            }
            let object = if need == ObjectUse::Never { "" } else { object };
            let base = if class == PROP_STATIC { object } else { class };
            let mut i = map::new_instance(map::new_id(s, base), object, at);
            if class != PROP_STATIC {
                i.class = Some(class.into());
            }
            i.keys.extend(values);
            if def.zone && object.is_empty() {
                i.zone = Some(map::new_zone());
            }
            let key = Key::Entity(i.id.clone());
            map::add(s, group.as_deref(), i);
            key
        });
        state.selection = key.into_iter().collect();
        state.rotating = false;
        if ask && let Some(s) = self.scene(id) {
            self.open_properties(id, &s, state);
        }
    }

    pub(super) fn open_properties(&mut self, id: usize, s: &Scene, state: &MapState) {
        self.dialog = match state.selection.last() {
            Some(key) => self.form_of(id, s, key),
            None => Some(Dialog::Map(Box::new(super::properties::MapForm::new(id, s)))),
        };
    }

    /// The keys of the map editor.
    fn map_keys(
        &mut self,
        ui: &Ui,
        id: usize,
        state: &mut MapState,
        tools: &mut ObjState,
        panes: &[PaneInput],
    ) {
        if ui.io().want_text_input || self.panel_focused || self.active != Some(id) {
            return;
        }
        let list = state.selection.clone();
        if ui.is_key_pressed(K::Escape) {
            let busy = state.drag.take().is_some() || tools.cancel();
            let picked = !tools.faces.is_empty() || !tools.verts.is_empty();
            tools.faces.clear();
            tools.verts.clear();
            if !busy && !picked {
                state.select(None, false);
            }
        }
        let enter =
            ui.is_key_pressed_no_repeat(K::Enter) && !ui.io().key_super && !ui.io().key_ctrl;
        match self.tool {
            Tool::Block if enter => self.create_block(id, tools),
            Tool::Clip if enter => self.apply_cut(id, tools),
            _ => {}
        }
        let delete = ui.is_key_pressed(K::Delete) || ui.is_key_pressed(K::Backspace);
        if !tools.faces.is_empty() && delete {
            let faces = std::mem::take(&mut tools.faces);
            self.edit_object(id, |o| {
                ops::delete_faces(o, &faces);
                Ok(())
            });
            return;
        }
        let over = panes.iter().find(|p| p.hovered && p.kind != Kind::Camera);
        if !tools.verts.is_empty() {
            let Some((u, v)) = over.map(|p| p.kind.axes()) else { return };
            let d = self.nudge(ui, u, v).as_dvec3();
            if d != DVec3::ZERO
                && let Some(all) = self.shapes(id)
            {
                let verts = tools.verts.clone();
                let at = |x: &ops::Vertex| (x.0, ops::points(&all.object, x.0)[x.1] + d);
                let moved: Vec<_> = verts.iter().map(at).collect();
                self.edit_object(id, |o| ops::move_vertices(o, &verts, d));
                if let Some(all) = self.shapes(id) {
                    tools.verts = find(&all.object, &moved);
                }
            }
            return;
        }
        if list.is_empty() {
            return;
        }
        if delete && self.tool != Tool::Vertex {
            self.edit_scene(id, |s| map::remove(s, &list));
            state.selection.clear();
        }
        if let Some((u, v)) = over.map(|p| p.kind.axes()) {
            let d = self.nudge(ui, u, v);
            if d != Vec3::ZERO {
                self.edit_scene(id, |s| map::translate(s, &list, d));
            }
        }
    }

    /// What the arrows move by, in a view.
    fn nudge(&self, ui: &Ui, u: Vec3, v: Vec3) -> Vec3 {
        let arrows = [(K::LeftArrow, -u), (K::RightArrow, u), (K::UpArrow, v), (K::DownArrow, -v)];
        let pressed = arrows.into_iter().filter(|a| ui.is_key_pressed(a.0));
        pressed.map(|a| a.1 * self.grid).sum()
    }

    pub(super) fn copy(&mut self, id: usize) {
        if self.is_panel(id) {
            return self.panel_copy(id);
        }
        self.object_copy(id);
        if let (Some(s), Some(m)) = (self.scene(id), self.maps.get(&id)) {
            let clip = map::copy(&s, &m.selection);
            if !clip.is_empty() {
                self.clip = clip;
            }
        }
    }

    /// Pastes one grid step aside, in any open scene.
    pub(super) fn paste(&mut self, id: usize) {
        if self.is_panel(id) {
            return self.panel_paste(id);
        }
        if self.object(id).is_some() {
            return self.object_paste(id);
        }
        let clip: Clip = self.clip.clone();
        if clip.is_empty() || self.scene(id).is_none() {
            return;
        }
        let d = Vec3::new(self.grid, 0.0, self.grid);
        if let Some(new) = self.edit_scene(id, |s| map::paste(s, &clip, d)) {
            self.maps.entry(id).or_default().selection = new;
        }
    }

    pub(super) fn cut(&mut self, id: usize) {
        self.copy(id);
        if self.is_panel(id) {
            return self.panel_delete(id);
        }
        let parts = self.objects.get_mut(&id).map(|s| std::mem::take(&mut s.selection));
        if let Some(list) = parts.filter(|l| !l.is_empty() && self.object(id).is_some()) {
            self.edit_object(id, |o| {
                crate::doc::object::remove(o, &list);
                Ok(())
            });
        }
        let list = self.maps.get(&id).map(|m| m.selection.clone()).unwrap_or_default();
        if !list.is_empty() {
            self.edit_scene(id, |s| map::remove(s, &list));
        }
    }
}

pub(super) fn corners(a: Vec2, b: Vec2) -> [Vec2; 4] {
    [a, Vec2::new(b.x, a.y), b, Vec2::new(a.x, b.y)]
}

/// The selection and what a drag would do, over a view.
#[allow(clippy::too_many_arguments)]
fn overlay(
    state: &MapState,
    tool: Tool,
    stretch: bool,
    kind: Kind,
    zoom: f32,
    slot: usize,
    panes: &[PaneInput],
    out: &mut Lines,
) {
    let m = match state.drag.as_ref() {
        Some(Drag { what: What::Move { d, .. }, .. }) => Mat4::from_translation(*d),
        Some(Drag { what: What::Rotate { angle }, slot, .. }) => {
            let view = panes.iter().find(|p| p.slot == *slot).map_or(Kind::Top, |p| p.kind);
            let (u, v) = view.axes();
            let q = Quat::from_axis_angle(u.cross(v), angle.to_radians());
            let p = state.pivot();
            Mat4::from_translation(p) * Mat4::from_quat(q) * Mat4::from_translation(-p)
        }
        Some(Drag { what: What::Resize { from, to, .. }, .. }) => {
            let (a, size) = (from.0.as_vec3(), (from.1 - from.0).as_vec3().max(Vec3::splat(1e-6)));
            let s = (to.1 - to.0).as_vec3() / size;
            Mat4::from_translation(to.0.as_vec3())
                * Mat4::from_scale(s)
                * Mat4::from_translation(-a)
        }
        _ => Mat4::IDENTITY,
    };
    for e in state.selected().flat_map(|i| &i.edges) {
        line(out, m.transform_point3(e[0]), m.transform_point3(e[1]), RED);
    }
    if kind == Kind::Camera {
        return;
    }
    let (u, v) = kind.axes();
    if let Some((a, b)) = state.selection_box() {
        let (a, b) = match state.drag.as_ref().map(|d| &d.what) {
            Some(What::Resize { to, .. }) => (to.0.as_vec3(), to.1.as_vec3()),
            _ => (a, b),
        };
        let d = match state.drag.as_ref().map(|d| &d.what) {
            Some(What::Move { d, .. }) => *d,
            _ => Vec3::ZERO,
        };
        let (a, b) = rect(a + d, b + d, u, v);
        let r = GRAB / zoom;
        let corners = corners(a, b).into_iter().filter(|_| tool == Tool::Select);
        let c = (a + b) * 0.5;
        let middles = [(c.x, a.y), (c.x, b.y), (a.x, c.y), (b.x, c.y)].map(Vec2::from);
        let middles = middles.into_iter().filter(|_| tool == Tool::Select && stretch);
        for c in corners.chain(middles) {
            if state.rotating && kind == Kind::Top {
                let p = |k: i32| {
                    let t = k as f32 / 8.0 * std::f32::consts::TAU;
                    c + Vec2::from_angle(t) * r
                };
                for k in 0..8 {
                    let (a, b) = (p(k), p(k + 1));
                    line(out, u * a.x + v * a.y, u * b.x + v * b.y, [1.0; 3]);
                }
            } else {
                outline(out, kind, c - r * 0.75, c + r * 0.75, [1.0; 3]);
            }
        }
        for d in [Vec2::ONE, Vec2::new(1.0, -1.0)] {
            let (a, b) = (c - d * r, c + d * r);
            line(out, u * a.x + v * a.y, u * b.x + v * b.y, RED);
        }
    }
    // The free camera, in the 2D views.
    if let Some(p) = panes.first() {
        let f = p.free;
        let tip = f.pos + f.forward() * 24.0 / zoom;
        line(out, f.pos, tip, [0.25, 0.8, 1.0]);
        let c = Vec2::new(f.pos.dot(u), f.pos.dot(v));
        outline(out, kind, c - 4.0 / zoom, c + 4.0 / zoom, [0.25, 0.8, 1.0]);
    }
    if let Some(d) = state.drag.as_ref().filter(|d| d.slot == slot && d.what == What::Marquee)
        && let Some(p) = panes.iter().find(|p| p.slot == slot)
    {
        outline(out, kind, d.from, p.plane(), [1.0, 1.0, 0.4]);
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::geom::camera::{FOV_Y, Free, Ortho};

    fn view(kind: Kind) -> Request {
        Request {
            slot: 0,
            texture: 0,
            pos: Vec2::ZERO,
            kind,
            size: Vec2::new(800.0, 600.0),
            scale: 1.0,
            // At the origin, 2 m up, looking north (-Z).
            free: Free { pos: Vec3::Y * 2.0, yaw: 0.0, pitch: 0.0, fov: FOV_Y },
            // 10 points a metre: 80 x 60 m around the origin.
            ortho: Ortho { center: Vec3::ZERO, zoom: 10.0 },
            grid: 1.0,
            sky: [0.0; 3],
            floor: false,
            layers: Vec::new(),
            overlay: Vec::new(),
        }
    }

    #[test]
    fn a_view_draws_only_the_terrain_it_can_see() {
        let block =
            |x: f32, z: f32| (Vec3::new(x - 4.0, 0.0, z - 4.0), Vec3::new(x + 4.0, 1.0, z + 4.0));
        let seen = |r: &Request, (a, b): (Vec3, Vec3), far: f32| in_view(r, a, b, far);
        let camera = view(Kind::Camera);
        assert!(seen(&camera, block(0.0, -50.0), 500.0), "ahead");
        assert!(!seen(&camera, block(0.0, 50.0), 500.0), "behind");
        assert!(!seen(&camera, block(0.0, -600.0), 500.0), "too far");
        assert!(!seen(&camera, block(500.0, -50.0), 5000.0), "far to the side");
        let top = view(Kind::Top);
        assert!(seen(&top, block(30.0, 20.0), 1.0), "the 2D views ignore the distance");
        assert!(!seen(&top, block(60.0, 0.0), 1.0), "out of the rectangle");
        assert!(!seen(&top, (Vec3::MAX, Vec3::MIN), 1.0), "an empty chunk");
    }
}
