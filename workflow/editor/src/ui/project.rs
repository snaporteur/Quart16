//! The Project Settings tab: a form on the project file. What is typed in a field is one step to
//! undo, once the field is left.

use std::sync::Arc;

use imgui::{StyleVar, TabBar, TabItem, Ui};
use tinyengine_compiler::font;
use tinyengine_formats::file::Ordered;
use tinyengine_formats::profile::ProfileKind;
use tinyengine_formats::project::{
    Budget, FontDef, MAX_POOL, MAX_WEIGHT, PoolItem, ProjectFile, RoleObjects,
};
use tinyengine_formats::tree::FONTS;

use super::dialogs::{Dialog, button};
use super::gamestate::MAX_ROOTS;
use super::properties::label;
use super::{Editor, Input, Output, Pick, texture};
use crate::doc::content::Content;
use crate::doc::files;
use crate::doc::project::{Asset, AssetKind};

#[derive(Default)]
pub struct SettingsState {
    /// The file being changed, and the content it comes from.
    draft: Option<(Arc<Content>, ProjectFile)>,
    /// What the last check says of the size of the game.
    pub size: String,
}

/// A list to choose from. `none` is the label of the choice of nothing, when there is one.
pub(super) fn combo(
    ui: &Ui,
    id: &str,
    value: &str,
    list: &[String],
    none: Option<&str>,
) -> Option<String> {
    let mut chosen = None;
    let shown = if value.is_empty() { none.unwrap_or_default() } else { value };
    if let Some(_c) = ui.begin_combo(id, shown) {
        if let Some(n) = none
            && ui.selectable_config(n).selected(value.is_empty()).build()
        {
            chosen = Some(String::new());
        }
        for v in list {
            if ui.selectable_config(v).selected(v == value).build() {
                chosen = Some(v.clone());
            }
        }
    }
    #[cfg(test)]
    super::tests::record_item(ui, id);
    chosen
}

/// Gives a role its objects, or none.
fn set_role(f: &mut ProjectFile, role: &str, given: Option<RoleObjects>) {
    match (f.objects.position(role), given) {
        (Some(k), Some(g)) => f.objects.0[k].1 = g,
        (Some(k), None) => drop(f.objects.0.remove(k)),
        (None, Some(g)) => f.objects.0.push((role.into(), g)),
        (None, None) => {}
    }
}

/// A box that puts a name in a list or takes it out of it.
fn member(ui: &Ui, name: &str, list: &mut Vec<String>, locked: bool) {
    let mut on = list.iter().any(|n| n == name);
    let clicked = {
        let _d = ui.begin_disabled(locked);
        ui.checkbox(name, &mut on)
    };
    #[cfg(test)]
    super::tests::record(&format!("box {name}"), ui.item_rect_min().map(|x| x + 8.0));
    if clicked {
        list.retain(|n| n != name);
        if on {
            list.push(name.to_string());
        }
    }
}

impl Editor {
    /// Keeps what is being typed in the form: one step to undo.
    pub(super) fn flush_settings(&mut self) {
        let Some((from, f)) = self.settings_ui.draft.take() else { return };
        let path = self.project.as_ref().map(|p| p.path.clone());
        let d = self.docs.list.iter_mut().find(|d| Some(&d.path) == path.as_ref());
        if let Some(d) = d.filter(|d| Arc::ptr_eq(&d.history.now, &from)) {
            d.history.edit(|c| *c = Content::Project(f));
        }
    }

    pub(super) fn project_editor(
        &mut self,
        ui: &Ui,
        id: usize,
        [w, h]: [f32; 2],
        input: Input,
        out: &mut Output,
    ) -> String {
        let Some(d) = self.docs.get(id) else { return String::new() };
        let (now, path) = (d.history.now.clone(), d.path.display().to_string());
        let Content::Project(saved) = &*now else { return path };
        let draft = self.settings_ui.draft.take().filter(|x| Arc::ptr_eq(&x.0, &now));
        let before = draft.map_or_else(|| saved.clone(), |x| x.1);
        let mut f = before.clone();
        let _padding = ui.push_style_var(StyleVar::WindowPadding([14.0, 12.0]));
        let _spacing = ui.push_style_var(StyleVar::ItemSpacing([6.0, 6.0]));
        ui.child_window("settings").size([w, h]).always_use_window_padding(true).build(|| {
            let problems = self.settings_problems(&f);
            for p in &problems {
                ui.text_colored([1.0, 0.45, 0.4, 1.0], p);
                #[cfg(test)]
                super::tests::record("settings problem", ui.item_rect_min());
            }
            TabBar::new("sections").build(ui, || {
                let section = |name: &str, draw: &mut dyn FnMut()| {
                    let t = TabItem::new(name).begin(ui);
                    #[cfg(test)]
                    super::tests::record_item(ui, name);
                    if t.is_some() {
                        ui.child_window("body").horizontal_scrollbar(true).build(draw);
                    }
                };
                section("Game", &mut || self.game_section(ui, &mut f));
                section("Objects", &mut || self.objects_section(ui, &mut f));
                section("Texts", &mut || self.texts_section(ui, &mut f));
                section("Font", &mut || self.font_section(ui, &mut f, input, out));
                section("Budgets", &mut || self.budget_section(ui, &mut f));
                section("Classes", &mut || self.classes_section(ui));
            });
        });
        if format!("{f:?}") != format!("{saved:?}") {
            self.settings_ui.draft = Some((now.clone(), f));
            if !ui.is_any_item_active() {
                self.flush_settings();
            }
        }
        path
    }

    fn game_section(&mut self, ui: &Ui, f: &mut ProjectFile) {
        let Some(p) = &self.project else { return };
        let scenes = p.names(AssetKind::Scene);
        label(ui, "Start scene");
        if let Some(s) = combo(ui, "##start", &f.start, &scenes, None) {
            if let Some(list) = f.scenes.as_mut().filter(|l| !l.contains(&s)) {
                list.push(s.clone());
            }
            f.start = s;
        }
        ui.text_disabled(
            "Where the game starts in it, its gamestates and its light: Map properties",
        );
        ui.separator();
        ui.text("Scenes of the game");
        let mut all = f.scenes.is_none();
        let clicked = ui.checkbox("Every scene of the project", &mut all);
        #[cfg(test)]
        super::tests::record("Every scene", ui.item_rect_min().map(|x| x + 8.0));
        if clicked {
            f.scenes = (!all).then(|| scenes.clone());
        }
        if let Some(list) = &mut f.scenes {
            // One that is gone can still be taken out.
            let gone: Vec<_> = list.iter().filter(|n| !scenes.contains(n)).cloned().collect();
            for n in scenes.iter().chain(&gone) {
                member(ui, n, list, *n == f.start);
            }
        }
        ui.separator();
        ui.text("Global gamestates");
        ui.text_disabled("Started with the game, whatever its start scene (at most 4, with those");
        ui.text_disabled("of the start scene)");
        let main: Vec<String> = p
            .assets
            .iter()
            .filter(|a| a.kind == AssetKind::Gamestate)
            .map(|a| a.name.clone())
            .collect();
        let gone: Vec<_> = f.gamestates.iter().filter(|n| !main.contains(n)).cloned().collect();
        for n in main.iter().chain(&gone) {
            let full = f.gamestates.len() >= MAX_ROOTS && !f.gamestates.contains(n);
            member(ui, n, &mut f.gamestates, full);
        }
    }

    fn objects_section(&mut self, ui: &Ui, f: &mut ProjectFile) {
        let Some(p) = &self.project else { return };
        let objects = p.names(AssetKind::Object);
        let (roles, rest): (Vec<_>, Vec<_>) =
            p.classes.roles().into_iter().partition(|r| r.pool.is_none());
        ui.text_disabled("What the game's code draws. A role is declared in classes.json");
        for role in roles {
            label(ui, &role.name);
            let given = f.objects.get(&role.name);
            let now = given.and_then(RoleObjects::object).unwrap_or_default().to_string();
            let none = (!role.required).then_some("(none)");
            if let Some(v) = combo(ui, &format!("##{}", role.name), &now, &objects, none) {
                set_role(f, &role.name, (!v.is_empty()).then_some(RoleObjects::One(v)));
            }
        }
        for role in rest {
            if let Some(kind) = role.pool {
                ui.separator();
                self.pool_section(ui, f, &role.name, kind, &objects);
            }
        }
    }

    /// The objects a role draws from, with what each one weighs.
    fn pool_section(
        &mut self,
        ui: &Ui,
        f: &mut ProjectFile,
        role: &str,
        kind: ProfileKind,
        objects: &[String],
    ) {
        let Some(p) = &self.project else { return };
        let profile_kind = AssetKind::Profile(kind);
        let profiles = p.names(profile_kind);
        let _id = ui.push_id(role);
        let before = f.objects.get(role).map(|r| r.items().to_vec()).unwrap_or_default();
        let mut items = before.clone();
        let sum: u32 = items.iter().map(|i| i.weight).sum();
        ui.text(format!("Pool: {role}"));
        ui.text_disabled("Drawn from at random: an object, its profile, how often it comes");
        let (mut gone, mut open) = (None, None);
        for (k, i) in items.iter_mut().enumerate() {
            let _id = ui.push_id_usize(k);
            // An object is in a pool once.
            let free = |o: &&String| **o == i.object || before.iter().all(|b| b.object != **o);
            let list: Vec<String> = objects.iter().filter(free).cloned().collect();
            ui.set_next_item_width(180.0);
            if let Some(v) = combo(ui, &format!("##{role} object {k}"), &i.object, &list, None) {
                i.object = v;
            }
            ui.same_line();
            ui.set_next_item_width(140.0);
            let id = format!("##{role} profile {k}");
            if let Some(v) = combo(ui, &id, &i.profile, &profiles, None) {
                i.profile = v;
            }
            ui.same_line();
            ui.set_next_item_width(120.0);
            let mut weight = i.weight as i32;
            if ui.slider("##weight", 1, MAX_WEIGHT as i32, &mut weight) {
                i.weight = weight.clamp(1, MAX_WEIGHT as i32) as u32;
            }
            ui.same_line();
            ui.text(format!("{:3.0} %", f64::from(i.weight) * 100.0 / f64::from(sum.max(1))));
            ui.same_line();
            if ui.small_button("Edit profile") {
                open = Some(i.profile.clone());
            }
            #[cfg(test)]
            super::tests::record_item(ui, &format!("{role} edit {k}"));
            ui.same_line();
            if ui.small_button("Remove") {
                gone = Some(k);
            }
            #[cfg(test)]
            super::tests::record_item(ui, &format!("{role} remove {k}"));
        }
        if let Some(k) = gone {
            items.remove(k);
        }
        let free = objects.iter().find(|o| items.iter().all(|i| i.object != **o));
        let add =
            free.zip(profiles.first()).filter(|_| items.len() < kind.max_pool().min(MAX_POOL));
        {
            let _d = ui.begin_disabled(add.is_none());
            if ui.small_button("Add object")
                && let Some((object, profile)) = add
            {
                // Most objects of a pool behave like the one before.
                let profile = items.last().map_or(profile, |i| &i.profile).clone();
                items.push(PoolItem { object: object.clone(), profile, weight: 1 });
            }
            #[cfg(test)]
            super::tests::record_item(ui, &format!("{role} add"));
        }
        ui.same_line();
        if ui.small_button("New profile...") {
            self.dialog = Some(Dialog::New(profile_kind, String::new()));
        }
        if items != before {
            set_role(f, role, (!items.is_empty()).then_some(RoleObjects::Pool(items)));
        }
        if let Some(name) = open {
            self.open_asset(&Asset { kind: profile_kind, name });
        }
    }

    fn texts_section(&mut self, ui: &Ui, f: &mut ProjectFile) {
        let Some(p) = &self.project else { return };
        let needed = p.classes.texts.clone();
        if button(ui, "New text") {
            self.dialog = Some(Dialog::New(AssetKind::Text, String::new()));
        }
        ui.same_line();
        ui.text_disabled("The names the game's code uses stay");
        let mut rows: Vec<(String, Option<usize>)> = Vec::new();
        if let Some(t) = &f.texts {
            rows.extend(t.0.iter().enumerate().map(|(k, t)| (t.0.clone(), Some(k))));
        }
        let missing = needed.iter().filter(|n| rows.iter().all(|r| r.0 != **n));
        let missing: Vec<_> = missing.map(|n| (n.clone(), None)).collect();
        rows.extend(missing);
        for (name, at) in rows {
            let _id = ui.push_id(&name);
            label(ui, &name);
            match at {
                Some(k) => {
                    if let Some(t) = f.texts.as_mut().and_then(|t| t.0.get_mut(k)) {
                        ui.input_text("##text", &mut t.1).build();
                        #[cfg(test)]
                        super::tests::record_item(ui, &format!("text {name}"));
                    }
                    let _d = ui.begin_disabled(needed.contains(&name));
                    let asset = Asset { kind: AssetKind::Text, name: name.clone() };
                    ui.same_line();
                    if ui.small_button("Rename") {
                        self.dialog = Some(Dialog::Rename(asset.clone(), name.clone()));
                    }
                    ui.same_line();
                    if ui.small_button("Delete")
                        && let Some(p) = &self.project
                    {
                        let users = files::users(p, &asset);
                        if let Some(users) = self.report(users) {
                            self.dialog = Some(Dialog::Delete(asset, users));
                        }
                    }
                }
                None => {
                    if ui.small_button("Add (the game's code needs it)") {
                        let list = f.texts.get_or_insert_with(Ordered::default);
                        list.0.push((name.clone(), String::new()));
                    }
                }
            }
        }
    }

    fn font_section(&mut self, ui: &Ui, f: &mut ProjectFile, input: Input, out: &mut Output) {
        let fonts: Vec<(String, crate::doc::content::Image)> =
            self.project.iter().flat_map(|p| p.fonts.clone()).collect();
        if button(ui, "Import...") {
            self.pick = Some(Pick::ImportFont);
        }
        ui.same_line();
        ui.text_disabled("A sheet of glyphs, read left to right and top to bottom");
        let names: Vec<String> = fonts.iter().map(|f| f.0.clone()).collect();
        label(ui, "Image");
        let now = f.font.as_ref().map(|f| f.image.clone()).unwrap_or_default();
        if let Some(v) = combo(ui, "##image", &now, &names, Some("(no font)")) {
            f.font = match (f.font.take(), v.is_empty()) {
                (_, true) => None,
                (Some(old), _) => Some(FontDef { image: v, ..old }),
                (None, _) => Some(FontDef { image: v, glyph: [6, 9], chars: " ?".into() }),
            };
        }
        let Some(def) = &mut f.font else { return };
        label(ui, "Glyph (pixels)");
        let mut glyph = def.glyph.map(|v| v as i32);
        if ui.input_scalar_n("##glyph", &mut glyph).build() {
            let most = [font::MAX_GLYPH_W as i32, font::MAX_GLYPH_H as i32];
            def.glyph = [0, 1].map(|k| glyph[k].clamp(1, most[k]) as u32);
        }
        label(ui, "Characters");
        ui.input_text("##chars", &mut def.chars).build();
        let image = fonts.iter().find(|i| i.0 == def.image).map(|i| &i.1);
        let cells = image.map_or(0, |i| (i.size[0] / def.glyph[0]) * (i.size[1] / def.glyph[1]));
        ui.text_disabled(format!("{} characters, {cells} cells", def.chars.chars().count()));
        if let Some(image) = image
            && let Some(t) = texture(input.images, image, out)
        {
            imgui::Image::new(t, image.size.map(|v| v as f32 * 3.0)).build(ui);
        }
    }

    fn budget_section(&mut self, ui: &Ui, f: &mut ProjectFile) {
        let mut b = f.budget.clone().unwrap_or_default();
        let before = format!("{b:?}");
        let Budget { flash_kb, max_tris_per_object, max_verts_per_object } = &mut b;
        for (name, v) in [
            ("Flash (KB)", flash_kb),
            ("Triangles per object", max_tris_per_object),
            ("Vertices per object", max_verts_per_object),
        ] {
            label(ui, name);
            let mut n = *v as i32;
            if ui.input_int(format!("##{name}"), &mut n).build() {
                *v = n.max(1) as u32;
            }
            #[cfg(test)]
            super::tests::record(name, ui.item_rect_min().map(|x| x + 12.0));
        }
        if format!("{b:?}") != before {
            f.budget = Some(b);
        }
        ui.separator();
        ui.text("The game as it was saved");
        ui.text_wrapped(&self.settings_ui.size);
    }

    fn classes_section(&mut self, ui: &Ui) {
        let Some(p) = &self.project else { return };
        ui.text_disabled("A class needs C code: classes.json is not edited here");
        let engine = p.classes.engine.0;
        for (k, c) in p.classes.classes.iter().enumerate() {
            let of = if k < engine { "engine" } else { "game" };
            if let Some(_t) = ui.tree_node(format!("{} ({of})", c.name)) {
                for (n, key) in &c.keys.0 {
                    let default = key.default.as_ref().map(|d| format!(" = {d}"));
                    ui.bullet_text(format!("{n}: {}{}", key.ty, default.unwrap_or_default()));
                }
                for (title, list) in [("input", &c.inputs), ("output", &c.outputs)] {
                    for (n, ty) in &list.0 {
                        ui.bullet_text(format!("{title} {n} ({ty})"));
                    }
                }
            }
        }
    }

    /// What the compiler would refuse of the file itself.
    fn settings_problems(&self, f: &ProjectFile) -> Vec<String> {
        let Some(p) = &self.project else { return Vec::new() };
        let mut out: Vec<String> = f.check().err().map(|e| format!("{e:#}")).into_iter().collect();
        let mut missing = |what: &str, kind: AssetKind, name: &str| {
            if p.names(kind).iter().all(|n| n != name) {
                out.push(format!("{what}: there is no {} {name:?}", kind.singular()));
            }
        };
        missing("Start scene", AssetKind::Scene, &f.start);
        f.scenes.iter().flatten().for_each(|s| missing("Scenes", AssetKind::Scene, s));
        f.gamestates.iter().for_each(|g| missing("Gamestates", AssetKind::Gamestate, g));
        let roles = p.classes.roles();
        for (role, given) in &f.objects.0 {
            let Some(r) = roles.iter().find(|r| r.name == *role) else {
                out.push(format!("{role:?} is not a role of classes.json"));
                continue;
            };
            let mut missing = |kind: AssetKind, name: &str| {
                if p.names(kind).iter().all(|n| n != name) {
                    out.push(format!("{role}: there is no {} {name:?}", kind.singular()));
                }
            };
            given.object().iter().for_each(|o| missing(AssetKind::Object, o));
            for i in given.items() {
                missing(AssetKind::Object, &i.object);
                r.pool.iter().for_each(|k| missing(AssetKind::Profile(*k), &i.profile));
            }
            if let Some(k) = r.pool.filter(|k| given.items().len() > k.max_pool()) {
                out.push(format!(
                    "{role}: more than {} objects in a pool of {}",
                    k.max_pool(),
                    k.pool_name()
                ));
            }
            if given.object().is_some() == r.pool.is_some() {
                let what = if r.pool.is_some() { "a pool" } else { "not a pool" };
                out.push(format!("{role} is {what}"));
            }
        }
        for r in roles.iter().filter(|r| r.required && f.objects.get(&r.name).is_none()) {
            out.push(format!("{} needs an object", r.name));
        }
        for t in &p.classes.texts {
            if f.texts.as_ref().and_then(|l| l.get(t)).is_none() {
                out.push(format!("The text {t:?} is missing: the game's code uses it"));
            }
        }
        if let Some(def) = &f.font {
            let font = font::load(&p.dir.join(FONTS), def);
            match font {
                Err(e) => out.push(format!("{e:#}")),
                Ok(font) => {
                    for (n, t) in f.texts.iter().flat_map(|t| &t.0) {
                        let e = font::check_text(&font, t).err();
                        out.extend(e.map(|e| format!("text {n:?}: {e:#}")));
                    }
                }
            }
        }
        out
    }
}
