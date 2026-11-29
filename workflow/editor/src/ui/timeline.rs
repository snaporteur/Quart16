//! A time line: tracks of keys under a ruler, with a play head.

use imgui::{MouseButton, StyleVar, Ui};

const NAMES: f32 = 110.0;
const RULER: f32 = 20.0;
const ROW: f32 = 20.0;
/// Times land on these steps.
pub const STEP: f64 = 0.05;
const GRAB: f32 = 6.0;

pub struct Track {
    pub name: String,
    pub color: [f32; 3],
    /// The time of each key, and how long it lasts.
    pub keys: Vec<(f64, f64)>,
}

#[derive(Default)]
pub struct Timeline {
    pub time: f64,
    pub playing: bool,
    /// How many times wider than the window.
    zoom: f32,
    /// The selected keys: track and number.
    pub selection: Vec<(usize, usize)>,
    drag: Option<Drag>,
}

enum Drag {
    Scrub,
    /// Keys, from a time.
    Keys {
        from: f64,
        by: f64,
        copy: bool,
    },
}

/// What is asked for, beside the selection and the play head.
pub enum Act {
    Move { by: f64, copy: bool },
    Add { track: usize, t: f64 },
}

pub fn snap(t: f64) -> f64 {
    ((t / STEP).round() * STEP * 1000.0).round() / 1000.0
}

impl Timeline {
    /// Moves the play head. At the end it stops, or starts again.
    pub fn advance(&mut self, dt: f32, duration: f64, again: bool) {
        if !self.playing {
            return;
        }
        self.time += f64::from(dt);
        if self.time >= duration {
            match again && duration > 0.0 {
                true => self.time %= duration,
                false => (self.time, self.playing) = (duration, false),
            }
        }
    }

    /// The buttons that play. Returns nothing: they change the play head.
    pub fn buttons(&mut self, ui: &Ui, duration: f64) {
        if ui.button(if self.playing { "Pause" } else { "Play" }) {
            self.toggle(duration);
        }
        #[cfg(test)]
        super::tests::record_item(ui, "play");
        ui.same_line();
        if ui.button("|<") {
            self.time = 0.0;
        }
        ui.same_line();
        ui.align_text_to_frame_padding();
        ui.text(format!("{:.2} / {duration:.2} s", self.time));
        ui.same_line();
        ui.set_next_item_width(80.0);
        let mut z = self.zoom.max(1.0);
        ui.slider_config("##zoom", 1.0, 20.0).display_format("x%.1f").build(&mut z);
        self.zoom = z;
    }

    pub fn toggle(&mut self, duration: f64) {
        self.playing = !self.playing;
        if self.playing && self.time >= duration {
            self.time = 0.0;
        }
    }

    pub fn show(&mut self, ui: &Ui, width: f32, tracks: &[Track], duration: f64) -> Option<Act> {
        self.time = self.time.clamp(0.0, duration.max(0.0));
        self.selection.retain(|s| tracks.get(s.0).is_some_and(|t| s.1 < t.keys.len()));
        let height = RULER + ROW * tracks.len() as f32;
        let mut act = None;
        let _p = ui.push_style_var(StyleVar::WindowPadding([0.0, 0.0]));
        let room = ui.content_region_avail()[1];
        ui.child_window("time").size([width, room]).build(|| {
            let [x, y] = ui.cursor_screen_pos();
            let draw = ui.get_window_draw_list();
            for (k, t) in tracks.iter().enumerate() {
                let at = [x + 4.0, y + RULER + ROW * k as f32 + 3.0];
                draw.add_text(at, [0.8, 0.8, 0.8, 1.0], &t.name);
            }
            drop(draw);
            ui.set_cursor_screen_pos([x + NAMES, y]);
            let view = (ui.content_region_avail()[0]).max(50.0);
            ui.child_window("lanes")
                .size([view, height + 16.0])
                .horizontal_scrollbar(true)
                .build(|| act = self.lanes(ui, view, height, tracks, duration));
        });
        act
    }

    fn lanes(
        &mut self,
        ui: &Ui,
        view: f32,
        height: f32,
        tracks: &[Track],
        duration: f64,
    ) -> Option<Act> {
        const EDGE: f32 = 8.0;
        let width = (view * self.zoom.max(1.0)).max(50.0);
        let scale = (width - 2.0 * EDGE) / duration.max(0.001) as f32;
        let origin = ui.cursor_screen_pos();
        ui.invisible_button("lanes", [width, height]);
        let (hovered, active) = (ui.is_item_hovered(), ui.is_item_active());
        let mouse = ui.io().mouse_pos;
        let at = f64::from((mouse[0] - origin[0] - EDGE) / scale).clamp(0.0, duration.max(0.0));
        let row = (mouse[1] - origin[1] - RULER) / ROW;
        let row = (row >= 0.0 && (row as usize) < tracks.len()).then_some(row as usize);
        let x_of = |t: f64| origin[0] + EDGE + t as f32 * scale;
        let key = row.and_then(|r| {
            let near = |k: &(usize, &(f64, f64))| {
                let (a, b) = (x_of(k.1.0), x_of(k.1.0 + k.1.1));
                mouse[0] >= a - GRAB && mouse[0] <= b.max(a) + GRAB
            };
            let found = tracks[r].keys.iter().enumerate().filter(near);
            let d = |k: &(f64, f64)| (x_of(k.0) - mouse[0]).abs();
            found.min_by(|a, b| d(a.1).total_cmp(&d(b.1))).map(|k| (r, k.0))
        });
        let io = ui.io();
        let add = if cfg!(target_os = "macos") { io.key_super } else { io.key_ctrl };
        let mut act = None;
        if hovered && ui.is_mouse_clicked(MouseButton::Left) {
            match (row, key) {
                (Some(track), None) if ui.is_mouse_double_clicked(MouseButton::Left) => {
                    act = Some(Act::Add { track, t: snap(at) });
                }
                (_, Some(k)) => {
                    match (self.selection.contains(&k), add) {
                        (true, true) => self.selection.retain(|s| *s != k),
                        (false, true) => self.selection.push(k),
                        (false, false) => self.selection = vec![k],
                        (true, false) => {}
                    }
                    self.time = tracks[k.0].keys[k.1].0;
                    self.drag = Some(Drag::Keys { from: at, by: 0.0, copy: io.key_shift });
                }
                (Some(_), None) => {
                    self.selection.clear();
                    self.drag = None;
                }
                (None, None) => self.drag = Some(Drag::Scrub),
            }
            self.playing = false;
        }
        let first = self.selection.first().map_or(0.0, |s| tracks[s.0].keys[s.1].0);
        match &mut self.drag {
            Some(Drag::Scrub) if active => self.time = at,
            Some(Drag::Keys { from, by, .. }) if active => {
                // The first key lands on a step, inside the line.
                let moved = (at - *from).abs() * f64::from(scale) > 3.0 || *by != 0.0;
                *by = if moved {
                    snap((first + at - *from).clamp(0.0, duration)) - first
                } else {
                    0.0
                };
            }
            Some(Drag::Keys { by, copy, .. }) => {
                if *by != 0.0 {
                    act = Some(Act::Move { by: *by, copy: *copy });
                    self.time = (first + *by).clamp(0.0, duration.max(0.0));
                }
                self.drag = None;
            }
            _ => self.drag = None,
        }
        let by = match &self.drag {
            Some(Drag::Keys { by, .. }) => *by,
            _ => 0.0,
        };
        let draw = ui.get_window_draw_list();
        // Ruler.
        let step = [0.1, 0.2, 0.5, 1.0, 2.0, 5.0, 10.0, 30.0, 60.0, 300.0, 600.0];
        let step = step.into_iter().find(|s| *s as f32 * scale > 45.0).unwrap_or(600.0);
        let mut k = 0;
        while f64::from(k) * step <= duration && k < 2000 {
            let t = f64::from(k) * step;
            let x = x_of(t);
            draw.add_line([x, origin[1]], [x, origin[1] + height], [0.2, 0.2, 0.2, 1.0]).build();
            let text = if step < 1.0 { format!("{t:.1}") } else { format!("{t:.0}") };
            draw.add_text([x + 3.0, origin[1] + 2.0], [0.6, 0.6, 0.6, 1.0], text);
            k += 1;
        }
        for (r, t) in tracks.iter().enumerate() {
            let y = origin[1] + RULER + ROW * r as f32;
            draw.add_line([origin[0], y], [origin[0] + width, y], [0.22, 0.22, 0.22, 1.0]).build();
            for (n, &(at, len)) in t.keys.iter().enumerate() {
                let chosen = self.selection.contains(&(r, n));
                let x = x_of(if chosen { at + by } else { at });
                let [cr, cg, cb] = t.color;
                let c = [cr, cg, cb, 1.0];
                if len > 0.0 {
                    let end = [x + len as f32 * scale, y + ROW - 4.0];
                    draw.add_rect([x, y + 4.0], end, [cr, cg, cb, 0.35]).filled(true).build();
                }
                let mid = y + ROW * 0.5;
                let side = if chosen { 6.0 } else { 5.0 };
                let c = if chosen { [1.0, 1.0, 1.0, 1.0] } else { c };
                let p = [[x, mid - side], [x + side, mid], [x, mid + side], [x - side, mid]];
                draw.add_triangle(p[0], p[1], p[2], c).filled(true).build();
                draw.add_triangle(p[0], p[2], p[3], c).filled(true).build();
                #[cfg(test)]
                super::tests::record(&format!("key {r} {n}"), [x, mid]);
            }
            #[cfg(test)]
            super::tests::record(&format!("lane {r}"), [x_of(duration * 0.5), y + ROW * 0.5]);
        }
        #[cfg(test)]
        super::tests::record("ruler", [x_of(duration * 0.5), origin[1] + 8.0]);
        let x = x_of(self.time);
        draw.add_line([x, origin[1]], [x, origin[1] + height], [1.0, 0.35, 0.3, 1.0]).build();
        act
    }
}
