//! The properties dialogs of the object editor: of a part, of the whole object.

use glam::DVec3;
use imgui::{TabBar, TabItem, Ui};
use serde_json::json;
use tinyengine_formats::DRAW_DISTANCE_M;
use tinyengine_formats::character::{CharacterDef, ImpostorDef, PartDef};
use tinyengine_formats::file::check_name;
use tinyengine_formats::object::{FarMesh, Object};

use super::Editor;
use super::dialogs::{Dialog, Step, act, button};
use super::object::{MESH, ROLES};
use super::properties::{FOOTER, label};
use crate::doc::object::{self as ops, Part};

#[derive(Debug, Clone)]
pub struct PartForm {
    pub doc: usize,
    pub part: Part,
    /// The part it was made from, and the form without a change.
    made_from: String,
    unchanged: String,
    name: String,
    role: String,
    tag: String,
    uv_scale: f64,
    low: [f64; 3],
    size: [f64; 3],
    from: (DVec3, DVec3),
}

impl PartForm {
    pub fn new(doc: usize, o: &Object, part: Part) -> Self {
        let from = ops::bounds(o, &[part]).unwrap_or_default();
        let size = (from.1 - from.0).to_array().map(|v| (v * 1e4).round() / 1e4);
        let v = match part {
            Part::Volume(i) => o.volumes.get(i).cloned(),
            Part::Mesh(_) => None,
        };
        let name = match part {
            Part::Mesh(i) => o.meshes[i].name.clone(),
            Part::Volume(_) => String::new(),
        };
        let mut f = Self {
            doc,
            part,
            made_from: describe(o, part),
            unchanged: String::new(),
            name,
            role: v.as_ref().map_or(MESH.into(), |v| v.role.clone()),
            tag: v.as_ref().and_then(|v| v.tag.clone()).unwrap_or_else(|| "zone".into()),
            uv_scale: v.as_ref().and_then(|v| v.uv_scale).unwrap_or(ops::SCALE),
            low: from.0.to_array(),
            size,
            from,
        };
        f.unchanged = format!("{f:?}");
        f
    }

    pub fn modified(&self) -> bool {
        let clean = Self { unchanged: String::new(), ..self.clone() };
        format!("{clean:?}") != self.unchanged
    }

    /// Why it cannot be applied.
    pub fn problem(&self, o: &Object) -> Option<&'static str> {
        if let Part::Mesh(i) = self.part {
            let taken = o.meshes.iter().enumerate().any(|(k, m)| k != i && m.name == self.name);
            if taken || self.name.is_empty() {
                return Some("The name is empty, or is another mesh's");
            }
        } else {
            if self.role == "zone" && check_name(&self.tag).is_err() {
                return Some("The tag takes lower-case letters, digits and _");
            }
            if matches!(self.role.as_str(), "solid" | "detail") && self.uv_scale <= 0.0 {
                return Some("The scale must be positive");
            }
        }
        self.size.iter().any(|v| *v < 0.0).then_some("A size cannot be negative")
    }

    /// The part changed outside of the form.
    pub fn stale(&self, o: &Object) -> bool {
        ops::exists(o, self.part) && describe(o, self.part) != self.made_from
    }
}

fn describe(o: &Object, part: Part) -> String {
    match part {
        Part::Mesh(i) => format!("{:?}", o.meshes.get(i)),
        Part::Volume(i) => format!("{:?}", o.volumes.get(i)),
    }
}

impl Editor {
    pub(super) fn part_form(&self, ui: &Ui, mut f: Box<PartForm>) -> Step {
        let Some(o) = self.object(f.doc) else { return Step::Close };
        match f.part {
            Part::Mesh(_) => {
                label(ui, "Mesh");
                ui.input_text("##name", &mut f.name).build();
            }
            Part::Volume(_) => {
                label(ui, "Role");
                if let Some(_c) = ui.begin_combo("##role", &f.role) {
                    for r in ROLES.into_iter().filter(|r| *r != MESH) {
                        if ui.selectable_config(r).selected(r == f.role).build() {
                            f.role = r.into();
                        }
                    }
                }
                if f.role == "zone" {
                    label(ui, "Tag");
                    ui.input_text("##tag", &mut f.tag).build();
                }
                if matches!(f.role.as_str(), "solid" | "detail") {
                    label(ui, "Metres per repeat");
                    ui.input_scalar("##uv", &mut f.uv_scale).display_format("%.2f").build();
                }
            }
        }
        label(ui, "Lowest corner");
        ui.input_scalar_n("##low", &mut f.low).display_format("%.3f").build();
        label(ui, "Size");
        ui.input_scalar_n("##size", &mut f.size).display_format("%.3f").build();
        let problem = f.problem(&o);
        ui.text_disabled(problem.unwrap_or(" "));
        let ok = {
            let _d = ui.begin_disabled(problem.is_some());
            button(ui, self.form_buttons().0)
        };
        if ok {
            return act(move |e| e.apply_part(*f));
        }
        ui.same_line();
        if button(ui, self.form_buttons().1) { Step::Close } else { Step::Stay(Dialog::Part(f)) }
    }

    pub(super) fn apply_part(&mut self, f: PartForm) {
        let Some(o) = self.object(f.doc).filter(|o| ops::exists(o, f.part)) else { return };
        if f.problem(&o).is_some() {
            return;
        }
        let material = self.some_material();
        let before = format!("{o:?}");
        let mut new = o;
        let low = DVec3::from(f.low);
        let to = (low, low + DVec3::from(f.size));
        if (to.0 - f.from.0).length() + (to.1 - f.from.1).length() > 1e-4 {
            ops::resize(&mut new, &[f.part], f.from, to);
        }
        match f.part {
            Part::Mesh(i) if new.meshes[i].name != f.name => {
                ops::rename_mesh(&mut new, i, &f.name);
            }
            Part::Mesh(_) => {}
            Part::Volume(i) => {
                let v = &mut new.volumes[i];
                ops::set_role(v, &f.role, &material);
                if v.tag.is_some() {
                    v.tag = Some(f.tag);
                }
                if v.material.is_some() {
                    v.uv_scale = Some(f.uv_scale).filter(|s| *s != ops::SCALE);
                }
            }
        }
        if format!("{new:?}") != before {
            self.edit_object(f.doc, |o| {
                *o = new;
                Ok(())
            });
        }
    }
}

#[derive(Clone)]
pub struct ObjectForm {
    doc: usize,
    lod: [f64; 3],
    /// 0: made by the compiler, 1: none, 2: the one of the file.
    far: usize,
    impostor: Option<ImpostorDef>,
    character: Option<CharacterDef>,
    meshes: Vec<String>,
}

impl ObjectForm {
    pub fn new(doc: usize, o: &Object) -> Self {
        Self {
            doc,
            lod: o.lod,
            far: match o.far() {
                Ok(FarMesh::None) => 1,
                Ok(FarMesh::Auto) => 0,
                _ => 2,
            },
            impostor: o.impostor.clone(),
            character: o.character.clone(),
            meshes: o.meshes.iter().map(|m| m.name.clone()).collect(),
        }
    }

    fn problem(&self) -> Option<String> {
        let l = self.lod;
        if !(0.0 < l[0] && l[0] <= l[1] && l[1] <= l[2] && l[2] <= DRAW_DISTANCE_M) {
            return Some(format!("The levels need 0 < full <= far <= sprite <= {DRAW_DISTANCE_M}"));
        }
        let anims = self.character.as_ref().map_or(&[][..], |c| &c.animations[..]);
        if let Some(e) = self.impostor.as_ref().and_then(|i| i.check(anims).err()) {
            return Some(format!("{e:#}"));
        }
        None
    }

    fn apply(self, o: &mut Object) {
        o.lod = self.lod;
        match self.far {
            0 => o.far_mesh = None,
            1 => o.far_mesh = Some(json!("none")),
            _ => {}
        }
        o.impostor = self.impostor;
        // The animations may have changed since.
        let kept = o.character.take().map(|c| c.animations);
        o.character = self.character;
        if let (Some(c), Some(a)) = (&mut o.character, kept) {
            c.animations = a;
        }
    }
}

fn power(ui: &Ui, id: &str, v: &mut u32, list: &[u32]) {
    if let Some(_c) = ui.begin_combo(id, v.to_string()) {
        for n in list {
            if ui.selectable_config(n.to_string()).selected(n == v).build() {
                *v = *n;
            }
        }
    }
}

impl Editor {
    pub(super) fn object_properties(&mut self, id: usize) {
        if let Some(o) = self.object(id) {
            self.dialog = Some(Dialog::Object(Box::new(ObjectForm::new(id, &o))));
        }
    }

    pub(super) fn object_form(&self, ui: &Ui, mut f: Box<ObjectForm>) -> Step {
        TabBar::new("object").build(ui, || {
            let body = |name: &str, draw: &mut dyn FnMut()| {
                TabItem::new(name).build(ui, || {
                    ui.child_window("body")
                        .size([0.0, -FOOTER])
                        .horizontal_scrollbar(true)
                        .build(draw);
                });
            };
            body("Levels of detail", &mut || levels(ui, &mut f));
            body("Character", &mut || character(ui, &mut f));
        });
        let problem = f.problem();
        ui.text_disabled(problem.as_deref().unwrap_or(" "));
        let ok = {
            let _d = ui.begin_disabled(problem.is_some());
            button(ui, "OK")
        };
        if ok {
            return act(move |e| {
                let Some(o) = e.object(f.doc) else { return };
                let (doc, mut new) = (f.doc, o.clone());
                f.apply(&mut new);
                if format!("{new:?}") != format!("{o:?}") {
                    e.edit_object(doc, |o| {
                        *o = new;
                        Ok(())
                    });
                }
            });
        }
        ui.same_line();
        if button(ui, "Cancel") { Step::Close } else { Step::Stay(Dialog::Object(f)) }
    }
}

fn levels(ui: &Ui, f: &mut ObjectForm) {
    label(ui, "Full, far, sprite (m)");
    ui.input_scalar_n("##lod", &mut f.lod).display_format("%.1f").build();
    label(ui, "Far mesh");
    let mut names = vec!["made by the compiler", "none"];
    if f.far == 2 {
        names.push("the one of the file");
    }
    if let Some(_c) = ui.begin_combo("##far", names[f.far]) {
        for (k, n) in names.iter().enumerate() {
            if ui.selectable_config(n).selected(k == f.far).build() {
                f.far = k;
            }
        }
    }
    label(ui, "Sprite");
    let mut on = f.impostor.is_some();
    if ui.checkbox("##sprite", &mut on) {
        f.impostor = on.then(|| ImpostorDef {
            size: [16, 32],
            directions: 8,
            mirror: false,
            frames: Vec::new(),
        });
    }
    if let Some(i) = &mut f.impostor {
        label(ui, "Width, height");
        ui.set_next_item_width(100.0);
        power(ui, "##w", &mut i.size[0], &[8, 16, 32, 64]);
        ui.same_line();
        ui.set_next_item_width(100.0);
        power(ui, "##h", &mut i.size[1], &[8, 16, 32, 64, 128]);
        label(ui, "Directions");
        power(ui, "##d", &mut i.directions, &[4, 8, 16]);
        label(ui, "Symmetric");
        ui.checkbox("##mirror", &mut i.mirror);
        label(ui, "Frames");
        ui.text_disabled(format!("{} (edited with the animations)", i.frames.len()));
    }
}

fn character(ui: &Ui, f: &mut ObjectForm) {
    let mut on = f.character.is_some();
    if ui.checkbox("The meshes are the parts of a character", &mut on) {
        f.character = on.then(|| CharacterDef {
            parts: f
                .meshes
                .iter()
                .map(|m| PartDef {
                    name: m.clone(),
                    parent: None,
                    joint: [0.0; 3],
                    mesh: m.clone(),
                })
                .collect(),
            animations: Vec::new(),
        });
    }
    let Some(c) = &mut f.character else { return };
    // A part added to the meshes since has no joint yet.
    for m in &f.meshes {
        if c.parts.iter().all(|p| p.mesh != *m) {
            ui.text(m);
            ui.same_line_with_pos(120.0);
            if ui.button(format!("Add as a part##{m}")) {
                c.parts.push(PartDef {
                    name: m.clone(),
                    parent: None,
                    joint: [0.0; 3],
                    mesh: m.clone(),
                });
            }
        }
    }
    let names: Vec<String> = c.parts.iter().map(|p| p.name.clone()).collect();
    let mut gone = None;
    for (k, p) in c.parts.iter_mut().enumerate() {
        let _id = ui.push_id_usize(k);
        ui.text(&p.name);
        ui.same_line_with_pos(90.0);
        ui.set_next_item_width(120.0);
        if let Some(_c) = ui.begin_combo("##parent", p.parent.as_deref().unwrap_or("(root)")) {
            if ui.selectable_config("(root)").selected(p.parent.is_none()).build() {
                p.parent = None;
            }
            // A parent comes before its children.
            for n in &names[..k] {
                if ui.selectable_config(n).selected(p.parent.as_ref() == Some(n)).build() {
                    p.parent = Some(n.clone());
                }
            }
        }
        ui.same_line();
        ui.set_next_item_width(260.0);
        ui.input_scalar_n("##joint", &mut p.joint).display_format("%.3f").build();
        ui.same_line();
        if ui.button("Remove") {
            gone = Some(k);
        }
    }
    if let Some(k) = gone {
        let p = c.parts.remove(k);
        c.parts.iter_mut().filter(|q| q.parent.as_ref() == Some(&p.name)).for_each(|q| {
            q.parent = p.parent.clone();
        });
    }
    ui.text_disabled("Part, parent, joint (m). The animations are in the Animation window.");
}
