//! The columns around the views: the tools on the left, and on the right what the scene editor
//! needs at hand: the object to place and the loadgroups.

use imgui::{StyleColor, StyleVar, Ui};

use super::dialogs::Dialog;
use super::map::{PLACE_POINT, PLACE_SPAWN, Tool};
use super::{Editor, Input};
use crate::doc::map;
use crate::doc::project::AssetKind;

pub const TOOLS_W: f32 = 44.0;
pub const SIDEBAR_W: f32 = 230.0;
const ICON: f32 = 34.0;

/// The strokes of a tool's icon, on 22 x 22 points.
fn icon(t: Tool) -> &'static [&'static [[f32; 2]]] {
    match t {
        Tool::Select => &[&[
            [5.0, 3.0],
            [17.0, 12.0],
            [11.0, 13.0],
            [14.0, 19.0],
            [12.0, 20.0],
            [9.0, 14.0],
            [5.0, 18.0],
            [5.0, 3.0],
        ]],
        Tool::Magnify => &[
            &[
                [4.0, 9.0],
                [6.0, 5.0],
                [10.0, 4.0],
                [14.0, 6.0],
                [15.0, 10.0],
                [13.0, 14.0],
                [9.0, 15.0],
                [5.0, 13.0],
                [4.0, 9.0],
            ],
            &[[13.0, 14.0], [19.0, 19.0]],
        ],
        Tool::Camera => &[
            &[[2.0, 7.0], [13.0, 7.0], [13.0, 16.0], [2.0, 16.0], [2.0, 7.0]],
            &[[13.0, 11.0], [20.0, 7.0], [20.0, 16.0], [13.0, 12.0]],
        ],
        Tool::Entity => &[
            &[[11.0, 2.0], [11.0, 12.0]],
            &[[7.0, 8.0], [11.0, 12.0], [15.0, 8.0]],
            &[[4.0, 16.0], [18.0, 16.0]],
        ],
    }
}

impl Editor {
    pub(super) fn tool_bar(&mut self, ui: &Ui) {
        let [x, y] = ui.cursor_screen_pos();
        for (n, (tool, label, _)) in Tool::ALL.into_iter().enumerate() {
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
            for stroke in icon(tool) {
                for s in stroke.windows(2) {
                    let at = |q: [f32; 2]| [p[0] + 6.0 + q[0], p[1] + 6.0 + q[1]];
                    draw.add_line(at(s[0]), at(s[1]), [0.9, 0.9, 0.9, 1.0]).thickness(1.5).build();
                }
            }
            if ui.is_item_hovered() {
                ui.tooltip_text(label);
            }
        }
    }

    pub(super) fn scene_sidebar(&mut self, ui: &Ui, id: usize, h: f32, _: Input) {
        let _padding = ui.push_style_var(StyleVar::WindowPadding([10.0, 10.0]));
        let _spacing = ui.push_style_var(StyleVar::ItemSpacing([6.0, 5.0]));
        ui.child_window("sidebar").size([SIDEBAR_W, h]).always_use_window_padding(true).build(
            || {
                ui.text_disabled("Object to place");
                ui.set_next_item_width(-1.0);
                if let Some(_c) = ui.begin_combo("##place", &self.placing) {
                    let objects = self.project.iter().flat_map(|p| &p.assets);
                    let objects = objects.filter(|a| a.kind == AssetKind::Object);
                    let mut pick = None;
                    let special = [PLACE_SPAWN, PLACE_POINT].into_iter();
                    for n in special.chain(objects.map(|a| a.name.as_str())) {
                        if ui.selectable_config(n).selected(n == self.placing).build() {
                            pick = Some(n.to_string());
                        }
                    }
                    if let Some(p) = pick {
                        self.placing = p;
                        self.tool = Tool::Entity;
                    }
                }
                ui.separator();
                ui.text("LoadGroups");
                self.load_groups(ui, id);
            },
        );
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

fn group_dialog(s: &crate::doc::content::Scene, id: usize, name: &str) -> Option<Dialog> {
    let g = s.groups.iter().find(|g| g.0 == name)?;
    Some(Dialog::Group(id, name.to_string(), g.1.start_loaded))
}
