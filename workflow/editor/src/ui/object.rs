//! The object editor: the selection of parts, and the tools block, clipping, vertex and texture.

use std::sync::Arc;

use glam::{DVec2, DVec3, Vec2, Vec3};
use imgui::{Key as K, MouseCursor, Ui};
use tinyengine_formats::object::Object;
use tinyengine_formats::volume::Role;

use super::dialogs::Dialog;
use super::map::{
    ANGLE_STEP, DRAG_START, GRAB, RED, Tool, WHITE, YELLOW, corners, depth, outline, rect,
};
use super::object_forms::{ObjectForm, PartForm};
use super::views::PaneInput;
use super::{Editor, Output};
use crate::doc::content::Content;
use crate::doc::map::Key;
use crate::doc::object::{self as ops, Face, Keep, Part, Vertex};
use crate::doc::shapes::{self, Owner};
use crate::geom::camera::Kind;
use crate::geom::grid::snap;
use crate::geom::mesh::Tri;
use crate::geom::pick::Ray;
use crate::view::{Layer, Lines, line};

pub const ORANGE: [f32; 3] = [1.0, 0.58, 0.1];
const PURPLE: [f32; 3] = [0.7, 0.5, 1.0];
const GREY: [f32; 3] = [0.6; 3];
const CYAN: [f32; 3] = [0.35, 0.85, 1.0];
/// What a block becomes, besides the roles of a volume.
pub const MESH: &str = "mesh";
pub const ROLES: [&str; 6] = [MESH, "collision", "zone", "solid", "detail", "occluder"];

pub fn role_color(r: Role) -> [f32; 3] {
    match r {
        Role::Solid => WHITE,
        Role::Detail => GREY,
        Role::Collision => ORANGE,
        Role::Zone => YELLOW,
        Role::Occluder => PURPLE,
    }
}

#[derive(Clone)]
struct Drag {
    slot: usize,
    mouse: Vec2,
    from: Vec2,
    moving: bool,
    what: What,
}

#[derive(Clone, PartialEq)]
enum What {
    Press,
    Move {
        d: DVec3,
        copy: bool,
    },
    /// Which sides of the box move, along the axes of the view.
    Resize {
        side: [i8; 2],
        to: (DVec3, DVec3),
    },
    Rotate {
        angle: f64,
    },
    Marquee,
    /// Drawing a block, or a line of cut.
    Draw,
    /// Moving the block that is drawn, and where it was.
    Slide {
        from: (DVec3, DVec3),
    },
    /// An end of the line of cut.
    End(usize),
    Vertices {
        d: DVec3,
    },
}

#[derive(Default)]
pub struct ObjState {
    pub selection: Vec<Part>,
    pub faces: Vec<Face>,
    pub verts: Vec<Vertex>,
    drag: Option<Drag>,
    rotating: bool,
    /// The box of the block that is not created yet.
    pub block: Option<(DVec3, DVec3)>,
    /// The line of cut, in a 2D view.
    pub line: Option<(Kind, [Vec2; 2])>,
    stamp: Vec<usize>,
    shown: Option<Arc<Content>>,
    shown_flags: [bool; 2],
    layer: Arc<Layer>,
    camera_slot: Option<usize>,
    started: bool,
    /// The tools work on the blocks and the zones of a scene.
    pub scene: bool,
    /// Of a scene: the loadgroup of what is made, and the entities to select next.
    pub group: Option<String>,
    pub select: Option<Vec<Key>>,
    pub owners: Vec<Owner>,
    /// What the triangles of a scene were made from.
    pub tris_of: Option<Arc<shapes::Shapes>>,
    /// What the camera view picks.
    pub tris: Vec<(Face, Tri)>,
}

impl ObjState {
    /// Drops what the tool has in progress. Returns whether it had something.
    pub fn cancel(&mut self) -> bool {
        self.drag.take().is_some() | self.block.take().is_some() | self.line.take().is_some()
    }

    /// A block is being drawn in the view `slot`.
    pub fn drawing(&self, slot: usize) -> bool {
        self.drag.as_ref().is_some_and(|d| d.slot == slot && d.what == What::Draw && d.moving)
    }

    /// Forgets what the object does not have any more.
    pub(super) fn keep_existing(&mut self, o: &Object) {
        self.selection.retain(|&p| ops::exists(o, p));
        self.faces.retain(|f| match *f {
            Face::Mesh(i, k) => o.meshes.get(i).is_some_and(|m| k < m.faces.len()),
            Face::Volume(i, _) => i < o.volumes.len(),
        });
        self.verts.retain(|v| ops::exists(o, v.0) && v.1 < ops::points(o, v.0).len());
    }
}

fn d3(v: Vec3) -> DVec3 {
    v.as_dvec3()
}

fn d2(v: Vec2) -> DVec2 {
    v.as_dvec2()
}

pub fn part_of(f: Face) -> Part {
    match f {
        Face::Mesh(i, _) => Part::Mesh(i),
        Face::Volume(i, _) => Part::Volume(i),
    }
}

/// The triangles of the drawn faces, with the face each belongs to.
pub(super) fn triangles(o: &Object) -> Vec<(Face, Tri, String)> {
    let mut out = Vec::new();
    let v3 = |p: [f64; 3]| Vec3::from(p.map(|x| x as f32));
    let v2 = |p: [f64; 2]| Vec2::from(p.map(|x| x as f32));
    for (i, m) in o.meshes.iter().enumerate() {
        for (k, f) in m.faces.iter().enumerate() {
            if f.v.iter().any(|&v| v >= m.vertices.len()) {
                continue;
            }
            let uv = |n: usize| f.uv.as_ref().and_then(|u| u.get(n)).map_or(Vec2::ZERO, |&u| v2(u));
            for n in 1..f.v.len().saturating_sub(1) {
                let mut add = |t: [usize; 3]| {
                    let p = t.map(|n| v3(m.vertices[f.v[n]]));
                    let tri = Tri { p, uv: t.map(uv), material: 0 };
                    out.push((Face::Mesh(i, k), tri, f.material.clone()));
                };
                add([0, n, n + 1]);
                if f.double_sided {
                    add([0, n + 1, n]);
                }
            }
        }
    }
    for (i, v) in o.volumes.iter().enumerate() {
        let Ok(v) = v.check() else { continue };
        let n = v.base.len();
        // The order of `Volume::triangles`: the top, the sides, the bottom.
        let counts = [n - 2, 2 * n, n - 2];
        let slots = (0..3)
            .filter(|&s| v.materials[s].is_some())
            .flat_map(|s| std::iter::repeat_n(s, counts[s]));
        for (t, s) in v.triangles().iter().zip(slots) {
            let tri = Tri { p: t.p.map(v3), uv: t.uv.map(v2), material: 0 };
            out.push((Face::Volume(i, s), tri, t.material.to_string()));
        }
    }
    out
}

impl Editor {
    pub(super) fn object(&self, id: usize) -> Option<Object> {
        match &*self.docs.get(id)?.history.now {
            Content::Object(o) => Some(o.clone()),
            _ => None,
        }
    }

    /// What the tools of objects work on: an object, or the blocks and the zones of a scene.
    pub(super) fn worked_on(&self, id: usize) -> Option<Object> {
        self.shapes(id).map(|s| s.object.clone()).or_else(|| self.object(id))
    }

    /// Changes an object, and gives the faces of textured materials what they need. Nothing is
    /// changed when `f` fails.
    pub(super) fn edit_object<T>(
        &mut self,
        id: usize,
        f: impl FnOnce(&mut Object) -> anyhow::Result<T>,
    ) -> Option<T> {
        let shapes = self.shapes(id);
        let mut o = match &shapes {
            Some(s) => s.object.clone(),
            None => self.object(id)?,
        };
        let r = f(&mut o);
        let out = self.report(r)?;
        let textured: Vec<String> =
            self.materials().into_iter().filter(|m| m.1.texture.is_some()).map(|m| m.0).collect();
        ops::complete(&mut o, |m| textured.iter().any(|t| t == m));
        if let Some(old) = shapes {
            let mut s = self.scene(id)?;
            let r = shapes::store(&mut s, &old, &o);
            self.report(r)?;
            self.edit_scene(id, |x| *x = s);
            return Some(out);
        }
        self.docs.get_mut(id)?.history.edit(|c| *c = Content::Object(o));
        Some(out)
    }

    /// A material to start with: the current one, else the first of the project.
    pub(super) fn some_material(&self) -> String {
        let list = self.materials();
        let current = list.iter().find(|m| m.0 == self.material);
        current.or(list.first()).map(|m| m.0.clone()).unwrap_or_default()
    }

    fn refresh_object(&mut self, id: usize, state: &mut ObjState) {
        let stamp = self.refresh_models();
        let Some(content) = self.docs.get(id).map(|d| d.history.now.clone()) else { return };
        let flags = [self.show_meshes, self.show_collisions];
        let same = state.shown.as_ref().is_some_and(|c| Arc::ptr_eq(c, &content));
        if same && state.stamp == stamp && state.shown_flags == flags {
            return;
        }
        let Content::Object(o) = &*content else { return };
        let Some(look) = self.look() else { return };
        let mut layer = Layer::new();
        let all = triangles(o);
        state.tris.clear();
        for (f, t, m) in all {
            let shown = match f {
                Face::Mesh(..) => flags[0],
                Face::Volume(..) => flags[1],
            };
            if shown {
                let names = [m];
                look.add(&mut layer, &[t], &names, glam::Mat4::IDENTITY);
                state.tris.push((f, t));
            }
        }
        for p in self.visible(o) {
            let color = match p {
                Part::Mesh(_) => WHITE,
                Part::Volume(i) => o.volumes[i].check().map_or(RED, |v| role_color(v.role)),
            };
            let drawn = match p {
                Part::Mesh(_) => true,
                Part::Volume(i) => o.volumes[i].check().is_ok_and(|v| v.role.drawn()),
            };
            for e in ops::edges(o, p) {
                let [a, b] = e.map(|p| p.as_vec3());
                line(&mut layer.edges, a, b, color);
                if !drawn {
                    line(&mut layer.marks, a, b, color);
                }
            }
        }
        state.layer = Arc::new(layer);
        state.stamp = stamp;
        state.shown = Some(content);
        state.shown_flags = flags;
    }

    /// The parts that are shown, which can be picked.
    fn visible(&self, o: &Object) -> Vec<Part> {
        let shown = |p: &Part| match p {
            Part::Mesh(_) => self.show_meshes,
            Part::Volume(_) => self.show_collisions,
        };
        ops::parts(o).into_iter().filter(shown).collect()
    }

    pub(super) fn object_tools(
        &mut self,
        ui: &Ui,
        id: usize,
        panes: &[PaneInput],
        first: usize,
        out: &mut Output,
    ) -> String {
        let Some(o) = self.object(id) else { return String::new() };
        let mut state = self.objects.remove(&id).unwrap_or_default();
        self.refresh_object(id, &mut state);
        state.keep_existing(&o);
        if !std::mem::replace(&mut state.started, true)
            && let Some((a, b)) = ops::bounds(&o, &ops::parts(&o))
            && let Some(v) = self.views.iter_mut().find(|v| v.0 == id)
        {
            v.1.fit(a.as_vec3(), b.as_vec3(), panes.first().map_or(Vec2::ZERO, |p| p.size));
            out.animating = true;
        }
        if let Some((posed, joints)) = self.posing(ui, id) {
            if self.dialog.is_none() {
                for p in panes {
                    match self.tool {
                        Tool::Magnify => self.magnify(ui, id, p),
                        Tool::Camera => self.camera_tool(id, &mut state.camera_slot, p),
                        _ => self.pose_tool(ui, id, &posed, &joints, p),
                    }
                }
            }
            let layer = Arc::new(self.pose_layer(&posed));
            for r in &mut out.views[first..] {
                r.sky = [0.16, 0.19, 0.23];
                r.layers = vec![layer.clone()];
                self.pose_overlay(id, &posed, &joints, &mut r.overlay);
            }
            out.animating |= self.anim_playing(id);
            self.objects.insert(id, state);
            return "Animation: click a part, drag it in a 2D view to turn it".into();
        }
        if self.dialog.is_none() {
            for p in panes {
                match self.tool {
                    Tool::Magnify => self.magnify(ui, id, p),
                    Tool::Camera => self.camera_tool(id, &mut state.camera_slot, p),
                    Tool::Block if p.kind != Kind::Camera => self.block_tool(ui, &mut state, p),
                    Tool::Clip if p.kind != Kind::Camera => self.clip_tool(&mut state, p),
                    Tool::Vertex if p.kind != Kind::Camera => {
                        self.vertex_tool(ui, id, &o, &mut state, p);
                    }
                    Tool::Texture => self.face_tool(ui, id, &mut state, p),
                    _ => self.part_tool(ui, id, &o, &mut state, p),
                }
            }
            self.object_keys(ui, id, &o, &mut state, panes);
        }
        // The tools may have changed the object, and what is selected of it.
        let Some(o) = self.object(id) else { return String::new() };
        state.keep_existing(&o);
        for r in &mut out.views[first..] {
            r.sky = [0.16, 0.19, 0.23];
            r.layers = vec![state.layer.clone()];
            self.object_overlay(&o, &state, r.kind, r.ortho.zoom, r.slot, panes, &mut r.overlay);
        }
        let box_ = state.block.or_else(|| ops::bounds(&o, &state.selection));
        let size = box_.map_or(String::new(), |(a, b)| {
            let d = b - a;
            format!("{:.2} x {:.2} x {:.2} m    ", d.x, d.y, d.z)
        });
        let over = panes.iter().find(|p| p.hovered && p.kind != Kind::Camera);
        let at = over.map(|p| snap(p.plane(), self.grid));
        let at = at.map_or(String::new(), |p| format!("{:.2}  {:.2}    ", p.x, p.y));
        let what = match &state.selection[..] {
            [] => String::new(),
            [Part::Mesh(i)] => format!("{}    ", o.meshes[*i].name),
            [Part::Volume(i)] => format!("{}    ", o.volumes[*i].role),
            list => format!("{} selected    ", list.len()),
        };
        let tris: usize = triangles(&o).len();
        let verts: usize = o.meshes.iter().map(|m| m.vertices.len()).sum();
        let status =
            format!("{what}{size}{at}Grid: {} m    {tris} triangles, {verts} vertices", self.grid);
        self.objects.insert(id, state);
        status
    }

    /// The parts under a point of a 2D view, the smallest first.
    fn under(&self, o: &Object, p: &PaneInput) -> Vec<Part> {
        let (u, v) = p.kind.axes();
        let grab = GRAB / p.ortho.zoom;
        let at = p.plane();
        let mut found: Vec<(f32, Part)> = self
            .visible(o)
            .into_iter()
            .filter_map(|part| {
                let (a, b) = ops::bounds(o, &[part])?;
                let (a, b) = rect(a.as_vec3(), b.as_vec3(), u, v);
                let inside = at.cmpge(a - grab).all() && at.cmple(b + grab).all();
                inside.then(|| ((b - a).max(Vec2::splat(grab)).element_product(), part))
            })
            .collect();
        found.sort_by(|a, b| a.0.total_cmp(&b.0));
        found.into_iter().map(|f| f.1).collect()
    }

    /// The face of a block or of an object under the mouse of the camera view, and how far.
    pub(super) fn hit_distance(&self, state: &ObjState, p: &PaneInput) -> Option<f32> {
        let ray = Ray::through(p.free.matrix(p.size), p.size, p.mouse);
        state.tris.iter().filter_map(|(_, t)| ray.triangle(t)).reduce(f32::min)
    }

    fn hit_face(&self, state: &ObjState, p: &PaneInput) -> Option<Face> {
        let ray = Ray::through(p.free.matrix(p.size), p.size, p.mouse);
        let hits = state.tris.iter().filter_map(|(f, t)| Some((ray.triangle(t)?, *f)));
        hits.min_by(|a, b| a.0.total_cmp(&b.0)).map(|h| h.1)
    }

    fn part_tool(&mut self, ui: &Ui, id: usize, o: &Object, state: &mut ObjState, p: &PaneInput) {
        let io = ui.io();
        let add = if cfg!(target_os = "macos") { io.key_super } else { io.key_ctrl };
        if p.kind == Kind::Camera {
            if p.pressed {
                let hit = self.hit_face(state, p).map(part_of);
                if !(p.double && hit.is_some()) {
                    toggle(&mut state.selection, hit, add);
                    state.rotating = false;
                }
            }
            if p.double && !state.selection.is_empty() {
                self.part_properties(id, o, state);
            }
            return;
        }
        let (u, v) = p.kind.axes();
        let at = p.plane();
        let box_ = ops::bounds(o, &state.selection);
        let flat = box_.map(|(a, b)| rect(a.as_vec3(), b.as_vec3(), u, v));
        let grab = GRAB / p.ortho.zoom;
        let inside =
            |q: Vec2| flat.is_some_and(|(a, b)| q.cmpge(a - grab).all() && q.cmple(b + grab).all());
        let handle = flat.and_then(|(a, b)| side(a, b, at, p.ortho.zoom));
        if p.hovered {
            match handle {
                Some(_) if state.rotating => ui.set_mouse_cursor(Some(MouseCursor::Hand)),
                Some(s) => ui.set_mouse_cursor(Some(resize_cursor(s))),
                None if inside(at) => ui.set_mouse_cursor(Some(MouseCursor::ResizeAll)),
                None => {}
            }
        }
        if p.double && self.under(o, p).iter().any(|x| state.selection.contains(x)) {
            state.drag = None;
            self.part_properties(id, o, state);
            return;
        }
        if p.pressed {
            let what = match (handle, box_) {
                (Some(_), Some(_)) if state.rotating => What::Rotate { angle: 0.0 },
                (Some(side), Some(b)) => What::Resize { side, to: b },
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
            d.what = match inside(d.from) {
                true => What::Move { d: DVec3::ZERO, copy: io.key_shift },
                false => What::Marquee,
            };
        }
        match &mut d.what {
            What::Move { d: delta, .. } if p.held => {
                // The corner of the box lands on the grid.
                let o = flat.map_or(Vec2::ZERO, |f| f.0);
                let to = snap(o + at - d.from, self.grid) - o;
                *delta = d3(u * to.x + v * to.y);
            }
            What::Resize { side, to } if p.held => {
                if let Some(b) = box_ {
                    *to = dragged_box(b, *side, snap(at, self.grid), u, v, self.grid);
                }
            }
            What::Rotate { angle } if p.held => {
                let c = flat.map_or(Vec2::ZERO, |(a, b)| (a + b) * 0.5);
                let a = (at - c).to_angle() - (d.from - c).to_angle();
                *angle = f64::from((a.to_degrees() / ANGLE_STEP).round() * ANGLE_STEP);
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
                let all = self.under(o, p);
                // Alt goes to the next part under the mouse.
                let current = all.iter().position(|x| state.selection.contains(x));
                let hit = match (io.key_alt, current) {
                    (true, Some(i)) => Some(all[(i + 1) % all.len()]),
                    _ => all.first().copied(),
                };
                let again = list.len() == 1 && current == Some(0) && !io.key_alt;
                if again && !add {
                    state.rotating = !state.rotating;
                } else {
                    toggle(&mut state.selection, hit, add);
                    state.rotating = false;
                }
            }
            What::Marquee => {
                let (a, b) = (d.from.min(at), d.from.max(at));
                if !add {
                    state.selection.clear();
                }
                for part in self.visible(o) {
                    let Some((lo, hi)) = ops::bounds(o, &[part]) else { continue };
                    let (lo, hi) = rect(lo.as_vec3(), hi.as_vec3(), u, v);
                    let inside = lo.cmpge(a).all() && hi.cmple(b).all();
                    if inside && !state.selection.contains(&part) {
                        state.selection.push(part);
                    }
                }
            }
            What::Move { d, copy } if d != DVec3::ZERO => {
                if copy {
                    let new = self.edit_object(id, |o| Ok(ops::duplicate(o, &list, d)));
                    state.selection = new.unwrap_or_default();
                } else {
                    self.edit_object(id, |o| {
                        ops::transform(o, &list, |p| p + d);
                        Ok(())
                    });
                }
            }
            What::Resize { to, .. } => {
                if let Some(from) = box_.filter(|b| *b != to) {
                    self.edit_object(id, |o| {
                        ops::resize(o, &list, from, to);
                        Ok(())
                    });
                }
            }
            What::Rotate { angle } if angle != 0.0 => {
                if let Some((a, b)) = box_ {
                    let (axis, sign) = turn(p.kind);
                    let pivot = (a + b) * 0.5;
                    self.edit_object(id, |o| {
                        ops::rotate(o, &list, axis, pivot, sign * angle);
                        Ok(())
                    });
                }
            }
            _ => {}
        }
    }

    pub(super) fn block_tool(&mut self, ui: &Ui, state: &mut ObjState, p: &PaneInput) {
        let (u, v) = p.kind.axes();
        let at = p.plane();
        let on = |b: (DVec3, DVec3)| {
            let (a, b) = rect(b.0.as_vec3(), b.1.as_vec3(), u, v);
            side(a, b, at, p.ortho.zoom)
        };
        let handle = state.block.and_then(on);
        if p.hovered
            && let Some(s) = handle
        {
            ui.set_mouse_cursor(Some(resize_cursor(s)));
        }
        // As in Hammer: a handle stretches the block, its inside moves it, a drag anywhere else
        // draws another one.
        let inside = state.block.filter(|b| {
            let (a, b) = rect(b.0.as_vec3(), b.1.as_vec3(), u, v);
            at.cmpge(a).all() && at.cmple(b).all()
        });
        if p.hovered && handle.is_none() && inside.is_some() {
            ui.set_mouse_cursor(Some(MouseCursor::ResizeAll));
        }
        if p.pressed {
            let what = match (handle, state.block) {
                (Some(side), Some(b)) => What::Resize { side, to: b },
                _ => inside.map_or(What::Draw, |from| What::Slide { from }),
            };
            let from = if what == What::Draw { snap(at, self.grid) } else { at };
            state.drag = Some(Drag { slot: p.slot, mouse: p.mouse, from, moving: false, what });
        }
        let Some(mut d) = state.drag.take() else { return };
        if d.slot != p.slot {
            state.drag = Some(d);
            return;
        }
        d.moving |= (p.mouse - d.mouse).length() > DRAG_START;
        if p.held && d.moving {
            let to = snap(at, self.grid);
            match (&d.what, state.block) {
                (What::Resize { side, .. }, Some(b)) => {
                    state.block = Some(dragged_box(b, *side, to, u, v, self.grid));
                }
                (What::Slide { from }, _) => {
                    let low = rect(from.0.as_vec3(), from.1.as_vec3(), u, v).0;
                    let to = snap(low + at - d.from, self.grid) - low;
                    let by = d3(u * to.x + v * to.y);
                    state.block = Some((from.0 + by, from.1 + by));
                }
                (What::Draw, _) => {
                    let (a, b) = (d.from.min(to), d.from.max(to));
                    let b = b.max(a + self.grid);
                    let plane = |p: Vec2| d3(u * p.x + v * p.y);
                    let k = d3(depth(p.kind));
                    // The third size is the last block's, else one that stands on the ground.
                    let (z0, z1) = self.block_depth[axis_of(k)];
                    let (p, q) = (plane(a), plane(b));
                    let lo = p.min(q) * (DVec3::ONE - k) + k * z0;
                    let hi = p.max(q) * (DVec3::ONE - k) + k * z1;
                    state.block = Some((lo, hi));
                }
                _ => {}
            }
        }
        if p.held || !p.released {
            state.drag = Some(d);
        } else if let Some((a, b)) = state.block {
            self.block_depth = std::array::from_fn(|k| (a[k], b[k]));
        }
    }

    /// Makes the block that is drawn.
    pub(super) fn create_block(&mut self, id: usize, state: &mut ObjState) {
        let Some((a, b)) = state.block.take() else { return };
        let (shape, role, material) = (self.shape, self.role.clone(), self.some_material());
        if state.scene {
            let (group, solid) = (state.group.clone(), self.block_solid);
            let textured =
                self.materials().iter().any(|m| m.0 == material && m.1.texture.is_some());
            let mut o = shapes::empty();
            ops::add_mesh(&mut o, shape, a, b, &material);
            ops::complete(&mut o, |_| textured);
            let new = self.edit_scene(id, |s| {
                let group = group.filter(|g| s.groups.iter().any(|x| x.0 == *g));
                shapes::add(s, group.as_deref(), o.meshes, solid)
            });
            state.select = new.map(|n| vec![Key::Entity(n)]);
            return;
        }
        let part = self.edit_object(id, |o| {
            Ok(match role.as_str() {
                MESH => ops::add_mesh(o, shape, a, b, &material),
                role => ops::add_volume(o, shape, (a, b), role, &material),
            })
        });
        state.selection = part.into_iter().collect();
        self.show_meshes |= role == MESH;
        self.show_collisions |= role != MESH;
    }

    pub(super) fn clip_tool(&mut self, state: &mut ObjState, p: &PaneInput) {
        let at = snap(p.plane(), self.grid);
        if p.pressed {
            let grab = 2.0 * GRAB / p.ortho.zoom;
            let end = state
                .line
                .filter(|l| l.0 == p.kind)
                .and_then(|l| (0..2).find(|&k| (l.1[k] - p.plane()).length() < grab));
            let what = end.map_or(What::Draw, What::End);
            if what == What::Draw {
                state.line = Some((p.kind, [at, at]));
            }
            state.drag = Some(Drag { slot: p.slot, mouse: p.mouse, from: at, moving: true, what });
        }
        let Some(d) = state.drag.clone().filter(|d| d.slot == p.slot) else { return };
        if p.held
            && let Some((_, l)) = &mut state.line
        {
            match d.what {
                What::Draw => l[1] = at,
                What::End(k) => l[k] = at,
                _ => {}
            }
        }
        if p.released || !p.held {
            state.drag = None;
            if state.line.is_some_and(|l| l.1[0] == l.1[1]) {
                state.line = None;
            }
        }
    }

    /// The plane of the line of cut: what is on its left is the front.
    fn cut_plane(kind: Kind, [a, b]: [Vec2; 2]) -> (DVec3, f64) {
        let (u, v) = kind.axes();
        let d = d2(b - a).normalize_or_zero();
        // To the right of the line; the front is the other side.
        let n = DVec2::new(d.y, -d.x);
        let n = d3(u) * n.x + d3(v) * n.y;
        (n, n.dot(d3(u * a.x + v * a.y)))
    }

    pub(super) fn apply_cut(&mut self, id: usize, state: &mut ObjState) {
        let Some((kind, l)) = state.line else { return };
        if let Some(all) = self.shapes(id) {
            let (n, d) = Self::cut_plane(kind, l);
            let Some(mut s) = self.scene(id) else { return };
            let r = match state.selection.is_empty() {
                true => Err(anyhow::anyhow!("Select the blocks or the zones to cut first")),
                false => shapes::cut(&mut s, &all, &state.selection, n, d, self.keep),
            };
            if let Some(new) = self.report(r) {
                self.edit_scene(id, |x| *x = s);
                state.select = Some(new.into_iter().map(Key::Entity).collect());
                state.line = None;
            }
            return;
        }
        let Some(o) = self.object(id) else { return };
        let list = match state.selection.is_empty() {
            true => self.visible(&o),
            false => state.selection.clone(),
        };
        let (n, d) = Self::cut_plane(kind, l);
        let keep = self.keep;
        if let Some(new) = self.edit_object(id, |o| ops::cut(o, &list, n, d, keep)) {
            state.selection = new;
            state.line = None;
        }
    }

    pub(super) fn vertex_tool(
        &mut self,
        ui: &Ui,
        id: usize,
        o: &Object,
        state: &mut ObjState,
        p: &PaneInput,
    ) {
        let io = ui.io();
        let add = if cfg!(target_os = "macos") { io.key_super } else { io.key_ctrl };
        let (u, v) = p.kind.axes();
        let at = p.plane();
        let all = self.all_vertices(o, state);
        let flat = |x: &Vertex| {
            let q = ops::points(o, x.0)[x.1].as_vec3();
            Vec2::new(q.dot(u), q.dot(v))
        };
        let grab = (GRAB + 3.0) / p.ortho.zoom;
        // Every vertex behind the one that is clicked goes with it.
        let near = |q: Vec2| -> Vec<Vertex> {
            let close = all.iter().filter(|x| (flat(x) - q).length() < grab);
            let best =
                close.min_by(|a, b| (flat(a) - q).length().total_cmp(&(flat(b) - q).length()));
            let Some(c) = best.map(flat) else { return Vec::new() };
            all.iter().copied().filter(|x| (flat(x) - c).length() < 1e-3).collect()
        };
        if p.hovered && !near(at).is_empty() {
            ui.set_mouse_cursor(Some(MouseCursor::Hand));
        }
        if p.pressed {
            let hit = near(at);
            if !hit.is_empty() && !hit.iter().any(|h| state.verts.contains(h)) {
                if !add {
                    state.verts.clear();
                }
                state.verts.extend(&hit);
            } else if add {
                state.verts.retain(|x| !hit.contains(x));
            }
            let what =
                if hit.is_empty() || add { What::Press } else { What::Vertices { d: DVec3::ZERO } };
            state.drag = Some(Drag { slot: p.slot, mouse: p.mouse, from: at, moving: false, what });
        }
        let Some(mut d) = state.drag.take() else { return };
        if d.slot != p.slot {
            state.drag = Some(d);
            return;
        }
        if p.held && !d.moving && (p.mouse - d.mouse).length() > DRAG_START {
            d.moving = true;
            if d.what == What::Press {
                d.what = What::Marquee;
            }
        }
        if p.held
            && d.moving
            && let What::Vertices { d: delta } = &mut d.what
        {
            let o = near(d.from).first().map_or(d.from, flat);
            let to = snap(o + at - d.from, self.grid) - o;
            *delta = d3(u * to.x + v * to.y);
        }
        if p.held || !p.released {
            state.drag = Some(d);
            return;
        }
        match d.what {
            What::Press if !add => state.verts.clear(),
            What::Marquee => {
                let (a, b) = (d.from.min(at), d.from.max(at));
                if !add {
                    state.verts.clear();
                }
                for x in &all {
                    let q = flat(x);
                    let inside = q.cmpge(a).all() && q.cmple(b).all();
                    if inside && !state.verts.contains(x) {
                        state.verts.push(*x);
                    }
                }
            }
            What::Vertices { d } if d != DVec3::ZERO => {
                let list = state.verts.clone();
                let moved: Vec<(Part, DVec3)> =
                    list.iter().map(|x| (x.0, ops::points(o, x.0)[x.1] + d)).collect();
                self.edit_object(id, |o| ops::move_vertices(o, &list, d));
                // The vertices may have other numbers: they are found again by their place.
                if let Some(o) = self.worked_on(id) {
                    state.verts = find(&o, &moved);
                }
            }
            _ => {}
        }
    }

    /// The vertices the vertex tool shows: those of the selection, else of everything shown.
    fn all_vertices(&self, o: &Object, state: &ObjState) -> Vec<Vertex> {
        let parts = match state.selection.is_empty() {
            true if state.scene => Vec::new(),
            true => self.visible(o),
            false => state.selection.clone(),
        };
        parts.into_iter().flat_map(|p| (0..ops::points(o, p).len()).map(move |k| (p, k))).collect()
    }

    pub(super) fn face_tool(&mut self, ui: &Ui, id: usize, state: &mut ObjState, p: &PaneInput) {
        if p.kind != Kind::Camera || !p.pressed {
            return;
        }
        let io = ui.io();
        let add = if cfg!(target_os = "macos") { io.key_super } else { io.key_ctrl };
        let hit = self.hit_face(state, p);
        if let Some(f) = hit.filter(|_| io.key_shift) {
            let name = self.some_material();
            self.edit_object(id, |o| {
                ops::set_material(o, f, &name);
                Ok(())
            });
            return;
        }
        if io.key_alt
            && let Some(m) = hit.and_then(|f| ops::material(&self.worked_on(id)?, f))
        {
            self.material = m;
            return;
        }
        toggle(&mut state.faces, hit, add);
    }

    /// Applies something to the selected faces.
    pub(super) fn on_faces(&mut self, id: usize, f: impl Fn(&mut Object, &[Face])) {
        let Some(list) = self.objects.get(&id).map(|s| s.faces.clone()) else { return };
        if !list.is_empty() {
            self.edit_object(id, |o| {
                f(o, &list);
                Ok(())
            });
        }
    }

    pub(super) fn part_properties(&mut self, id: usize, o: &Object, state: &ObjState) {
        self.dialog = Some(match state.selection.last() {
            Some(&p) => Dialog::Part(Box::new(PartForm::new(id, o, p))),
            None => Dialog::Object(Box::new(ObjectForm::new(id, o))),
        });
    }

    fn object_keys(
        &mut self,
        ui: &Ui,
        id: usize,
        o: &Object,
        state: &mut ObjState,
        panes: &[PaneInput],
    ) {
        if ui.io().want_text_input || self.panel_focused || self.active != Some(id) {
            return;
        }
        if ui.is_key_pressed(K::Escape) {
            let busy = state.drag.take().is_some()
                || state.block.take().is_some()
                || state.line.take().is_some();
            if !busy {
                state.selection.clear();
                state.faces.clear();
                state.verts.clear();
            }
        }
        let enter =
            ui.is_key_pressed_no_repeat(K::Enter) && !ui.io().key_super && !ui.io().key_ctrl;
        match self.tool {
            Tool::Block if enter => self.create_block(id, state),
            Tool::Clip if enter => self.apply_cut(id, state),
            _ => {}
        }
        let delete = ui.is_key_pressed(K::Delete) || ui.is_key_pressed(K::Backspace);
        if delete && self.tool == Tool::Texture && !state.faces.is_empty() {
            let list = std::mem::take(&mut state.faces);
            self.edit_object(id, |o| {
                ops::delete_faces(o, &list);
                Ok(())
            });
        } else if delete && self.tool != Tool::Vertex && !state.selection.is_empty() {
            let list = std::mem::take(&mut state.selection);
            self.edit_object(id, |o| {
                ops::remove(o, &list);
                Ok(())
            });
        }
        let over = panes.iter().find(|p| p.hovered && p.kind != Kind::Camera);
        let Some((u, v)) = over.map(|p| p.kind.axes()) else { return };
        let arrows = [(K::LeftArrow, -u), (K::RightArrow, u), (K::UpArrow, v), (K::DownArrow, -v)];
        let moved = arrows.into_iter().filter(|a| ui.is_key_pressed(a.0));
        let d = d3(moved.map(|a| a.1 * self.grid).sum());
        if d == DVec3::ZERO {
            return;
        }
        if self.tool == Tool::Vertex && !state.verts.is_empty() {
            let list = state.verts.clone();
            let moved: Vec<(Part, DVec3)> =
                list.iter().map(|x| (x.0, ops::points(o, x.0)[x.1] + d)).collect();
            self.edit_object(id, |o| ops::move_vertices(o, &list, d));
            if let Some(o) = self.object(id) {
                state.verts = find(&o, &moved);
            }
        } else if !state.selection.is_empty() {
            let list = state.selection.clone();
            self.edit_object(id, |o| {
                ops::transform(o, &list, |p| p + d);
                Ok(())
            });
        }
    }

    #[allow(clippy::too_many_arguments)]
    pub(super) fn object_overlay(
        &self,
        o: &Object,
        state: &ObjState,
        kind: Kind,
        zoom: f32,
        slot: usize,
        panes: &[PaneInput],
        out: &mut Lines,
    ) {
        let drag = state.drag.as_ref().map(|d| (&d.what, d.slot));
        let box_ = ops::bounds(o, &state.selection);
        let moved = |p: DVec3| match (drag, box_) {
            (Some((What::Move { d, .. }, _)), _) => p + *d,
            (Some((What::Resize { to, .. }, _)), Some((a, b))) if self.tool != Tool::Block => {
                let size = (b - a).max(DVec3::splat(1e-6));
                to.0 + (p - a) / size * (to.1 - to.0)
            }
            (Some((What::Rotate { angle }, slot)), Some((a, b))) => {
                let view = panes.iter().find(|p| p.slot == slot).map_or(Kind::Top, |p| p.kind);
                let (u, v) = view.axes();
                let q = glam::DQuat::from_axis_angle(d3(u.cross(v)), angle.to_radians());
                let c = (a + b) * 0.5;
                q * (p - c) + c
            }
            _ => p,
        };
        for &p in &state.selection {
            for e in ops::edges(o, p) {
                let [a, b] = e.map(|p| moved(p).as_vec3());
                line(out, a, b, RED);
            }
        }
        for f in &state.faces {
            for (g, t) in &state.tris {
                if g == f {
                    (0..3).for_each(|k| line(out, t.p[k], t.p[(k + 1) % 3], RED));
                }
            }
        }
        if let Some((a, b)) = state.block {
            let (a, b) = (a.as_vec3(), b.as_vec3());
            let base = [[a.x, a.z], [b.x, a.z], [b.x, b.z], [a.x, b.z]].map(Vec2::from);
            for e in crate::geom::mesh::prism_edges(&base, &[a.y; 4], &[b.y; 4]) {
                line(out, e[0], e[1], [1.0, 1.0, 0.4]);
            }
        }
        // The joints of a character.
        for p in o.character.iter().flat_map(|c| &c.parts) {
            let c = DVec3::from(p.joint).as_vec3();
            for d in [Vec3::X, Vec3::Y, Vec3::Z] {
                line(out, c - d * 0.04, c + d * 0.04, CYAN);
            }
        }
        if self.tool == Tool::Vertex {
            let d = match drag {
                Some((What::Vertices { d }, _)) => *d,
                _ => DVec3::ZERO,
            };
            for x in self.all_vertices(o, state) {
                let chosen = state.verts.contains(&x);
                let p = ops::points(o, x.0)[x.1] + if chosen { d } else { DVec3::ZERO };
                mark(out, kind, p.as_vec3(), zoom, panes, if chosen { RED } else { [1.0; 3] });
            }
        }
        if kind == Kind::Camera {
            if let Some((k, l)) = state.line {
                let (u, v) = k.axes();
                let w = depth(k);
                let p = |q: Vec2, t: f32| u * q.x + v * q.y + w * t;
                let c = [p(l[0], -8.0), p(l[1], -8.0), p(l[1], 8.0), p(l[0], 8.0)];
                (0..4).for_each(|i| line(out, c[i], c[(i + 1) % 4], CYAN));
            }
            return;
        }
        let (u, v) = kind.axes();
        if let Some((k, l)) = state.line.filter(|l| l.0 == kind) {
            let p = |q: Vec2| u * q.x + v * q.y;
            line(out, p(l[0]), p(l[1]), CYAN);
            l.iter().for_each(|&q| outline(out, k, q - GRAB / zoom, q + GRAB / zoom, CYAN));
            // Arrows towards what is kept.
            let d = (l[1] - l[0]).normalize_or_zero();
            let m = (l[0] + l[1]) * 0.5;
            let left = Vec2::new(-d.y, d.x) * 16.0 / zoom;
            if self.keep != Keep::Back {
                line(out, p(m), p(m + left), CYAN);
            }
            if self.keep != Keep::Front {
                line(out, p(m), p(m - left), CYAN);
            }
        }
        let handles = match self.tool {
            Tool::Block => state.block,
            Tool::Select | Tool::Entity | Tool::Displacement => {
                box_.map(|(a, b)| (moved(a).min(moved(b)), moved(a).max(moved(b))))
            }
            _ => None,
        };
        if let Some((a, b)) = handles {
            let (a, b) = rect(a.as_vec3(), b.as_vec3(), u, v);
            let r = GRAB / zoom;
            let c = (a + b) * 0.5;
            let turns = state.rotating && self.tool != Tool::Block;
            let middles = [
                Vec2::new(c.x, a.y),
                Vec2::new(c.x, b.y),
                Vec2::new(a.x, c.y),
                Vec2::new(b.x, c.y),
            ];
            let all = corners(a, b).into_iter().chain(middles.into_iter().filter(|_| !turns));
            for q in all {
                let color = if turns { CYAN } else { [1.0; 3] };
                outline(out, kind, q - r * 0.75, q + r * 0.75, color);
            }
        }
        if let Some(d) = state.drag.as_ref().filter(|d| d.slot == slot && d.what == What::Marquee)
            && let Some(p) = panes.iter().find(|p| p.slot == slot)
        {
            outline(out, kind, d.from, p.plane(), [1.0, 1.0, 0.4]);
        }
    }

    pub(super) fn object_copy(&mut self, id: usize) {
        if let (Some(o), Some(s)) = (self.object(id), self.objects.get(&id)) {
            let c = ops::copy(&o, &s.selection);
            if !c.is_empty() {
                self.part_clip = c;
            }
        }
    }

    pub(super) fn object_paste(&mut self, id: usize) {
        let clip = self.part_clip.clone();
        if clip.is_empty() {
            return;
        }
        let d = DVec3::new(f64::from(self.grid), 0.0, f64::from(self.grid));
        if let Some(new) = self.edit_object(id, |o| Ok(ops::paste(o, &clip, d))) {
            self.objects.entry(id).or_default().selection = new;
        }
    }
}

/// The vertices at given places.
pub(super) fn find(o: &Object, list: &[(Part, DVec3)]) -> Vec<Vertex> {
    let mut out = Vec::new();
    for (part, p) in list.iter().filter(|x| ops::exists(o, x.0)) {
        let pts = ops::points(o, *part);
        out.extend((0..pts.len()).filter(|&k| pts[k].distance(*p) < 1e-3).map(|k| (*part, k)));
    }
    out.sort();
    out.dedup();
    out
}

/// A click on something: alone, or added to the list and taken from it.
fn toggle<T: PartialEq + Copy>(list: &mut Vec<T>, hit: Option<T>, add: bool) {
    if !add {
        list.clear();
    }
    if let Some(h) = hit {
        match list.iter().position(|x| *x == h) {
            Some(i) => drop(list.remove(i)),
            None => list.push(h),
        }
    }
}

/// The handle of a rectangle under a point: which sides it moves.
pub(super) fn side(a: Vec2, b: Vec2, at: Vec2, zoom: f32) -> Option<[i8; 2]> {
    let r = (GRAB + 2.0) / zoom;
    let c = (a + b) * 0.5;
    let x = [(a.x, -1), (c.x, 0), (b.x, 1)];
    let y = [(a.y, -1), (c.y, 0), (b.y, 1)];
    for (px, sx) in x {
        for (py, sy) in y {
            if (sx, sy) != (0, 0) && (at - Vec2::new(px, py)).abs().max_element() < r {
                return Some([sx, sy]);
            }
        }
    }
    None
}

pub(super) fn resize_cursor(s: [i8; 2]) -> MouseCursor {
    match s {
        [0, _] => MouseCursor::ResizeNS,
        [_, 0] => MouseCursor::ResizeEW,
        [a, b] if a == b => MouseCursor::ResizeNESW,
        _ => MouseCursor::ResizeNWSE,
    }
}

/// A box with the sides a handle moves at a point of the view. It keeps at least one grid step.
pub(super) fn dragged_box(
    (a, b): (DVec3, DVec3),
    side: [i8; 2],
    to: Vec2,
    u: Vec3,
    v: Vec3,
    grid: f32,
) -> (DVec3, DVec3) {
    let (mut lo, mut hi) = (a, b);
    let grid = f64::from(grid);
    for (s, axis, t) in [(side[0], u, to.x), (side[1], v, to.y)] {
        if s == 0 {
            continue;
        }
        let k = axis_of(d3(axis.abs()));
        // An axis may go the other way in the view.
        let sign = f64::from(axis[k]);
        let t = f64::from(t) * sign;
        if f64::from(s) * sign > 0.0 {
            hi[k] = t.max(lo[k] + grid);
        } else {
            lo[k] = t.min(hi[k] - grid);
        }
    }
    (lo, hi)
}

/// 0, 1 or 2 for a unit axis.
fn axis_of(k: DVec3) -> usize {
    (0..3).find(|&i| k[i].abs() > 0.5).unwrap_or(0)
}

/// The axis a 2D view turns around, and the sign of a counter-clockwise turn in it.
fn turn(kind: Kind) -> (usize, f64) {
    let (u, v) = kind.axes();
    let n = d3(u.cross(v));
    let k = axis_of(n);
    (k, n[k].signum())
}

/// A small square around a vertex.
fn mark(out: &mut Lines, kind: Kind, p: Vec3, zoom: f32, panes: &[PaneInput], color: [f32; 3]) {
    if kind != Kind::Camera {
        let (u, v) = kind.axes();
        let q = Vec2::new(p.dot(u), p.dot(v));
        let r = 3.0 / zoom;
        outline(out, kind, q - r, q + r, color);
        return;
    }
    let eye = panes.iter().find(|p| p.kind == Kind::Camera).map(|p| p.free);
    let Some(f) = eye else { return };
    let r = (p - f.pos).dot(f.forward()).max(0.1) * 0.008;
    let (x, y) = (f.right() * r, f.right().cross(f.forward()) * r);
    let c = [p - x - y, p + x - y, p + x + y, p - x + y];
    (0..4).for_each(|i| line(out, c[i], c[(i + 1) % 4], color));
}
