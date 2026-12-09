//! The tools "Traffic" (the nodes and the roads the cars follow) and "Walk" (where pedestrians
//! may go) of a map.

use std::sync::Arc;

use glam::{Mat4, Vec2, Vec3};
use imgui::{Key as K, Ui};
use quart16_formats::terrain::{TerrainGrids, WALK_CROSSING, WALK_NONE, WALK_PAVEMENT};
use quart16_formats::traffic::{LANE_WIDTHS, Link, MAX_LANES, MAX_SPEED, NODE_NO_TURNS, UNITS};

use super::dialogs::wide_button;
use super::map::{MapState, Tool};
use super::terrain::ground_point;
use super::views::PaneInput;
use super::{Editor, map::DRAG_START, map::GRAB};
use crate::doc::content::Scene;
use crate::doc::terrain;
use crate::doc::traffic::{self, NewRoad, Pick};
use crate::geom::camera::Kind;
use crate::geom::grid::snap;
use crate::geom::mesh::Ground;
use crate::view::{Layer, Lines, Vertex, line};

const ROAD: [f32; 3] = [0.95, 0.75, 0.2];
const LANE: [f32; 3] = [0.35, 0.75, 1.0];
const CHOSEN: [f32; 3] = [1.0, 0.23, 0.19];
const PAVEMENT: [f32; 3] = [0.25, 0.75, 0.35];
const CROSSING: [f32; 3] = [0.95, 0.9, 0.35];
/// Height of the drawings above the ground.
const ABOVE: f32 = 0.08;
/// Nearest a click must be to a node in the camera view, metres.
const NEAR: f32 = 1.5;

/// What the tool does with a click.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum Mode {
    /// Adds a node and joins it to the chosen one.
    #[default]
    Draw,
    /// Chooses, and moves nodes.
    Edit,
}

/// The settings of both tools.
pub struct Settings {
    pub mode: Mode,
    pub road: NewRoad,
    pub walk: u8,
    pub radius: f32,
}

impl Default for Settings {
    fn default() -> Self {
        let road = NewRoad::default();
        Self { mode: Mode::Draw, road, walk: WALK_PAVEMENT, radius: 0.0 }
    }
}

/// The state of both tools on a map.
#[derive(Default)]
pub struct TrafficState {
    pub chosen: Option<Pick>,
    /// The node being moved: the view, where the mouse was pressed, and where it is now.
    drag: Option<(usize, Vec2, u16, Option<Vec2>)>,
    walk: Option<(Arc<TerrainGrids>, Arc<Layer>)>,
}

impl Editor {
    pub(super) fn traffic_tool(
        &mut self,
        id: usize,
        s: &Scene,
        state: &mut MapState,
        p: &PaneInput,
    ) {
        let Some(at) = ground_point(state, p) else { return };
        let grab = match p.kind {
            Kind::Camera => NEAR,
            _ => (2.0 * GRAB / p.ortho.zoom).max(0.5),
        };
        let snapped = snap(at, self.grid);
        let t = &mut state.traffic;
        if p.pressed {
            let found = traffic::pick(&s.traffic, crate::doc::map::origin(s), at, grab);
            match (self.traffic.mode, found) {
                (Mode::Edit, found) => {
                    t.chosen = found;
                    if let Some(Pick::Node(n)) = found {
                        t.drag = Some((p.slot, p.mouse, n, None));
                    }
                }
                (Mode::Draw, Some(Pick::Node(n))) => {
                    let from = t.chosen.replace(Pick::Node(n));
                    if let Some(Pick::Node(a)) = from.filter(|f| *f != Pick::Node(n)) {
                        let road = self.traffic.road;
                        let mut new = s.clone();
                        if traffic::connect(&mut new, a, n, road) {
                            self.edit_scene(id, |s| *s = new);
                        }
                    }
                }
                (Mode::Draw, _) => {
                    let road = self.traffic.road;
                    let from = match t.chosen {
                        Some(Pick::Node(a)) => Some(a),
                        _ => None,
                    };
                    let mut new = s.clone();
                    if let Some(n) = traffic::add_node(&mut new, snapped) {
                        if let Some(a) = from {
                            traffic::connect(&mut new, a, n, road);
                        }
                        self.edit_scene(id, |s| *s = new);
                        t.chosen = Some(Pick::Node(n));
                    }
                }
            }
        }
        if let Some((slot, from, _, to)) = &mut t.drag
            && *slot == p.slot
            && p.held
            && (to.is_some() || p.mouse.distance(*from) > DRAG_START)
        {
            *to = Some(snapped);
        }
    }

    /// The keys of the tool, and the end of a drag wherever it is.
    pub(super) fn traffic_keys(&mut self, ui: &Ui, id: usize, state: &mut MapState, held: bool) {
        let t = &mut state.traffic;
        if !held && let Some((_, _, n, Some(at))) = t.drag.take() {
            self.edit_scene(id, |s| traffic::move_node(s, n, at));
        }
        if ui.io().want_text_input || self.panel_focused || self.active != Some(id) {
            return;
        }
        if ui.is_key_pressed(K::Escape) {
            (t.chosen, t.drag) = (None, None);
        }
        if (ui.is_key_pressed(K::Delete) || ui.is_key_pressed(K::Backspace))
            && let Some(p) = t.chosen.take()
        {
            t.drag = None;
            self.edit_scene(id, |s| traffic::remove(s, p));
        }
    }

    /// The roads and the nodes.
    pub(super) fn traffic_lines(&self, s: &Scene, state: &MapState) -> Lines {
        let mut out = Lines::new();
        let t = &s.traffic;
        let st = &state.traffic;
        let at = |id: u16| {
            let n = t.node(id)?;
            let mut p = traffic::point(crate::doc::map::origin(s), n);
            if let Some((_, _, m, Some(to))) = st.drag
                && m == id
            {
                (p.x, p.z) = (to.x, to.y);
            }
            Some(p + Vec3::Y * ABOVE)
        };
        for l in &t.links {
            let (Some(a), Some(b)) = (at(l.a), at(l.b)) else { continue };
            let chosen = st.chosen == Some(Pick::Road(l.a, l.b));
            road_lines(&mut out, l, a, b, if chosen { CHOSEN } else { ROAD });
        }
        for n in &t.nodes {
            let Some(p) = at(n.id) else { continue };
            let color = if st.chosen == Some(Pick::Node(n.id)) { CHOSEN } else { ROAD };
            let r = 0.6;
            let c = [[-r, -r], [r, -r], [r, r], [-r, r]].map(|[x, z]| p + Vec3::new(x, 0.0, z));
            (0..4).for_each(|i| line(&mut out, c[i], c[(i + 1) % 4], color));
            line(&mut out, p, p + Vec3::Y * 1.5, color);
        }
        out
    }

    /// The cells of the walk grid, over the terrain.
    pub(super) fn walk_layer(&self, s: &Scene, state: &mut MapState) -> Arc<Layer> {
        let grids = state.work.as_ref().map_or(&s.grids, |w| w.grids()).clone();
        if let Some((g, l)) = &state.traffic.walk
            && Arc::ptr_eq(g, &grids)
        {
            return l.clone();
        }
        let mut layer = Layer::new();
        let [w, _] = s.file.size;
        let m = Mat4::from_translation(Vec3::Y * ABOVE);
        for (i, &v) in grids.walk.iter().enumerate().filter(|c| *c.1 != WALK_NONE) {
            let color = if v == WALK_CROSSING { CROSSING } else { PAVEMENT };
            let c = Ground::cell(grids.corners[i], i % w, i / w, crate::doc::map::origin(s));
            let c = c.map(|p| m.transform_point3(p));
            let [nw, ne, sw, se] = c;
            let vertex = |p: Vec3| Vertex { pos: p.to_array(), color, uv: [0.0; 2] };
            layer.faces(None).extend([nw, sw, se, nw, se, ne].map(vertex));
            for (a, b) in [(nw, ne), (ne, se), (se, sw), (sw, nw), (nw, se)] {
                line(&mut layer.edges, a, b, color);
            }
        }
        let layer = Arc::new(layer);
        state.traffic.walk = Some((grids, layer.clone()));
        layer
    }

    pub(super) fn traffic_panel(&mut self, ui: &Ui, id: usize) {
        ui.text("Traffic");
        for (label, m) in [("Draw", Mode::Draw), ("Edit", Mode::Edit)] {
            if ui.radio_button_bool(label, self.traffic.mode == m) {
                self.traffic.mode = m;
            }
            #[cfg(test)]
            super::tests::record_item(ui, label);
            ui.same_line();
        }
        ui.new_line();
        let Some(s) = self.scene(id) else { return };
        ui.text(format!("{} nodes, {} roads", s.traffic.nodes.len(), s.traffic.links.len()));
        let chosen = self.maps.get(&id).and_then(|m| m.traffic.chosen);
        ui.separator();
        match chosen {
            Some(Pick::Node(n)) => self.node_panel(ui, id, &s, n),
            Some(Pick::Road(a, b)) => self.road_panel(ui, id, &s, a, b),
            None => ui.text_disabled("Click: a node, or a road"),
        }
        if self.traffic.mode == Mode::Draw {
            ui.separator();
            ui.text_disabled("New roads");
            let r = &mut self.traffic.road;
            let mut l = Link { a: 0, b: 0, ab: r.ab, ba: r.ba, width: r.width, speed: r.speed };
            if link_form(ui, &mut l) {
                *r = NewRoad { ab: l.ab, ba: l.ba, width: l.width, speed: l.speed };
            }
            ui.text_disabled("Escape ends the road");
        }
    }

    fn node_panel(&mut self, ui: &Ui, id: usize, s: &Scene, n: u16) {
        let Some(node) = s.traffic.node(n) else { return };
        ui.text(format!("Node {n}"));
        let mut new = *node;
        ui.text_disabled("Height (m)");
        metres(ui, "##y", &mut new.y, 0.25);
        ui.text_disabled("Radius (m), 0: computed");
        metres(ui, "##radius", &mut new.radius, 0.5);
        ui.checkbox_flags("No turns", &mut new.flags, NODE_NO_TURNS);
        if new != *node {
            self.edit_scene(id, |s| traffic::node_mut(s, n).map(|x| *x = new));
        }
        if wide_button(ui, "Put on the ground") {
            self.edit_scene(id, |s| traffic::drop_node(s, n));
        }
        self.choice_buttons(ui, id, Pick::Node(n));
    }

    fn road_panel(&mut self, ui: &Ui, id: usize, s: &Scene, a: u16, b: u16) {
        let Some(old) = traffic::road(&s.traffic, a, b).copied() else { return };
        ui.text(format!("Road {a} - {b}"));
        let mut l = old;
        if link_form(ui, &mut l) && l != old {
            self.edit_scene(id, |s| {
                let links = &mut Arc::make_mut(&mut s.traffic).links;
                links.iter_mut().filter(|x| **x == old).for_each(|x| *x = l);
            });
        }
        if wide_button(ui, "Split")
            && let Some(n) = self.edit_scene(id, |s| traffic::split(s, a, b)).flatten()
            && let Some(m) = self.maps.get_mut(&id)
        {
            m.traffic.chosen = Some(Pick::Node(n));
            return;
        }
        self.choice_buttons(ui, id, Pick::Road(a, b));
    }

    fn choice_buttons(&mut self, ui: &Ui, id: usize, p: Pick) {
        let delete = wide_button(ui, "Delete##traffic");
        let end = wide_button(ui, "Deselect");
        if delete {
            self.edit_scene(id, |s| traffic::remove(s, p));
        }
        if let Some(m) = self.maps.get_mut(&id).filter(|_| delete || end) {
            m.traffic.chosen = None;
        }
    }

    pub(super) fn walk_panel(&mut self, ui: &Ui, id: usize) {
        ui.text("Walk");
        let all = [("Pavement", WALK_PAVEMENT), ("Crossing", WALK_CROSSING), ("None", WALK_NONE)];
        for (label, v) in all {
            if ui.radio_button_bool(label, self.traffic.walk == v) {
                self.traffic.walk = v;
            }
        }
        ui.text_disabled("Radius (m), 0: one cell");
        ui.set_next_item_width(-1.0);
        ui.slider_config("##walk", 0.0, 32.0)
            .display_format("%.1f")
            .build(&mut self.traffic.radius);
        ui.separator();
        self.material_list(ui);
        if wide_button(ui, "Fill this material") {
            let (m, v) = (self.material.clone(), self.traffic.walk);
            let Some(mut s) = self.scene(id) else { return };
            if terrain::fill_walk(&mut s.grids, &s.file.terrain.materials, &m, v) {
                self.edit_scene(id, |x| x.grids = s.grids);
            }
        }
    }

    pub(super) fn is_traffic_tool(&self) -> bool {
        matches!(self.tool, Tool::Traffic | Tool::Walk)
    }
}

/// A length of the file, shown in metres.
fn metres(ui: &Ui, label: &str, v: &mut u16, step: f64) {
    let mut m = f64::from(*v) / UNITS;
    ui.set_next_item_width(-1.0);
    if ui.input_scalar(label, &mut m).step(step).display_format("%.2f").build() {
        *v = quart16_formats::traffic::units(m);
    }
}

/// The lanes, the width and the speed of a road. Returns whether they changed to something
/// valid.
fn link_form(ui: &Ui, l: &mut Link) -> bool {
    let old = *l;
    let int = |label: &str, text: &str, v: u8, max: u8| {
        let mut n = i32::from(v);
        ui.text_disabled(text);
        ui.set_next_item_width(-1.0);
        ui.input_int(label, &mut n).step(1).build();
        n.clamp(0, i32::from(max)) as u8
    };
    l.ab = int("##ab", "Lanes forwards", l.ab, MAX_LANES);
    l.ba = int("##ba", "Lanes backwards", l.ba, MAX_LANES);
    let mut w = u16::from(l.width);
    ui.text_disabled("Width of a lane (m)");
    metres(ui, "##width", &mut w, 0.5);
    l.width = w.clamp(u16::from(*LANE_WIDTHS.start()), u16::from(*LANE_WIDTHS.end())) as u8;
    l.speed = int("##speed", "Limit (m/s), 0: none", l.speed, MAX_SPEED);
    if l.ab + l.ba == 0 {
        (l.ab, l.ba) = (old.ab, old.ba);
    }
    *l != old
}

/// A road: its middle, its edges, and an arrow on each lane.
fn road_lines(out: &mut Lines, l: &Link, a: Vec3, b: Vec3, color: [f32; 3]) {
    let d = Vec3::new(b.x - a.x, 0.0, b.z - a.z).normalize_or_zero();
    let right = Vec3::new(-d.z, 0.0, d.x);
    line(out, a, b, color);
    let half = right * traffic::half_width(l);
    line(out, a + half, b + half, color.map(|c| c * 0.5));
    line(out, a - half, b - half, color.map(|c| c * 0.5));
    for (n, other, side) in [(l.ab, l.ba, 1.0), (l.ba, l.ab, -1.0)] {
        let middle = if other == 0 { f32::from(n) / 2.0 } else { 0.0 };
        for k in 0..n {
            let off = (f32::from(k) + 0.5 - middle) * f32::from(l.width) / UNITS as f32;
            let c = (a + b) * 0.5 + right * off * side;
            let tip = c + d * side;
            line(out, c - d * side, tip, LANE);
            line(out, tip, c + right * 0.5, LANE);
            line(out, tip, c - right * 0.5, LANE);
        }
    }
}
