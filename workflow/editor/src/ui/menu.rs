//! The menus as data: [`Editor::menu_model`] describes them for this frame, ImGui draws them in
//! its menu bar, and on macOS `app` puts them in the system's menu bar instead
//! ([`Editor::set_native_menu`]). Both call [`Editor::menu_action`], so they cannot disagree.

use imgui::Ui;

use super::Editor;
use super::dialogs::Dialog;
use super::properties::MapForm;
use super::shell::Panel;
use crate::geom::grid;

/// What an item of the menus does.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Action {
    NewProject,
    OpenProject,
    /// By its place in the list of recent projects.
    Recent(usize),
    Save,
    SaveAll,
    CloseTab,
    Quit,
    Undo,
    Redo,
    Cut,
    Copy,
    Paste,
    ProjectSettings,
    RunGame,
    BuildMap,
    RunMap,
    RunCamera,
    Stop,
    Properties,
    MapProperties,
    GroupBlocks,
    FinerGrid,
    CoarserGrid,
    /// Shows or hides a window around the documents.
    Panel(Panel),
    ResetLayout,
    CheckProject,
}

impl Action {
    /// The actions that a text field being typed in takes for itself: the menus leave them to it.
    pub fn is_text_edit(self) -> bool {
        matches!(self, Action::Undo | Action::Redo | Action::Cut | Action::Copy | Action::Paste)
    }
}

/// The keys of an item.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Shortcut {
    /// With Cmd on macOS, Ctrl elsewhere: a letter in lower case or `'\n'` for Enter, and
    /// whether Shift is held.
    Command(char, bool),
    /// A key alone, such as `"F5"` or `"["`.
    Key(&'static str),
}

impl Shortcut {
    /// As ImGui writes it beside the item.
    pub fn text(self) -> String {
        match self {
            Shortcut::Command(c, shift) => {
                let key = if c == '\n' { "Enter".to_string() } else { c.to_uppercase().collect() };
                let shift = if shift { "Shift+" } else { "" };
                let command = if cfg!(target_os = "macos") { "Cmd" } else { "Ctrl" };
                format!("{command}+{shift}{key}")
            }
            Shortcut::Key(k) => k.to_string(),
        }
    }
}

#[derive(Debug, Clone, PartialEq)]
pub struct Item {
    pub label: String,
    pub action: Action,
    pub shortcut: Option<Shortcut>,
    pub enabled: bool,
    /// A check mark, for the items that show something or not.
    pub checked: Option<bool>,
}

#[derive(Debug, Clone, PartialEq)]
pub enum Entry {
    Item(Item),
    Separator,
    /// A menu inside a menu, enabled or not.
    Menu(String, bool, Vec<Entry>),
}

/// A menu of the menu bar.
#[derive(Debug, Clone, PartialEq)]
pub struct Menu {
    pub title: &'static str,
    pub entries: Vec<Entry>,
}

fn item(label: &str, action: Action, shortcut: Option<Shortcut>, enabled: bool) -> Entry {
    Entry::Item(Item { label: label.into(), action, shortcut, enabled, checked: None })
}

fn command(c: char) -> Option<Shortcut> {
    Some(Shortcut::Command(c, false))
}

fn command_shift(c: char) -> Option<Shortcut> {
    Some(Shortcut::Command(c, true))
}

impl Editor {
    /// The menus as they are now: what they hold, and what can be chosen.
    pub fn menu_model(&self) -> Vec<Menu> {
        use Action as A;
        let active = self.active.and_then(|id| self.docs.get(id));
        let dirty = active.is_some_and(|d| d.history.dirty());
        let open = active.is_some();
        let any_dirty = self.docs.dirty().next().is_some();
        let recent = self.settings.recent.iter().enumerate();
        let recent = recent.map(|(i, p)| item(&p.display().to_string(), A::Recent(i), None, true));
        let file = vec![
            item("New project...", A::NewProject, None, true),
            item("Open project...", A::OpenProject, command('o'), true),
            Entry::Menu(
                "Recent projects".into(),
                !self.settings.recent.is_empty(),
                recent.collect(),
            ),
            Entry::Separator,
            item("Save", A::Save, command('s'), dirty),
            item("Save all", A::SaveAll, command_shift('s'), any_dirty),
            item("Close tab", A::CloseTab, command('w'), open),
            Entry::Separator,
            item("Quit", A::Quit, command('q'), true),
        ];
        let h = active.map(|d| &d.history);
        let (undo, redo) = (h.is_some_and(|h| h.can_undo()), h.is_some_and(|h| h.can_redo()));
        let views = self.clip_target().is_some();
        let edit = vec![
            item("Undo", A::Undo, command('z'), undo),
            item("Redo", A::Redo, command_shift('z'), redo),
            Entry::Separator,
            item("Cut", A::Cut, command('x'), views),
            item("Copy", A::Copy, command('c'), views),
            item("Paste", A::Paste, command('v'), views),
            Entry::Separator,
            item("Project Settings", A::ProjectSettings, None, self.project.is_some()),
        ];
        let scene = self.active.is_some_and(|id| self.scene(id).is_some());
        let busy = self.runner.running();
        let (free, any) = (scene && !busy, self.project.is_some() && !busy);
        let map = vec![
            item("Run game", A::RunGame, Some(Shortcut::Key("F5")), any),
            item("Build map", A::BuildMap, None, free),
            item("Run map", A::RunMap, Some(Shortcut::Key("F9")), free),
            item("Run map from the camera", A::RunCamera, None, free),
            item("Stop", A::Stop, None, busy),
            Entry::Separator,
            item("Properties", A::Properties, command('\n'), open),
            item("Map properties", A::MapProperties, None, scene),
            item("Group blocks", A::GroupBlocks, command('g'), scene),
            Entry::Separator,
            item("Finer grid", A::FinerGrid, Some(Shortcut::Key("[")), true),
            item("Coarser grid", A::CoarserGrid, Some(Shortcut::Key("]")), true),
        ];
        let mut window: Vec<Entry> = Panel::ALL
            .into_iter()
            .map(|p| {
                Entry::Item(Item {
                    label: p.label().into(),
                    action: A::Panel(p),
                    shortcut: None,
                    enabled: self.panel_fits(p),
                    checked: Some(self.shown_panels[p as usize]),
                })
            })
            .collect();
        window.push(Entry::Separator);
        window.push(item("Reset the layout", A::ResetLayout, None, true));
        let tools = vec![item("Check project", A::CheckProject, None, self.project.is_some())];
        vec![
            Menu { title: "File", entries: file },
            Menu { title: "Edit", entries: edit },
            Menu { title: "Map", entries: map },
            Menu { title: "Window", entries: window },
            Menu { title: "Tools", entries: tools },
        ]
    }

    /// The document that Cut, Copy and Paste act on: one with views, or a window that takes them.
    fn clip_target(&self) -> Option<usize> {
        let has_views = |id| self.docs.get(id).is_some_and(|d| d.kind.has_views());
        self.active.filter(|&id| has_views(id) || self.is_panel(id))
    }

    /// Does what an item of the menus says.
    pub(super) fn menu_action(&mut self, action: Action) {
        use Action as A;
        match action {
            A::NewProject => self.ask_new_project(),
            A::OpenProject => self.ask_project(),
            A::Recent(i) => {
                if let Some(p) = self.settings.recent.get(i).cloned() {
                    self.open_recent(p);
                }
            }
            A::Save => self.save_active(),
            A::SaveAll => drop(self.save_all()),
            A::CloseTab => {
                if let Some(id) = self.active {
                    self.request_close(id);
                }
            }
            A::Quit => self.request_quit(),
            A::Undo => self.undo(),
            A::Redo => self.redo(),
            A::Cut => self.clip_target().into_iter().for_each(|id| self.cut(id)),
            A::Copy => self.clip_target().into_iter().for_each(|id| self.copy(id)),
            A::Paste => self.clip_target().into_iter().for_each(|id| self.paste(id)),
            A::ProjectSettings => {
                if self.project.is_some() {
                    self.open_settings();
                }
            }
            A::RunGame => self.run_game(),
            A::BuildMap => self.run_map(false),
            A::RunMap => self.run_map(true),
            A::RunCamera => self.run_camera(),
            A::Stop => self.runner.stop(),
            A::Properties => {
                if self.active.is_some() {
                    self.properties();
                }
            }
            A::MapProperties => {
                let scene = self.active.and_then(|id| Some((id, self.scene(id)?)));
                if let Some((id, s)) = scene {
                    self.dialog = Some(Dialog::Map(Box::new(MapForm::new(id, &s))));
                }
            }
            A::GroupBlocks => {
                if let Some(id) = self.active.filter(|&id| self.scene(id).is_some()) {
                    self.group_blocks(id);
                }
            }
            A::FinerGrid => self.grid = grid::finer(self.grid),
            A::CoarserGrid => self.grid = grid::coarser(self.grid),
            A::Panel(p) => {
                let shown = self.shown_panels[p as usize];
                self.shown_panels[p as usize] = !shown;
                if !shown {
                    self.front = Some(p);
                }
            }
            A::ResetLayout => {
                self.reset_layout = true;
                self.front = Some(Panel::Content);
                self.shown_panels = Panel::shown(None);
            }
            A::CheckProject => {
                if self.project.is_some() {
                    self.check();
                }
            }
        }
    }

    /// The menus in ImGui's menu bar, when the system does not show them.
    pub(super) fn imgui_menus(&mut self, ui: &Ui) {
        let mut chosen = None;
        for menu in self.menu_model() {
            if let Some(_m) = ui.begin_menu(menu.title) {
                imgui_entries(ui, &menu.entries, &mut chosen);
            }
        }
        if let Some(a) = chosen {
            self.menu_action(a);
        }
    }

    #[cfg(target_os = "macos")]
    /// The system's menu bar shows the menus (macOS): ImGui's menu bar keeps only the buttons.
    pub fn set_native_menu(&mut self, native: bool) {
        self.native_menu = native;
    }

    #[cfg(target_os = "macos")]
    /// No item of the menus can be chosen now: a dialog waits for an answer.
    pub fn menus_blocked(&self) -> bool {
        self.dialog.is_some()
    }
}

fn imgui_entries(ui: &Ui, entries: &[Entry], chosen: &mut Option<Action>) {
    for e in entries {
        match e {
            Entry::Separator => ui.separator(),
            Entry::Menu(label, enabled, inner) => {
                if let Some(_m) = ui.begin_menu_with_enabled(label, *enabled) {
                    imgui_entries(ui, inner, chosen);
                }
            }
            Entry::Item(i) => {
                let mut config = ui.menu_item_config(&i.label).enabled(i.enabled);
                let text = i.shortcut.map(Shortcut::text);
                if let Some(t) = &text {
                    config = config.shortcut(t);
                }
                if let Some(c) = i.checked {
                    config = config.selected(c);
                }
                if config.build() {
                    *chosen = Some(i.action);
                }
            }
        }
    }
}
