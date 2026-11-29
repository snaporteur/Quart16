//! The window "Tool" of the object editor: what the current tool needs, and what is shown.

use imgui::Ui;

use super::Editor;
use super::map::Tool;
use super::object::{MESH, ROLES};
use crate::doc::object::{self as ops, Face, Keep, Mapping, Part, Shape};

const WIDE: [f32; 2] = [-1.0, 0.0];

impl Editor {
    pub(super) fn object_panel(&mut self, ui: &Ui, id: usize) {
        match self.tool {
            Tool::Block => self.block_panel(ui, id),
            Tool::Clip => self.clip_panel(ui, id),
            Tool::Vertex => self.vertex_panel(ui, id),
            Tool::Texture => self.face_panel(ui, id),
            _ => self.part_panel(ui, id),
        }
        ui.separator();
        ui.text_disabled("Show");
        ui.checkbox("Meshes", &mut self.show_meshes);
        ui.checkbox("Collisions and volumes", &mut self.show_collisions);
    }

    fn selection(&self, id: usize) -> Vec<Part> {
        self.objects.get(&id).map(|s| s.selection.clone()).unwrap_or_default()
    }

    fn part_panel(&mut self, ui: &Ui, id: usize) {
        if ui.button_with_size("Edit Properties", WIDE) {
            self.properties();
        }
        if ui.button_with_size("Object properties", WIDE) {
            self.object_properties(id);
        }
        ui.separator();
        ui.text("Collisions");
        ui.text_disabled("Of the selected meshes,\nelse of all of them");
        if ui.button_with_size("One box", WIDE) {
            self.make_collisions(id, |o, list| Ok(ops::collision_boxes(o, list, false)));
        }
        if ui.button_with_size("A box per mesh", WIDE) {
            self.make_collisions(id, |o, list| Ok(ops::collision_boxes(o, list, true)));
        }
        if ui.button_with_size("Outline (8 sides)", WIDE) {
            self.make_collisions(id, |o, list| Ok(vec![ops::collision_hull(o, list)?]));
        }
        ui.text_disabled("Custom: cut them, or move\ntheir vertices");
        ui.separator();
        ui.text("Mirror");
        for (axis, label) in ["X", "Y", "Z"].into_iter().enumerate() {
            if ui.button_with_size(label, [60.0, 0.0]) {
                let list = self.selection(id);
                if !list.is_empty() {
                    self.edit_object(id, |o| {
                        ops::mirror(o, &list, axis);
                        Ok(())
                    });
                }
            }
            if axis < 2 {
                ui.same_line();
            }
        }
        ui.text_disabled("Alt+click: next part under\nthe mouse");
    }

    pub(super) fn make_collisions(
        &mut self,
        id: usize,
        f: impl FnOnce(&mut tinyengine_formats::object::Object, &[Part]) -> anyhow::Result<Vec<Part>>,
    ) {
        let list = self.selection(id);
        if let Some(new) = self.edit_object(id, |o| f(o, &list)) {
            self.objects.entry(id).or_default().selection = new;
            self.show_collisions = true;
        }
    }

    pub(super) fn block_panel(&mut self, ui: &Ui, id: usize) {
        ui.text("Block");
        let scene = self.scene(id).is_some();
        if scene {
            ui.checkbox("It collides", &mut self.block_solid);
        } else {
            ui.text_disabled("The block becomes");
            ui.set_next_item_width(-1.0);
        }
        if !scene && let Some(_c) = ui.begin_combo("##role", &self.role) {
            for r in ROLES {
                if ui.selectable_config(r).selected(r == self.role).build() {
                    self.role = r.into();
                }
            }
        }
        ui.text_disabled("Shape");
        ui.set_next_item_width(-1.0);
        let shown = Shape::ALL.iter().find(|s| s.0 == self.shape).map_or("", |s| s.1);
        if let Some(_c) = ui.begin_combo("##shape", shown) {
            for (s, label) in Shape::ALL {
                if ui.selectable_config(label).selected(s == self.shape).build() {
                    self.shape = s;
                }
            }
        }
        if scene || [MESH, "solid", "detail"].contains(&self.role.as_str()) {
            self.material_list(ui);
        }
        let ready = self.objects.get(&id).is_some_and(|s| s.block.is_some());
        let _d = ui.begin_disabled(!ready);
        if ui.button_with_size("Create (Enter)", WIDE)
            && let Some(mut s) = self.objects.remove(&id)
        {
            self.create_block(id, &mut s);
            self.objects.insert(id, s);
        }
        drop(_d);
        if scene {
            self.selected_blocks(ui, id);
        }
    }

    /// What is done to the blocks selected on a map.
    fn selected_blocks(&mut self, ui: &Ui, id: usize) {
        let list = self.maps.get(&id).map(|m| m.selection.clone()).unwrap_or_default();
        ui.separator();
        ui.text("Selected blocks");
        let _d = ui.begin_disabled(list.is_empty());
        if ui.button_with_size("Group into one object", WIDE) {
            self.group_blocks(id);
        }
        for (label, solid) in [("Collide", true), ("Do not collide", false)] {
            if ui.button_with_size(label, WIDE) {
                self.edit_scene(id, |s| crate::doc::shapes::set_solid(s, &list, solid));
            }
        }
    }

    pub(super) fn clip_panel(&mut self, ui: &Ui, id: usize) {
        ui.text("Clipping");
        ui.text_disabled(
            "Draw a line in a 2D view.\nIt cuts the selection; in an\nobject without one, everything.",
        );
        for (k, label) in [
            (Keep::Front, "Keep the left"),
            (Keep::Back, "Keep the right"),
            (Keep::Both, "Keep both"),
        ] {
            if ui.radio_button_bool(label, self.keep == k) {
                self.keep = k;
            }
        }
        let ready = self.objects.get(&id).is_some_and(|s| s.line.is_some());
        let _d = ui.begin_disabled(!ready);
        if ui.button_with_size("Cut (Enter)", WIDE)
            && let Some(mut s) = self.objects.remove(&id)
        {
            self.apply_cut(id, &mut s);
            self.objects.insert(id, s);
        }
    }

    pub(super) fn vertex_panel(&mut self, ui: &Ui, id: usize) {
        ui.text("Vertices");
        let verts = self.objects.get(&id).map(|s| s.verts.clone()).unwrap_or_default();
        ui.text_disabled(format!("{} selected", verts.len()));
        let _d = ui.begin_disabled(verts.len() < 2);
        if ui.button_with_size("Weld", WIDE) {
            self.edit_object(id, |o| ops::weld(o, &verts));
            self.objects.entry(id).or_default().verts.clear();
        }
        let _e = ui.begin_disabled(verts.len() < 3);
        if ui.button_with_size("Create face", WIDE) {
            let m = self.some_material();
            self.edit_object(id, |o| ops::create_face(o, &verts, &m));
        }
    }

    pub(super) fn face_panel(&mut self, ui: &Ui, id: usize) {
        ui.text("Texture application");
        let faces = self.objects.get(&id).map(|s| s.faces.clone()).unwrap_or_default();
        ui.text_disabled(format!("{} face(s) selected", faces.len()));
        self.material_list(ui);
        let none = ui.begin_disabled(faces.is_empty());
        if ui.button_with_size("Apply the material", WIDE) {
            let m = self.some_material();
            self.on_faces(id, |o, l| l.iter().for_each(|&f| ops::set_material(o, f, &m)));
        }
        ui.text_disabled("Scale (m per repeat)");
        ui.set_next_item_width(-1.0);
        ui.input_scalar_n("##scale", &mut self.mapping.scale).display_format("%.2f").build();
        ui.text_disabled("Shift (repeats)");
        ui.set_next_item_width(-1.0);
        ui.input_scalar_n("##shift", &mut self.mapping.shift).display_format("%.3f").build();
        ui.text_disabled("Angle");
        ui.set_next_item_width(-1.0);
        ui.input_scalar("##angle", &mut self.mapping.angle).display_format("%.1f").build();
        let m = Mapping { scale: self.mapping.scale.map(|s| s.max(0.01)), ..self.mapping };
        if ui.button_with_size("Apply the mapping", WIDE) {
            self.on_faces(id, |o, l| l.iter().for_each(|&f| ops::set_mapping(o, f, &m)));
        }
        if ui.button_with_size("Fit", WIDE) {
            self.on_faces(id, |o, l| l.iter().for_each(|&f| ops::fit(o, f)));
        }
        ui.separator();
        ui.set_next_item_width(90.0);
        ui.input_scalar("##by", &mut self.extrude).display_format("%.2f").build();
        ui.same_line();
        if ui.button_with_size("Extrude", WIDE) {
            let by = self.extrude;
            self.on_faces(id, |o, l| l.iter().for_each(|&f| ops::extrude(o, f, by)));
        }
        if ui.button_with_size("Flip", [66.0, 0.0]) {
            self.on_faces(id, ops::flip_faces);
        }
        ui.same_line();
        if ui.button_with_size("Delete", [66.0, 0.0]) {
            self.on_faces(id, ops::delete_faces);
            self.objects.entry(id).or_default().faces.clear();
        }
        let double = faces.first().is_some_and(|f| self.is_double(id, *f));
        let mut on = double;
        if ui.checkbox("Double sided", &mut on) {
            self.on_faces(id, |o, l| ops::set_double_sided(o, l, on));
        }
        drop(none);
        ui.text_disabled("Shift+click: paint\nAlt+click: take");
    }

    fn is_double(&self, id: usize, f: Face) -> bool {
        let Face::Mesh(i, k) = f else { return false };
        self.worked_on(id)
            .and_then(|o| Some(o.meshes.get(i)?.faces.get(k)?.double_sided))
            .unwrap_or(false)
    }
}
