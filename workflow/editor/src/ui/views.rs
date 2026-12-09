//! The four views of a scene or an object: layout, navigation, the menu of each view.

use glam::{Vec2, Vec3};
use imgui::{ButtonFlags, ItemHoveredFlags, MouseButton, MouseCursor, StyleVar, TextureId, Ui};

use super::{Keys, Output};
use crate::geom::camera::{Free, Kind, Ortho};
use crate::geom::pick::Ray;
use crate::view::{Request, SLOTS};

/// Space between the views, which also resizes them.
const GAP: f32 = 4.0;
/// Where the ray of a 2D view starts, in metres: above and around any map.
const FAR: f32 = 10000.0;
/// Metres per second of the free camera, at first.
pub const FLY_SPEED: f32 = 12.0;
/// The speeds the camera's speed button offers, and the limits of its slider.
const SPEEDS: [f32; 7] = [3.0, 6.0, 12.0, 24.0, 48.0, 96.0, 192.0];
const SPEED_RANGE: (f32, f32) = (1.0, 500.0);
/// How far the camera view draws the terrain at first, metres, and the limits of its slider.
pub const DRAW_DISTANCE: f32 = 500.0;
const DISTANCE_RANGE: (f32, f32) = (50.0, 2000.0);
/// Zoom factor of one notch of the wheel.
const ZOOM_STEP: f32 = 1.15;

struct Pane {
    kind: Kind,
    ortho: Ortho,
}

/// What the mouse does over a view, for the tools.
#[derive(Clone)]
pub struct PaneInput {
    pub slot: usize,
    pub kind: Kind,
    pub size: Vec2,
    /// From the top left corner of the view, in points.
    pub mouse: Vec2,
    pub hovered: bool,
    /// Over it even while something else is dragged.
    pub over: bool,
    /// The left button: pressed this frame, held since it was pressed here, released.
    pub pressed: bool,
    pub held: bool,
    pub released: bool,
    pub double: bool,
    pub free: Free,
    pub ortho: Ortho,
}

impl PaneInput {
    /// What is under the mouse: from the eye, or from far in front of a 2D view.
    pub fn ray(&self) -> Ray {
        if self.kind == Kind::Camera {
            return Ray::through(self.free.matrix(self.size), self.size, self.mouse);
        }
        let (u, v) = self.kind.axes();
        let at = self.plane();
        let towards = u.cross(v);
        Ray { from: u * at.x + v * at.y + towards * FAR, dir: -towards }
    }

    /// The position of the mouse in the plane of a 2D view.
    pub fn plane(&self) -> Vec2 {
        self.ortho.plane_at(self.kind, self.size, self.mouse)
    }
}

pub struct Views {
    panes: [Pane; SLOTS],
    /// Shared by every pane that shows the camera.
    free: Free,
    /// Share of the area the left column and the top row take.
    split: [f32; 2],
    /// The only pane shown, if any.
    maximized: Option<usize>,
    /// Metres per second of the free camera; the editor keeps one for every document.
    pub speed: f32,
    /// How far the camera view draws the terrain, metres; the editor keeps one likewise.
    pub distance: f32,
}

impl Views {
    pub fn new() -> Self {
        let pane = |kind| Pane { kind, ortho: Ortho { center: Vec3::Y, zoom: 32.0 } };
        Self {
            panes: [Kind::Camera, Kind::Top, Kind::Left, Kind::Right].map(pane),
            free: Free {
                pos: Vec3::new(8.0, 7.0, 12.0),
                yaw: 0.6,
                pitch: -0.42,
                fov: crate::geom::camera::FOV_Y,
            },
            split: [0.5, 0.5],
            maximized: None,
            speed: FLY_SPEED,
            distance: DRAW_DISTANCE,
        }
    }

    pub fn free(&self) -> Free {
        self.free
    }

    pub fn free_mut(&mut self) -> &mut Free {
        &mut self.free
    }

    pub fn ortho_mut(&mut self, slot: usize) -> &mut Ortho {
        &mut self.panes[slot].ortho
    }

    /// Centres every view on a point.
    pub fn look_at(&mut self, p: Vec3) {
        self.panes.iter_mut().for_each(|x| x.ortho = Ortho { center: p, zoom: 32.0 });
        self.free.pos = p - self.free.forward() * 14.0;
    }

    /// Shows a whole box in every view of about `size` points.
    pub fn fit(&mut self, lo: Vec3, hi: Vec3, size: Vec2) {
        let r = ((hi - lo).max_element() * 0.5).max(0.25);
        let zoom = size.min_element().max(64.0) * 0.35 / r;
        let center = (lo + hi) * 0.5;
        self.panes.iter_mut().for_each(|x| x.ortho = Ortho { center, zoom });
        self.free.pos = center - self.free.forward() * r * 3.5;
    }

    /// Shows the views in the rectangle of size `area` at the cursor. Returns what the mouse
    /// does over each. Their textures are the ones from `first` on.
    #[expect(clippy::too_many_arguments)]
    pub fn show(
        &mut self,
        ui: &Ui,
        area: [f32; 2],
        textures: &[TextureId],
        first: usize,
        keys: Keys,
        grid: f32,
        out: &mut Output,
    ) -> Vec<PaneInput> {
        let origin = Vec2::from(ui.cursor_screen_pos());
        let area = Vec2::from(area).max(Vec2::splat(64.0));
        let mut over = None;
        let mut all = Vec::new();
        for i in 0..SLOTS {
            let texture = (first + i, textures.get(first + i).copied());
            if self.maximized.is_some_and(|m| m != i) {
                continue;
            }
            let (pos, size) = match self.maximized {
                Some(_) => (Vec2::ZERO, area),
                None => self.cell(i, area),
            };
            let (hovered, p) = self.pane(ui, i, origin + pos, size, texture, keys, grid, out);
            all.push(p);
            if hovered {
                over = Some(i);
            }
        }
        if self.maximized.is_none() {
            self.splitters(ui, origin, area);
        }
        if keys.maximize && !ui.io().want_text_input && !keys.modifier && over.is_some() {
            self.maximized = if self.maximized.is_some() { None } else { over };
        }
        all
    }

    /// Position and size of a pane.
    fn cell(&self, i: usize, area: Vec2) -> (Vec2, Vec2) {
        let first = ((area - GAP) * Vec2::from(self.split)).floor();
        let axis = |second: bool, a: f32, total: f32| {
            if second { (a + GAP, total - a - GAP) } else { (0.0, a) }
        };
        let (x, w) = axis(i % 2 == 1, first.x, area.x);
        let (y, h) = axis(i >= 2, first.y, area.y);
        (Vec2::new(x, y), Vec2::new(w, h))
    }

    fn splitters(&mut self, ui: &Ui, origin: Vec2, area: Vec2) {
        let first = ((area - GAP) * Vec2::from(self.split)).floor();
        for (axis, id, cursor) in
            [(0, "##split_x", MouseCursor::ResizeEW), (1, "##split_y", MouseCursor::ResizeNS)]
        {
            let (mut pos, mut size) = (origin, area);
            pos[axis] += first[axis];
            size[axis] = GAP;
            ui.set_cursor_screen_pos(pos.to_array());
            ui.invisible_button(id, size.to_array());
            if ui.is_item_hovered() || ui.is_item_active() {
                ui.set_mouse_cursor(Some(cursor));
            }
            if ui.is_item_active() {
                let mouse = ui.io().mouse_pos[axis] - origin[axis];
                self.split[axis] = (mouse / area[axis]).clamp(0.1, 0.9);
            }
        }
    }

    /// One view. Returns whether the mouse is over it, and what it does.
    #[allow(clippy::too_many_arguments)]
    fn pane(
        &mut self,
        ui: &Ui,
        slot: usize,
        pos: Vec2,
        size: Vec2,
        (texture, image): (usize, Option<TextureId>),
        keys: Keys,
        grid: f32,
        out: &mut Output,
    ) -> (bool, PaneInput) {
        let _id = ui.push_id_usize(slot);
        let (a, b) = (pos.to_array(), (pos + size).to_array());

        // The name of the view opens its menu. It is laid over the view but comes first, since
        // ImGui gives the mouse to the first of two widgets that overlap.
        let label = self.panes[slot].kind.label();
        let label_size = Vec2::from(ui.calc_text_size(label)) + Vec2::new(12.0, 6.0);
        ui.set_cursor_screen_pos(a);
        if ui.invisible_button("label", label_size.to_array()) {
            ui.open_popup("kind");
        }
        let label_hovered = ui.is_item_hovered();
        // The speed of the camera, next to its name.
        let speed_label = format!("{} m/s", self.speed.round());
        let speed_size = Vec2::new(ui.calc_text_size(&speed_label)[0] + 12.0, label_size.y);
        let speed_pos = pos + Vec2::new(label_size.x + 2.0, 0.0);
        let camera = self.panes[slot].kind == Kind::Camera;
        let mut speed_hovered = false;
        if camera {
            ui.set_cursor_screen_pos(speed_pos.to_array());
            if ui.invisible_button("speed", speed_size.to_array()) {
                ui.open_popup("speed");
            }
            speed_hovered = ui.is_item_hovered();
            if speed_hovered {
                ui.tooltip_text("Speed of the camera");
            }
        }

        ui.set_cursor_screen_pos(a);
        let buttons = ButtonFlags::MOUSE_BUTTON_LEFT
            | ButtonFlags::MOUSE_BUTTON_RIGHT
            | ButtonFlags::MOUSE_BUTTON_MIDDLE;
        ui.invisible_button_flags("view", size.to_array(), buttons);
        let (hovered, active) = (ui.is_item_hovered(), ui.is_item_active());
        let over =
            ui.is_item_hovered_with_flags(ItemHoveredFlags::ALLOW_WHEN_BLOCKED_BY_ACTIVE_ITEM);
        let released = ui.is_item_deactivated() && ui.is_mouse_released(MouseButton::Left);
        let io = ui.io();
        let mouse = Vec2::from(io.mouse_pos) - pos;
        let delta = Vec2::from(io.mouse_delta);
        let dragging = |b| active && ui.is_mouse_down(b);
        let looking = dragging(MouseButton::Right);
        let panning = looking || dragging(MouseButton::Middle);

        let pane = &mut self.panes[slot];
        if pane.kind == Kind::Camera {
            if looking {
                self.free.look(delta + Vec2::from(keys.look));
                out.looking = true;
            }
            if hovered && io.mouse_wheel != 0.0 {
                self.free.fly(Vec3::Z * io.mouse_wheel * self.speed / FLY_SPEED);
            }
            if (hovered || active) && !io.want_text_input && !keys.modifier && !io.key_shift {
                let axis = |plus: bool, minus: bool| f32::from(plus) - f32::from(minus);
                let d = Vec3::new(
                    axis(keys.right, keys.left),
                    axis(keys.up, keys.down),
                    axis(keys.forward, keys.back),
                );
                if d != Vec3::ZERO {
                    self.free.fly(d.normalize() * self.speed * io.delta_time.min(0.1));
                    out.animating = true;
                }
            }
        } else {
            if panning {
                pane.ortho.pan(pane.kind, delta);
            }
            if hovered && io.mouse_wheel != 0.0 {
                let factor = ZOOM_STEP.powf(io.mouse_wheel);
                pane.ortho.zoom_at(pane.kind, size, mouse, factor);
            }
        }

        let draw = ui.get_window_draw_list();
        match image {
            Some(t) => draw.add_image(t, a, b).build(),
            // The texture exists from the next frame on.
            None => out.animating = true,
        }
        if hovered || active {
            draw.add_rect(a, b, [0.24, 0.435, 0.706, 1.0]).build();
        }
        let back = if label_hovered { [0.24, 0.435, 0.706, 1.0] } else { [0.0, 0.0, 0.0, 0.8] };
        draw.add_rect(a, (pos + label_size).to_array(), back).filled(true).build();
        draw.add_text((pos + Vec2::new(6.0, 3.0)).to_array(), [1.0; 4], label);
        if camera {
            let back = if speed_hovered { [0.24, 0.435, 0.706, 1.0] } else { [0.0, 0.0, 0.0, 0.8] };
            let end = (speed_pos + speed_size).to_array();
            draw.add_rect(speed_pos.to_array(), end, back).filled(true).build();
            let text = (speed_pos + Vec2::new(6.0, 3.0)).to_array();
            draw.add_text(text, [1.0; 4], &speed_label);
        }
        drop(draw);

        // The main window has no padding nor spacing: a menu needs some.
        let _padding = ui.push_style_var(StyleVar::WindowPadding([8.0, 8.0]));
        let _spacing = ui.push_style_var(StyleVar::ItemSpacing([6.0, 4.0]));
        let (speed, distance) = (&mut self.speed, &mut self.distance);
        ui.popup("speed", || {
            ui.text("Speed of the camera");
            for v in SPEEDS {
                let label = format!("{v} m/s");
                if ui.menu_item_config(&label).selected((*speed - v).abs() < 0.5).build() {
                    *speed = v;
                }
            }
            ui.slider_config("##speed", SPEED_RANGE.0, SPEED_RANGE.1)
                .display_format("%.0f m/s")
                .flags(imgui::SliderFlags::LOGARITHMIC)
                .build(speed);
            ui.separator();
            ui.text("Terrain drawn up to");
            ui.slider_config("##distance", DISTANCE_RANGE.0, DISTANCE_RANGE.1)
                .display_format("%.0f m")
                .flags(imgui::SliderFlags::LOGARITHMIC)
                .build(distance);
        });
        ui.popup("kind", || {
            for kind in Kind::ALL {
                if ui.menu_item_config(kind.label()).selected(kind == pane.kind).build() {
                    pane.kind = kind;
                }
            }
        });
        let scale = io.display_framebuffer_scale[0];
        let (kind, ortho) = (pane.kind, pane.ortho);
        out.views.push(Request {
            slot,
            texture,
            pos,
            kind,
            size,
            scale,
            free: self.free,
            ortho,
            grid,
            sky: [0.0; 3],
            floor: true,
            layers: Vec::new(),
            overlay: Vec::new(),
        });
        let input = PaneInput {
            slot,
            kind,
            size,
            mouse,
            hovered,
            over,
            pressed: hovered && ui.is_mouse_clicked(MouseButton::Left),
            held: active && ui.is_mouse_down(MouseButton::Left),
            released,
            double: hovered && ui.is_mouse_double_clicked(MouseButton::Left),
            free: self.free,
            ortho,
        };
        (hovered || label_hovered, input)
    }
}
