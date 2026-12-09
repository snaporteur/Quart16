//! The system's menu bar, on macOS only: it shows the menus of [`Editor::menu_model`] in place
//! of ImGui's (`docs/editor.md`, "The menu bar on macOS"). `app` calls [`NativeMenu::sync`]
//! after each frame and turns the system's events into [`MenuAction`]s with
//! [`NativeMenu::action`]. Other systems keep ImGui's menu bar and never build this module.
//!
//! [`Editor::menu_model`]: crate::ui::Editor::menu_model

use std::collections::HashMap;

use muda::accelerator::{Accelerator, Code, Modifiers};
use muda::{AboutMetadata, CheckMenuItem, MenuId, MenuItem, PredefinedMenuItem, Submenu};

use crate::ui::{Menu, MenuAction, MenuEntry, Shortcut};

/// What can change in an item without building the bar again: enabled, and its check mark.
type State = (bool, Option<bool>);

/// An item of the bar that [`NativeMenu::sync`] updates, in the order of the model.
enum Handle {
    Item(MenuItem),
    Check(CheckMenuItem),
    Menu(Submenu),
}

impl Handle {
    fn set(&self, (enabled, checked): State) {
        match self {
            Handle::Item(i) => i.set_enabled(enabled),
            Handle::Check(i) => {
                i.set_enabled(enabled);
                i.set_checked(checked.unwrap_or(false));
            }
            Handle::Menu(m) => m.set_enabled(enabled),
        }
    }
}

/// The bar of the application, built from the editor's menus.
#[derive(Default)]
pub struct NativeMenu {
    bar: Option<muda::Menu>,
    /// The model the bar was built from, with every state as [`shape`] leaves it.
    shape: Vec<Menu>,
    handles: Vec<Handle>,
    states: Vec<State>,
    actions: HashMap<MenuId, MenuAction>,
}

impl NativeMenu {
    /// Brings the bar in step with the menus: builds it again when items came or went (the
    /// recent projects), or else only changes what is enabled or checked. Main thread only.
    pub fn sync(&mut self, model: Vec<Menu>, blocked: bool) {
        let states = states(&model, blocked);
        let shape = shape(model);
        if self.bar.is_none() || shape != self.shape {
            self.build(&shape);
            self.shape = shape;
            self.states.clear();
        }
        for (k, (h, s)) in self.handles.iter().zip(&states).enumerate() {
            if self.states.get(k) != Some(s) {
                h.set(*s);
            }
        }
        self.states = states;
    }

    /// What an item of the bar does.
    pub fn action(&self, id: &MenuId) -> Option<MenuAction> {
        self.actions.get(id).copied()
    }

    fn build(&mut self, model: &[Menu]) {
        self.handles.clear();
        self.actions.clear();
        let bar = muda::Menu::new();
        let app = Submenu::new("Quart16", true);
        let about = AboutMetadata {
            name: Some("Quart16 editor".into()),
            version: Some(env!("CARGO_PKG_VERSION").into()),
            ..Default::default()
        };
        let _ = app.append_items(&[
            &PredefinedMenuItem::about(Some("About Quart16 editor"), Some(about)),
            &PredefinedMenuItem::separator(),
            &PredefinedMenuItem::services(None),
            &PredefinedMenuItem::separator(),
            &PredefinedMenuItem::hide(None),
            &PredefinedMenuItem::hide_others(None),
            &PredefinedMenuItem::show_all(None),
            &PredefinedMenuItem::separator(),
        ]);
        let _ = bar.append(&app);
        // Quit is in the application's menu on macOS, not in File.
        let mut quit = None;
        for m in model {
            let menu = Submenu::new(m.title, true);
            self.entries(&menu, &m.entries, &mut quit);
            let _ = bar.append(&menu);
        }
        if let Some(q) = quit {
            let _ = app.append(&q);
        }
        bar.init_for_nsapp();
        self.bar = Some(bar);
    }

    fn entries(&mut self, menu: &Submenu, entries: &[MenuEntry], quit: &mut Option<MenuItem>) {
        for (k, e) in entries.iter().enumerate() {
            match e {
                MenuEntry::Separator => {
                    let next_quits = matches!(entries.get(k + 1),
                        Some(MenuEntry::Item(i)) if i.action == MenuAction::Quit);
                    if !next_quits {
                        let _ = menu.append(&PredefinedMenuItem::separator());
                    }
                }
                MenuEntry::Menu(label, enabled, inner) => {
                    let sub = Submenu::new(label, *enabled);
                    self.handles.push(Handle::Menu(sub.clone()));
                    self.entries(&sub, inner, quit);
                    let _ = menu.append(&sub);
                }
                MenuEntry::Item(i) => {
                    let id = MenuId::new(format!("quart16.{}", self.actions.len()));
                    self.actions.insert(id.clone(), i.action);
                    let keys = i.shortcut.and_then(accelerator);
                    if let Some(c) = i.checked {
                        let item = CheckMenuItem::with_id(id, &i.label, i.enabled, c, keys);
                        let _ = menu.append(&item);
                        self.handles.push(Handle::Check(item));
                        continue;
                    }
                    let item = MenuItem::with_id(id, &i.label, i.enabled, keys);
                    if i.action == MenuAction::Quit {
                        *quit = Some(item.clone());
                    } else {
                        let _ = menu.append(&item);
                    }
                    self.handles.push(Handle::Item(item));
                }
            }
        }
    }
}

/// The keys the system catches for an item. Only Cmd shortcuts and function keys: a key
/// alone such as `[` would no longer reach the text fields. Cmd+Enter is left to the window,
/// since the system's Enter is the keypad's.
fn accelerator(s: Shortcut) -> Option<Accelerator> {
    match s {
        Shortcut::Command('\n', _) => None,
        Shortcut::Command(c, shift) => {
            let code: Code = format!("Key{}", c.to_ascii_uppercase()).parse().ok()?;
            let mods = if shift { Modifiers::SUPER | Modifiers::SHIFT } else { Modifiers::SUPER };
            Some(Accelerator::new(Some(mods), code))
        }
        Shortcut::Key("F5") => Some(Accelerator::new(None, Code::F5)),
        Shortcut::Key("F9") => Some(Accelerator::new(None, Code::F9)),
        Shortcut::Key(_) => None,
    }
}

/// The states of the items and inner menus, in the order [`NativeMenu::entries`] meets them.
fn states(model: &[Menu], blocked: bool) -> Vec<State> {
    fn walk(entries: &[MenuEntry], blocked: bool, out: &mut Vec<State>) {
        for e in entries {
            match e {
                MenuEntry::Separator => {}
                MenuEntry::Menu(_, enabled, inner) => {
                    out.push((*enabled && !blocked, None));
                    walk(inner, blocked, out);
                }
                MenuEntry::Item(i) => out.push((i.enabled && !blocked, i.checked)),
            }
        }
    }
    let mut out = Vec::new();
    model.iter().for_each(|m| walk(&m.entries, blocked, &mut out));
    out
}

/// The model without its states: what decides whether the bar is built again.
fn shape(mut model: Vec<Menu>) -> Vec<Menu> {
    fn clear(entries: &mut [MenuEntry]) {
        for e in entries {
            match e {
                MenuEntry::Separator => {}
                MenuEntry::Menu(_, enabled, inner) => {
                    *enabled = true;
                    clear(inner);
                }
                MenuEntry::Item(i) => {
                    i.enabled = true;
                    i.checked = i.checked.map(|_| false);
                }
            }
        }
    }
    model.iter_mut().for_each(|m| clear(&mut m.entries));
    model
}
