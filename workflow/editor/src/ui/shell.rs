//! The frame of the window: the menu bar, the dock space with the documents and the windows
//! around them, the status bar.

use imgui::{Condition, StyleVar, Ui, WindowFlags, WindowFocusedFlags};

use super::dialogs::Dialog;
use super::map::Tool;
use super::properties::MapForm;
use super::sidebar::TOOLS_W;
use super::views::Views;
use super::{Editor, Input, Output, Pick, docking};
use crate::doc::Kind;
use crate::geom::grid;
use crate::view::SLOTS;

const STATUS_H: f32 = 24.0;

const NOTE: &str = "; hidden: ";

/// A window around the documents.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Panel {
    Tool,
    Place,
    Groups,
    Content,
    Problems,
    Console,
    Properties,
    Cinematic,
    Animation,
}

impl Panel {
    pub const ALL: [Panel; 9] = [
        Panel::Tool,
        Panel::Place,
        Panel::Groups,
        Panel::Content,
        Panel::Problems,
        Panel::Console,
        Panel::Properties,
        Panel::Cinematic,
        Panel::Animation,
    ];

    /// The ones that are shown, from what [`Panel::note`] wrote: at first all but the properties.
    pub fn shown(layout: Option<&str>) -> [bool; 9] {
        let note = layout.and_then(|l| l.lines().find_map(|l| l.strip_prefix(NOTE)));
        Panel::ALL.map(|p| match note {
            Some(n) => n.split(',').all(|h| h != p.label()),
            None => p != Panel::Properties,
        })
    }

    /// The hidden ones, as a comment line of the saved layout.
    pub fn note(shown: &[bool; 9]) -> String {
        let hidden = Panel::ALL.into_iter().filter(|p| !shown[*p as usize]);
        format!("{NOTE}{}\n", hidden.map(Panel::label).collect::<Vec<_>>().join(","))
    }

    fn label(self) -> &'static str {
        match self {
            Panel::Tool => "Tool",
            Panel::Place => "Class to place",
            Panel::Groups => "LoadGroups",
            Panel::Content => "Content",
            Panel::Problems => "Problems",
            Panel::Console => "Console",
            Panel::Properties => "Properties",
            Panel::Cinematic => "Cinematic",
            Panel::Animation => "Animation",
        }
    }
}

impl Editor {
    /// The windows on the side depend on the document: the maps have their own, and the tool's
    /// settings are there for objects, and for the tools of maps that have some.
    fn panel_fits(&self, p: Panel) -> bool {
        let kind = self.active.and_then(|id| self.docs.get(id)).map(|d| d.kind);
        match p {
            Panel::Animation => kind == Some(Kind::Object),
            Panel::Place | Panel::Groups | Panel::Cinematic => kind == Some(Kind::Scene),
            Panel::Tool => match kind {
                Some(Kind::Object | Kind::Panel) => true,
                Some(Kind::Scene) => {
                    !matches!(self.tool, Tool::Select | Tool::Magnify | Tool::Camera | Tool::Entity)
                }
                _ => false,
            },
            Panel::Content | Panel::Problems | Panel::Console | Panel::Properties => true,
        }
    }
}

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
            self.run_buttons(ui);
        }
        let [w, h] = ui.io().display_size;
        let flags = WindowFlags::NO_DECORATION
            | WindowFlags::NO_MOVE
            | WindowFlags::NO_SAVED_SETTINGS
            | WindowFlags::NO_BRING_TO_FRONT_ON_FOCUS
            | WindowFlags::NO_DOCKING
            | WindowFlags::NO_NAV;
        let status = std::mem::take(&mut self.status_text);
        let reset = std::mem::take(&mut self.reset_layout);
        let padding = ui.push_style_var(StyleVar::WindowPadding([0.0, 0.0]));
        let node = ui
            .window("##main")
            .position([0.0, top], Condition::Always)
            .size([w.max(1.0), (h - top).max(1.0)], Condition::Always)
            .flags(flags)
            .build(|| {
                let [aw, ah] = ui.content_region_avail();
                let [x, y] = ui.cursor_screen_pos();
                let node = docking::space(ui, [aw, ah - STATUS_H], reset);
                if self.docs.list.iter().all(|d| !d.tab) {
                    ui.set_cursor_screen_pos([x, y]);
                    self.welcome(ui, [aw * 0.8, ah * 0.7]);
                }
                ui.set_cursor_screen_pos([x + 10.0, y + ah - STATUS_H + 5.0]);
                ui.text(status);
                node
            });
        padding.pop();
        self.documents(ui, node.unwrap_or(0), reset, input, out);
        self.panel_focused = false;
        self.panels(ui, reset, input, out);
        self.properties_popup(ui);
    }

    /// A window for each open document.
    fn documents(&mut self, ui: &Ui, node: u32, reset: bool, input: Input, out: &mut Output) {
        let select = self.select.take();
        let list: Vec<_> = self
            .docs
            .list
            .iter()
            .filter(|d| d.tab)
            .map(|d| (d.id, format!("{}###doc {}", d.title, d.path.display()), d.history.dirty()))
            .collect();
        if self.active.is_none_or(|a| list.iter().all(|d| d.0 != a)) {
            self.active = list.first().map(|d| d.0);
        }
        for (id, label, dirty) in list {
            let mut open = true;
            docking::first_place(node, reset);
            let padding = ui.push_style_var(StyleVar::WindowPadding([0.0, 0.0]));
            let spacing = ui.push_style_var(StyleVar::ItemSpacing([0.0, 0.0]));
            let mut window = ui
                .window(label)
                .opened(&mut open)
                .unsaved_document(dirty)
                .scroll_bar(false)
                .scrollable(false)
                .size([900.0, 600.0], Condition::FirstUseEver);
            if select == Some(id) {
                window = window.focused(true);
            }
            window.build(|| {
                let focused =
                    ui.is_window_focused_with_flags(WindowFocusedFlags::ROOT_AND_CHILD_WINDOWS);
                if focused || select == Some(id) {
                    self.active = Some(id);
                }
                let area = ui.content_region_avail();
                let status = self.document(ui, id, area, input, out);
                if self.active == Some(id) {
                    self.status_text = status;
                }
            });
            spacing.pop();
            padding.pop();
            if !open {
                self.request_close(id);
            }
        }
    }

    /// The windows around the documents, each shown or not (the Window menu).
    fn panels(&mut self, ui: &Ui, reset: bool, input: Input, out: &mut Output) {
        let errors = self.problems.iter().filter(|p| p.error).count();
        let problems = match (self.checker.running(), self.problems.len()) {
            (true, _) => "Problems (checking)".to_string(),
            (_, 0) => "Problems".into(),
            (_, n) => format!("Problems ({errors} / {n})"),
        };
        let problems = format!("{problems}{}", docking::PROBLEMS);
        // A window that was just docked cannot come to the front yet.
        let front = if reset || ui.frame_count() < 3 { None } else { self.front.take() };
        out.animating |= self.front.is_some();
        let d = self.inspector.take();
        if self.shown_panels[Panel::Properties as usize] {
            self.inspector = self.follow(d);
        }
        let mut bottom = 0;
        for p in Panel::ALL {
            if !self.shown_panels[p as usize] || !self.panel_fits(p) {
                continue;
            }
            let label = match p {
                Panel::Content => docking::CONTENT,
                Panel::Problems => &problems,
                Panel::Console => docking::CONSOLE,
                Panel::Place => docking::PLACE,
                Panel::Groups => docking::GROUPS,
                Panel::Tool => docking::TOOL,
                Panel::Properties => docking::INSPECTOR,
                Panel::Cinematic => docking::CINEMATIC,
                Panel::Animation => docking::ANIMATION,
            };
            // New windows go next to the content browser.
            if matches!(p, Panel::Cinematic | Panel::Animation) {
                docking::first_place(bottom, false);
            }
            let mut open = true;
            let mut window = ui
                .window(label)
                .focus_on_appearing(false)
                .opened(&mut open)
                .size([320.0, 360.0], Condition::FirstUseEver);
            if front == Some(p) {
                window = window.focused(true);
            }
            window.build(|| {
                if matches!(p, Panel::Content | Panel::Problems | Panel::Console) {
                    bottom = docking::node();
                }
                let focused =
                    ui.is_window_focused_with_flags(WindowFocusedFlags::ROOT_AND_CHILD_WINDOWS);
                let scene = self.active.filter(|&id| self.scene(id).is_some());
                match p {
                    Panel::Content => self.browser(ui, input, out),
                    Panel::Problems => self.problem_list(ui),
                    Panel::Console => self.console_text(ui),
                    Panel::Place => self.place_panel(ui, scene),
                    Panel::Groups => self.groups_panel(ui, scene),
                    Panel::Tool => self.tool_panel(ui),
                    Panel::Properties => self.properties_panel(ui),
                    Panel::Cinematic => self.cinematic_panel(ui, scene, focused),
                    Panel::Animation => self.animation_panel(ui, focused),
                }
                #[cfg(test)]
                super::tests::record(p.label(), ui.window_size());
                // The keys of the views do not act on what another window shows.
                if focused
                    && matches!(
                        p,
                        Panel::Content
                            | Panel::Problems
                            | Panel::Console
                            | Panel::Properties
                            | Panel::Cinematic
                            | Panel::Animation
                    )
                {
                    self.panel_focused = true;
                }
            });
            if !open {
                self.shown_panels[p as usize] = false;
            }
        }
    }

    /// Run game, Build map, Run map and Stop, at the right of the menu bar.
    fn run_buttons(&mut self, ui: &Ui) {
        let labels = ["Run game", "Build map", "Run map", "Stop"];
        let pad = 2.0 * ui.clone_style().frame_padding[0];
        let width: f32 = labels.iter().map(|l| ui.calc_text_size(l)[0] + pad + 6.0).sum();
        let x = ui.window_size()[0] - width - 10.0;
        if x > ui.cursor_pos()[0] {
            ui.set_cursor_pos([x, ui.cursor_pos()[1]]);
        }
        let busy = self.runner.running();
        let scene = self.active.is_some_and(|id| self.scene(id).is_some());
        let enabled = [self.project.is_some() && !busy, scene && !busy, scene && !busy, busy];
        let _spacing = ui.push_style_var(StyleVar::ItemSpacing([6.0, 4.0]));
        for (k, label) in labels.into_iter().enumerate() {
            let clicked = {
                let _d = ui.begin_disabled(!enabled[k]);
                ui.small_button(label)
            };
            #[cfg(test)]
            super::tests::record_item(ui, label);
            match (clicked, k) {
                (true, 0) => self.run_game(),
                (true, 1) => self.run_map(false),
                (true, 2) => self.run_map(true),
                (true, _) => self.runner.stop(),
                _ => {}
            }
        }
    }

    fn menus(&mut self, ui: &Ui) {
        if let Some(_m) = ui.begin_menu("File") {
            if ui.menu_item("New project...") {
                self.ask_new_project();
            }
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
            let views = self.active.filter(|&id| has_views(self, id) || self.is_panel(id));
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
            let free = scene.is_some() && !self.runner.running();
            let any = self.project.is_some() && !self.runner.running();
            if ui.menu_item_config("Run game").shortcut("F5").enabled(any).build() {
                self.run_game();
            }
            if ui.menu_item_config("Build map").enabled(free).build() {
                self.run_map(false);
            }
            if ui.menu_item_config("Run map").shortcut("F9").enabled(free).build() {
                self.run_map(true);
            }
            if ui.menu_item_config("Run map from the camera").enabled(free).build() {
                self.run_camera();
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
            let group = ui.menu_item_config("Group blocks").shortcut(shortcut("G"));
            if group.enabled(scene.is_some()).build()
                && let Some(id) = scene
            {
                self.group_blocks(id);
            }
            ui.separator();
            if ui.menu_item_config("Finer grid").shortcut("[").build() {
                self.grid = grid::finer(self.grid);
            }
            if ui.menu_item_config("Coarser grid").shortcut("]").build() {
                self.grid = grid::coarser(self.grid);
            }
        }
        if let Some(_m) = ui.begin_menu("Window") {
            for p in Panel::ALL {
                let shown = self.shown_panels[p as usize];
                let fits = self.panel_fits(p);
                if ui.menu_item_config(p.label()).selected(shown).enabled(fits).build() {
                    self.shown_panels[p as usize] = !shown;
                    if !shown {
                        self.front = Some(p);
                    }
                }
            }
            ui.separator();
            if ui.menu_item("Reset the layout") {
                self.reset_layout = true;
                self.front = Some(Panel::Content);
                self.shown_panels = Panel::shown(None);
            }
        }
        if let Some(_m) = ui.begin_menu("Tools")
            && ui.menu_item_config("Check project").enabled(self.project.is_some()).build()
        {
            self.check();
        }
    }

    /// The editor of a document. Returns the text of the status bar.
    fn document(
        &mut self,
        ui: &Ui,
        id: usize,
        area: [f32; 2],
        input: Input,
        out: &mut Output,
    ) -> String {
        let Some(d) = self.docs.get(id) else { return String::new() };
        let (kind, path) = (d.kind, d.path.display().to_string());
        if kind == Kind::Texture {
            self.texture_viewer(ui, id, area, input, out);
            return path;
        }
        if kind == Kind::Gamestate {
            return self.gamestate_editor(ui, id, area);
        }
        if kind == Kind::Material {
            return self.material_editor(ui, id, area);
        }
        if kind == Kind::Profile {
            return self.profile_editor(ui, id, area);
        }
        if kind == Kind::Panel {
            return self.panel_editor(ui, id, area, input, out);
        }
        if kind == Kind::Project {
            return self.project_editor(ui, id, area, input, out);
        }
        let i = self.views.iter().position(|v| v.0 == id).unwrap_or_else(|| {
            self.views.push((id, Views::new()));
            self.views.len() - 1
        });
        let [x, y] = ui.cursor_screen_pos();
        if self.active == Some(id) && !self.tool.fits(kind) {
            self.tool = Tool::Select;
        }
        self.tool_bar(ui, kind);
        let view = [(area[0] - TOOLS_W).max(64.0), area[1].max(64.0)];
        ui.set_cursor_screen_pos([x + TOOLS_W, y]);
        // Another document may be shown at the same time: each one has its own textures.
        let first = out.views.len();
        let grid = self.grid;
        let views = &mut self.views[i].1;
        let panes = views.show(ui, view, input.views, i * SLOTS, input.keys, grid, out);
        match kind {
            Kind::Scene => self.map_tools(ui, id, &panes, first, out),
            _ => self.object_tools(ui, id, &panes, first, out),
        }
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
            if ui.button("New project...") {
                self.pick = Some(Pick::NewProject);
            }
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
