//! The tab of a material: a form on its file. What is dragged in the colour is one step to undo,
//! once the mouse is up.

use std::sync::Arc;

use imgui::{StyleVar, Ui};
use tinyengine_formats::material::Material;

use super::Editor;
use super::dialogs::{color_of, format_color};
use crate::doc::content::Content;
use crate::doc::project::AssetKind;

/// A material being changed: its document, the content it comes from, and what it becomes.
pub type Draft = (usize, Arc<Content>, Material);

impl Editor {
    /// Keeps what is being changed in the form: one step to undo.
    pub(super) fn flush_material(&mut self) {
        let Some((id, from, m)) = self.material_draft.take() else { return };
        if let Some(d) = self.docs.get_mut(id).filter(|d| Arc::ptr_eq(&d.history.now, &from)) {
            d.history.edit(|c| *c = Content::Material(m));
        }
    }

    pub(super) fn material_editor(&mut self, ui: &Ui, id: usize, [w, h]: [f32; 2]) -> String {
        let Some(d) = self.docs.get(id) else { return String::new() };
        let (now, path) = (d.history.now.clone(), d.path.display().to_string());
        let Content::Material(saved) = &*now else { return path };
        let textures =
            self.project.as_ref().map(|p| p.names(AssetKind::Texture)).unwrap_or_default();
        // Another tab may be shown at the same time, with the form being changed.
        let draft = self.material_draft.as_ref().filter(|x| x.0 == id && Arc::ptr_eq(&x.1, &now));
        let mut m = draft.map_or_else(|| saved.clone(), |x| x.2.clone());
        let _padding = ui.push_style_var(StyleVar::WindowPadding([14.0, 12.0]));
        let _spacing = ui.push_style_var(StyleVar::ItemSpacing([6.0, 6.0]));
        ui.child_window("material").size([w, h]).always_use_window_padding(true).build(|| {
            if ui.radio_button_bool("Colour", m.color.is_some()) && m.color.is_none() {
                (m.color, m.texture) = (Some(format_color(color_of(&m))), None);
            }
            #[cfg(test)]
            super::tests::record_item(ui, "Colour");
            ui.same_line();
            {
                let _d = ui.begin_disabled(textures.is_empty());
                if ui.radio_button_bool("Texture", m.texture.is_some()) && m.texture.is_none() {
                    (m.color, m.texture) = (None, textures.first().cloned());
                }
                #[cfg(test)]
                super::tests::record_item(ui, "Texture");
            }
            ui.set_next_item_width(240.0);
            if let Some(texture) = &mut m.texture {
                if let Some(_c) = ui.begin_combo("##texture", texture.as_str()) {
                    for t in &textures {
                        if ui.selectable_config(t).selected(t == texture).build() {
                            texture.clone_from(t);
                        }
                    }
                }
            } else {
                let mut color = color_of(&m);
                if ui.color_edit3("##color", &mut color) {
                    m.color = Some(format_color(color));
                }
            }
            ui.checkbox("Unlit", &mut m.unlit);
            #[cfg(test)]
            super::tests::record_item(ui, "Unlit");
            ui.checkbox("No fog", &mut m.no_fog);
        });
        if m != *saved {
            // The form of another material was left.
            if self.material_draft.as_ref().is_some_and(|x| x.0 != id) {
                self.flush_material();
            }
            self.material_draft = Some((id, now.clone(), m));
            if !ui.is_any_item_active() {
                self.flush_material();
            }
        } else if self.material_draft.as_ref().is_some_and(|x| x.0 == id) {
            self.material_draft = None;
        }
        path
    }
}
