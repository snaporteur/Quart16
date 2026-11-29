//! The frame of the window: menu bar, document tabs, document area, status bar.

use imgui::{Condition, StyleVar, TabBarFlags, TabItem, TextureId, Ui, WindowFlags};

use super::views::Views;
use super::{Editor, Keys, Output};
use crate::geom::grid;
use crate::view::SLOTS;

const STATUS_H: f32 = 24.0;

impl Editor {
    pub(super) fn shell(
        &mut self,
        ui: &Ui,
        textures: [TextureId; SLOTS],
        keys: Keys,
        out: &mut Output,
    ) {
        if !ui.io().want_text_input && !keys.modifier {
            if keys.finer {
                self.grid = grid::finer(self.grid);
            }
            if keys.coarser {
                self.grid = grid::coarser(self.grid);
            }
        }
        let mut top = 0.0;
        if let Some(_bar) = ui.begin_main_menu_bar() {
            top = ui.window_size()[1];
            self.menus(ui);
        }
        let [w, h] = ui.io().display_size;
        let flags = WindowFlags::NO_DECORATION
            | WindowFlags::NO_MOVE
            | WindowFlags::NO_SAVED_SETTINGS
            | WindowFlags::NO_BRING_TO_FRONT_ON_FOCUS
            | WindowFlags::NO_NAV;
        let _padding = ui.push_style_var(StyleVar::WindowPadding([0.0, 0.0]));
        let _spacing = ui.push_style_var(StyleVar::ItemSpacing([0.0, 0.0]));
        ui.window("##main")
            .position([0.0, top], Condition::Always)
            .size([w.max(1.0), (h - top).max(1.0)], Condition::Always)
            .flags(flags)
            .build(|| {
                self.tabs(ui);
                let [aw, ah] = ui.content_region_avail();
                let area = [aw, ah - STATUS_H];
                let origin = ui.cursor_screen_pos();
                let status = self.document(ui, area, textures, keys, out);
                ui.set_cursor_screen_pos([origin[0] + 10.0, origin[1] + area[1] + 5.0]);
                ui.text(status);
            });
    }

    fn menus(&mut self, ui: &Ui) {
        if let Some(_m) = ui.begin_menu("File") {
            if ui.menu_item_config("Close tab").enabled(self.active.is_some()).build()
                && let Some(id) = self.active
            {
                self.close(id);
            }
            ui.separator();
            if ui.menu_item("Quit") {
                self.quit = true;
            }
        }
        if let Some(_m) = ui.begin_menu("Map") {
            if ui.menu_item_config("Finer grid").shortcut("[").build() {
                self.grid = grid::finer(self.grid);
            }
            if ui.menu_item_config("Coarser grid").shortcut("]").build() {
                self.grid = grid::coarser(self.grid);
            }
        }
    }

    fn tabs(&mut self, ui: &Ui) {
        let mut closed = None;
        let flags = TabBarFlags::REORDERABLE | TabBarFlags::FITTING_POLICY_SCROLL;
        if let Some(_bar) = ui.tab_bar_with_flags("documents", flags) {
            for d in &self.docs.list {
                let mut open = true;
                let label = format!("{}###doc{}", d.title, d.id);
                if let Some(_t) = TabItem::new(label).opened(&mut open).begin(ui) {
                    self.active = Some(d.id);
                }
                if !open {
                    closed = Some(d.id);
                }
            }
        }
        if let Some(id) = closed {
            self.close(id);
        }
    }

    /// The editor of the selected document. Returns the text of the status bar.
    fn document(
        &mut self,
        ui: &Ui,
        area: [f32; 2],
        textures: [TextureId; SLOTS],
        keys: Keys,
        out: &mut Output,
    ) -> String {
        let Some(d) = self.docs.list.iter().find(|d| Some(d.id) == self.active) else {
            message(ui, area, "No file open");
            return String::new();
        };
        if !d.kind.has_views() {
            message(ui, area, "This editor is not implemented yet");
            return d.path.display().to_string();
        }
        let id = d.id;
        let i = self.views.iter().position(|v| v.0 == id).unwrap_or_else(|| {
            self.views.push((id, Views::new()));
            self.views.len() - 1
        });
        let at = self.views[i].1.show(ui, area, textures, keys, self.grid, out);
        let cursor = at.map_or(String::new(), |p| format!("{:.2}  {:.2}    ", p.x, p.y));
        format!("{cursor}Grid: {} m", self.grid)
    }
}

fn message(ui: &Ui, area: [f32; 2], text: &str) {
    let [x, y] = ui.cursor_screen_pos();
    let [w, h] = ui.calc_text_size(text);
    let pos = [x + (area[0] - w) * 0.5, y + (area[1] - h) * 0.5];
    ui.get_window_draw_list().add_text(pos, [0.6, 0.6, 0.6, 1.0], text);
}
