//! The Project Settings tab: a form on the project file. What is typed in a field is one step to
//! undo, once the field is left.

use std::sync::Arc;

use imgui::{StyleVar, TabBar, TabItem, Ui};
use tinyengine_compiler::font;
use tinyengine_formats::file::Ordered;
use tinyengine_formats::logic::Classes;
use tinyengine_formats::project::{Budget, FontDef, ProjectFile};
use tinyengine_formats::tree::FONTS;

use super::dialogs::{Dialog, button};
use super::gamestate::MAX_ROOTS;
use super::properties::label;
use super::{Editor, Input, Output, Pick, texture};
use crate::doc::content::Content;
use crate::doc::files;
use crate::doc::project::{Asset, AssetKind};

/// The role every game gives to an object.
const PLAYER: &str = "player";

#[derive(Default)]
pub struct SettingsState {
    /// The file being changed, and the content it comes from.
    draft: Option<(Arc<Content>, ProjectFile)>,
    /// What the last check says of the size of the game.
    pub size: String,
}

/// The roles the C code gives to objects, and whether one is required.
fn roles(c: &Classes) -> Vec<(String, bool)> {
    let mut all = c.objects.clone();
    if all.iter().all(|r| r.0 != PLAYER) {
        all.insert(0, (PLAYER.into(), true));
    }
    all
}

/// A list to choose from. `none` is the label of the choice of nothing, when there is one.
fn combo(ui: &Ui, id: &str, value: &str, list: &[String], none: Option<&str>) -> Option<String> {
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
        ui.text_disabled("Where the game starts in it, its intro and its light: Map properties");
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
        ui.text_disabled("What the game's code draws. A role is declared in classes.json");
        for (role, required) in roles(&p.classes) {
            label(ui, &role);
            let now = f.objects.get(&role).cloned().unwrap_or_default();
            let none = (!required).then_some("(none)");
            if let Some(v) = combo(ui, &format!("##{role}"), &now, &objects, none) {
                match f.objects.position(&role) {
                    Some(k) if v.is_empty() => drop(f.objects.0.remove(k)),
                    Some(k) => f.objects.0[k].1 = v,
                    None if v.is_empty() => {}
                    None => f.objects.0.push((role, v)),
                }
            }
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
        f.objects.0.iter().for_each(|o| missing(&o.0, AssetKind::Object, &o.1));
        let roles = roles(&p.classes);
        for (role, _) in roles.iter().filter(|r| r.1 && f.objects.get(&r.0).is_none()) {
            out.push(format!("{role} needs an object"));
        }
        for (role, _) in f.objects.0.iter().filter(|o| roles.iter().all(|r| r.0 != o.0)) {
            out.push(format!("{role:?} is not a role of classes.json"));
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
