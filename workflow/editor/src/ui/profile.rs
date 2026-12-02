//! The tab of a profile: a form on its file. What is typed in a field is one step to undo, once
//! the field is left.

use std::sync::Arc;

use imgui::{StyleVar, Ui};
use tinyengine_formats::profile::Profile;
use tinyengine_formats::project::Project as Merged;

use super::Editor;
use super::project::combo;
use super::properties::label;
use crate::doc::content::Content;
use crate::doc::project::AssetKind;

/// Whether the profile of this content names a text: only then are the texts read.
fn p_kind_has_text(c: &Content) -> bool {
    matches!(c, Content::Profile(p) if p.kind.names().contains(&"text"))
}

/// A profile being changed: its document, the content it comes from, and what it becomes.
pub type Draft = (usize, Arc<Content>, Profile);

impl Editor {
    /// Keeps what is being changed in the form: one step to undo.
    pub(super) fn flush_profile(&mut self) {
        let Some((id, from, p)) = self.profile_draft.take() else { return };
        if let Some(d) = self.docs.get_mut(id).filter(|d| Arc::ptr_eq(&d.history.now, &from)) {
            d.history.edit(|c| *c = Content::Profile(p));
        }
    }

    pub(super) fn profile_editor(&mut self, ui: &Ui, id: usize, [w, h]: [f32; 2]) -> String {
        let Some(d) = self.docs.get(id) else { return String::new() };
        let (now, path) = (d.history.now.clone(), d.path.display().to_string());
        let Content::Profile(saved) = &*now else { return path };
        let objects = self.project.as_ref().map(|p| p.names(AssetKind::Object)).unwrap_or_default();
        // The texts of the project, for a weapon's name.
        let texts: Vec<String> = match (&self.project, p_kind_has_text(&now)) {
            (Some(p), true) => {
                Merged::load(&p.path).map(|m| m.texts.into_keys().collect()).unwrap_or_default()
            }
            _ => Vec::new(),
        };
        // Another tab may be shown at the same time, with the form being changed.
        let draft = self.profile_draft.as_ref().filter(|x| x.0 == id && Arc::ptr_eq(&x.1, &now));
        let mut p = draft.map_or_else(|| saved.clone(), |x| x.2.clone());
        let _padding = ui.push_style_var(StyleVar::WindowPadding([14.0, 12.0]));
        let _spacing = ui.push_style_var(StyleVar::ItemSpacing([6.0, 6.0]));
        ui.child_window("profile").size([w, h]).always_use_window_padding(true).build(|| {
            if let Err(e) = p.check() {
                ui.text_colored([1.0, 0.45, 0.4, 1.0], format!("{e:#}"));
                #[cfg(test)]
                super::tests::record("profile problem", ui.item_rect_min());
            }
            for (f, v) in p.kind.fields().iter().zip(&mut p.values) {
                label(ui, f.name);
                ui.input_scalar(format!("##{}", f.name), v).display_format("%.3f").build();
                #[cfg(test)]
                super::tests::record_item(ui, &format!("field {}", f.name));
                ui.same_line();
                ui.text_disabled(f.measure);
            }
            for &name in p.kind.names() {
                let (list, none, slot) = match name {
                    "corpse" => (&objects, "(the game's)", &mut p.corpse),
                    "impact" => (&objects, "(the game's)", &mut p.impact),
                    _ => (&texts, "(none)", &mut p.text),
                };
                label(ui, name);
                let now = slot.clone().unwrap_or_default();
                if let Some(v) = combo(ui, &format!("##{name}"), &now, list, Some(none)) {
                    *slot = (!v.is_empty()).then_some(v);
                }
                #[cfg(test)]
                super::tests::record_item(ui, &format!("field {name}"));
            }
        });
        if p != *saved {
            // The form of another profile was left.
            if self.profile_draft.as_ref().is_some_and(|x| x.0 != id) {
                self.flush_profile();
            }
            self.profile_draft = Some((id, now.clone(), p));
            if !ui.is_any_item_active() {
                self.flush_profile();
            }
        } else if self.profile_draft.as_ref().is_some_and(|x| x.0 == id) {
            self.profile_draft = None;
        }
        path
    }
}
