//! The frame of the window: menu bar, document tabs, document area, dock, status bar.

use imgui::{Condition, StyleVar, TabBarFlags, TabItem, TabItemFlags, Ui, WindowFlags};

use super::dialogs::Dialog;
use super::map::Tool;
use super::properties::MapForm;
use super::sidebar::{SIDEBAR_W, TOOLS_W};
use super::views::Views;
use super::{Editor, Input, Output, Pick};
use crate::doc::Kind;
use crate::geom::grid;

const STATUS_H: f32 = 24.0;

/// The name of a shortcut on this system.
fn shortcut(key: &str) -> String {
    format!("{}+{key}", if cfg!(target_os = "macos") { "Cmd" } else { "Ctrl" })
}

impl Editor {
    pub(super) fn shell(&mut self, ui: &Ui, input: Input, out: &mut Output) {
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
        let padding = ui.push_style_var(StyleVar::WindowPadding([0.0, 0.0]));
        let spacing = ui.push_style_var(StyleVar::ItemSpacing([0.0, 0.0]));
        ui.window("##main")
            .position([0.0, top], Condition::Always)
            .size([w.max(1.0), (h - top).max(1.0)], Condition::Always)
            .flags(flags)
            .build(|| {
                self.tabs(ui);
                let [aw, ah] = ui.content_region_avail();
                let area = [aw, (ah - STATUS_H - self.dock.height).max(64.0)];
                let [x, y] = ui.cursor_screen_pos();
                let status = self.document(ui, area, input, out);
                ui.set_cursor_screen_pos([x, y + area[1]]);
                self.dock(ui, aw, input, out);
                ui.set_cursor_screen_pos([x + 10.0, y + ah - STATUS_H + 5.0]);
                ui.text(status);
            });
        spacing.pop();
        padding.pop();
    }

    fn menus(&mut self, ui: &Ui) {
        if let Some(_m) = ui.begin_menu("File") {
            if ui.menu_item_config("Open project...").shortcut(shortcut("O")).build() {
                self.ask_project();
            }
            if let Some(_r) =
                ui.begin_menu_with_enabled("Recent projects", !self.settings.recent.is_empty())
            {
                for p in self.settings.recent.clone() {
                    if ui.menu_item(p.display().to_string()) {
                        self.open_recent(p);
                    }
                }
            }
            ui.separator();
            let active = self.active.and_then(|id| self.docs.get(id));
            let dirty = active.is_some_and(|d| d.history.dirty());
            let open = active.is_some();
            if ui.menu_item_config("Save").shortcut(shortcut("S")).enabled(dirty).build() {
                self.save_active();
            }
            let any = self.docs.dirty().next().is_some();
            let all = ui.menu_item_config("Save all").shortcut(shortcut("Shift+S"));
            if all.enabled(any).build() {
                self.save_all();
            }
            let close = ui.menu_item_config("Close tab").shortcut(shortcut("W"));
            if close.enabled(open).build()
                && let Some(id) = self.active
            {
                self.request_close(id);
            }
            ui.separator();
            if ui.menu_item_config("Quit").shortcut(shortcut("Q")).build() {
                self.request_quit();
            }
        }
        if let Some(_m) = ui.begin_menu("Edit") {
            let h = self.active.and_then(|id| self.docs.get(id)).map(|d| &d.history);
            let (undo, redo) = (h.is_some_and(|h| h.can_undo()), h.is_some_and(|h| h.can_redo()));
            if ui.menu_item_config("Undo").shortcut(shortcut("Z")).enabled(undo).build() {
                self.undo();
            }
            if ui.menu_item_config("Redo").shortcut(shortcut("Shift+Z")).enabled(redo).build() {
                self.redo();
            }
            ui.separator();
            let has_views = |e: &Self, id| e.docs.get(id).is_some_and(|d| d.kind.has_views());
            let views = self.active.filter(|&id| has_views(self, id));
            for (label, key, f) in [
                ("Cut", "X", Self::cut as fn(&mut Self, usize)),
                ("Copy", "C", Self::copy),
                ("Paste", "V", Self::paste),
            ] {
                let item = ui.menu_item_config(label).shortcut(shortcut(key));
                if item.enabled(views.is_some()).build()
                    && let Some(id) = views
                {
                    f(self, id);
                }
            }
            ui.separator();
            let settings = ui.menu_item_config("Project Settings");
            if settings.enabled(self.project.is_some()).build() {
                self.open_settings();
            }
        }
        if let Some(_m) = ui.begin_menu("Map") {
            let scene = self.active.filter(|&id| self.scene(id).is_some());
            if ui.menu_item_config("Run map").shortcut("F9").enabled(scene.is_some()).build() {
                self.run_map();
            }
            if ui.menu_item_config("Stop").enabled(self.runner.running()).build() {
                self.runner.stop();
            }
            ui.separator();
            let properties = ui.menu_item_config("Properties").shortcut(shortcut("Enter"));
            if properties.enabled(self.active.is_some()).build() {
                self.properties();
            }
            let map = ui.menu_item_config("Map properties").enabled(scene.is_some());
            if map.build()
                && let Some((id, s)) = scene.and_then(|id| Some((id, self.scene(id)?)))
            {
                self.dialog = Some(Dialog::Map(Box::new(MapForm::new(id, &s))));
            }
            ui.separator();
            if ui.menu_item_config("Finer grid").shortcut("[").build() {
                self.grid = grid::finer(self.grid);
            }
            if ui.menu_item_config("Coarser grid").shortcut("]").build() {
                self.grid = grid::coarser(self.grid);
            }
        }
        if let Some(_m) = ui.begin_menu("Tools")
            && ui.menu_item_config("Check project").enabled(self.project.is_some()).build()
        {
            self.check();
        }
    }

    fn tabs(&mut self, ui: &Ui) {
        let mut closed = None;
        let select = self.select.take();
        let flags = TabBarFlags::REORDERABLE | TabBarFlags::FITTING_POLICY_SCROLL;
        if let Some(_bar) = ui.tab_bar_with_flags("documents", flags) {
            for d in self.docs.list.iter().filter(|d| d.tab) {
                let mut open = true;
                let label = format!("{}###doc{}", d.title, d.id);
                let mut flags = TabItemFlags::empty();
                flags.set(TabItemFlags::UNSAVED_DOCUMENT, d.history.dirty());
                flags.set(TabItemFlags::SET_SELECTED, select == Some(d.id));
                if let Some(_t) = TabItem::new(label).opened(&mut open).flags(flags).begin(ui) {
                    self.active = Some(d.id);
                }
                if !open {
                    closed = Some(d.id);
                }
            }
        }
        if let Some(id) = closed {
            self.request_close(id);
        }
    }

    /// The editor of the selected document. Returns the text of the status bar.
    fn document(&mut self, ui: &Ui, area: [f32; 2], input: Input, out: &mut Output) -> String {
        let found = self.active.and_then(|id| self.docs.get(id)).filter(|d| d.tab);
        let Some(d) = found else {
            self.welcome(ui, area);
            return String::new();
        };
        let (id, kind, path) = (d.id, d.kind, d.path.display().to_string());
        if kind == Kind::Texture {
            self.texture_viewer(ui, id, area, input, out);
            return path;
        }
        if !kind.has_views() {
            message(ui, area, "This editor is not implemented yet");
            return path;
        }
        let i = self.views.iter().position(|v| v.0 == id).unwrap_or_else(|| {
            self.views.push((id, Views::new()));
            self.views.len() - 1
        });
        let [x, y] = ui.cursor_screen_pos();
        if !self.tool.fits(kind) {
            self.tool = Tool::Select;
        }
        self.tool_bar(ui, kind);
        let view = [(area[0] - TOOLS_W - SIDEBAR_W).max(64.0), area[1]];
        ui.set_cursor_screen_pos([x + TOOLS_W, y]);
        let panes = self.views[i].1.show(ui, view, input.views, input.keys, self.grid, out);
        let status = match kind {
            Kind::Scene => self.map_tools(ui, id, &panes, out),
            _ => self.object_tools(ui, id, &panes, out),
        };
        ui.set_cursor_screen_pos([x + TOOLS_W + view[0], y]);
        match kind {
            Kind::Scene => self.scene_sidebar(ui, id, area[1], input),
            _ => self.object_sidebar(ui, id, area[1]),
        }
        status
    }

    /// Shown without a document: how to open a project.
    fn welcome(&mut self, ui: &Ui, area: [f32; 2]) {
        if self.project.is_some() {
            message(ui, area, "Double-click a file of the content browser to open it");
            return;
        }
        let [x, y] = ui.cursor_screen_pos();
        ui.set_cursor_screen_pos([x + 40.0, y + 40.0]);
        ui.group(|| {
            let _spacing = ui.push_style_var(StyleVar::ItemSpacing([8.0, 8.0]));
            if ui.button("Open project...") {
                self.pick = Some(Pick::Project);
            }
            for p in self.settings.recent.clone() {
                let label = p.display().to_string();
                let size = [ui.calc_text_size(&label)[0], 0.0];
                if ui.selectable_config(label).size(size).build() {
                    self.open_recent(p);
                }
            }
        });
    }
}

fn message(ui: &Ui, area: [f32; 2], text: &str) {
    let [x, y] = ui.cursor_screen_pos();
    let [w, h] = ui.calc_text_size(text);
    let pos = [x + (area[0] - w) * 0.5, y + (area[1] - h) * 0.5];
    ui.get_window_draw_list().add_text(pos, [0.6, 0.6, 0.6, 1.0], text);
}
