//! The properties dialogs of the map editor: an entity (class, outputs, inputs, flags), a
//! spawn, the map.

use std::collections::BTreeMap;
use std::sync::Arc;

use imgui::{ComboBoxFlags, TabBar, TabItem, Ui};
use quart16_formats::cutscene::Cutscene;
use quart16_formats::file::check_name;
use quart16_formats::logic::{Class, Classes, Gamestate};
use quart16_formats::project::Project as Merged;
use quart16_formats::scene::{Camera, Instance, Origin, Output, SceneFile, SceneStart, Spawn, Sun};
use quart16_formats::ui::{BUTTON_CLASS, PANEL_CLASS, Panel, UI_PREFIX};
use serde_json::{Map, Value, json};

use super::Editor;
use super::dialogs::{Dialog, Step, act, button, format_color, parse_color};
use super::gamestate::MAX_ROOTS;
use super::sidebar::is_ui;
use crate::doc::content::{Content, Scene, group_files};
use crate::doc::map::{self, Key};
use crate::doc::project::AssetKind;
use crate::doc::shapes;

/// Height kept for the buttons under a form.
pub(super) const FOOTER: f32 = 54.0;
/// Column of the values in the forms.
const VALUE_X: f32 = 150.0;
const VALUE_W: f32 = 330.0;

/// The names the lists of a form propose.
#[derive(Default)]
pub struct Names {
    pub classes: Classes,
    pub(super) gamestates: Vec<(String, Gamestate)>,
    pub(super) texts: Vec<String>,
    objects: Vec<String>,
    /// The objects of the pools, by role.
    pools: BTreeMap<String, Vec<String>>,
    cutscenes: Vec<String>,
    events: Vec<String>,
    /// The spawns and the loadgroups of each scene.
    pub(super) scenes: BTreeMap<String, (Vec<String>, Vec<String>)>,
    /// The gamestates of the start of each scene.
    pub(super) starts: Vec<(String, Vec<String>)>,
    /// The targets of the open scene, each with a class.
    pub(super) targets: Vec<(String, String)>,
    /// `scene/name` of the other scenes.
    pub(super) far: Vec<(String, String)>,
    scene: String,
    /// What sends something to the entity or listens to it: where, and what.
    inputs: Vec<(String, String)>,
}

/// `*` stands for anything.
fn matches(pattern: &str, name: &str) -> bool {
    match pattern.split_once('*') {
        None => pattern == name,
        Some((head, tail)) => {
            name.len() >= head.len() + tail.len()
                && name.starts_with(head)
                && name.is_char_boundary(head.len())
                && (0..=name.len() - head.len())
                    .filter(|&i| name.is_char_boundary(head.len() + i))
                    .any(|i| matches(tail, &name[head.len() + i..]))
        }
    }
}

fn class_of(i: &Instance) -> &str {
    i.class.as_deref().unwrap_or("prop_static")
}

impl Names {
    /// `id` is the document the names are for: a scene, or a gamestate.
    pub(super) fn new(e: &Editor, id: usize, about: Option<&Instance>) -> Self {
        let mut n = Self::default();
        let Some(p) = &e.project else { return n };
        n.classes = p.classes.clone();
        n.scene = e
            .docs
            .get(id)
            .map(|d| d.title.trim_end_matches(".scene").to_string())
            .unwrap_or_default();
        if let Ok(m) = Merged::load(&p.path) {
            n.texts = m.texts.into_keys().collect();
            for (role, given) in &m.objects.0 {
                let list = given.items().iter().map(|i| i.object.clone()).collect();
                n.pools.insert(role.clone(), list);
            }
        }
        let objects = p.assets.iter().filter(|a| a.kind == AssetKind::Object);
        n.objects = objects.map(|a| a.name.clone()).collect();
        for (name, path) in p.files(AssetKind::Cutscene) {
            if let Ok(c) = Cutscene::read(&path) {
                n.events.extend(c.events.into_iter().map(|e| e.name));
            }
            n.cutscenes.push(name);
        }
        // Those of the open scenes may not be saved.
        for d in &e.docs.list {
            if let Content::Scene(s) = &*d.history.now {
                n.events
                    .extend(s.cutscenes.iter().flat_map(|c| &c.1.events).map(|e| e.name.clone()));
                n.cutscenes.extend(s.cutscenes.iter().map(|c| c.0.clone()));
            }
        }
        n.cutscenes.sort();
        n.cutscenes.dedup();
        n.events.sort();
        n.events.dedup();
        for (name, path) in p.files(AssetKind::Scene) {
            // The open documents may have changes that are not saved.
            let open = e.docs.list.iter().find(|d| d.path == path).map(|d| d.history.now.clone());
            let scene = match open.as_deref() {
                Some(Content::Scene(s)) => s.clone(),
                _ => match read_scene(&path) {
                    Some(s) => s,
                    None => continue,
                },
            };
            let spawns = scene.file.spawns.keys().cloned().collect();
            let groups = scene.groups.iter().map(|g| g.0.clone()).collect();
            let here = name == n.scene;
            for (_, i) in map::entities(&scene) {
                if i.is_static() {
                    continue;
                }
                let (target, class) = (i.target_name().to_string(), class_of(i).to_string());
                match here {
                    true => n.targets.push((target, class)),
                    false => n.far.push((format!("{name}/{target}"), class)),
                }
            }
            if let Some(a) = about {
                for (_, i) in map::entities(&scene) {
                    let aimed = i.outputs.iter().filter(|o| n.aims(&o.target, here, i, a));
                    let found: Vec<_> = aimed
                        .map(|o| (format!("{name}: {}", i.id), format!("{} -> {}", o.on, o.input)))
                        .collect();
                    n.inputs.extend(found);
                }
            }
            n.starts.push((name.clone(), scene.file.start.gamestates.clone()));
            n.scenes.insert(name, (spawns, groups));
        }
        // The panels and their buttons, those being changed included.
        for (name, path) in p.files(AssetKind::Panel) {
            let open = e.docs.list.iter().find(|d| d.path == path).and_then(|d| e.panel(d.id));
            let Some(panel) = open.or_else(|| Panel::read(&path).ok()) else { continue };
            n.far.push((format!("{UI_PREFIX}/{name}"), PANEL_CLASS.into()));
            for b in panel.buttons().filter_map(|w| w.id.as_deref()) {
                n.far.push((format!("{UI_PREFIX}/{name}/{b}"), BUTTON_CLASS.into()));
            }
        }
        n.targets.sort();
        n.targets.dedup();
        n.far.sort();
        n.far.dedup();
        if let Some(a) = about {
            n.gamestate_inputs(e, a);
        }
        n
    }

    /// An output of `from` goes to `to`.
    fn aims(&self, target: &str, here: bool, from: &Instance, to: &Instance) -> bool {
        let name = match target.split_once('/') {
            Some((scene, name)) if scene == self.scene => name,
            Some(_) => return false,
            None if here => target,
            None => return false,
        };
        matches(name, to.target_name()) || (name == "!self" && from.id == to.id)
    }

    fn gamestate_inputs(&mut self, e: &Editor, to: &Instance) {
        let Some(p) = &e.project else { return };
        let hit = |target: &str| match target.split_once('/') {
            Some((scene, name)) => scene == self.scene && matches(name, to.target_name()),
            None => !target.starts_with('!') && matches(target, to.target_name()),
        };
        let mut found = Vec::new();
        for (name, path) in p.files(AssetKind::Gamestate) {
            let Ok(g) = Gamestate::read(&path) else { continue };
            let states = g.states.0.iter().map(|(n, s)| (n.as_str(), &s.on, Some(s)));
            for (state, rules, s) in states.chain([("(all states)", &g.on, None)]) {
                let place = format!("{name}: {state}");
                for r in rules.iter() {
                    if let Some((t, o)) = r.output.as_deref().and_then(|o| o.rsplit_once('.'))
                        && hit(t)
                    {
                        found.push((place.clone(), format!("listens to {o}")));
                    }
                }
                let actions = rules.iter().flat_map(|r| &r.actions);
                let more = s.iter().flat_map(|s| s.enter.iter().chain(&s.exit));
                for a in actions.chain(more) {
                    if let Some(t) = a.get("send").and_then(Value::as_str)
                        && hit(t)
                    {
                        let input = a.get("input").and_then(Value::as_str).unwrap_or_default();
                        found.push((place.clone(), format!("sends {input}")));
                    }
                }
            }
        }
        self.inputs.extend(found);
    }

    /// The inputs of what an output aims at, with their types.
    pub(super) fn inputs_of(&self, target: &str, own: &str) -> Vec<(String, String)> {
        let classes: Vec<&str> = match target {
            "!self" => vec![own],
            "!player" => vec!["player"],
            t => self
                .targets
                .iter()
                .chain(&self.far)
                .filter(|x| matches(t, &x.0))
                .map(|x| x.1.as_str())
                .collect(),
        };
        self.members(&classes, |c| &c.inputs)
    }

    pub(super) fn inputs_of_classes(&self, classes: &[&str]) -> Vec<(String, String)> {
        self.members(classes, |c| &c.inputs)
    }

    /// The outputs of what a target names.
    pub(super) fn outputs_of(&self, target: &str) -> Vec<(String, String)> {
        let classes = self.classes_of(target);
        self.members(&classes, |c| &c.outputs)
    }

    /// The classes of what a target names, with `*`s.
    pub(super) fn classes_of(&self, target: &str) -> Vec<&str> {
        if target == "!player" {
            return vec!["player"];
        }
        let all = self.targets.iter().chain(&self.far);
        all.filter(|x| {
            matches(target, &x.0)
                || (!target.contains('/')
                    && !is_ui(&x.1)
                    && x.0.split_once('/').is_some_and(|n| matches(target, n.1)))
        })
        .map(|x| x.1.as_str())
        .collect()
    }

    fn members(
        &self,
        classes: &[&str],
        of: impl Fn(&quart16_formats::logic::Class) -> &quart16_formats::file::Ordered<String>,
    ) -> Vec<(String, String)> {
        let mut out: Vec<(String, String)> = Vec::new();
        for c in &self.classes.classes {
            // Who `!activator` or an unknown name is cannot be known: any input.
            if !classes.is_empty() && !classes.contains(&c.name.as_str()) {
                continue;
            }
            for i in &of(c).0 {
                if out.iter().all(|o| o.0 != i.0) {
                    out.push(i.clone());
                }
            }
        }
        out
    }

    /// The loadgroups of every scene, as `scene/group`.
    pub(super) fn groups(&self) -> Vec<String> {
        let of = |(s, x): (&String, &(Vec<String>, Vec<String>))| {
            x.1.iter().map(|g| format!("{s}/{g}")).collect::<Vec<_>>()
        };
        self.scenes.iter().flat_map(of).collect()
    }

    /// Those of a gamestate, with the gamestates of the files and of the open documents.
    pub(super) fn of_gamestate(e: &Editor, id: usize) -> Self {
        let mut n = Self::new(e, id, None);
        let Some(p) = &e.project else { return n };
        for (name, path) in p.files(AssetKind::Gamestate) {
            n.gamestates.extend(Gamestate::read(&path).ok().map(|g| (name, g)));
        }
        for d in &e.docs.list {
            if let Content::Gamestate(g) = &*d.history.now {
                n.gamestates.retain(|x| g.get(&x.0).is_none());
                n.gamestates.extend(g.files.iter().cloned());
            }
        }
        n
    }

    pub(super) fn list(&self, ty: &str, scene: &str) -> Option<Vec<String>> {
        let here = self.scenes.get(scene);
        Some(match ty {
            "text" => self.texts.clone(),
            // A text parameter: written as it is, or a text of the project after `@`.
            PARAM_TEXT => self.texts.iter().map(|t| format!("@{t}")).collect(),
            "scene" => self.scenes.keys().cloned().collect(),
            "spawn" => here.map(|s| s.0.clone()).unwrap_or_default(),
            // A loadgroup is named with its scene, as the compiler wants.
            "group" => self.groups(),
            "cutscene" => self.cutscenes.clone(),
            "event" => self.events.clone(),
            "object" => self.objects.clone(),
            // Of the pool the key `type` next to it names, which is given as the scene.
            "pool_object" => self.pools.get(scene).cloned().unwrap_or_default(),
            "entity" => {
                self.targets.iter().chain(&self.far).map(|t| t.0.clone()).collect::<Vec<_>>()
            }
            // An object of the pool of that role; empty: none.
            _ if ty.starts_with("pool:") => {
                let role = ty.trim_start_matches("pool:").trim_end_matches('?');
                self.pools.get(role).cloned().unwrap_or_default()
            }
            _ => self.classes.enums.get(ty.strip_prefix("enum:")?)?.clone(),
        })
    }
}

fn read_scene(path: &std::path::Path) -> Option<Scene> {
    let file = SceneFile::read(path).ok()?;
    let groups = group_files(path).ok()?.into_iter();
    let groups = groups
        .filter_map(|(n, p)| Some((n, quart16_formats::scene::GroupFile::read(&p).ok()?)))
        .collect();
    Some(Scene {
        file,
        grids: Arc::default(),
        traffic: Default::default(),
        groups,
        name: String::new(),
        blocks: Vec::new(),
        cutscenes: Vec::new(),
    })
}

pub(super) fn label(ui: &Ui, text: &str) {
    ui.align_text_to_frame_padding();
    ui.text(text);
    // The window may be docked in a narrow column.
    let wide = ui.window_content_region_max()[0];
    ui.same_line_with_pos(VALUE_X.min(wide * 0.45));
    ui.set_next_item_width(VALUE_W.min(ui.content_region_avail()[0]).max(60.0));
}

/// The type a parameter of type `ty` is edited as: a text parameter is written in place
/// (`docs/formats.md` §9.2), so it gets [`PARAM_TEXT`].
pub(super) fn param_type(ty: &str) -> &str {
    match ty.trim_end_matches('?') {
        "text" => PARAM_TEXT,
        _ => ty,
    }
}

/// The type of a text parameter for [`typed`] and `Names::list`: the text itself, or
/// `@<name>` for a text of the project.
pub(super) const PARAM_TEXT: &str = "param_text";

/// The width of the field of a parameter of type `ty`: a text is a sentence.
pub(super) fn param_width(ty: &str) -> f32 {
    if param_type(ty) == PARAM_TEXT { 360.0 } else { 160.0 }
}

/// A list to choose from that also takes what is typed.
pub(super) fn choose(ui: &Ui, id: &str, value: &mut String, list: &[String]) {
    let _id = ui.push_id(id);
    let w = ui.calc_item_width();
    ui.set_next_item_width(w - 26.0);
    ui.input_text("##text", value).build();
    ui.same_line_with_spacing(0.0, 2.0);
    if let Some(_c) = ui.begin_combo_no_preview_with_flags("##list", ComboBoxFlags::NO_PREVIEW) {
        for (k, v) in list.iter().enumerate() {
            if ui.selectable_config(format!("{v}##{k}")).selected(v == value).build() {
                *value = v.clone();
            }
        }
    }
}

/// A value of a type of `classes.json`. Returns whether it changed.
pub(super) fn typed(
    ui: &Ui,
    id: &str,
    ty: &str,
    v: &mut Value,
    names: &Names,
    scene: &str,
) -> bool {
    let before = v.clone();
    match ty.trim_end_matches('?') {
        "none" => ui.text_disabled("none"),
        "bool" => {
            let mut b = v.as_bool().unwrap_or(false);
            ui.checkbox(format!("##{id}"), &mut b);
            *v = json!(b);
        }
        "int" => {
            let mut i = v.as_i64().unwrap_or(0) as i32;
            ui.input_int(format!("##{id}"), &mut i).build();
            *v = json!(i);
        }
        "fixed" => {
            let mut f = v.as_f64().unwrap_or(0.0);
            ui.input_scalar(format!("##{id}"), &mut f).display_format("%.3f").build();
            *v = json!(f);
        }
        ty => {
            let mut s = v.as_str().unwrap_or_default().to_string();
            choose(ui, id, &mut s, &names.list(ty, scene).unwrap_or_default());
            *v = json!(s);
        }
    }
    // 4 and 4.0 are the same number.
    *v != before && (v.as_f64().is_none() || v.as_f64() != before.as_f64())
}

#[derive(Clone)]
pub struct EntityForm {
    pub doc: usize,
    /// Its identifier when the dialog was opened.
    pub id: String,
    /// The entity it was made from, and what OK would write without a change.
    from: Instance,
    unchanged: String,
    i: Instance,
    name: String,
    names: Arc<Names>,
    new_prop: String,
}

impl EntityForm {
    pub fn new(e: &Editor, doc: usize, i: &Instance) -> Self {
        let mut f = Self {
            doc,
            id: i.id.clone(),
            from: i.clone(),
            unchanged: String::new(),
            name: i.name.clone().unwrap_or_default(),
            i: i.clone(),
            names: Arc::new(Names::new(e, doc, Some(i))),
            new_prop: String::new(),
        };
        f.unchanged = f.result();
        f
    }

    /// What OK would write.
    fn result(&self) -> String {
        format!("{:?}", self.clone().finish(!self.i.object.is_empty()))
    }

    #[cfg(test)]
    pub fn pos(&self) -> [f64; 3] {
        self.i.pos
    }

    pub fn modified(&self) -> bool {
        self.result() != self.unchanged
    }

    /// The entity changed outside of the form (moved, undone): the form takes what it did not
    /// change itself.
    pub fn refresh(&mut self, s: &Scene) {
        let Some(new) = map::entity(s, &self.id) else { return };
        if format!("{new:?}") == format!("{:?}", self.from) {
            return;
        }
        if !self.modified() {
            self.i = new.clone();
            self.name = new.name.clone().unwrap_or_default();
        } else {
            let old = &self.from;
            let same = |a: f64, b: f64| a == b || (a.is_nan() && b.is_nan());
            if (0..3).all(|k| same(self.i.pos[k], old.pos[k])) {
                self.i.pos = new.pos;
            }
            for (mine, old, new) in [
                (&mut self.i.yaw, old.yaw, new.yaw),
                (&mut self.i.pitch, old.pitch, new.pitch),
                (&mut self.i.roll, old.roll, new.roll),
            ] {
                if *mine == old {
                    *mine = new;
                }
            }
        }
        self.from = new.clone();
        let clean =
            Self { i: new.clone(), name: new.name.clone().unwrap_or_default(), ..self.clone() };
        self.unchanged = clean.result();
    }

    /// Another object: an identifier that was generated from the old one follows it. One that is
    /// aimed at keeps its name, or what aims at it would miss.
    pub fn set_object(&mut self, s: &Scene, object: &str) {
        let block = s.blocks.iter().any(|b| b.0 == self.i.object);
        let base = if block { shapes::BASE } else { &self.i.object };
        let generated = !self.i.object.is_empty()
            && self
                .i
                .id
                .strip_prefix(base)
                .and_then(|r| r.strip_prefix('_'))
                .is_some_and(|n| !n.is_empty() && n.bytes().all(|c| c.is_ascii_digit()));
        self.i.object = object.into();
        if generated && !object.is_empty() && self.names.inputs.is_empty() {
            self.i.id = map::new_id(s, object);
        }
    }

    /// What the first two fields of the form do.
    #[cfg(test)]
    pub fn set(&mut self, class: &str, name: &str) {
        self.i.class = Some(class.into());
        self.name = name.into();
    }

    /// Why it cannot be accepted.
    pub fn problem(&self, s: &Scene) -> Option<String> {
        if check_name(&self.i.id).is_err() {
            return Some("The identifier takes lower-case letters, digits and _".into());
        }
        if self.i.id != self.id && map::entity(s, &self.i.id).is_some() {
            return Some("Another entity has this identifier".into());
        }
        if !self.name.is_empty() && check_name(&self.name).is_err() {
            return Some("The name takes lower-case letters, digits and _".into());
        }
        if self.i.is_static() && self.i.object.is_empty() {
            return Some("Without an object it needs a class".into());
        }
        let class = self.names.classes.find(class_of(&self.i)).ok()?.1;
        if class.object && self.i.object.is_empty() {
            return Some(format!("{} needs an object", class.name));
        }
        let missing = class.keys.0.iter().find(|(n, k)| {
            let v = self.i.keys.get(n);
            k.default.is_none() && v.is_none_or(|v| v.as_str() == Some(""))
        });
        missing.map(|(n, _)| format!("The key {n} needs a value"))
    }

    /// The entity as it is written: nothing its class does not have.
    fn finish(mut self, zone_of_object: bool) -> Instance {
        self.i.name = Some(self.name).filter(|n| !n.is_empty());
        if self.i.class.as_deref() == Some("prop_static") {
            self.i.class = None;
        }
        if self.i.is_static() {
            self.i.name = None;
            self.i.keys.clear();
            self.i.outputs.clear();
            (self.i.disabled, self.i.reset) = (false, false);
        }
        if !self.i.object.is_empty() {
            self.i.zone = None;
        } else {
            self.i.props.clear();
        }
        if let Ok((_, c)) = self.names.classes.find(class_of(&self.i)) {
            self.i.keys.retain(|n, v| {
                c.keys.get(n).is_some_and(|k| k.default.as_ref().is_none_or(|d| !same(d, v)))
            });
            self.i.outputs.retain(|o| c.outputs.get(&o.on).is_some());
            if c.zone && self.i.zone.is_none() && self.i.object.is_empty() && !zone_of_object {
                self.i.zone = Some(map::new_zone());
                if !map::placed(&self.i) {
                    self.i.pos = [0.0; 3];
                }
            }
        }
        self.i
    }
}

/// The same value, 4 and 4.0 included.
fn same(a: &Value, b: &Value) -> bool {
    a == b || (a.as_f64().is_some() && a.as_f64() == b.as_f64())
}

impl Editor {
    pub(super) fn entity_form(&self, ui: &Ui, mut f: Box<EntityForm>) -> Step {
        let Some(scene) = self.scene(f.doc) else { return Step::Close };
        TabBar::new("properties").build(ui, || {
            let body = |name: &str, draw: &mut dyn FnMut()| {
                TabItem::new(name).build(ui, || {
                    ui.child_window("body")
                        .size([0.0, -FOOTER])
                        .horizontal_scrollbar(true)
                        .build(draw);
                });
            };
            body("Class", &mut || self.class_tab(ui, &mut f));
            let n = f.i.outputs.len();
            if !f.i.is_static() {
                body(&format!("Outputs ({n})###outputs"), &mut || outputs_tab(ui, &mut f));
                let n = f.names.inputs.len();
                body(&format!("Inputs ({n})###inputs"), &mut || {
                    for (place, what) in &f.names.inputs {
                        ui.text(place);
                        ui.same_line_with_pos(280.0);
                        ui.text(what);
                    }
                });
                body("Flags", &mut || {
                    ui.checkbox("Starts disabled", &mut f.i.disabled);
                    ui.checkbox("Reset whenever its scene is entered", &mut f.i.reset);
                });
            }
        });
        let problem = f.problem(&scene);
        ui.text_disabled(problem.as_deref().unwrap_or(" "));
        let (ok, apply) = {
            let _d = ui.begin_disabled(problem.is_some());
            let ok = button(ui, self.form_buttons().0);
            let mut apply = false;
            if !self.in_panel {
                ui.same_line();
                apply = button(ui, "Apply");
            }
            (ok, apply)
        };
        ui.same_line();
        if button(ui, self.form_buttons().1) {
            return Step::Close;
        }
        if !(ok || apply) {
            return Step::Stay(Dialog::Entity(f));
        }
        act(move |e| {
            let doc = f.doc;
            let id = e.apply_entity(*f);
            if apply && let Some(s) = e.scene(doc) {
                e.dialog = e.form_of(doc, &s, &Key::Entity(id));
            }
        })
    }

    /// Writes the entity of a form. Returns its identifier.
    pub(super) fn apply_entity(&mut self, f: EntityForm) -> String {
        let (doc, id) = (f.doc, f.id.clone());
        let has_zone = !f.i.object.is_empty();
        let mut new = f.finish(has_zone);
        // A block whose class needs a zone is one.
        let class = self.project.as_ref().and_then(|p| p.classes.find(class_of(&new)).ok());
        if class.is_some_and(|c| c.1.zone && !c.1.object)
            && let Some(s) = self.scene(doc)
        {
            shapes::to_zone(&s, &mut new);
        }
        let new_id = new.id.clone();
        let same = self
            .scene(doc)
            .and_then(|s| Some(format!("{:?}", map::entity(&s, &id)?)))
            .is_some_and(|old| old == format!("{new:?}"));
        if !same {
            self.edit_scene(doc, |s| {
                if let Some(i) = map::entity_mut(s, &id) {
                    *i = new;
                }
            });
        }
        if let Some(m) = self.maps.get_mut(&doc) {
            for k in &mut m.selection {
                if *k == Key::Entity(id.clone()) {
                    *k = Key::Entity(new_id.clone());
                }
            }
        }
        new_id
    }

    pub(super) fn apply_spawn(&mut self, f: SpawnForm) {
        let Some(s) = self.scene(f.doc) else { return };
        let taken = f.name != f.old && s.file.spawns.contains_key(&f.name);
        let gone = !s.file.spawns.contains_key(&f.old);
        if gone || taken || check_name(&f.name).is_err() || !f.modified() {
            return;
        }
        let (old, new) = (f.old.clone(), f.name.clone());
        self.edit_scene(f.doc, |s| {
            s.file.spawns.remove(&old);
            s.file.spawns.insert(new.clone(), f.spawn);
        });
        if let Some(m) = self.maps.get_mut(&f.doc) {
            m.selection = vec![Key::Spawn(new)];
        }
    }

    /// The form of something selected on a map.
    pub(super) fn form_of(&self, id: usize, s: &Scene, key: &Key) -> Option<Dialog> {
        match key {
            Key::Entity(e) => {
                let i = map::entity(s, e)?;
                Some(Dialog::Entity(Box::new(EntityForm::new(self, id, i))))
            }
            Key::Spawn(n) => {
                let sp = s.file.spawns.get(n)?;
                Some(Dialog::Spawn(Box::new(SpawnForm::new(id, n, sp))))
            }
        }
    }

    fn class_tab(&self, ui: &Ui, f: &mut EntityForm) {
        let names = f.names.clone();
        label(ui, "Class");
        let current = class_of(&f.i).to_string();
        if let Some(_c) = ui.begin_combo("##class", &current) {
            for c in names.classes.classes.iter().filter(|c| c.name != "player" && !is_ui(&c.name))
            {
                if ui.selectable_config(&c.name).selected(c.name == current).build() {
                    f.i.class = Some(c.name.clone()).filter(|c| c != "prop_static");
                    f.i.keys = c
                        .keys
                        .0
                        .iter()
                        .filter_map(|(n, _)| Some((n.clone(), f.i.keys.get(n)?.clone())))
                        .collect();
                }
            }
        }
        label(ui, "Identifier");
        ui.input_text("##id", &mut f.i.id).build();
        if !f.i.is_static() {
            label(ui, "Name");
            ui.input_text("##name", &mut f.name).hint("its identifier").build();
        }
        label(ui, "Object");
        let shown = if f.i.object.is_empty() { "(no object)" } else { &f.i.object };
        if let Some(_c) = ui.begin_combo("##object", shown) {
            let mut pick = None;
            if ui.selectable_config("(no object)").selected(f.i.object.is_empty()).build() {
                pick = Some(String::new());
            }
            for o in &names.objects {
                if ui.selectable_config(o).selected(*o == f.i.object).build() {
                    pick = Some(o.clone());
                }
            }
            if let Some(o) = pick.filter(|o| *o != f.i.object)
                && let Some(s) = self.scene(f.doc)
            {
                f.set_object(&s, &o);
            }
        }
        label(ui, "Position");
        if map::placed(&f.i) {
            ui.input_scalar_n("##pos", &mut f.i.pos).display_format("%.3f").build();
        } else if ui.button("Give it a place") {
            f.i.pos = [0.0; 3];
        }
        label(ui, "Yaw");
        ui.input_scalar("##yaw", &mut f.i.yaw).display_format("%.2f").build();
        if self.model(&f.i.object).is_some_and(|m| !m.upright) {
            label(ui, "Pitch, roll");
            let mut v = [f.i.pitch, f.i.roll];
            ui.input_scalar_n("##tilt", &mut v).display_format("%.2f").build();
            [f.i.pitch, f.i.roll] = v;
        }
        if f.i.object.is_empty()
            && let Some(z) = &mut f.i.zone
        {
            label(ui, "Zone bottom, top");
            let mut v = [z.bottom, z.top];
            ui.input_scalar_n("##zone", &mut v).display_format("%.3f").build();
            [z.bottom, z.top] = v;
        }
        if let Ok((_, class)) = names.classes.find(class_of(&f.i)) {
            if !class.keys.is_empty() {
                ui.separator();
            }
            for (name, key) in &class.keys.0 {
                label(ui, name);
                // A spawn is one of the scene the same entity names, else of its own.
                let scene = f.i.keys.get("scene").and_then(Value::as_str).unwrap_or(&names.scene);
                let role = f.i.keys.get("type").and_then(Value::as_str).unwrap_or_default();
                let scene = match key.ty.as_str() {
                    "spawn" => scene,
                    "pool_object" => role,
                    _ => &names.scene,
                };
                let scene = scene.to_string();
                let mut v =
                    f.i.keys.get(name).or(key.default.as_ref()).cloned().unwrap_or(Value::Null);
                if typed(ui, name, &key.ty, &mut v, &names, &scene) || key.default.is_none() {
                    f.i.keys.insert(name.clone(), v);
                }
            }
        }
        if !f.i.object.is_empty() {
            props(ui, &mut f.i.props, &mut f.new_prop);
        }
    }

    pub(super) fn spawn_form(&self, ui: &Ui, mut f: Box<SpawnForm>) -> Step {
        let Some(scene) = self.scene(f.doc) else { return Step::Close };
        label(ui, "Class");
        ui.text("info_spawn");
        label(ui, "Name");
        ui.input_text("##name", &mut f.name).build();
        label(ui, "Position");
        ui.input_scalar_n("##pos", &mut f.spawn.pos[..]).display_format("%.3f").build();
        label(ui, "On the ground");
        let mut on_ground = f.spawn.pos.len() == 2;
        if ui.checkbox("##ground", &mut on_ground) {
            let p = &f.spawn.pos;
            f.spawn.pos = match p[..] {
                [x, z] => {
                    vec![x, f64::from(map::ground(&scene, x as f32, z as f32)), z]
                }
                [x, _, z] => vec![x, z],
                _ => vec![0.0, 0.0],
            };
        }
        label(ui, "Yaw");
        ui.input_scalar("##yaw", &mut f.spawn.yaw).display_format("%.2f").build();
        let free = f.name == f.old || !scene.file.spawns.contains_key(&f.name);
        let valid = check_name(&f.name).is_ok() && free;
        ui.text_disabled(if valid { " " } else { "This name is not valid, or is used" });
        let ok = {
            let _d = ui.begin_disabled(!valid);
            button(ui, self.form_buttons().0)
        };
        if ok {
            return act(move |e| e.apply_spawn(*f));
        }
        ui.same_line();
        if button(ui, self.form_buttons().1) { Step::Close } else { Step::Stay(Dialog::Spawn(f)) }
    }

    pub(super) fn map_form(&self, ui: &Ui, mut f: Box<MapForm>) -> Step {
        let Some(scene) = self.scene(f.doc) else { return Step::Close };
        ui.child_window("body").size([0.0, -FOOTER]).build(|| self.map_fields(ui, &mut f, &scene));
        let problem = f.problem();
        ui.text_disabled(problem.unwrap_or(" "));
        let ok = {
            let _d = ui.begin_disabled(problem.is_some());
            button(ui, "OK")
        };
        if ok {
            return act(move |e| {
                e.edit_scene(f.doc, |s| f.apply(s));
            });
        }
        ui.same_line();
        if button(ui, "Cancel") { Step::Close } else { Step::Stay(Dialog::Map(f)) }
    }

    /// What a map has to say of a game that starts in it.
    fn start_fields(&self, ui: &Ui, f: &mut MapForm, scene: &Scene) {
        ui.separator();
        ui.text("When the game starts here");
        let spawns: Vec<String> = scene.file.spawns.keys().cloned().collect();
        let none = "(start, else the first)";
        label(ui, "Spawn");
        let shown = f.start.spawn.clone().unwrap_or_else(|| none.into());
        if let Some(_c) = ui.begin_combo("##spawn", shown) {
            if ui.selectable(none) {
                f.start.spawn = None;
            }
            for n in &spawns {
                if ui.selectable(n) {
                    f.start.spawn = Some(n.clone());
                }
            }
        }
        let global = self.settings_file().map(|p| p.gamestates).unwrap_or_default();
        let all = self.project.iter().flat_map(|p| &p.assets);
        let main = all.filter(|a| a.kind == AssetKind::Gamestate).map(|a| a.name.clone());
        let mut main: Vec<String> = main.collect();
        // One that is gone can still be taken out.
        main.extend(
            f.start.gamestates.iter().filter(|n| !main.contains(n)).cloned().collect::<Vec<_>>(),
        );
        label(ui, "Gamestates");
        ui.text_disabled("with the global ones of the project");
        for n in &main {
            if global.contains(n) && !f.start.gamestates.contains(n) {
                continue;
            }
            let mut on = f.start.gamestates.contains(n);
            let full = global.len() + f.start.gamestates.len() >= MAX_ROOTS;
            let _d = ui.begin_disabled(full && !on);
            if ui.checkbox(n, &mut on) {
                f.start.gamestates.retain(|x| x != n);
                f.start.gamestates.extend(on.then(|| n.clone()));
            }
        }
    }

    fn map_fields(&self, ui: &Ui, f: &mut MapForm, scene: &Scene) {
        label(ui, "Size (cells)");
        ui.input_scalar_n("##size", &mut f.size).build();
        label(ui, "Sky");
        ui.color_edit3("##sky", &mut f.sky);
        label(ui, "Fog");
        ui.checkbox("##fog", &mut f.fog);
        if f.fog {
            label(ui, "Fog start, end (m)");
            ui.input_scalar_n("##range", &mut f.range).display_format("%.1f").build();
        }
        label(ui, "Fog of its own colour");
        ui.checkbox("##own", &mut f.own_color);
        if f.own_color {
            label(ui, "Fog colour");
            ui.color_edit3("##fogcolor", &mut f.fog_color);
        }
        label(ui, "Own camera distance");
        ui.checkbox("##camera", &mut f.camera);
        if f.camera {
            label(ui, "Distance (m)");
            ui.input_scalar("##distance", &mut f.distance).display_format("%.2f").build();
        }
        label(ui, "Visibility sets");
        ui.checkbox("##pvs", &mut f.pvs);
        label(ui, "(0, 0) at the centre");
        ui.checkbox("##centred", &mut f.centred);
        ui.separator();
        label(ui, "Light goes (x, y, z)");
        ui.input_scalar_n("##sun", &mut f.sun.direction).display_format("%.2f").build();
        label(ui, "Ambient light (0-1)");
        ui.input_scalar("##ambient", &mut f.sun.ambient).display_format("%.2f").build();
        self.start_fields(ui, f, scene);
    }
}

/// The integers and references the game's code reads.
fn props(ui: &Ui, list: &mut Map<String, Value>, new: &mut String) {
    ui.separator();
    ui.text_disabled("Props read by the game's code");
    let mut gone = None;
    for (k, v) in list.iter_mut() {
        let _id = ui.push_id(k.as_str());
        label(ui, k);
        let mut text = v.as_str().map_or_else(|| v.to_string(), str::to_string);
        ui.set_next_item_width((VALUE_W.min(ui.content_region_avail()[0]) - 70.0).max(60.0));
        if ui.input_text("##value", &mut text).build() {
            *v = text.parse::<i32>().map_or_else(|_| json!(text), |n| json!(n));
        }
        ui.same_line();
        if ui.button("Remove") {
            gone = Some(k.clone());
        }
    }
    if let Some(k) = gone {
        list.remove(&k);
    }
    label(ui, "New prop");
    ui.set_next_item_width((VALUE_W.min(ui.content_region_avail()[0]) - 70.0).max(60.0));
    ui.input_text("##new", new).build();
    ui.same_line();
    let valid = check_name(new).is_ok() && !list.contains_key(new.as_str());
    let _d = ui.begin_disabled(!valid);
    if ui.button("Add") {
        list.insert(std::mem::take(new), json!(0));
    }
}

fn outputs_tab(ui: &Ui, f: &mut EntityForm) {
    let names = f.names.clone();
    let Ok((_, class)) = names.classes.find(class_of(&f.i)) else { return };
    outputs_list(ui, &mut f.i.outputs, class, &names);
}

/// The messages an entity sends, of a class.
pub(super) fn outputs_list(ui: &Ui, list: &mut Vec<Output>, class: &Class, names: &Names) {
    let outs: Vec<String> = class.outputs.0.iter().map(|o| o.0.clone()).collect();
    let mut targets: Vec<String> =
        ["!player", "!self", "!activator", "!caller"].map(str::to_string).into();
    targets.extend(names.targets.iter().chain(&names.far).map(|t| t.0.clone()));
    let mut gone = None;
    for (k, o) in list.iter_mut().enumerate() {
        let _id = ui.push_id_usize(k);
        ui.set_next_item_width(150.0);
        if let Some(_c) = ui.begin_combo("##on", &o.on) {
            for n in &outs {
                if ui.selectable_config(n).selected(*n == o.on).build() {
                    o.on = n.clone();
                }
            }
        }
        ui.same_line();
        ui.set_next_item_width(230.0);
        choose(ui, "target", &mut o.target, &targets);
        let inputs = names.inputs_of(&o.target, &class.name);
        ui.same_line();
        ui.set_next_item_width(170.0);
        if let Some(_c) = ui.begin_combo("##input", &o.input) {
            for (n, _) in &inputs {
                if ui.selectable_config(n).selected(*n == o.input).build() {
                    o.input = n.clone();
                    o.param = None;
                }
            }
        }
        ui.same_line();
        if ui.button("Remove") {
            gone = Some(k);
        }
        let ty = inputs.iter().find(|i| i.0 == o.input).map_or("none", |i| i.1.as_str());
        ui.indent();
        if ty != "none" {
            let mut given = o.param.is_some();
            if ui.checkbox("Parameter", &mut given) {
                o.param = given.then_some(Value::Null);
            }
            ui.same_line();
            if let Some(p) = &mut o.param {
                ui.set_next_item_width(param_width(ty));
                typed(ui, "param", param_type(ty), p, names, &names.scene);
                ui.same_line();
            }
        }
        ui.set_next_item_width(70.0);
        ui.input_scalar("Delay (s)", &mut o.delay).display_format("%.2f").build();
        ui.same_line();
        ui.checkbox("Once", &mut o.once);
        ui.unindent();
        ui.separator();
    }
    if let Some(k) = gone {
        list.remove(k);
    }
    if ui.button("Add output") {
        list.push(Output {
            on: outs.first().cloned().unwrap_or_default(),
            target: String::new(),
            input: String::new(),
            param: None,
            delay: 0.0,
            once: false,
        });
    }
}

#[derive(Clone)]
pub struct SpawnForm {
    pub doc: usize,
    pub old: String,
    from: String,
    name: String,
    spawn: Spawn,
}

impl SpawnForm {
    pub fn new(doc: usize, name: &str, spawn: &Spawn) -> Self {
        let from = format!("{spawn:?}");
        Self { doc, old: name.into(), from, name: name.into(), spawn: spawn.clone() }
    }

    pub fn modified(&self) -> bool {
        self.name != self.old || format!("{:?}", self.spawn) != self.from
    }

    /// The spawn changed outside of the form.
    pub fn refresh(&mut self, s: &Scene) {
        let Some(new) = s.file.spawns.get(&self.old) else { return };
        let now = format!("{new:?}");
        if now != self.from {
            self.spawn = new.clone();
            self.from = now;
        }
    }
}

#[derive(Clone)]
pub struct MapForm {
    doc: usize,
    size: [i32; 2],
    sky: [f32; 3],
    fog: bool,
    range: [f64; 2],
    own_color: bool,
    fog_color: [f32; 3],
    camera: bool,
    distance: f64,
    pvs: bool,
    /// The scene's origin is the middle of the map (`Origin::Center`).
    centred: bool,
    sun: Sun,
    start: SceneStart,
}

impl MapForm {
    pub fn new(doc: usize, s: &Scene) -> Self {
        let env = &s.file.environment;
        let sky = parse_color(&env.sky).unwrap_or([0.5; 3]);
        Self {
            doc,
            size: s.file.size.map(|v| v as i32),
            sky,
            fog: env.fog.enabled,
            range: [env.fog.start, env.fog.end],
            own_color: env.fog.color.is_some(),
            fog_color: env.fog.color.as_deref().and_then(parse_color).unwrap_or(sky),
            camera: s.file.camera.is_some(),
            distance: s.file.camera.as_ref().map_or(4.5, |c| c.distance),
            pvs: s.file.pvs,
            centred: s.file.origin == Origin::Center,
            sun: env.sun.clone(),
            start: s.file.start.clone(),
        }
    }

    fn problem(&self) -> Option<&'static str> {
        let chunk = quart16_formats::CHUNK_CELLS as i32;
        let max = quart16_formats::DRAW_DISTANCE_M;
        if self.size.iter().any(|&v| v <= 0 || v % chunk != 0) {
            return Some("Each side is a multiple of 16 cells");
        }
        let chunks = i64::from(self.size[0] / chunk) * i64::from(self.size[1] / chunk);
        if chunks > quart16_formats::scene::MAX_CHUNKS as i64 {
            return Some("The map has too many chunks (at most 1023)");
        }
        if self.sun.check().is_err() {
            return Some("The light needs a direction, and an ambient light of 0 to 1");
        }
        let [a, b] = self.range;
        if self.fog && !(0.0 <= a && a < b && b <= max) {
            return Some("The fog needs 0 <= start < end <= 26 m");
        }
        if self.camera && !(0.5..=20.0).contains(&self.distance) {
            return Some("The camera distance goes from 0.5 to 20 m");
        }
        None
    }

    fn apply(&self, s: &mut Scene) {
        let before = map::origin(s);
        map::resize(s, self.size.map(|v| v as usize));
        s.file.origin = if self.centred { Origin::Center } else { Origin::Corner };
        // What is placed stays where it is on the terrain.
        map::shift(s, before - map::origin(s));
        let env = &mut s.file.environment;
        env.sky = format_color(self.sky);
        env.fog.enabled = self.fog;
        [env.fog.start, env.fog.end] = self.range;
        env.fog.color = self.own_color.then(|| format_color(self.fog_color));
        s.file.camera = self.camera.then_some(Camera { distance: self.distance });
        env.sun = self.sun.clone();
        s.file.start = self.start.clone();
        s.file.pvs = self.pvs;
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_star_stands_for_anything() {
        assert!(matches("guard_*", "guard_1") && matches("*", "x") && matches("a*c", "abbc"));
        assert!(matches("a*b*c", "a1b2c") && matches("phone", "phone"));
        assert!(!matches("guard_*", "guard") && !matches("a*a", "a") && !matches("x", "xy"));
    }
}
