//! The dialogs of the editor: those that ask something, one at a time over everything, and the
//! window of the properties, which floats and docks.

use std::path::PathBuf;

use imgui::{Condition, FocusedWidget, Key, StyleVar, Ui, WindowFlags, WindowFocusedFlags};
use tinyengine_formats::file::check_name;
use tinyengine_formats::project::Material;

use super::Editor;
use super::cinematic::CutName;
use super::gamestate::{GsName, RuleForm};
use super::object_forms::{ObjectForm, PartForm};
use super::properties::{EntityForm, MapForm, SpawnForm};
use crate::doc::content::Scene;
use crate::doc::object as ops;
use crate::doc::project::{Asset, AssetKind};
use crate::doc::{files, map};

/// What waits for the unsaved changes to be saved or dropped.
#[derive(Clone)]
pub enum After {
    Close(usize),
    Quit,
    /// The file to open, or the system's dialog.
    OpenProject(Option<PathBuf>),
    NewProject,
}

#[derive(Clone)]
pub enum Dialog {
    Error(String),
    Unsaved(After),
    /// A document whose file was changed by another program.
    Changed(usize),
    New(AssetKind, String),
    /// In a folder, and of a folder.
    NewFolder(PathBuf, String),
    RenameFolder(PathBuf, String),
    Duplicate(Asset, String),
    Rename(Asset, String),
    /// The asset and the files that name it.
    Delete(Asset, Vec<String>),
    Material(Box<MaterialForm>),
    Entity(Box<EntityForm>),
    Spawn(Box<SpawnForm>),
    Map(Box<MapForm>),
    Part(Box<PartForm>),
    Object(Box<ObjectForm>),
    /// Of a document.
    NewGroup(usize, String),
    /// A loadgroup of a document, and whether it starts loaded.
    Group(usize, String, bool),
    /// A name of a gamestate, new or changed.
    GsName(Box<GsName>, String),
    Rule(Box<RuleForm>),
    /// A name of a cutscene, and of an animation.
    CutName(usize, CutName, String),
    AnimName(usize, Option<String>, String),
}

#[derive(Clone)]
pub struct MaterialForm {
    /// None: a new material.
    edited: Option<String>,
    name: String,
    textured: bool,
    color: [f32; 3],
    texture: String,
    unlit: bool,
    no_fog: bool,
}

pub fn parse_color(s: &str) -> Option<[f32; 3]> {
    let h = s.strip_prefix('#').filter(|h| h.len() == 6 && h.is_ascii())?;
    let c = |i: usize| u8::from_str_radix(&h[i..i + 2], 16).ok();
    Some([c(0)?, c(2)?, c(4)?].map(|v| f32::from(v) / 255.0))
}

pub fn format_color(c: [f32; 3]) -> String {
    let [r, g, b] = c.map(|v| (v.clamp(0.0, 1.0) * 255.0).round() as u8);
    format!("#{r:02x}{g:02x}{b:02x}")
}

/// The colour of a material, or a grey one.
pub fn color_of(m: &Material) -> [f32; 3] {
    m.color.as_deref().and_then(parse_color).unwrap_or([0.5; 3])
}

impl Dialog {
    pub fn material(edited: Option<String>, m: Material) -> Self {
        Self::Material(Box::new(MaterialForm {
            name: edited.clone().unwrap_or_default(),
            edited,
            textured: m.texture.is_some(),
            color: color_of(&m),
            texture: m.texture.unwrap_or_default(),
            unlit: m.unlit,
            no_fog: m.no_fog,
        }))
    }

    /// The form of a new material with the look of another one.
    pub fn material_copy(name: String, m: Material) -> Self {
        let Self::Material(mut f) = Self::material(None, m) else { unreachable!() };
        f.name = name;
        Self::Material(f)
    }

    pub fn new_material() -> Self {
        let color = Some("#808080".to_string());
        Self::material(None, Material { color, texture: None, unlit: false, no_fog: false })
    }

    fn title(&self) -> String {
        match self {
            Dialog::Error(_) => "Error".into(),
            Dialog::Unsaved(_) => "Unsaved changes".into(),
            Dialog::Changed(_) => "File changed".into(),
            Dialog::New(k, _) => format!("New {}", k.singular()),
            Dialog::NewFolder(..) => "New folder".into(),
            Dialog::RenameFolder(..) => "Rename the folder".into(),
            Dialog::Duplicate(a, _) => format!("Duplicate {}", a.name),
            Dialog::Rename(a, _) => format!("Rename {}", a.name),
            Dialog::Delete(a, _) => format!("Delete {}", a.name),
            Dialog::Material(_) => "Material".into(),
            Dialog::Entity(_) => "Object Properties".into(),
            Dialog::Spawn(_) => "Object Properties".into(),
            Dialog::Map(_) => "Map Properties".into(),
            Dialog::Part(_) => "Part Properties".into(),
            Dialog::Object(_) => "Object Properties".into(),
            Dialog::NewGroup(..) => "New LoadGroup".into(),
            Dialog::GsName(n, _) => n.title(),
            Dialog::Rule(_) => "Rule".into(),
            Dialog::CutName(_, CutName::New, _) => "New cutscene".into(),
            Dialog::CutName(_, CutName::Rename(_), _) => "Rename the cutscene".into(),
            Dialog::CutName(_, CutName::Actor(None), _) => "New actor".into(),
            Dialog::CutName(_, CutName::Actor(_), _) => "Rename the actor".into(),
            Dialog::AnimName(_, None, _) => "New animation".into(),
            Dialog::AnimName(..) => "Rename the animation".into(),
            Dialog::Group(_, n, _) => format!("LoadGroup {n}"),
        }
    }
}

/// What a dialog did this frame.
pub(super) enum Step {
    /// It stays, maybe changed.
    Stay(Dialog),
    Close,
    /// It closes and this happens. Another dialog may open.
    Do(Box<dyn FnOnce(&mut Editor)>),
}

pub(super) fn act(f: impl FnOnce(&mut Editor) + 'static) -> Step {
    Step::Do(Box::new(f))
}

impl Dialog {
    /// It is a window like the others, next to which one goes on working.
    fn floats(&self) -> bool {
        matches!(
            self,
            Dialog::Entity(_)
                | Dialog::Spawn(_)
                | Dialog::Part(_)
                | Dialog::Map(_)
                | Dialog::Object(_)
                | Dialog::Material(_)
                | Dialog::Rule(_)
        )
    }

    /// It belongs to what is selected, and follows it.
    fn of_selection(&self) -> bool {
        matches!(self, Dialog::Entity(_) | Dialog::Spawn(_) | Dialog::Part(_))
    }
}

impl Editor {
    /// The window "Edit Properties" opens. It does not dock.
    pub(super) fn properties_popup(&mut self, ui: &Ui) {
        let mut focus = false;
        if self.dialog.as_ref().is_some_and(Dialog::floats) {
            for old in [self.popup.take(), self.inspector.take()].into_iter().flatten() {
                self.commit(old);
            }
            self.popup = self.dialog.take_if(|d| d.floats());
            (self.popup_open, focus) = (true, true);
        }
        if !self.popup_open {
            return;
        }
        let d = self.popup.take();
        self.popup = self.follow(d);
        let mut open = true;
        let title = self.popup.as_ref().map_or("Properties".into(), Dialog::title);
        let [w, h] = ui.io().display_size;
        let mut window = ui
            .window(format!("{title}###properties"))
            .opened(&mut open)
            .flags(WindowFlags::NO_DOCKING)
            .size([600.0, 480.0], Condition::FirstUseEver)
            .position([w * 0.3, h * 0.2], Condition::FirstUseEver);
        if focus {
            window = window.focused(true);
        }
        let mut close = false;
        window.build(|| {
            let root = WindowFocusedFlags::ROOT_AND_CHILD_WINDOWS;
            let focused = ui.is_window_focused_with_flags(root);
            self.panel_focused |= focused;
            let Some(d) = self.popup.take() else {
                close = focused && ui.is_key_pressed(Key::Escape);
                ui.text_disabled("Nothing is selected");
                return;
            };
            match self.dialog_body(ui, d) {
                Step::Stay(d) => {
                    close = focused && ui.is_key_pressed(Key::Escape);
                    self.popup = Some(d);
                }
                Step::Close => close = true,
                Step::Do(f) => {
                    f(self);
                    // The other window shows what was just applied.
                    self.inspector = None;
                    // What applies without closing comes back.
                    self.popup = self.dialog.take_if(|d| d.floats());
                    close = self.popup.is_none();
                }
            }
        });
        if close || !open {
            (self.popup, self.popup_open) = (None, false);
        }
    }

    /// The window "Properties", which docks: always the selection's.
    pub(super) fn properties_panel(&mut self, ui: &Ui) {
        let Some(d) = self.inspector.take() else {
            ui.text_disabled("Nothing is selected");
            return;
        };
        self.in_panel = true;
        let step = self.dialog_body(ui, d);
        self.in_panel = false;
        self.inspector = match step {
            Step::Stay(d) => Some(d),
            Step::Close => self.follow(None),
            Step::Do(f) => {
                f(self);
                if self.popup.as_ref().is_some_and(Dialog::of_selection) {
                    self.popup = self.follow(None);
                }
                self.follow(None)
            }
        };
    }

    /// The buttons under a form: those of a window that closes, or stays.
    pub(super) fn form_buttons(&self) -> (&'static str, &'static str) {
        if self.in_panel { ("Apply", "Revert") } else { ("OK", "Cancel") }
    }

    /// Applies the changes of a properties form, if it has some and they are valid.
    fn commit(&mut self, d: Dialog) {
        match d {
            Dialog::Entity(f) if f.modified() => {
                let valid = self
                    .scene(f.doc)
                    .is_some_and(|s| map::entity(&s, &f.id).is_some() && f.problem(&s).is_none());
                if valid {
                    self.apply_entity(*f);
                }
            }
            Dialog::Spawn(f) if f.modified() => self.apply_spawn(*f),
            Dialog::Part(f) if f.modified() => self.apply_part(*f),
            _ => {}
        }
    }

    /// The form of the selection, which is `d` if it is already. What was changed in another
    /// one and not applied is applied, as in Hammer. Without a selection there is no form.
    pub(super) fn follow(&mut self, d: Option<Dialog>) -> Option<Dialog> {
        if d.as_ref().is_some_and(|d| !d.of_selection()) {
            return d;
        }
        let id = self.active.unwrap_or(usize::MAX);
        let key = self.maps.get(&id).and_then(|m| m.selection.last().cloned());
        let part = self.objects.get(&id).and_then(|o| o.selection.last().copied());
        match (d, &key, part) {
            (Some(Dialog::Entity(mut f)), Some(map::Key::Entity(e)), _)
                if f.doc == id && f.id == *e =>
            {
                let s = self.scene(id).filter(|s| map::entity(s, e).is_some())?;
                f.refresh(&s);
                return Some(Dialog::Entity(f));
            }
            (Some(Dialog::Spawn(mut f)), Some(map::Key::Spawn(n)), _)
                if f.doc == id && f.old == *n =>
            {
                let s = self.scene(id).filter(|s| s.file.spawns.contains_key(n))?;
                f.refresh(&s);
                return Some(Dialog::Spawn(f));
            }
            (Some(Dialog::Part(f)), _, Some(p)) if f.doc == id && f.part == p => {
                let o = self.object(id).filter(|o| ops::exists(o, p))?;
                if !f.stale(&o) {
                    return Some(Dialog::Part(f));
                }
            }
            (Some(old), ..) => self.commit(old),
            (None, ..) => {}
        }
        if let Some(s) = self.scene(id) {
            return self.form_of(id, &s, &key?);
        }
        let part = part?;
        let o = self.object(id).filter(|o| ops::exists(o, part))?;
        Some(Dialog::Part(Box::new(PartForm::new(id, &o, part))))
    }

    pub(super) fn dialogs(&mut self, ui: &Ui) {
        // The floating ones are shown by `properties_popup`, from the next frame on.
        let Some(d) = self.dialog.take_if(|d| !d.floats()) else { return };
        // The title may change from a frame to the next; what follows ### is the identity.
        let label = format!("{}###dialog", d.title());
        let _padding = ui.push_style_var(StyleVar::WindowPadding([12.0, 12.0]));
        ui.open_popup(&label);
        let [w, h] = ui.io().display_size;
        // SAFETY: plain calls into ImGui, in a frame.
        unsafe {
            imgui::sys::igSetNextWindowPos(
                imgui::sys::ImVec2::new(w * 0.5, h * 0.4),
                Condition::Always as i32,
                imgui::sys::ImVec2::new(0.5, 0.5),
            );
        }
        let step = ui
            .modal_popup_config(&label)
            .resizable(false)
            .movable(false)
            .always_auto_resize(true)
            .save_settings(false)
            .build(|| {
                let mut step = self.dialog_body(ui, d.clone());
                // A changed file needs an answer; the others are cancelled.
                if ui.is_key_pressed(Key::Escape)
                    && matches!(step, Step::Stay(_))
                    && !matches!(d, Dialog::Changed(_))
                {
                    step = Step::Close;
                }
                if !matches!(step, Step::Stay(_)) {
                    ui.close_current_popup();
                }
                step
            });
        match step.unwrap_or(Step::Stay(d)) {
            Step::Stay(d) => self.dialog = Some(d),
            Step::Close => {}
            Step::Do(f) => f(self),
        }
    }

    fn dialog_body(&self, ui: &Ui, d: Dialog) -> Step {
        match d {
            Dialog::Error(text) => {
                wrapped(ui, &text);
                if button(ui, "OK") { Step::Close } else { Step::Stay(Dialog::Error(text)) }
            }
            Dialog::Unsaved(after) => self.unsaved(ui, after),
            Dialog::Changed(id) => {
                let Some(doc) = self.docs.get(id) else { return Step::Close };
                wrapped(ui, &format!("Another program changed {}.", doc.title));
                if button(ui, "Reload") {
                    return act(move |e| {
                        let r = e.docs.get_mut(id).map_or(Ok(()), |d| d.reload());
                        e.report(r);
                    });
                }
                ui.same_line();
                if button(ui, "Keep mine") {
                    return act(move |e| {
                        if let Some(d) = e.docs.get_mut(id) {
                            d.ignore_disk();
                        }
                    });
                }
                Step::Stay(Dialog::Changed(id))
            }
            Dialog::New(kind, name) => self.named(
                ui,
                name,
                "Create",
                move |name| Dialog::New(kind, name),
                move |e, name| {
                    if kind == AssetKind::Text {
                        e.new_text(name);
                        return;
                    }
                    // A plain colour if there is one.
                    let list = e.materials();
                    let plain = list.iter().find(|m| m.1.color.is_some());
                    let material = plain.or(list.first()).map(|m| m.0.clone());
                    let Some(material) = material else {
                        e.dialog = Some(Dialog::Error("The project has no material yet".into()));
                        return;
                    };
                    let asset = Asset { kind, name };
                    if e.file_operation(|p| files::create(p, &asset, &material)) {
                        e.open_asset(&asset);
                    }
                },
            ),
            Dialog::NewFolder(parent, name) => {
                let again = parent.clone();
                self.named(
                    ui,
                    name,
                    "Create",
                    move |name| Dialog::NewFolder(again, name),
                    move |e, name| {
                        if e.file_operation(|p| files::create_folder(p, &parent, &name).map(drop)) {
                            e.show_folder(Some(parent.join(name)));
                        }
                    },
                )
            }
            Dialog::RenameFolder(path, name) => {
                let again = path.clone();
                self.named(
                    ui,
                    name,
                    "Rename",
                    move |name| Dialog::RenameFolder(again, name),
                    move |e, name| e.rename_folder(&path, &name),
                )
            }
            Dialog::Duplicate(asset, name) => {
                let again = asset.clone();
                self.named(
                    ui,
                    name,
                    "Duplicate",
                    move |name| Dialog::Duplicate(again, name),
                    move |e, name| {
                        let to = Asset { kind: asset.kind, name };
                        if e.file_operation(|p| files::duplicate(p, &asset, &to.name)) {
                            e.open_asset(&to);
                        }
                    },
                )
            }
            Dialog::Rename(asset, name) => {
                wrapped(
                    ui,
                    "Every file that names it is changed, and everything is saved first. This \
                     cannot be undone. C code that names it is not changed.",
                );
                let again = asset.clone();
                self.named(
                    ui,
                    name,
                    "Rename",
                    move |name| Dialog::Rename(again, name),
                    move |e, name| {
                        e.file_operation(|p| files::rename(p, &asset, &name));
                    },
                )
            }
            Dialog::Delete(asset, users) => {
                if users.is_empty() {
                    ui.text("No file of the project names it.");
                } else {
                    ui.text(format!("{} file(s) name it and will not compile:", users.len()));
                    users.iter().take(12).for_each(|u| ui.bullet_text(u));
                }
                if !matches!(asset.kind, AssetKind::Material | AssetKind::Text) {
                    ui.text("Everything is saved first. This cannot be undone.");
                }
                if button(ui, "Delete") {
                    return act(move |e| {
                        if asset.kind == AssetKind::Text {
                            e.edit_settings(|p| {
                                p.texts.iter_mut().for_each(|t| t.0.retain(|x| x.0 != asset.name));
                            });
                        } else if asset.kind == AssetKind::Material {
                            e.edit_materials(|m| m.retain(|x| x.0 != asset.name));
                        } else {
                            e.file_operation(|p| files::delete(p, &asset));
                        }
                    });
                }
                ui.same_line();
                if button(ui, "Cancel") {
                    return Step::Close;
                }
                Step::Stay(Dialog::Delete(asset, users))
            }
            Dialog::Material(form) => self.material_form(ui, form),
            Dialog::GsName(n, name) => {
                let again = n.clone();
                self.named(
                    ui,
                    name,
                    "OK",
                    move |name| Dialog::GsName(again, name),
                    move |e, name| e.gs_named(*n, &name),
                )
            }
            Dialog::CutName(id, what, name) => {
                let again = what.clone();
                self.named(
                    ui,
                    name,
                    "OK",
                    move |name| Dialog::CutName(id, again, name),
                    move |e, name| e.cut_named(id, what, &name),
                )
            }
            Dialog::AnimName(id, old, name) => {
                let again = old.clone();
                self.named(
                    ui,
                    name,
                    "OK",
                    move |name| Dialog::AnimName(id, again, name),
                    move |e, name| e.anim_named(id, old, &name),
                )
            }
            Dialog::Rule(form) => self.rule_form(ui, form),
            Dialog::Entity(form) => self.entity_form(ui, form),
            Dialog::Spawn(form) => self.spawn_form(ui, form),
            Dialog::Map(form) => self.map_form(ui, form),
            Dialog::Part(form) => self.part_form(ui, form),
            Dialog::Object(form) => self.object_form(ui, form),
            Dialog::NewGroup(id, name) => self.named(
                ui,
                name,
                "Create",
                move |name| Dialog::NewGroup(id, name),
                move |e, name| {
                    let taken = e.scene(id).is_some_and(|s| s.groups.iter().any(|g| g.0 == name));
                    if taken {
                        e.dialog = Some(Dialog::Error("This LoadGroup already exists".into()));
                    } else {
                        e.edit_scene(id, |s| map::new_group(s, name.clone()));
                        e.maps.entry(id).or_default().group = Some(name);
                    }
                },
            ),
            Dialog::Group(id, name, mut loaded) => {
                ui.checkbox("Loaded when the game starts", &mut loaded);
                if button(ui, "OK") {
                    return act(move |e| {
                        e.edit_scene(id, |s| {
                            for g in s.groups.iter_mut().filter(|g| g.0 == name) {
                                g.1.start_loaded = loaded;
                            }
                        });
                    });
                }
                ui.same_line();
                let empty =
                    |s: &Scene| s.groups.iter().any(|g| g.0 == name && g.1.entities.is_empty());
                let empty = self.scene(id).is_some_and(|s| empty(&s));
                let delete = {
                    let _d = ui.begin_disabled(!empty);
                    button(ui, "Delete")
                };
                if delete {
                    return act(move |e| {
                        e.edit_scene(id, |s| s.groups.retain(|g| g.0 != name));
                    });
                }
                ui.same_line();
                if button(ui, "Cancel") {
                    return Step::Close;
                }
                Step::Stay(Dialog::Group(id, name, loaded))
            }
        }
    }

    fn unsaved(&self, ui: &Ui, after: After) -> Step {
        let ids: Vec<usize> = match after {
            After::Close(id) => vec![id],
            _ => self.docs.dirty().map(|d| d.id).collect(),
        };
        for d in ids.iter().filter_map(|&id| self.docs.get(id)) {
            ui.bullet_text(&d.title);
        }
        let next = after.clone();
        if button(ui, "Save") {
            return act(move |e| {
                if e.save(&ids) {
                    e.after(next);
                }
            });
        }
        ui.same_line();
        if button(ui, "Discard") {
            return act(move |e| e.after(next));
        }
        ui.same_line();
        if button(ui, "Cancel") {
            return Step::Close;
        }
        Step::Stay(Dialog::Unsaved(after))
    }

    /// A dialog that asks for a name.
    fn named(
        &self,
        ui: &Ui,
        mut name: String,
        verb: &str,
        stay: impl FnOnce(String) -> Dialog,
        done: impl FnOnce(&mut Editor, String) + 'static,
    ) -> Step {
        if ui.is_window_appearing() {
            ui.set_keyboard_focus_here();
        }
        ui.set_next_item_width(320.0);
        let enter = ui.input_text("##name", &mut name).enter_returns_true(true).build();
        let valid = check_name(&name).is_ok();
        if enter && !valid {
            // Enter left the field: come back to it.
            ui.set_keyboard_focus_here_with_offset(FocusedWidget::Previous);
        }
        ui.text_disabled("Lower-case letters, digits and _");
        let clicked = {
            let _d = ui.begin_disabled(!valid);
            button(ui, verb)
        };
        if valid && (enter || clicked) {
            return act(move |e| done(e, name));
        }
        ui.same_line();
        if button(ui, "Cancel") {
            return Step::Close;
        }
        Step::Stay(stay(name))
    }

    fn material_form(&self, ui: &Ui, mut f: Box<MaterialForm>) -> Step {
        #[cfg(test)]
        super::tests::record("Name", ui.cursor_screen_pos().map(|v| v + 10.0));
        ui.set_next_item_width(240.0);
        match &f.edited {
            Some(name) => ui.text(name),
            None => drop(ui.input_text("Name", &mut f.name).build()),
        }
        if ui.radio_button_bool("Colour", !f.textured) {
            f.textured = false;
        }
        ui.same_line();
        if ui.radio_button_bool("Texture", f.textured) {
            f.textured = true;
        }
        ui.set_next_item_width(240.0);
        if f.textured {
            let textures = self.project.iter().flat_map(|p| &p.assets);
            let textures = textures.filter(|a| a.kind == AssetKind::Texture);
            if let Some(_c) = ui.begin_combo("##texture", &f.texture) {
                for t in textures {
                    if ui.selectable_config(&t.name).selected(t.name == f.texture).build() {
                        f.texture = t.name.clone();
                    }
                }
            }
        } else {
            ui.color_edit3("##color", &mut f.color);
        }
        ui.checkbox("Unlit", &mut f.unlit);
        ui.checkbox("No fog", &mut f.no_fog);
        let taken = f.edited.is_none()
            && self.materials().iter().any(|m| m.0 == f.name || f.name == "none");
        let valid = check_name(&f.name).is_ok()
            && f.name != "none"
            && !taken
            && (!f.textured || !f.texture.is_empty());
        if taken {
            ui.text("This name is already used");
        }
        let ok = {
            let _d = ui.begin_disabled(!valid);
            button(ui, "OK")
        };
        if ok {
            return act(move |e| {
                let material = Material {
                    color: (!f.textured).then(|| format_color(f.color)),
                    texture: f.textured.then_some(f.texture),
                    unlit: f.unlit,
                    no_fog: f.no_fog,
                };
                e.set_material(f.name, material);
            });
        }
        ui.same_line();
        if button(ui, "Cancel") {
            return Step::Close;
        }
        Step::Stay(Dialog::Material(f))
    }

    fn new_text(&mut self, name: String) {
        self.flush_settings();
        let taken =
            self.settings_file().and_then(|f| f.texts).is_some_and(|t| t.get(&name).is_some());
        if taken {
            self.dialog = Some(Dialog::Error(format!("there is already a text named {name:?}")));
            return;
        }
        self.edit_settings(|p| {
            p.texts.get_or_insert_with(Default::default).0.push((name, String::new()));
        });
    }

    /// Adds or changes a material, unless it would stay the same.
    fn set_material(&mut self, name: String, m: Material) {
        if self.materials().iter().any(|x| x.0 == name && x.1 == m) {
            return;
        }
        self.edit_materials(|list| match list.iter_mut().find(|x| x.0 == name) {
            Some(x) => x.1 = m,
            None => list.push((name, m)),
        });
    }
}

pub(super) fn button(ui: &Ui, label: &str) -> bool {
    let b = ui.button_with_size(label, [100.0, 0.0]);
    #[cfg(test)]
    super::tests::record_item(ui, label);
    b
}

/// A button as wide as its window.
pub(super) fn wide_button(ui: &Ui, label: &str) -> bool {
    let b = ui.button_with_size(label, [-1.0, 0.0]);
    #[cfg(test)]
    super::tests::record_item(ui, label);
    b
}

fn wrapped(ui: &Ui, text: &str) {
    let _wrap = ui.push_text_wrap_pos_with_pos(480.0);
    ui.text(text);
    ui.spacing();
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn colours_survive_a_round_trip() {
        for c in ["#000000", "#ffffff", "#8cb8e0", "#0102fe"] {
            assert_eq!(format_color(parse_color(c).unwrap()), c);
        }
        for c in ["", "8cb8e0", "#8cb8e", "#8cb8e0f", "#gggggg", "#é1234"] {
            assert_eq!(parse_color(c), None, "{c}");
        }
    }
}
