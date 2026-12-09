//! The tools that work on the terrain with a brush: the displacement and, on a map, the
//! texture application.

use std::sync::Arc;

use glam::{Vec2, Vec3};
use imgui::Ui;
use quart16_formats::terrain::TerrainGrids;

use super::map::{MapState, Tool};
use super::views::PaneInput;
use super::{Editor, dialogs::color_of};
use crate::doc::content::Scene;
use crate::doc::map;
use crate::doc::terrain::{self, MAX_SLOPES, Mode, Paint, Stroke};
use crate::geom::camera::Kind;
use crate::geom::pick::Ray;
use crate::view::{Lines, line};

/// Share of the radius the mouse moves between two dabs.
const SPACING: f32 = 0.2;
/// Seconds between two dabs when the mouse does not move.
const RATE: f32 = 0.12;
const RING: usize = 48;

/// A stroke that is not finished.
pub enum Work {
    Shape { stroke: Stroke, last: Vec2, since: f32 },
    Paint { grids: Arc<TerrainGrids>, materials: Vec<String>, changed: bool },
    Walk { grids: Arc<TerrainGrids>, changed: bool },
}

impl Work {
    pub fn grids(&self) -> &Arc<TerrainGrids> {
        match self {
            Work::Shape { stroke, .. } => &stroke.grids,
            Work::Paint { grids, .. } | Work::Walk { grids, .. } => grids,
        }
    }

    pub fn materials(&self, s: &Scene) -> Vec<String> {
        match self {
            Work::Shape { .. } | Work::Walk { .. } => s.file.terrain.materials.clone(),
            Work::Paint { materials, .. } => materials.clone(),
        }
    }
}

/// Where the mouse is on the ground: in the top view and in the camera view.
pub(super) fn ground_point(state: &MapState, p: &PaneInput) -> Option<Vec2> {
    match p.kind {
        Kind::Top => {
            let (u, v) = p.kind.axes();
            let at = p.plane();
            let w = u * at.x + v * at.y;
            Some(Vec2::new(w.x, w.z))
        }
        Kind::Camera => {
            let ray = Ray::through(p.free.matrix(p.size), p.size, p.mouse);
            let at = ray.at(state.ground_hit(&ray)?);
            Some(Vec2::new(at.x, at.z))
        }
        _ => None,
    }
}

impl Editor {
    pub(super) fn brush_tool(
        &mut self,
        ui: &Ui,
        id: usize,
        s: &Scene,
        state: &mut MapState,
        p: &PaneInput,
    ) {
        if p.hovered && ui.io().mouse_wheel != 0.0 && ui.io().key_ctrl {
            let k = 1.1f32.powf(ui.io().mouse_wheel);
            self.brush.radius = (self.brush.radius * k).clamp(1.0, 64.0);
        }
        let size = s.file.size;
        let at = ground_point(state, p);
        if p.pressed
            && let Some(at) = at
        {
            if self.tool == Tool::Texture && ui.io().key_alt {
                self.lift(s, at);
                return;
            }
            let work = match self.tool {
                Tool::Displacement => {
                    let level = map::ground(s, at.x, at.y);
                    let stroke = Stroke::new(&s.grids, size, level);
                    Work::Shape { stroke, last: at + self.brush.radius, since: RATE }
                }
                Tool::Walk => Work::Walk { grids: s.grids.clone(), changed: false },
                _ => Work::Paint {
                    grids: s.grids.clone(),
                    materials: s.file.terrain.materials.clone(),
                    changed: false,
                },
            };
            state.work = Some(work);
            state.work_slot = p.slot;
        }
        if state.work.is_none() || state.work_slot != p.slot {
            return;
        }
        if p.held
            && let Some(at) = at
        {
            let mut brush = self.brush;
            // Shift does the opposite.
            brush.mode = match (brush.mode, ui.io().key_shift) {
                (Mode::Raise, true) => Mode::Lower,
                (Mode::Lower, true) => Mode::Raise,
                (m, _) => m,
            };
            let (paint, radius) = (self.paint(), self.paint_radius);
            match &mut state.work {
                Some(Work::Shape { stroke, last, since }) => {
                    *since += ui.io().delta_time;
                    if at.distance(*last) > brush.radius * SPACING || *since >= RATE {
                        stroke.dab(&brush, at + map::origin(s));
                        (*last, *since) = (at, 0.0);
                    }
                }
                Some(Work::Paint { grids, materials, changed }) => {
                    if let Some(what) = paint {
                        let at = at + map::origin(s);
                        *changed |= terrain::paint(grids, materials, size, at, radius, &what);
                    }
                }
                Some(Work::Walk { grids, changed }) => {
                    let (r, v) = (self.traffic.radius, self.traffic.walk);
                    *changed |= terrain::paint_walk(grids, size, at + map::origin(s), r, v);
                }
                None => {}
            }
        }
        if p.released || !p.held {
            match state.work.take() {
                Some(Work::Shape { stroke, .. }) if stroke.changed => {
                    self.edit_scene(id, |s| s.grids = stroke.grids);
                }
                Some(Work::Walk { grids, changed: true }) => {
                    self.edit_scene(id, |s| s.grids = grids);
                }
                Some(Work::Paint { grids, materials, changed: true }) => {
                    self.edit_scene(id, |s| {
                        s.grids = grids;
                        s.file.terrain.materials = materials;
                    });
                }
                _ => {}
            }
        }
    }

    fn paint(&self) -> Option<Paint> {
        match self.no_draw {
            true => Some(Paint::NoDraw),
            false if self.material.is_empty() => None,
            false => Some(Paint::Material { name: self.material.clone(), water: self.water }),
        }
    }

    /// Takes the material of a cell.
    fn lift(&mut self, s: &Scene, at: Vec2) {
        let cell = terrain::cell_at(s.file.size, at + map::origin(s));
        let found = cell.and_then(|c| s.file.terrain.materials.get(s.grids.ground[c] as usize));
        if let Some(m) = found {
            self.material = m.clone();
            self.no_draw = false;
        }
    }

    /// The edge of the brush, on the ground.
    pub(super) fn brush_ring(&self, s: &Scene, state: &MapState, panes: &[PaneInput]) -> Lines {
        let mut out = Lines::new();
        let radius = match self.tool {
            Tool::Displacement => self.brush.radius,
            Tool::Texture => self.paint_radius.max(0.5),
            Tool::Walk => self.traffic.radius.max(0.5),
            _ => return out,
        };
        let over = panes.iter().find(|p| p.hovered);
        let Some(c) = over.and_then(|p| ground_point(state, p)) else { return out };
        let at = |k: usize| {
            let a = k as f32 / RING as f32 * std::f32::consts::TAU;
            let p = c + Vec2::from_angle(a) * radius;
            Vec3::new(p.x, map::ground(s, p.x, p.y) + 0.05, p.y)
        };
        (0..RING).for_each(|k| line(&mut out, at(k), at(k + 1), [1.0; 3]));
        out
    }

    pub(super) fn displacement_panel(&mut self, ui: &Ui, id: usize) {
        ui.text("Displacement");
        for (m, label) in Mode::ALL {
            if ui.radio_button_bool(label, self.brush.mode == m) {
                self.brush.mode = m;
            }
        }
        let w = ui.push_item_width(-1.0);
        ui.text_disabled("Radius (m)");
        ui.slider_config("##radius", 1.0, 32.0)
            .display_format("%.1f")
            .build(&mut self.brush.radius);
        if self.brush.mode == Mode::Height {
            ui.text_disabled("Height, y (m)");
            let mut h = self.brush.height;
            if ui
                .input_float("##height", &mut h)
                .step(0.25)
                .step_fast(1.0)
                .display_format("%.2f")
                .build()
            {
                // The terrain goes in 0.25 m steps, from 0 to 63.75 m.
                self.brush.height = ((h / 0.25).round() * 0.25).clamp(0.0, 63.75);
            }
        } else {
            ui.text_disabled("Force (m)");
            let force = &mut self.brush.force;
            ui.slider_config("##force", 0.05, 2.0).display_format("%.2f").build(force);
        }
        w.end();
        ui.checkbox("Weld corners", &mut self.brush.weld);
        ui.text_disabled("Shift: raise / lower");
        ui.separator();
        if let Some(s) = self.scene(id) {
            let n = terrain::most_slopes(&s.grids, s.file.size);
            ui.text("Slopes of a chunk:");
            ui.text(format!("{n} / {MAX_SLOPES}"));
            ui.text_colored([1.0, 0.5, 0.25, 1.0], "Orange: a wall (> 45 deg)");
        }
    }

    /// The list of the materials, and the one in use.
    pub(super) fn material_list(&mut self, ui: &Ui) {
        ui.text_disabled("Current material");
        ui.set_next_item_width(-1.0);
        let materials = self.materials();
        if let Some(_c) = ui.begin_combo("##material", &self.material) {
            for (name, m) in &materials {
                let [r, g, b] = color_of(m);
                ui.color_button(format!("##{name}"), [r, g, b, 1.0]);
                ui.same_line();
                if ui.selectable_config(name).selected(*name == self.material).build() {
                    self.material = name.clone();
                    self.no_draw = false;
                }
            }
        }
    }

    pub(super) fn paint_panel(&mut self, ui: &Ui) {
        ui.text("Texture application");
        self.material_list(ui);
        ui.checkbox("nodraw", &mut self.no_draw);
        ui.checkbox("water", &mut self.water);
        if ui.is_item_hovered() {
            ui.tooltip_text("Painted cells are water: whoever stands there drowns");
        }
        ui.text_disabled("Radius (m), 0: one cell");
        ui.set_next_item_width(-1.0);
        ui.slider_config("##radius", 0.0, 32.0)
            .display_format("%.1f")
            .build(&mut self.paint_radius);
        ui.text_disabled("Alt+click: take a material");
    }
}
