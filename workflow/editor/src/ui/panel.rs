//! The tab of a panel of the user interface: the screen of the calculator, where its widgets are
//! drawn, moved and resized. The window "Tool" has the grid, the order and the values of the
//! preview; the window "Properties" has the selected widget, or the panel without a selection.
//! What is dragged or typed is one step to undo, once the mouse is up.

use std::collections::BTreeMap;
use std::sync::Arc;

use imgui::{Key as K, MouseButton, Ui};
use tinyengine_formats::file::check_name;
use tinyengine_formats::ui::{
    Align, BUTTONS, Background, COMPARISONS, Panel, PanelType, SCREEN, Visible, Widget, WidgetType,
};

use super::dialogs::{Dialog, format_color, parse_color, wide_button};
use super::properties::{Names, label, outputs_list};
use super::shell::Panel as Window;
use super::{Editor, Input, Output, texture};
use crate::doc::content::{Content, Image};
use crate::doc::panel::{self as ops, Preview, Rect};
use crate::doc::project::{Asset, AssetKind};
use crate::doc::{Kind, files};

const TOOLS_W: f32 = 84.0;
/// Half the side of a handle, in points.
const HANDLE: f32 = 4.0;
const GRIDS: [i32; 5] = [1, 2, 4, 8, 16];

#[derive(Clone)]
enum Drag {
    /// Where the mouse was, and the panel then.
    Move([f32; 2], Box<Panel>),
    Resize([f32; 2], [i32; 2], Box<Panel>),
    /// A widget being drawn, or a rectangle that selects.
    Draw([i32; 2]),
    Select([i32; 2]),
}

pub struct PanelState {
    /// What a drag draws; none selects.
    tool: Option<WidgetType>,
    selection: Vec<usize>,
    drag: Option<Drag>,
    grid: i32,
    /// Points by pixel, 0: as large as the window allows.
    zoom: i32,
    values: BTreeMap<String, i32>,
    /// Another panel, shown under this one.
    behind: Option<String>,
    draft: Option<(Arc<Content>, Panel)>,
    names: Option<(u64, Arc<Names>)>,
    users: Option<(u64, String, Vec<String>)>,
}

impl Default for PanelState {
    fn default() -> Self {
        Self {
            tool: None,
            selection: Vec::new(),
            drag: None,
            grid: 2,
            zoom: 0,
            values: BTreeMap::new(),
            behind: None,
            draft: None,
            names: None,
            users: None,
        }
    }
}

impl PanelState {
    fn set(&mut self, from: &Arc<Content>, p: Panel) {
        self.draft = Some((from.clone(), p));
    }
}

/// The screen of the calculator in the window: its corner, and the points of a pixel.
#[derive(Clone, Copy)]
struct Screen {
    at: [f32; 2],
    zoom: f32,
}

impl Screen {
    fn point(&self, p: [i32; 2]) -> [f32; 2] {
        [0, 1].map(|k| self.at[k] + p[k] as f32 * self.zoom)
    }

    fn pixel(&self, p: [f32; 2]) -> [i32; 2] {
        [0, 1].map(|k| ((p[k] - self.at[k]) / self.zoom).floor() as i32)
    }

    fn corners(&self, [x, y, w, h]: Rect) -> ([f32; 2], [f32; 2]) {
        (self.point([x, y]), self.point([x + w, y + h]))
    }
}

fn color(c: &Option<String>, default: [f32; 3]) -> [f32; 4] {
    let [r, g, b] = c.as_deref().and_then(parse_color).unwrap_or(default);
    [r, g, b, 1.0]
}

/// The glyphs of the project's font, as the preview draws them.
struct Glyphs {
    image: Image,
    size: [i32; 2],
    chars: Vec<char>,
}

impl Glyphs {
    /// Each run of lit pixels of a glyph: its place in the glyph, and its length.
    fn runs(&self, c: char) -> Vec<([i32; 2], i32)> {
        let [w, h] = self.size;
        let find = |c| self.chars.iter().position(|x| *x == c);
        let Some(i) = find(c).or_else(|| find('?')) else { return Vec::new() };
        let columns = (self.image.size[0] as i32 / w.max(1)).max(1);
        let (cx, cy) = (i as i32 % columns * w, i as i32 / columns * h);
        let lit = |x: i32, y: i32| {
            let k = 4 * ((cy + y) as usize * self.image.size[0] as usize + (cx + x) as usize);
            self.image.rgba.get(k..k + 4).is_some_and(|p| p[3] >= 128 && p[1] >= 128)
        };
        let mut out = Vec::new();
        for y in 0..h {
            let mut x = 0;
            while x < w {
                let from = x;
                while x < w && lit(x, y) {
                    x += 1;
                }
                if x > from {
                    out.push(([from, y], x - from));
                }
                x += 1;
            }
        }
        out
    }
}

impl Editor {
    /// The panel of a document, with what is being changed.
    pub(super) fn panel(&self, id: usize) -> Option<Panel> {
        let d = self.docs.get(id)?;
        let Content::Panel(p) = &*d.history.now else { return None };
        let draft = self.panels.get(&id).and_then(|s| s.draft.as_ref());
        let draft = draft.filter(|x| Arc::ptr_eq(&x.0, &d.history.now));
        Some(draft.map_or_else(|| p.clone(), |x| x.1.clone()))
    }

    pub(super) fn flush_panels(&mut self) {
        for (id, s) in &mut self.panels {
            let Some((from, p)) = s.draft.take() else { continue };
            let Some(d) = self.docs.get_mut(*id) else { continue };
            if Arc::ptr_eq(&d.history.now, &from) && text(&Content::Panel(p.clone())) != text(&from)
            {
                d.history.edit(|c| *c = Content::Panel(p));
            }
        }
    }

    /// One step to undo.
    fn edit_panel<T>(&mut self, id: usize, f: impl FnOnce(&mut Panel) -> T) -> Option<T> {
        self.flush_panels();
        let mut out = None;
        self.docs.get_mut(id)?.history.edit(|c| {
            if let Content::Panel(p) = c {
                out = Some(f(p));
            }
        });
        out
    }

    pub(super) fn panel_copy(&mut self, id: usize) {
        let (Some(p), Some(s)) = (self.panel(id), self.panels.get(&id)) else { return };
        let mut list = s.selection.clone();
        list.sort_unstable();
        if !list.is_empty() {
            self.widgets = list.iter().filter_map(|&i| p.widgets.get(i).cloned()).collect();
        }
    }

    pub(super) fn panel_paste(&mut self, id: usize) {
        if self.widgets.is_empty() {
            return;
        }
        let (list, by) = (self.widgets.clone(), self.panels.entry(id).or_default().grid.max(4));
        if let Some(new) = self.edit_panel(id, |p| ops::paste(p, &list, by)) {
            self.panels.entry(id).or_default().selection = new;
        }
    }

    pub(super) fn panel_delete(&mut self, id: usize) {
        let list = std::mem::take(&mut self.panels.entry(id).or_default().selection);
        if !list.is_empty() {
            self.edit_panel(id, |p| ops::remove(p, &list));
        }
    }

    /// What the preview knows of the project, with the changes that are not saved.
    fn preview(&self, values: &BTreeMap<String, i32>) -> (Preview, Option<Glyphs>) {
        let mut v = Preview { glyph: [6, 9], values: values.clone(), ..Default::default() };
        let Some(p) = &self.project else { return (v, None) };
        v.images.extend(p.ui_images.iter().map(|i| (i.0.clone(), i.1.size.map(|s| s as i32))));
        let Some(f) = self.settings_file() else { return (v, None) };
        v.texts = f.texts.unwrap_or_default().0.into_iter().collect();
        let Some(font) = f.font else { return (v, None) };
        v.glyph = font.glyph.map(|g| g as i32);
        let image = p.fonts.iter().find(|x| x.0 == font.image).map(|x| x.1.clone());
        let size = v.glyph;
        (v, image.map(|image| Glyphs { image, size, chars: font.chars.chars().collect() }))
    }

    pub(super) fn panel_editor(
        &mut self,
        ui: &Ui,
        id: usize,
        [w, h]: [f32; 2],
        input: Input,
        out: &mut Output,
    ) -> String {
        let (Some(d), Some(p)) = (self.docs.get(id), self.panel(id)) else { return String::new() };
        let (now, path) = (d.history.now.clone(), d.path.display().to_string());
        let mut s = self.panels.remove(&id).unwrap_or_default();
        s.draft.take_if(|x| !Arc::ptr_eq(&x.0, &now));
        s.selection.retain(|&i| i < p.widgets.len());
        let [x, y] = ui.cursor_screen_pos();
        self.widget_tools(ui, &mut s, &p);

        // As large as possible in whole pixels, in the middle.
        let area = [(w - TOOLS_W).max(64.0), h.max(64.0)];
        let fit = (0..2).map(|k| (area[k] / SCREEN[k] as f32).floor() as i32).min().unwrap_or(1);
        let zoom = if s.zoom > 0 { s.zoom } else { fit.max(1) } as f32;
        let corner = [x + TOOLS_W, y];
        let at = [0, 1]
            .map(|k| (corner[k] + ((area[k] - SCREEN[k] as f32 * zoom) * 0.5).max(0.0)).floor());
        let screen = Screen { at, zoom };
        ui.set_cursor_screen_pos(corner);
        ui.invisible_button("##screen", area);
        let hovered = ui.is_item_hovered();
        #[cfg(test)]
        super::tests::record("screen", at);
        #[cfg(test)]
        super::tests::record("pixel", [zoom, zoom]);

        let (view, glyphs) = self.preview(&s.values);
        self.panel_input(ui, id, &mut s, &p, &now, &view, screen, hovered);
        let shown = s.draft.as_ref().map_or(&p, |x| &x.1).clone();
        s.selection.retain(|&i| i < shown.widgets.len());

        let below = s.behind.as_ref().and_then(|n| self.panel_named(n));
        let back = ui.get_window_draw_list();
        back.add_rect(corner, [corner[0] + area[0], corner[1] + area[1]], [0.1, 0.1, 0.1, 1.0])
            .filled(true)
            .build();
        let end = [corner[0] + area[0], corner[1] + area[1]];
        back.with_clip_rect_intersect(corner, end, || {
            let (a, b) = screen.corners([0, 0, SCREEN[0], SCREEN[1]]);
            back.add_rect(a, b, [0.36, 0.45, 0.52, 1.0]).filled(true).build();
        });
        drop(back);
        for q in below.iter().chain([&shown]) {
            let top = std::ptr::eq(q, &shown);
            self.draw_panel(ui, q, top, &view, glyphs.as_ref(), screen, (corner, end), input, out);
        }
        draw_marks(ui, &s, &shown, &view, screen, (corner, end));

        if !ui.is_any_item_active() && s.drag.is_none() && s.draft.is_some() {
            self.panels.insert(id, s);
            self.flush_panels();
        } else {
            self.panels.insert(id, s);
        }
        path
    }

    fn panel_named(&self, name: &str) -> Option<Panel> {
        let p = self.project.as_ref()?;
        let path = p.file(&Asset { kind: AssetKind::Panel, name: name.into() });
        match self.docs.list.iter().find(|d| d.path == path) {
            Some(d) => self.panel(d.id),
            None => Panel::read(&path).ok(),
        }
    }

    /// The column of the tools. An overlay has no buttons.
    fn widget_tools(&self, ui: &Ui, s: &mut PanelState, p: &Panel) {
        let [x, y] = ui.cursor_screen_pos();
        let tools = std::iter::once(None).chain(WidgetType::ALL.map(Some));
        for (n, t) in tools.enumerate() {
            let name = t.map_or("Select".to_string(), |t| {
                let n = t.name();
                format!("{}{}", n[..1].to_uppercase(), &n[1..])
            });
            ui.set_cursor_screen_pos([x + 5.0, y + 6.0 + n as f32 * 30.0]);
            let off = t == Some(WidgetType::Button) && p.kind == PanelType::Overlay;
            let _d = ui.begin_disabled(off);
            let on = ui.push_style_color(
                imgui::StyleColor::Button,
                if s.tool == t { [0.24, 0.435, 0.706, 1.0] } else { [0.22, 0.22, 0.22, 1.0] },
            );
            if ui.button_with_size(&name, [TOOLS_W - 10.0, 26.0]) {
                s.tool = t;
            }
            on.pop();
            #[cfg(test)]
            super::tests::record_item(ui, &format!("tool {name}"));
        }
    }

    #[allow(clippy::too_many_arguments)]
    fn panel_input(
        &mut self,
        ui: &Ui,
        id: usize,
        s: &mut PanelState,
        p: &Panel,
        now: &Arc<Content>,
        view: &Preview,
        screen: Screen,
        hovered: bool,
    ) {
        let mouse = ui.io().mouse_pos;
        let at = screen.pixel(mouse);
        let add = ui.io().key_super || ui.io().key_ctrl;
        let snapped = at.map(|v| ops::snap(v, s.grid));
        if hovered && ui.is_mouse_clicked(MouseButton::Left) {
            let handle = handles(s, p, view, screen)
                .into_iter()
                .find(|(_, c)| (0..2).all(|k| (c[k] - mouse[k]).abs() <= HANDLE + 1.0));
            if s.tool.is_some() {
                s.drag = Some(Drag::Draw(snapped));
            } else if let Some((dir, _)) = handle {
                s.drag = Some(Drag::Resize(mouse, dir, Box::new(p.clone())));
            } else if let Some(i) = view.at(p, at) {
                if add {
                    match s.selection.iter().position(|x| *x == i) {
                        Some(k) => drop(s.selection.remove(k)),
                        None => s.selection.push(i),
                    }
                } else if !s.selection.contains(&i) {
                    s.selection = vec![i];
                }
                s.drag = Some(Drag::Move(mouse, Box::new(p.clone())));
            } else {
                if !add {
                    s.selection.clear();
                }
                s.drag = Some(Drag::Select(at));
            }
        }
        if hovered && s.tool.is_none() && ui.is_mouse_double_clicked(MouseButton::Left) {
            self.show_properties();
        }
        let by = |from: [f32; 2]| {
            [0, 1].map(|k| ops::snap(((mouse[k] - from[k]) / screen.zoom).round() as i32, s.grid))
        };
        match s.drag.clone() {
            Some(Drag::Move(from, start)) => {
                let d = by(from);
                let mut q = *start;
                ops::shift(&mut q, &s.selection, d);
                if d != [0, 0] || s.draft.is_some() {
                    s.set(now, q);
                }
            }
            Some(Drag::Resize(from, dir, start)) => {
                let d = by(from);
                let mut q = *start;
                if let [i] = s.selection[..] {
                    ops::resize(&mut q.widgets[i], dir, d);
                }
                if d != [0, 0] || s.draft.is_some() {
                    s.set(now, q);
                }
            }
            _ => {}
        }
        if ui.is_mouse_released(MouseButton::Left) {
            match s.drag.take() {
                Some(Drag::Draw(from)) => {
                    if let Some(kind) = s.tool.take() {
                        let mut q = p.clone();
                        let [x, y, w, h] = ops::between(from, snapped);
                        let small = w < ops::MIN || h < ops::MIN;
                        let size = if small { [64, 16] } else { [w, h] };
                        let mut new = Widget::new(kind, [x, y], size);
                        self.first_names(&mut new);
                        s.selection = vec![ops::add(&mut q, new)];
                        s.set(now, q);
                    }
                }
                Some(Drag::Select(from)) => {
                    for i in view.inside(p, ops::between(from, at)) {
                        if !s.selection.contains(&i) {
                            s.selection.push(i);
                        }
                    }
                }
                _ => {}
            }
        }
        self.panel_keys(ui, id, s, p, now);
    }

    /// A new image or bar shows the first one there is.
    fn first_names(&self, w: &mut Widget) {
        let Some(p) = &self.project else { return };
        if let Some(i) = &mut w.image {
            *i = p.ui_images.first().map(|i| i.0.clone()).unwrap_or_default();
        }
        if let Some(v) = &mut w.value {
            *v = p.classes.ui_values.first().cloned().unwrap_or_default();
        }
    }

    fn panel_keys(
        &mut self,
        ui: &Ui,
        id: usize,
        s: &mut PanelState,
        p: &Panel,
        now: &Arc<Content>,
    ) {
        let busy = ui.io().want_text_input || self.dialog.is_some() || self.panel_focused;
        if self.active != Some(id) || busy {
            return;
        }
        if ui.is_key_pressed(K::Escape) {
            match s.drag.take() {
                Some(_) => s.draft = None,
                None if s.tool.take().is_some() => {}
                None => s.selection.clear(),
            }
        }
        if s.selection.is_empty() || s.drag.is_some() {
            return;
        }
        let mut q = s.draft.as_ref().map_or(p, |x| &x.1).clone();
        if ui.is_key_pressed(K::Delete) || ui.is_key_pressed(K::Backspace) {
            ops::remove(&mut q, &std::mem::take(&mut s.selection));
            s.set(now, q);
            return;
        }
        let arrows = [
            (K::LeftArrow, [-1, 0]),
            (K::RightArrow, [1, 0]),
            (K::UpArrow, [0, -1]),
            (K::DownArrow, [0, 1]),
        ];
        for (_, d) in arrows.into_iter().filter(|a| ui.is_key_pressed(a.0)) {
            ops::shift(&mut q, &s.selection, d.map(|v| v * s.grid));
            s.set(now, q.clone());
        }
    }

    #[allow(clippy::too_many_arguments)]
    fn draw_panel(
        &self,
        ui: &Ui,
        p: &Panel,
        top: bool,
        view: &Preview,
        glyphs: Option<&Glyphs>,
        screen: Screen,
        clip: ([f32; 2], [f32; 2]),
        input: Input,
        out: &mut Output,
    ) {
        // Cut by the screen, as on the calculator.
        let (a, b) = screen.corners([0, 0, SCREEN[0], SCREEN[1]]);
        let lo = [a[0].max(clip.0[0]), a[1].max(clip.0[1])];
        let hi = [b[0].min(clip.1[0]), b[1].min(clip.1[1])];
        let draw = ui.get_window_draw_list();
        let dark = [0.0, 0.0, 0.0, 0.5];
        draw.with_clip_rect_intersect(lo, hi, || {
            let fill = |r: Rect, c: [f32; 4]| {
                let (a, b) = screen.corners(r);
                draw.add_rect(a, b, c).filled(true).build();
            };
            let write = |text: &str, x: i32, y: i32, align: Align, c: [f32; 4]| {
                let Some(g) = glyphs else { return };
                for (n, line) in text.split('\n').enumerate() {
                    let w = line.chars().count() as i32 * view.glyph[0];
                    let x = match align {
                        Align::Left => x,
                        Align::Center => x - w / 2,
                        Align::Right => x - w,
                    };
                    let y = y + n as i32 * (view.glyph[1] + 1);
                    for (k, ch) in line.chars().enumerate() {
                        for ([rx, ry], len) in g.runs(ch) {
                            fill([x + k as i32 * view.glyph[0] + rx, y + ry, len, 1], c);
                        }
                    }
                }
            };
            match p.background {
                Background::Dim => fill([0, 0, SCREEN[0], SCREEN[1]], dark),
                Background::Opaque => {
                    fill([0, 0, SCREEN[0], SCREEN[1]], color(&p.color, [0.0; 3]));
                }
                Background::None => {}
            }
            // The first button that is there has the focus.
            let pressable =
                |w: &&Widget| w.kind == WidgetType::Button && !w.disabled && view.visible(w);
            let focus = p.widgets.iter().find(pressable).filter(|_| top);
            for w in p.widgets.iter().filter(|w| view.visible(w)) {
                let r = view.rect(w);
                match w.kind {
                    WidgetType::Rect if w.dim => fill(r, dark),
                    WidgetType::Rect => fill(r, color(&w.color, [0.0; 3])),
                    WidgetType::Text => {
                        let t = view.text(w);
                        if t.is_empty() {
                            continue;
                        }
                        if w.color.is_some() {
                            fill(r, color(&w.color, [0.0; 3]));
                        }
                        write(&t, w.pos[0], w.pos[1], w.align, color(&w.text_color, [1.0; 3]));
                    }
                    WidgetType::Image => {
                        let name = w.image.as_deref().unwrap_or_default();
                        let found = self.project.as_ref().and_then(|p| p.ui_image(name));
                        match found.and_then(|i| texture(input.images, i, out)) {
                            Some(t) => {
                                let (a, b) = screen.corners(r);
                                draw.add_image(t, a, b).build();
                            }
                            None => fill(r, [1.0, 0.0, 1.0, 1.0]),
                        }
                    }
                    WidgetType::Bar => {
                        if w.text_color.is_some() {
                            fill(r, color(&w.text_color, [0.0; 3]));
                        }
                        let max = i64::from(w.max.unwrap_or(1).max(1));
                        let v = view.value(w.value.as_deref().unwrap_or_default());
                        let v = i64::from(v).clamp(0, max);
                        let full = (v * i64::from(r[2]) / max) as i32;
                        fill([r[0], r[1], full, r[3]], color(&w.color, [0.0; 3]));
                    }
                    WidgetType::Button => {
                        let on = focus.is_some_and(|f| std::ptr::eq(f, w));
                        let back =
                            if on && w.focus_color.is_some() { &w.focus_color } else { &w.color };
                        if back.is_some() {
                            fill(r, color(back, [0.0; 3]));
                        }
                        let ink = if on && w.focus_text_color.is_some() {
                            &w.focus_text_color
                        } else {
                            &w.text_color
                        };
                        let mut ink = color(ink, [1.0; 3]);
                        if w.disabled {
                            ink = [ink[0] * 0.5, ink[1] * 0.5, ink[2] * 0.5, 1.0];
                        }
                        let t = view.text(w);
                        let th = view.measure(&t)[1];
                        let y = r[1] + (r[3] - th) / 2;
                        write(&t, r[0] + r[2] / 2, y, Align::Center, ink);
                    }
                }
            }
        });
    }

    /// Shows the window "Properties".
    pub(super) fn show_properties(&mut self) {
        self.shown_panels[Window::Properties as usize] = true;
        self.front = Some(Window::Properties);
    }

    /// The window "Tool" of a panel.
    pub(super) fn panel_tool(&mut self, ui: &Ui, id: usize) {
        let mut s = self.panels.remove(&id).unwrap_or_default();
        label(ui, "Grid");
        if let Some(_c) = ui.begin_combo("##grid", format!("{} px", s.grid)) {
            for g in GRIDS {
                if ui.selectable_config(format!("{g} px")).selected(g == s.grid).build() {
                    s.grid = g;
                }
            }
        }
        label(ui, "Zoom");
        let zoom = |z: i32| if z == 0 { "fit".to_string() } else { format!("x{z}") };
        if let Some(_c) = ui.begin_combo("##zoom", zoom(s.zoom)) {
            for z in 0..=4 {
                if ui.selectable_config(zoom(z)).selected(z == s.zoom).build() {
                    s.zoom = z;
                }
            }
        }
        let names = self.project.as_ref().map(|p| p.names(AssetKind::Panel)).unwrap_or_default();
        let own = self.docs.get(id).map(|d| d.title.trim_end_matches(".ui").to_string());
        label(ui, "Panel behind");
        if let Some(_c) = ui.begin_combo("##behind", s.behind.as_deref().unwrap_or("(none)")) {
            if ui.selectable("(none)") {
                s.behind = None;
            }
            for n in names.iter().filter(|n| Some(*n) != own.as_ref()) {
                if ui.selectable_config(n).selected(s.behind.as_ref() == Some(n)).build() {
                    s.behind = Some(n.clone());
                }
            }
        }
        {
            let _d = ui.begin_disabled(s.selection.is_empty());
            for (name, front) in [("Bring forward", true), ("Send backward", false)] {
                if wide_button(ui, name) {
                    self.panels.insert(id, std::mem::take(&mut s));
                    let list = self.panels[&id].selection.clone();
                    let new = self.edit_panel(id, |p| ops::reorder(p, &list, front));
                    s = self.panels.remove(&id).unwrap_or_default();
                    s.selection = new.unwrap_or_default();
                }
            }
        }
        if wide_button(ui, "Edit Properties") {
            self.show_properties();
        }
        ui.separator();
        ui.text_disabled("Values of the preview");
        let known = self.project.as_ref().map(|p| p.classes.ui_values.clone()).unwrap_or_default();
        for n in &known {
            label(ui, n);
            let mut v = s.values.get(n).copied().unwrap_or(0);
            if ui.input_int(format!("##value {n}"), &mut v).build() {
                s.values.insert(n.clone(), v);
            }
        }
        if known.is_empty() {
            ui.text_wrapped("The game gives no value (ui_values of classes.json).");
        }
        self.panels.insert(id, s);
    }

    /// The window "Properties" of a panel: the selected widget, or the panel.
    pub(super) fn panel_properties(&mut self, ui: &Ui, id: usize) {
        let (Some(d), Some(mut p)) = (self.docs.get(id), self.panel(id)) else { return };
        let (now, title) = (d.history.now.clone(), d.title.clone());
        let name = title.trim_end_matches(".ui").to_string();
        let mut s = self.panels.remove(&id).unwrap_or_default();
        s.selection.retain(|&i| i < p.widgets.len());
        let revision = self.project.as_ref().map_or(0, |p| p.revision);
        if s.names.as_ref().is_none_or(|n| n.0 != revision) {
            s.names = Some((revision, Arc::new(Names::new(self, id, None))));
        }
        let names = s.names.as_ref().map(|n| n.1.clone()).unwrap_or_default();
        let before = text(&Content::Panel(p.clone()));
        match s.selection[..] {
            [] => {
                self.panel_form(ui, &name, &mut p, &names);
                self.used_by(ui, &mut s, revision, AssetKind::Panel, &name);
            }
            [i] => {
                let count = p.widgets.len();
                let w = &mut p.widgets[i];
                ui.text_disabled(format!("{} ({} of {count})", w.kind.name(), i + 1));
                self.widget_form(ui, &name, w, &names);
                if let Some(b) = &w.id {
                    let b = format!("{name}/{b}");
                    self.used_by(ui, &mut s, revision, AssetKind::Button, &b);
                }
            }
            _ => ui.text_disabled(format!("{} widgets are selected", s.selection.len())),
        }
        if text(&Content::Panel(p.clone())) != before {
            s.set(&now, p);
        }
        self.panels.insert(id, s);
        if !ui.is_any_item_active() && self.panels[&id].drag.is_none() {
            self.flush_panels();
        }
    }

    /// The files that name a panel or a button.
    fn used_by(&self, ui: &Ui, s: &mut PanelState, revision: u64, kind: AssetKind, name: &str) {
        let Some(p) = &self.project else { return };
        let key = format!("{kind:?} {name}");
        if s.users.as_ref().is_none_or(|u| u.0 != revision || u.1 != key) {
            let asset = Asset { kind, name: name.into() };
            s.users = Some((revision, key, files::users(p, &asset).unwrap_or_default()));
        }
        let list = s.users.as_ref().map(|u| &u.2[..]).unwrap_or_default();
        ui.separator();
        ui.text_disabled(if list.is_empty() { "No file names it" } else { "Named by" });
        list.iter().for_each(|f| ui.bullet_text(f));
    }

    fn panel_form(&self, ui: &Ui, name: &str, p: &mut Panel, names: &Names) {
        label(ui, "Panel");
        ui.text(name);
        label(ui, "Type");
        let buttons = p.buttons().next().is_some();
        ui.group(|| {
            if ui.radio_button_bool("Menu", p.kind == PanelType::Menu) {
                (p.kind, p.order) = (PanelType::Menu, 0);
            }
            let _d = ui.begin_disabled(buttons);
            if ui.radio_button_bool("Overlay", p.kind == PanelType::Overlay) {
                p.kind = PanelType::Overlay;
                (p.pause, p.background, p.color, p.open) = (true, Background::None, None, None);
            }
        });
        if buttons {
            ui.text_disabled("An overlay has no buttons");
        }
        label(ui, "There from the start");
        ui.checkbox("##shown", &mut p.shown);
        #[cfg(test)]
        super::tests::record_item(ui, "shown");
        if p.kind == PanelType::Overlay {
            label(ui, "Order");
            ui.input_int("##order", &mut p.order).build();
        } else {
            label(ui, "Pauses the game");
            ui.checkbox("##pause", &mut p.pause);
            label(ui, "Background");
            ui.group(|| {
                for (b, text) in [
                    (Background::None, "None"),
                    (Background::Dim, "Dim"),
                    (Background::Opaque, "Opaque"),
                ] {
                    if ui.radio_button_bool(text, p.background == b) {
                        p.background = b;
                        p.color = (b == Background::Opaque).then(|| "#000000".into());
                    }
                    #[cfg(test)]
                    super::tests::record_item(ui, text);
                }
            });
            if p.background == Background::Opaque {
                color_field(ui, "Colour", &mut p.color, false);
            }
            label(ui, "Opened by");
            if let Some(_c) = ui.begin_combo("##open", p.open.as_deref().unwrap_or("(nothing)")) {
                if ui.selectable("(nothing)") {
                    p.open = None;
                }
                for b in BUTTONS {
                    if ui.selectable_config(b).selected(p.open.as_deref() == Some(b)).build() {
                        p.open = Some(b.into());
                    }
                }
            }
        }
        ui.separator();
        ui.text_disabled("Outputs");
        if let Ok((_, class)) = names.classes.find(tinyengine_formats::ui::PANEL_CLASS) {
            outputs_list(ui, &mut p.outputs, class, names);
        }
    }

    fn widget_form(&self, ui: &Ui, panel: &str, w: &mut Widget, names: &Names) {
        use WidgetType as T;
        let kind = w.kind;
        if let Some(b) = &w.id {
            label(ui, "Name");
            ui.text(b);
            ui.same_line();
            if ui.small_button("Rename...") {
                let name = format!("{panel}/{b}");
                let asset = Asset { kind: AssetKind::Button, name };
                self.ask.replace(Some(Dialog::Rename(asset, b.clone())));
            }
            #[cfg(test)]
            super::tests::record_item(ui, "Rename...");
        }
        label(ui, "Position");
        ui.input_scalar_n("##pos", &mut w.pos).build();
        w.pos = w.pos.map(|v| v.clamp(-1024, 1024));
        if let Some(size) = &mut w.size {
            label(ui, "Size");
            ui.input_scalar_n("##size", size).build();
            *size = [0, 1].map(|k| size[k].clamp(1, SCREEN[k]));
        }
        if let Some(t) = &mut w.text {
            label(ui, "Text");
            ui.input_text_multiline("##text", t, [ui.calc_item_width(), 54.0]).build();
            #[cfg(test)]
            super::tests::record_item(ui, "text");
            ui.text_disabled("{value}  {@value}: the text it numbers  {text:name}");
            if let Some(_c) = ui.begin_combo("##insert", "Insert...") {
                let values = &names.classes.ui_values;
                let all = values
                    .iter()
                    .map(|v| format!("{{{v}}}"))
                    .chain(names.texts.iter().map(|n| format!("{{text:{n}}}")));
                for piece in all.collect::<Vec<_>>() {
                    if ui.selectable(&piece) {
                        t.push_str(&piece);
                    }
                }
            }
        }
        if kind == T::Text {
            label(ui, "Align");
            ui.group(|| {
                for (a, text) in
                    [(Align::Left, "Left"), (Align::Center, "Center"), (Align::Right, "Right")]
                {
                    if ui.radio_button_bool(text, w.align == a) {
                        w.align = a;
                    }
                }
            });
        }
        match kind {
            T::Rect => {
                label(ui, "Darkens");
                if ui.checkbox("##dim", &mut w.dim) {
                    w.color = (!w.dim).then(|| "#202030".into());
                }
                if !w.dim {
                    color_field(ui, "Colour", &mut w.color, false);
                }
            }
            T::Text => {
                color_field(ui, "Text colour", &mut w.text_color, true);
                color_field(ui, "Box colour", &mut w.color, true);
            }
            T::Bar => {
                color_field(ui, "Colour", &mut w.color, false);
                color_field(ui, "Empty colour", &mut w.text_color, true);
                label(ui, "Value");
                value_field(ui, w.value.get_or_insert_default(), names);
                label(ui, "Full at");
                let mut max = w.max.unwrap_or(100);
                ui.input_int("##max", &mut max).build();
                w.max = Some(max.max(1));
            }
            T::Button => {
                color_field(ui, "Text colour", &mut w.text_color, true);
                color_field(ui, "Colour", &mut w.color, true);
                color_field(ui, "Focus text", &mut w.focus_text_color, true);
                if w.color.is_some() {
                    color_field(ui, "Focus colour", &mut w.focus_color, true);
                } else {
                    w.focus_color = None;
                }
                label(ui, "Starts disabled");
                ui.checkbox("##disabled", &mut w.disabled);
            }
            T::Image => {
                label(ui, "Image");
                let list = self.project.as_ref().map(|p| p.names(AssetKind::Image));
                let name = w.image.get_or_insert_default();
                if let Some(_c) = ui.begin_combo("##image", &*name) {
                    for i in list.unwrap_or_default() {
                        if ui.selectable_config(&i).selected(i == *name).build() {
                            *name = i;
                        }
                    }
                }
            }
        }
        label(ui, "Only while");
        let mut on = w.visible.is_some();
        if ui.checkbox("##visible", &mut on) {
            let value = names.classes.ui_values.first().cloned().unwrap_or_default();
            w.visible = on.then(|| Visible { value, op: "==".into(), to: 1 });
        }
        if let Some(v) = &mut w.visible {
            label(ui, " ");
            ui.set_next_item_width(120.0);
            value_field(ui, &mut v.value, names);
            ui.same_line();
            ui.set_next_item_width(56.0);
            if let Some(_c) = ui.begin_combo("##op", &v.op) {
                for c in COMPARISONS {
                    if ui.selectable_config(c).selected(c == v.op).build() {
                        v.op = c.into();
                    }
                }
            }
            ui.same_line();
            ui.set_next_item_width(90.0);
            ui.input_int("##to", &mut v.to).build();
        }
        if kind == T::Button
            && let Ok((_, class)) = names.classes.find(tinyengine_formats::ui::BUTTON_CLASS)
        {
            ui.separator();
            ui.text_disabled("Outputs");
            outputs_list(ui, &mut w.outputs, class, names);
        }
    }

    /// The name of a new panel, and what it is.
    pub(super) fn new_panel_type(ui: &Ui, kind: PanelType) -> PanelType {
        let mut k = kind;
        for (t, name) in [(PanelType::Menu, "Menu"), (PanelType::Overlay, "Overlay")] {
            if ui.radio_button_bool(name, k == t) {
                k = t;
            }
            #[cfg(test)]
            super::tests::record_item(ui, name);
            ui.same_line();
        }
        ui.new_line();
        ui.text_disabled(match k {
            PanelType::Menu => "Takes the buttons of the calculator",
            PanelType::Overlay => "Drawn over the game, which keeps the buttons",
        });
        k
    }

    pub(super) fn create_panel(&mut self, name: String, kind: PanelType) {
        if check_name(&name).is_err() {
            return;
        }
        let asset = Asset { kind: AssetKind::Panel, name };
        if self.file_operation(|p| files::create_panel(p, &asset, kind)) {
            self.open_asset(&asset);
        }
    }

    pub(super) fn is_panel(&self, id: usize) -> bool {
        self.docs.get(id).is_some_and(|d| d.kind == Kind::Panel)
    }
}

/// What a content would write, to see whether it changed.
fn text(c: &Content) -> String {
    match c {
        Content::Panel(p) => tinyengine_formats::write::to_text(p).unwrap_or_default(),
        _ => String::new(),
    }
}

fn value_field(ui: &Ui, v: &mut String, names: &Names) {
    if let Some(_c) = ui.begin_combo("##valuename", &*v) {
        for n in &names.classes.ui_values {
            if ui.selectable_config(n).selected(n == v).build() {
                v.clone_from(n);
            }
        }
    }
}

/// A colour; one that may be left out has a check box.
fn color_field(ui: &Ui, name: &str, c: &mut Option<String>, optional: bool) {
    let _id = ui.push_id(name);
    label(ui, name);
    if optional {
        let mut on = c.is_some();
        if ui.checkbox("##on", &mut on) {
            *c = on.then(|| "#ffffff".into());
        }
        ui.same_line();
        ui.set_next_item_width((ui.content_region_avail()[0] - 10.0).clamp(60.0, 240.0));
    }
    if let Some(c) = c {
        let mut v = parse_color(c).unwrap_or([0.0; 3]);
        if ui.color_edit3("##color", &mut v) {
            *c = format_color(v);
        }
    } else {
        ui.text_disabled("none");
    }
}

/// The handles of the only selected widget that has a size: the side each moves, and where it is.
fn handles(s: &PanelState, p: &Panel, view: &Preview, screen: Screen) -> Vec<([i32; 2], [f32; 2])> {
    let [i] = s.selection[..] else { return Vec::new() };
    let Some(w) = p.widgets.get(i).filter(|w| w.kind.has_size()) else { return Vec::new() };
    let (a, b) = screen.corners(view.rect(w));
    let mut out = Vec::new();
    for dy in -1..=1 {
        for dx in -1..=1 {
            if (dx, dy) != (0, 0) {
                let at = |k: usize, d: i32| a[k] + (b[k] - a[k]) * (d + 1) as f32 * 0.5;
                out.push(([dx, dy], [at(0, dx), at(1, dy)]));
            }
        }
    }
    out
}

/// The frame of the screen, the selection and what is being drawn.
fn draw_marks(
    ui: &Ui,
    s: &PanelState,
    p: &Panel,
    view: &Preview,
    screen: Screen,
    clip: ([f32; 2], [f32; 2]),
) {
    let draw = ui.get_window_draw_list();
    let line = [0.5, 0.75, 1.0, 1.0];
    draw.with_clip_rect_intersect(clip.0, clip.1, || {
        let (a, b) = screen.corners([0, 0, SCREEN[0], SCREEN[1]]);
        draw.add_rect(a, b, [0.6, 0.6, 0.6, 1.0]).build();
        // What the values of the preview hide can still be seen and grabbed.
        for w in p.widgets.iter().filter(|w| !view.visible(w)) {
            let (a, b) = screen.corners(view.rect(w));
            draw.add_rect(a, b, [0.6, 0.6, 0.6, 0.45]).build();
        }
        for w in s.selection.iter().filter_map(|&i| p.widgets.get(i)) {
            let (a, b) = screen.corners(view.rect(w));
            let c = if view.visible(w) { line } else { [1.0, 0.6, 0.2, 1.0] };
            draw.add_rect(a, b, c).thickness(1.5).build();
        }
        for (_, [x, y]) in handles(s, p, view, screen) {
            let (a, b) = ([x - HANDLE, y - HANDLE], [x + HANDLE, y + HANDLE]);
            draw.add_rect(a, b, line).filled(true).build();
        }
        let mouse = screen.pixel(ui.io().mouse_pos);
        let r = match &s.drag {
            Some(Drag::Draw(from)) => ops::between(*from, mouse.map(|v| ops::snap(v, s.grid))),
            Some(Drag::Select(from)) => ops::between(*from, mouse),
            _ => return,
        };
        let (a, b) = screen.corners(r);
        draw.add_rect(a, b, [1.0, 1.0, 1.0, 1.0]).build();
    });
}
