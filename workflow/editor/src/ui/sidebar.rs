//! The tool bar of the views, and the windows "Class to place", "LoadGroups" and "Tool".

use imgui::{StyleColor, StyleVar, Ui};

use tinyengine_formats::ui::{BUTTON_CLASS, PANEL_CLASS};

use super::Editor;
use super::dialogs::Dialog;
use super::map::{INFO_SPAWN, PROP_STATIC, Tool};
use crate::doc::project::{Asset, AssetKind};
use crate::doc::{Kind, map};

pub const TOOLS_W: f32 = 44.0;
const ICON: f32 = 34.0;

/// The icon of a tool, a character of the font of Boxicons.
fn icon(t: Tool) -> char {
    match t {
        Tool::Select => '\u{ef5e}',       // bx-pointer
        Tool::Magnify => '\u{ec90}',      // bx-zoom-in
        Tool::Camera => '\u{ec6e}',       // bx-video
        Tool::Entity => '\u{eb56}',       // bx-map
        Tool::Block => '\u{ea8d}',        // bx-cube
        Tool::Texture => '\u{eba7}',      // bx-paint
        Tool::Clip => '\u{ea92}',         // bx-cut
        Tool::Vertex => '\u{ebff}',       // bx-shape-polygon
        Tool::Displacement => '\u{eb2a}', // bx-landscape
        Tool::Traffic => '\u{ec55}',      // bx-trip
        Tool::Walk => '\u{ec77}',         // bx-walk
    }
}

impl Editor {
    pub(super) fn tool_bar(&mut self, ui: &Ui, kind: Kind) {
        let [x, y] = ui.cursor_screen_pos();
        for (n, (tool, label, _)) in Tool::ALL.into_iter().filter(|t| t.0.fits(kind)).enumerate() {
            let p = [x + 5.0, y + 6.0 + n as f32 * (ICON + 3.0)];
            ui.set_cursor_screen_pos(p);
            if ui.invisible_button(label, [ICON, ICON]) {
                self.tool = tool;
            }
            let draw = ui.get_window_draw_list();
            let back = match (self.tool == tool, ui.is_item_hovered()) {
                (true, _) => [0.24, 0.435, 0.706, 1.0],
                (_, true) => [0.27, 0.27, 0.27, 1.0],
                _ => [0.0; 4],
            };
            draw.add_rect(p, [p[0] + ICON, p[1] + ICON], back).filled(true).build();
            // The second font has the icons; the tests have none.
            let font = ui.fonts().fonts().get(1).map(|f| ui.push_font(*f));
            let text = icon(tool).to_string();
            let size = ui.calc_text_size(&text);
            let at = [0, 1].map(|k| (p[k] + (ICON - size[k]) * 0.5).round());
            draw.add_text(at, [0.9, 0.9, 0.9, 1.0], text);
            drop(font);
            if ui.is_item_hovered() {
                ui.tooltip_text(label);
            }
        }
    }

    /// The window "Class to place".
    pub(super) fn place_panel(&mut self, ui: &Ui, scene: Option<usize>) {
        let Some(id) = scene else {
            ui.text_disabled("Open a scene");
            return;
        };
        self.placing_form(ui);
        let selected = self.maps.get(&id).is_some_and(|m| !m.selection.is_empty());
        {
            let _d = ui.begin_disabled(!selected);
            if super::dialogs::wide_button(ui, "Edit Properties") {
                self.properties();
            }
        }
        if let Some(object) = self.library_object(id)
            && super::dialogs::wide_button(ui, "Open object")
        {
            self.open_asset(&Asset { kind: AssetKind::Object, name: object });
        }
        ui.checkbox("Show collisions", &mut self.show_collisions);
    }

    /// The object of the only selected thing, when it has a file of its own to open.
    fn library_object(&self, id: usize) -> Option<String> {
        let [map::Key::Entity(e)] = &self.maps.get(&id)?.selection[..] else { return None };
        let s = self.scene(id)?;
        let name = map::entity(&s, e)?.object.clone();
        let asset = Asset { kind: AssetKind::Object, name };
        self.project.as_ref()?.assets.contains(&asset).then_some(asset.name)
    }

    /// The window "LoadGroups".
    pub(super) fn groups_panel(&mut self, ui: &Ui, scene: Option<usize>) {
        match scene {
            Some(id) => self.load_groups(ui, id),
            None => ui.text_disabled("Open a scene"),
        }
    }

    /// The window "Tool": the settings of the current tool.
    pub(super) fn tool_panel(&mut self, ui: &Ui) {
        let Some(id) = self.active else { return };
        match (self.docs.get(id).map(|d| d.kind), self.tool) {
            (Some(Kind::Scene), Tool::Displacement) => self.displacement_panel(ui, id),
            (Some(Kind::Scene), Tool::Traffic) => self.traffic_panel(ui, id),
            (Some(Kind::Scene), Tool::Walk) => self.walk_panel(ui, id),
            (Some(Kind::Scene), Tool::Texture) => self.map_texture_panel(ui, id),
            (Some(Kind::Scene), Tool::Block) => self.block_panel(ui, id),
            (Some(Kind::Scene), Tool::Clip) => self.clip_panel(ui, id),
            (Some(Kind::Scene), Tool::Vertex) => self.vertex_panel(ui, id),
            (Some(Kind::Object), _) => self.object_panel(ui, id),
            (Some(Kind::Panel), _) => self.panel_tool(ui, id),
            _ => ui.text_disabled("This tool has no setting"),
        }
    }

    fn map_texture_panel(&mut self, ui: &Ui, id: usize) {
        for (label, on) in [("Paint", false), ("Select faces", true)] {
            if ui.radio_button_bool(label, self.select_faces == on) {
                self.select_faces = on;
                self.texture_hint = None;
                if let Some(s) = self.objects.get_mut(&id) {
                    s.faces.clear();
                }
            }
            #[cfg(test)]
            super::tests::record_item(ui, label);
            ui.same_line();
        }
        ui.new_line();
        if let Some(name) = self.texture_hint.clone() {
            ui.text_wrapped(format!("{name} is an object of the library: its tab edits it."));
            if super::dialogs::wide_button(ui, "Open object") {
                self.open_asset(&Asset { kind: AssetKind::Object, name });
            }
            ui.separator();
        }
        if !self.select_faces {
            self.paint_panel(ui);
            ui.checkbox("Whole block", &mut self.whole_block);
        } else if self.objects.get(&id).is_some_and(|s| !s.faces.is_empty()) {
            self.face_panel(ui, id);
        } else {
            ui.text_disabled("Click faces of blocks");
        }
    }

    /// The class the entity tool places. Its object is changed in the properties.
    fn placing_form(&mut self, ui: &Ui) {
        let Some(p) = &self.project else { return };
        let mut tool = self.tool;
        ui.set_next_item_width(-1.0);
        if let Some(_c) = ui.begin_combo("##class", &self.placing) {
            let classes = p.classes.classes.iter().map(|c| c.name.as_str());
            let classes = classes.filter(|c| *c != PROP_STATIC && *c != "player" && !is_ui(c));
            for n in [PROP_STATIC, INFO_SPAWN].into_iter().chain(classes) {
                if ui.selectable_config(n).selected(n == self.placing).build() {
                    self.placing = n.to_string();
                    tool = Tool::Entity;
                }
            }
        }
        self.tool = tool;
    }

    fn load_groups(&mut self, ui: &Ui, id: usize) {
        let Some(s) = self.scene(id) else { return };
        let mut state = self.maps.remove(&id).unwrap_or_default();
        let mut current = state.group.clone().filter(|g| s.groups.iter().any(|x| x.0 == *g));
        let list = std::iter::once(None).chain(s.groups.iter().map(|g| Some(g.0.clone())));
        let height = (ui.content_region_avail()[1] - 62.0).max(60.0);
        ui.child_window("groups").size([0.0, height]).border(true).build(|| {
            for g in list {
                let name = g.as_deref().unwrap_or("world");
                let _id = ui.push_id(name);
                let mut shown = !state.hidden.contains(&g);
                let small = ui.push_style_var(StyleVar::FramePadding([2.0, 1.0]));
                if ui.checkbox("##shown", &mut shown) {
                    match shown {
                        true => state.hidden.retain(|x| *x != g),
                        false => state.hidden.push(g.clone()),
                    }
                }
                small.pop();
                ui.same_line();
                let click = ui
                    .selectable_config(name)
                    .selected(current == g)
                    .allow_double_click(true)
                    .build();
                if click {
                    current = g.clone();
                    if let Some(g) = &g
                        && ui.is_mouse_double_clicked(imgui::MouseButton::Left)
                    {
                        self.dialog = group_dialog(&s, id, g);
                    }
                }
            }
        });
        state.group = current.clone();
        let size = [102.0, 0.0];
        if ui.button_with_size("New...", size) {
            self.dialog = Some(Dialog::NewGroup(id, String::new()));
        }
        ui.same_line();
        {
            let _d = ui.begin_disabled(current.is_none());
            if ui.button_with_size("Edit...", size)
                && let Some(g) = &current
            {
                self.dialog = group_dialog(&s, id, g);
            }
        }
        {
            let _d = ui.begin_disabled(state.selection.is_empty());
            let _c = ui.push_style_color(StyleColor::TextDisabled, [0.5, 0.5, 0.5, 1.0]);
            if ui.button_with_size("Move here", size) {
                let list = state.selection.clone();
                self.edit_scene(id, |s| map::set_group(s, &list, current.as_deref()));
            }
        }
        if ui.is_item_hovered() {
            ui.tooltip_text("Moves the selection to the highlighted LoadGroup");
        }
        ui.same_line();
        if ui.button_with_size("Show all", size) {
            state.hidden.clear();
        }
        self.maps.insert(id, state);
    }
}

/// The class of a panel or of a button, which no scene places.
pub(super) fn is_ui(class: &str) -> bool {
    class == PANEL_CLASS || class == BUTTON_CLASS
}

fn group_dialog(s: &crate::doc::content::Scene, id: usize, name: &str) -> Option<Dialog> {
    let g = s.groups.iter().find(|g| g.0 == name)?;
    Some(Dialog::Group(id, name.to_string(), g.1.start_loaded))
}
