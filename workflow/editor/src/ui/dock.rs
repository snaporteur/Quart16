//! The windows Content, Problems and Console.

use std::path::{Path, PathBuf};

use imgui::{MouseButton, StyleColor, TreeNodeFlags, Ui};

use super::dialogs::{Dialog, button, color_of, format_color, parse_color};
use super::{Editor, Input, Output, Pick, texture};
use crate::check::Problem;
use crate::doc::content::Content;
use crate::doc::files::{self, Item};
use crate::doc::map;
use crate::doc::project::{Asset, AssetKind, Folder};

/// Size of an asset in the browser: its picture, then its name.
const CARD: [f32; 2] = [92.0, 84.0];
const PICTURE: f32 = 64.0;
const TREE_W: f32 = 190.0;
const FOLDER: [f32; 3] = [0.45, 0.45, 0.45];

#[derive(Default)]
pub struct Dock {
    search: String,
    /// The folder shown, none for the assets folder itself.
    folder: Option<PathBuf>,
    /// The materials are shown instead: they are in the project file, not in a folder.
    materials: bool,
    /// What is dragged from the browser, and the folder under the mouse.
    drag: Option<Item>,
    over: Option<PathBuf>,
    /// The folder whose colour is being chosen, and the colour.
    color: Option<(PathBuf, [f32; 3])>,
}

impl Dock {
    /// What was dragged is dropped, here or elsewhere.
    pub fn end_drag(&mut self) {
        self.drag = None;
    }
}

fn name_of(path: &Path) -> &str {
    path.file_name().and_then(|f| f.to_str()).unwrap_or_default()
}

fn folder_color(f: &Folder) -> [f32; 3] {
    f.file.as_ref().and_then(|f| parse_color(f.color.as_deref()?)).unwrap_or(FOLDER)
}

impl Editor {
    pub(super) fn browser(&mut self, ui: &Ui, input: Input, out: &mut Output) {
        let Some(p) = &self.project else {
            ui.text_disabled("No project is open");
            return;
        };
        if self.dock.folder.as_ref().is_some_and(|n| p.folders.iter().all(|f| f.path != *n)) {
            self.dock.folder = None;
        }
        self.dock.over = None;
        if ui.button("New...") {
            ui.open_popup("new");
        }
        ui.same_line();
        ui.set_next_item_width(200.0);
        ui.input_text("##search", &mut self.dock.search).hint("Search").build();
        ui.same_line();
        self.path_bar(ui);
        if let Some(_p) = ui.begin_popup("new") {
            self.new_menu(ui);
        }
        ui.child_window("folders").size([TREE_W, 0.0]).border(true).build(|| self.tree(ui));
        ui.same_line();
        ui.child_window("assets").build(|| self.cards(ui, input, out));
        self.drop(ui);
        self.color_popup(ui);
    }

    #[cfg(test)]
    pub(super) fn search_for(&mut self, text: &str) {
        self.dock.search = text.into();
    }

    /// Where a new folder goes.
    fn parent(&self) -> PathBuf {
        let root = self.project.as_ref().map(|p| p.dir.clone()).unwrap_or_default();
        self.dock.folder.clone().unwrap_or(root)
    }

    /// Makes a folder the one that is shown, none for the assets folder; new assets go to it.
    pub(super) fn show_folder(&mut self, folder: Option<PathBuf>) {
        self.dock.search.clear();
        if let Some(p) = &mut self.project {
            p.new_in = Some(folder.clone().unwrap_or_else(|| p.dir.clone()));
        }
        self.dock.materials = false;
        self.dock.folder = folder;
    }

    pub(super) fn show_materials(&mut self) {
        self.show_folder(None);
        self.dock.materials = true;
        if let Some(p) = &mut self.project {
            p.new_in = None;
        }
    }

    /// Where the folder shown is: each part leads to its folder, and takes what is dropped on it.
    fn path_bar(&mut self, ui: &Ui) {
        let Some(root) = self.project.as_ref().map(|p| p.dir.clone()) else { return };
        let here = self.dock.folder.clone().unwrap_or_else(|| root.clone());
        let mut parts: Vec<PathBuf> =
            here.ancestors().take_while(|a| a.starts_with(&root)).map(Path::to_path_buf).collect();
        parts.reverse();
        for part in parts {
            let _id = ui.push_id(part.display().to_string());
            let top = part == root;
            let name = if top { "assets" } else { name_of(&part) };
            let clicked = ui.button(name);
            #[cfg(test)]
            super::tests::record_item(ui, &format!("path {name}"));
            self.drop_target(ui, &part);
            if clicked {
                self.show_folder((!top).then(|| part.clone()));
            }
            ui.same_line_with_spacing(0.0, 2.0);
            ui.text_disabled(">");
            ui.same_line_with_spacing(0.0, 2.0);
        }
        match self.dock.materials {
            true => ui.text("Materials"),
            false => ui.new_line(),
        }
    }

    /// The materials, then the assets folder and the folders in it.
    fn tree(&mut self, ui: &Ui) {
        let Some(p) = &self.project else { return };
        let (root, folders) = (p.dir.clone(), p.folders.clone());
        let clicked = ui.selectable_config("Materials").selected(self.dock.materials).build();
        #[cfg(test)]
        super::tests::record_item(ui, "folder Materials");
        if clicked {
            self.show_materials();
        }
        ui.separator();
        let here = self.dock.folder.is_none() && !self.dock.materials;
        let clicked = ui.selectable_config("assets").selected(here).build();
        #[cfg(test)]
        super::tests::record_item(ui, "folder assets");
        self.drop_target(ui, &root);
        if clicked {
            self.show_folder(None);
        }
        if let Some(_m) = ui.begin_popup_context_item() {
            self.new_menu(ui);
        }
        self.branch(ui, &root, &folders);
    }

    fn branch(&mut self, ui: &Ui, parent: &Path, folders: &[Folder]) {
        for f in folders.iter().filter(|f| f.path.parent() == Some(parent)) {
            let leaf = folders.iter().all(|o| o.path.parent() != Some(&f.path));
            let mut flags = TreeNodeFlags::OPEN_ON_ARROW | TreeNodeFlags::SPAN_AVAIL_WIDTH;
            flags.set(TreeNodeFlags::LEAF, leaf);
            flags.set(TreeNodeFlags::SELECTED, self.dock.folder.as_ref() == Some(&f.path));
            let id = f.file.as_ref().map_or_else(|| f.path.display().to_string(), |x| x.id.clone());
            let [r, g, b] = folder_color(f);
            // The colour is a square before the name.
            let node = ui
                .tree_node_config(format!("   {}###{id} {}", name_of(&f.path), f.path.display()))
                .flags(flags)
                .push();
            let (lo, hi) = (ui.item_rect_min(), ui.item_rect_max());
            let x = lo[0] + ui.current_font_size() + 8.0;
            let y = (lo[1] + hi[1]) * 0.5;
            ui.get_window_draw_list()
                .add_rect([x, y - 5.0], [x + 14.0, y + 5.0], [r, g, b, 1.0])
                .filled(true)
                .build();
            #[cfg(test)]
            super::tests::record_item(ui, &format!("folder {}", name_of(&f.path)));
            self.drop_target(ui, &f.path);
            if ui.is_item_active() && ui.is_mouse_dragging(MouseButton::Left) {
                self.dock.drag = Some(Item::Folder(f.path.clone()));
            }
            // A click, not the end of a drag.
            if ui.is_item_hovered()
                && ui.is_mouse_released(MouseButton::Left)
                && self.dock.drag.is_none()
            {
                self.show_folder(Some(f.path.clone()));
            }
            if let Some(_m) = ui.begin_popup_context_item() {
                self.folder_menu(ui, f);
            }
            if let Some(_n) = node {
                self.branch(ui, &f.path, folders);
            }
        }
    }

    /// The last item is a folder something can be dropped on.
    fn drop_target(&mut self, ui: &Ui, folder: &Path) {
        // An item being dragged keeps the others from being hovered.
        let (lo, hi) = (ui.item_rect_min(), ui.item_rect_max());
        if self.dock.drag.is_some() && ui.is_mouse_hovering_rect(lo, hi) {
            self.dock.over = Some(folder.to_path_buf());
            ui.get_foreground_draw_list().add_rect(lo, hi, [0.5, 0.75, 1.0, 1.0]).build();
        }
    }

    fn drop(&mut self, ui: &Ui) {
        if !ui.is_mouse_released(MouseButton::Left) {
            return;
        }
        let (Some(item), Some(folder)) = (self.dock.drag.take(), self.dock.over.take()) else {
            return;
        };
        self.move_item(&item, &folder);
    }

    /// Moves something into a folder. The open documents follow their files.
    pub(super) fn move_item(&mut self, item: &Item, folder: &Path) {
        if !self.save_all() {
            return;
        }
        let Some(p) = &self.project else { return };
        let moved = files::move_into(p, item, folder);
        self.moved(moved);
    }

    fn moved(&mut self, moved: anyhow::Result<Vec<(PathBuf, PathBuf)>>) {
        let Some(moved) = self.report(moved) else { return };
        let to = |path: &Path| {
            let m = moved.iter().find(|m| path.starts_with(&m.0))?;
            let rest = path.strip_prefix(&m.0).ok()?;
            Some(if rest.as_os_str().is_empty() { m.1.clone() } else { m.1.join(rest) })
        };
        for d in &mut self.docs.list {
            if let Some(new) = to(&d.path) {
                d.path = new;
            }
            // Everything was saved: what changed is where the files are.
            d.ignore_disk();
        }
        if let Some(new) = self.dock.folder.as_deref().and_then(to) {
            self.show_folder(Some(new));
        }
        let r = self.refresh();
        self.report(r);
    }

    pub(super) fn rename_folder(&mut self, path: &Path, name: &str) {
        if !self.save_all() {
            return;
        }
        let Some(p) = &self.project else { return };
        let to = path.with_file_name(name);
        let r = files::rename_folder(p, path, name).map(|_| vec![(path.to_path_buf(), to)]);
        self.moved(r);
    }

    fn new_menu(&mut self, ui: &Ui) {
        if ui.menu_item("Folder") {
            self.dialog = Some(Dialog::NewFolder(self.parent(), String::new()));
        }
        ui.separator();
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

    fn folder_menu(&mut self, ui: &Ui, f: &Folder) {
        if ui.menu_item("Open") {
            self.show_folder(Some(f.path.clone()));
        }
        if ui.menu_item("New folder...") {
            self.dialog = Some(Dialog::NewFolder(f.path.clone(), String::new()));
        }
        if ui.menu_item("Rename...") {
            let name = name_of(&f.path).to_string();
            self.dialog = Some(Dialog::RenameFolder(f.path.clone(), name));
        }
        if ui.menu_item("Colour...") {
            self.dock.color = Some((f.path.clone(), folder_color(f)));
        }
        if let Some(id) = f.file.as_ref().map(|f| f.id.clone()) {
            ui.text_disabled(format!("id: {id}"));
        }
        ui.separator();
        if ui.menu_item("Delete (when empty)") {
            let path = f.path.clone();
            self.file_operation(|p| files::delete_folder(p, &path));
        }
    }

    /// A small window: the colour picker needs to stay while the mouse is down.
    fn color_popup(&mut self, ui: &Ui) {
        let Some((path, mut color)) = self.dock.color.take() else { return };
        let mut open = true;
        let mut done = None;
        ui.window(format!("Colour of {}###foldercolor", name_of(&path)))
            .opened(&mut open)
            .always_auto_resize(true)
            .save_settings(false)
            .build(|| {
                ui.color_picker3("##color", &mut color);
                if button(ui, "OK") {
                    done = Some(Some(format_color(color)));
                }
                ui.same_line();
                if button(ui, "No colour") {
                    done = Some(None);
                }
            });
        match done {
            Some(c) => drop(self.file_operation(|p| files::set_color(p, &path, c))),
            None if open => self.dock.color = Some((path, color)),
            None => {}
        }
    }

    /// What the folder shown holds, by name. A search looks in every folder, and in the materials.
    fn shown(&self) -> Vec<Asset> {
        let Some(p) = &self.project else { return Vec::new() };
        let search = self.dock.search.to_lowercase();
        let materials = self.materials().into_iter();
        let materials = materials.map(|(name, _)| Asset { kind: AssetKind::Material, name });
        let files = AssetKind::ALL.into_iter().flat_map(|kind| {
            p.files(kind).into_iter().map(move |(name, path)| (Asset { kind, name }, path))
        });
        let here = self.dock.folder.as_ref().unwrap_or(&p.dir);
        let mut all: Vec<Asset> = match (search.is_empty(), self.dock.materials) {
            (true, true) => materials.collect(),
            (true, false) => files.filter(|f| f.1.parent() == Some(here)).map(|f| f.0).collect(),
            _ => files.map(|f| f.0).chain(materials).collect(),
        };
        all.retain(|a| a.name.contains(search.as_str()));
        all.sort_by(|a, b| a.name.cmp(&b.name));
        all
    }

    /// The folders of the one that is shown.
    fn folder_cards(&mut self, ui: &Ui, right: f32) {
        let Some(p) = &self.project else { return };
        if self.dock.materials || !self.dock.search.is_empty() {
            return;
        }
        let here = self.dock.folder.clone().unwrap_or_else(|| p.dir.clone());
        let inside = p.folders.iter().filter(|f| f.path.parent() == Some(&here));
        for f in inside.cloned().collect::<Vec<_>>() {
            let _id = ui.push_id(f.path.display().to_string());
            let [x, y] = ui.cursor_screen_pos();
            ui.invisible_button("card", CARD);
            #[cfg(test)]
            super::tests::record_item(ui, &format!("card {}", name_of(&f.path)));
            self.drop_target(ui, &f.path);
            if ui.is_item_active() && ui.is_mouse_dragging(MouseButton::Left) {
                self.dock.drag = Some(Item::Folder(f.path.clone()));
            }
            let hovered = ui.is_item_hovered();
            if hovered && ui.is_mouse_double_clicked(MouseButton::Left) {
                self.show_folder(Some(f.path.clone()));
            }
            if let Some(_m) = ui.begin_popup_context_item() {
                self.folder_menu(ui, &f);
            }
            let [r, g, b] = folder_color(&f);
            {
                let draw = ui.get_window_draw_list();
                if hovered {
                    let end = [x + CARD[0], y + CARD[1]];
                    draw.add_rect([x, y], end, [0.27, 0.27, 0.27, 1.0]).filled(true).build();
                }
                let a = [x + (CARD[0] - PICTURE) * 0.5, y + 10.0];
                let c = [r, g, b, 1.0];
                draw.add_rect(a, [a[0] + 28.0, a[1] + 10.0], c).filled(true).build();
                let end = [a[0] + PICTURE, a[1] + 50.0];
                draw.add_rect([a[0], a[1] + 8.0], end, c).filled(true).build();
            }
            card_name(ui, [x, y], name_of(&f.path));
            if x + 2.0 * CARD[0] + 8.0 < right {
                ui.same_line_with_spacing(0.0, 8.0);
            }
        }
    }

    fn cards(&mut self, ui: &Ui, input: Input, out: &mut Output) {
        let materials = self.materials();
        let right = ui.window_pos()[0] + ui.window_content_region_max()[0];
        self.folder_cards(ui, right);
        let shown = self.shown();
        if shown.is_empty() && !self.dock.search.is_empty() {
            ui.text_disabled("Nothing has this name");
        }
        for (i, asset) in shown.iter().enumerate() {
            let _id = ui.push_id(format!("{:?}{}", asset.kind, asset.name));
            let [x, y] = ui.cursor_screen_pos();
            #[cfg(test)]
            super::tests::record(&asset.name, [x + 40.0, y + 30.0]);
            ui.invisible_button("card", CARD);
            let hovered = ui.is_item_hovered();
            if ui.is_item_active() && ui.is_mouse_dragging(MouseButton::Left) {
                if asset.kind == AssetKind::Object {
                    self.dragged = Some(asset.name.clone());
                }
                if asset.kind != AssetKind::Material {
                    self.dock.drag = Some(Item::Asset(asset.clone()));
                }
            }
            if ui.is_item_clicked() && asset.kind == AssetKind::Material {
                self.material = asset.name.clone();
                self.no_draw = false;
            }
            if self.dock.drag.as_ref() == Some(&Item::Asset(asset.clone())) {
                ui.tooltip_text(&asset.name);
            }
            if hovered {
                let mut text = format!("{} {}", asset.kind.singular(), asset.name);
                if let Some(p) = &self.project
                    && asset.kind != AssetKind::Material
                    && let Ok(f) = p.file(asset).strip_prefix(&p.dir)
                {
                    text = format!("{text}\n{}", f.display());
                }
                ui.tooltip_text(text);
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
            AssetKind::Cutscene => "cutscene",
            _ => "",
        };
        let w = ui.calc_text_size(icon)[0];
        let at = [a[0] + (PICTURE - w) * 0.5, a[1] + PICTURE * 0.5 - 7.0];
        draw.add_text(at, [0.6, 0.6, 0.6, 1.0], icon);
        drop(draw);
        card_name(ui, [x, y], &asset.name);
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
        let (Some(id), Some(e)) = (self.select, &p.entity) else { return };
        let found = self.docs.get(id).and_then(|d| match &*d.history.now {
            Content::Scene(s) => map::entity(s, e),
            _ => None,
        });
        if let Some(pos) = found.map(|i| i.pos) {
            self.maps.entry(id).or_default().selection = vec![map::Key::Entity(e.clone())];
            if p.cell.is_none() && pos.iter().all(|v| *v >= 0.0) {
                self.look_at_cell = Some(([pos[0], pos[2]].map(|v| (v / 2.0) as usize), id));
            }
        }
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

/// The name under a card, cut to its width.
fn card_name(ui: &Ui, [x, y]: [f32; 2], name: &str) {
    let mut name = name.to_string();
    while name.len() > 3 && ui.calc_text_size(&name)[0] > CARD[0] {
        name.truncate(name.trim_end_matches("..").len() - 1);
        name.push_str("..");
    }
    let w = ui.calc_text_size(&name)[0];
    let at = [x + (CARD[0] - w) * 0.5, y + PICTURE + 5.0];
    ui.get_window_draw_list().add_text(at, [0.88, 0.88, 0.88, 1.0], name);
}
