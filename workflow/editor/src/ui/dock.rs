//! The windows Content, Problems and Console.

use imgui::{MouseButton, StyleColor, Ui};

use super::dialogs::{Dialog, button, color_of};
use super::{Editor, Input, Output, Pick, texture};
use crate::check::Problem;
use crate::doc::files;
use crate::doc::project::{Asset, AssetKind};

/// Size of an asset in the browser: its picture, then its name.
const CARD: [f32; 2] = [92.0, 84.0];
const PICTURE: f32 = 64.0;

#[derive(Default)]
pub struct Dock {
    /// The type shown, none for all.
    filter: Option<AssetKind>,
    search: String,
}

impl Editor {
    pub(super) fn browser(&mut self, ui: &Ui, input: Input, out: &mut Output) {
        if self.project.is_none() {
            ui.text_disabled("No project is open");
            return;
        }
        let mut filter = self.dock.filter;
        let all = std::iter::once((None, "All"));
        for (k, label) in all.chain(AssetKind::ALL.map(|k| (Some(k), k.label()))) {
            let _c = (filter == k)
                .then(|| ui.push_style_color(StyleColor::Button, [0.24, 0.435, 0.706, 1.0]));
            if ui.button(label) {
                filter = k;
            }
            ui.same_line();
        }
        self.dock.filter = filter;
        ui.set_next_item_width(200.0);
        ui.input_text("##search", &mut self.dock.search).hint("Filter").build();
        ui.same_line();
        if ui.button("New...") {
            ui.open_popup("new");
        }
        if let Some(_p) = ui.begin_popup("new") {
            self.new_menu(ui);
        }
        ui.child_window("assets").build(|| self.cards(ui, input, out));
    }

    fn new_menu(&mut self, ui: &Ui) {
        for kind in [AssetKind::Scene, AssetKind::Object, AssetKind::Gamestate] {
            if ui.menu_item(capital(kind.singular())) {
                self.dialog = Some(Dialog::New(kind, String::new()));
            }
        }
        if ui.menu_item("Material") {
            self.dialog = Some(Dialog::new_material());
        }
        if ui.menu_item("Import texture...") {
            self.pick = Some(Pick::ImportTexture);
        }
    }

    /// The assets the filter and the search keep.
    fn shown(&self) -> Vec<Asset> {
        let mut all: Vec<Asset> = self.project.iter().flat_map(|p| p.assets.clone()).collect();
        let materials = self.materials().into_iter();
        all.extend(materials.map(|(name, _)| Asset { kind: AssetKind::Material, name }));
        all.sort_by_key(|a| AssetKind::ALL.iter().position(|k| *k == a.kind));
        let search = self.dock.search.to_lowercase();
        all.retain(|a| {
            self.dock.filter.is_none_or(|k| k == a.kind) && a.name.contains(search.as_str())
        });
        all
    }

    fn cards(&mut self, ui: &Ui, input: Input, out: &mut Output) {
        let materials = self.materials();
        let right = ui.window_pos()[0] + ui.window_content_region_max()[0];
        let shown = self.shown();
        for (i, asset) in shown.iter().enumerate() {
            let _id = ui.push_id(format!("{:?}{}", asset.kind, asset.name));
            let [x, y] = ui.cursor_screen_pos();
            #[cfg(test)]
            super::tests::record(&asset.name, [x + 40.0, y + 30.0]);
            ui.invisible_button("card", CARD);
            let hovered = ui.is_item_hovered();
            if ui.is_item_active()
                && asset.kind == AssetKind::Object
                && ui.is_mouse_dragging(MouseButton::Left)
            {
                self.dragged = Some(asset.name.clone());
            }
            if ui.is_item_clicked() && asset.kind == AssetKind::Material {
                self.material = asset.name.clone();
                self.no_draw = false;
            }
            if self.dragged.as_ref() == Some(&asset.name) {
                ui.tooltip_text(&asset.name);
            }
            if hovered {
                ui.tooltip_text(format!("{} {}", asset.kind.singular(), asset.name));
                if ui.is_mouse_double_clicked(MouseButton::Left) {
                    self.open_asset(asset);
                }
            }
            if let Some(_p) = ui.begin_popup_context_item() {
                self.asset_menu(ui, asset);
            }
            if ui.is_item_visible() {
                self.card(ui, [x, y], hovered, asset, &materials, input, out);
            }
            if i + 1 < shown.len() && x + 2.0 * CARD[0] + 8.0 < right {
                ui.same_line_with_spacing(0.0, 8.0);
            }
        }
    }

    #[allow(clippy::too_many_arguments)]
    fn card(
        &self,
        ui: &Ui,
        [x, y]: [f32; 2],
        hovered: bool,
        asset: &Asset,
        materials: &[(String, tinyengine_formats::project::Material)],
        input: Input,
        out: &mut Output,
    ) {
        let draw = ui.get_window_draw_list();
        if hovered {
            let b = [x + CARD[0], y + CARD[1]];
            draw.add_rect([x, y], b, [0.27, 0.27, 0.27, 1.0]).filled(true).build();
        }
        let a = [x + (CARD[0] - PICTURE) * 0.5, y + 2.0];
        let b = [a[0] + PICTURE, a[1] + PICTURE];
        let mut picture = None;
        let mut fill = [0.0, 0.0, 0.0, 1.0];
        let image = |name: &str| self.project.as_ref().and_then(|p| p.image(name));
        match asset.kind {
            AssetKind::Texture => picture = image(&asset.name),
            AssetKind::Material => {
                if let Some((_, m)) = materials.iter().find(|m| m.0 == asset.name) {
                    let [r, g, b] = color_of(m);
                    fill = [r, g, b, 1.0];
                    picture = m.texture.as_deref().and_then(image);
                }
            }
            _ => {}
        }
        match picture.and_then(|p| texture(input.images, p, out)) {
            Some(t) => draw.add_image(t, a, b).build(),
            None => draw.add_rect(a, b, fill).filled(true).build(),
        }
        draw.add_rect(a, b, [0.29, 0.29, 0.29, 1.0]).build();
        let icon = match asset.kind {
            AssetKind::Scene => "scene",
            AssetKind::Object => "object",
            AssetKind::Gamestate => "states",
            _ => "",
        };
        let w = ui.calc_text_size(icon)[0];
        let at = [a[0] + (PICTURE - w) * 0.5, a[1] + PICTURE * 0.5 - 7.0];
        draw.add_text(at, [0.6, 0.6, 0.6, 1.0], icon);
        let mut name = asset.name.clone();
        while name.len() > 3 && ui.calc_text_size(&name)[0] > CARD[0] {
            name.truncate(name.trim_end_matches("..").len() - 1);
            name.push_str("..");
        }
        let w = ui.calc_text_size(&name)[0];
        draw.add_text([x + (CARD[0] - w) * 0.5, y + PICTURE + 5.0], [0.88, 0.88, 0.88, 1.0], name);
    }

    fn asset_menu(&mut self, ui: &Ui, asset: &Asset) {
        if ui.menu_item("Open") {
            self.open_asset(asset);
        }
        if ui.menu_item("Duplicate...") {
            let name = format!("{}_copy", asset.name);
            self.dialog = match asset.kind {
                AssetKind::Material => {
                    let m = self.materials().into_iter().find(|m| m.0 == asset.name);
                    m.map(|(_, m)| Dialog::material_copy(name, m))
                }
                _ => Some(Dialog::Duplicate(asset.clone(), name)),
            };
        }
        if ui.menu_item("Rename...") {
            self.dialog = Some(Dialog::Rename(asset.clone(), asset.name.clone()));
        }
        if ui.menu_item("Delete...")
            && let Some(p) = &self.project
        {
            let users = files::users(p, asset);
            if let Some(users) = self.report(users) {
                self.dialog = Some(Dialog::Delete(asset.clone(), users));
            }
        }
    }

    pub(super) fn problem_list(&mut self, ui: &Ui) {
        if self.problems.is_empty() {
            ui.text_disabled(if self.checker.running() { "Checking..." } else { "No problem" });
            return;
        }
        if button(ui, "Copy all") {
            let all: Vec<String> = self.problems.iter().map(|p| p.line()).collect();
            ui.set_clipboard_text(all.join("\n"));
        }
        ui.same_line();
        ui.text_disabled("Double-click: go there. Right-click: copy");
        let mut open = None;
        ui.child_window("problems").horizontal_scrollbar(true).build(|| {
            for (i, p) in self.problems.iter().enumerate() {
                let _id = ui.push_id_usize(i);
                let color = if p.error { [1.0, 0.45, 0.4, 1.0] } else { [1.0, 0.8, 0.35, 1.0] };
                let c = ui.push_style_color(StyleColor::Text, color);
                let label = p.line().replace('\n', " ");
                ui.selectable_config(label).allow_double_click(true).build();
                c.pop();
                if ui.is_item_hovered() && ui.is_mouse_double_clicked(MouseButton::Left) {
                    open = Some(p.clone());
                }
                if let Some(_m) = ui.begin_popup_context_item()
                    && ui.menu_item("Copy")
                {
                    ui.set_clipboard_text(p.line());
                }
            }
        });
        if let Some(p) = open {
            self.go_to(&p);
        }
    }

    /// Opens the file a problem is about, and looks at the cell it names.
    pub(super) fn go_to(&mut self, p: &Problem) {
        let Some(path) = &p.file else { return };
        let r = self.open_tab(path);
        self.report(r);
        self.look_at_cell = p.cell.zip(self.select);
    }

    /// The text can be selected with the mouse, and copied.
    pub(super) fn console_text(&mut self, ui: &Ui) {
        if button(ui, "Copy") {
            ui.set_clipboard_text(&self.console);
        }
        ui.same_line();
        if button(ui, "Clear") {
            self.console.clear();
        }
        ui.child_window("console").horizontal_scrollbar(true).build(|| {
            let bottom = ui.scroll_y() >= ui.scroll_max_y();
            // As big as the text, so that the window scrolls and follows the last line.
            let [w, h] = ui.calc_text_size(&self.console);
            let [aw, ah] = ui.content_region_avail();
            let size = [(w + 20.0).max(aw), (h + 2.0 * ui.text_line_height() + 16.0).max(ah)];
            let _flat = ui.push_style_color(StyleColor::FrameBg, [0.0; 4]);
            ui.input_text_multiline("##text", &mut self.console, size).read_only(true).build();
            if bottom {
                ui.set_scroll_here_y_with_ratio(1.0);
            }
        });
    }
}

fn capital(s: &str) -> String {
    s[..1].to_uppercase() + &s[1..]
}
