//! What the menus, the shortcuts and the dialogs do.

use std::path::{Path, PathBuf};

use anyhow::{Context, Result};
use imgui::Ui;
use tinyengine_formats::file::Ordered;
use tinyengine_formats::project::{Material, ProjectFile};

use super::dialogs::{After, Dialog};
use super::map::Tool;
use super::shell::Panel;
use super::{Editor, Keys, Pick};
use crate::check::run;
use crate::doc::content::{Content, Image};
use crate::doc::gamestate;
use crate::doc::map::Key;
use crate::doc::project::{Asset, AssetKind, Project};
use crate::doc::{files, project};
use crate::geom::grid;

/// Most characters of the console.
const MAX_CONSOLE: usize = 100_000;

impl Editor {
    /// Shows the error of an action that failed.
    pub(super) fn report<T>(&mut self, r: Result<T>) -> Option<T> {
        r.inspect_err(|e| self.dialog = Some(Dialog::Error(format!("{e:#}")))).ok()
    }

    pub(super) fn shortcuts(&mut self, ui: &Ui, keys: Keys) {
        if self.dialog.is_some() {
            return;
        }
        if ui.io().want_text_input {
            // The other shortcuts are the field's. Saving takes what is being typed.
            match keys.shortcut {
                Some(('s', false)) => self.save_active(),
                Some(('s', true)) => drop(self.save_all()),
                _ => {}
            }
            return;
        }
        if !keys.modifier {
            if keys.finer {
                self.grid = grid::finer(self.grid);
            }
            if keys.coarser {
                self.grid = grid::coarser(self.grid);
            }
        }
        if keys.run {
            self.run_map(true);
        }
        if ui.io().key_shift && !keys.modifier {
            let tool = Tool::ALL.into_iter().find(|t| ui.is_key_pressed_no_repeat(t.2));
            self.tool = tool.map_or(self.tool, |t| t.0);
        }
        match keys.shortcut {
            Some(('o', false)) => self.ask_project(),
            Some(('s', false)) => self.save_active(),
            Some(('s', true)) => drop(self.save_all()),
            Some(('z', false)) => self.undo(),
            Some(('z', true)) | Some(('y', false)) => self.redo(),
            Some(('w', false)) => {
                if let Some(id) = self.active {
                    self.request_close(id);
                }
            }
            Some(('c', false)) => self.active.into_iter().for_each(|id| self.copy(id)),
            Some(('x', false)) => self.active.into_iter().for_each(|id| self.cut(id)),
            Some(('v', false)) => self.active.into_iter().for_each(|id| self.paste(id)),
            Some(('\n', false)) => self.properties(),
            Some(('g', false)) => self.active.into_iter().for_each(|id| self.group_blocks(id)),
            Some(('q', false)) => self.request_quit(),
            _ => {}
        }
    }

    /// Opens what the command line or the system names: a project, or a file of one.
    pub fn open_path(&mut self, path: &Path) -> Result<()> {
        let file = path.file_name().and_then(|f| f.to_str()).unwrap_or_default();
        if file == "project.json" || file.ends_with(".project.json") {
            return self.open_project(path);
        }
        if self.project.is_none() {
            let p = project::find(path)
                .with_context(|| format!("{} is not in a project", path.display()))?;
            self.open_project(&p)?;
        }
        self.open_tab(path)
    }

    pub(super) fn ask_project(&mut self) {
        if self.docs.dirty().next().is_some() {
            self.dialog = Some(Dialog::Unsaved(After::OpenProject(None)));
        } else {
            self.pick = Some(Pick::Project);
        }
    }

    pub(super) fn open_recent(&mut self, path: PathBuf) {
        if self.docs.dirty().next().is_some() {
            self.dialog = Some(Dialog::Unsaved(After::OpenProject(Some(path))));
        } else {
            let r = self.open_project(&path);
            self.report(r);
        }
    }

    /// Opens a project in place of the present one, whose changes are lost.
    pub(super) fn open_project(&mut self, path: &Path) -> Result<()> {
        let p = Project::open(path)?;
        self.docs.list.clear();
        self.views.clear();
        self.maps.clear();
        (self.inspector, self.popup, self.popup_open) = (None, None, false);
        self.objects.clear();
        self.gamestates.clear();
        self.cines.clear();
        self.anims.clear();
        self.cast_of = None;
        self.shapes_of.clear();
        self.block_models.clear();
        self.models.clear();
        self.problems.clear();
        self.active = None;
        self.docs.open(&p.materials, false)?;
        self.settings.add_recent(&p.path);
        self.project = Some(p);
        self.check();
        Ok(())
    }

    pub(super) fn open_tab(&mut self, path: &Path) -> Result<()> {
        // A sub-gamestate is edited in the document of its main one.
        let file = path.file_name().and_then(|f| f.to_str()).unwrap_or_default();
        let sub = crate::doc::Kind::of(file).is_some_and(|k| k.0 == crate::doc::Kind::Gamestate);
        let main = if sub { gamestate::root(path) } else { path.to_path_buf() };
        let id = self.docs.open(&main, true)?;
        if sub {
            self.show_gamestate(id, &gamestate::name_of(path));
        }
        self.select = Some(id);
        Ok(())
    }

    pub(super) fn open_asset(&mut self, asset: &Asset) {
        let Some(p) = &self.project else { return };
        if asset.kind == AssetKind::Material {
            let found = self.materials().into_iter().find(|m| m.0 == asset.name);
            self.dialog = found.map(|(name, m)| Dialog::material(Some(name), m));
            return;
        }
        let r = self.open_tab(&p.file(asset));
        self.report(r);
    }

    /// A file the system's dialog gave.
    pub fn picked(&mut self, pick: Pick, path: &Path) {
        let r = match pick {
            Pick::Project => self.open_project(path),
            Pick::ImportTexture => self.import_texture(path),
            Pick::ReplaceTexture(id) => self.replace_texture(id, path),
        };
        self.report(r);
    }

    fn import_texture(&mut self, path: &Path) -> Result<()> {
        let Some(p) = &self.project else { return Ok(()) };
        let asset = files::import_texture(p, path)?;
        self.refresh()?;
        self.open_asset(&asset);
        Ok(())
    }

    /// Another image under the same name. It is written when the document is saved.
    fn replace_texture(&mut self, id: usize, path: &Path) -> Result<()> {
        let image = Image::load(path)?;
        image.check_texture()?;
        if let Some(d) = self.docs.get_mut(id) {
            d.history.edit(|c| *c = Content::Texture(image));
        }
        Ok(())
    }

    pub(super) fn undo(&mut self) {
        self.flush_gamestates();
        if let Some(d) = self.active.and_then(|id| self.docs.get_mut(id)) {
            d.history.undo();
        }
    }

    pub(super) fn redo(&mut self) {
        self.flush_gamestates();
        if let Some(d) = self.active.and_then(|id| self.docs.get_mut(id)) {
            d.history.redo();
        }
    }

    pub(super) fn save_active(&mut self) {
        self.flush_gamestates();
        if let Some(id) = self.active {
            self.save(&[id]);
        }
    }

    pub(super) fn save_all(&mut self) -> bool {
        self.flush_gamestates();
        let ids: Vec<_> = self.docs.dirty().map(|d| d.id).collect();
        self.save(&ids)
    }

    /// Saves documents, unless another program changed one: the user chooses first.
    pub(super) fn save(&mut self, ids: &[usize]) -> bool {
        let mut saved = false;
        for &id in ids {
            let Some(d) = self.docs.get_mut(id).filter(|d| d.history.dirty()) else { continue };
            if d.changed_on_disk() {
                self.dialog = Some(Dialog::Changed(id));
                return false;
            }
            let r = d.save();
            if self.report(r).is_none() {
                return false;
            }
            saved = true;
        }
        if saved {
            let r = self.refresh();
            return self.report(r).is_some();
        }
        true
    }

    /// The files on the disk changed: lists the assets again and checks the project.
    pub(super) fn refresh(&mut self) -> Result<()> {
        if let Some(p) = &self.project {
            // The classes or the chain of `extends` may have changed as well.
            let images = p.images.clone();
            let mut p = Project::open(&p.path)?;
            p.images = images;
            p.rescan()?;
            self.docs.open(&p.materials, false)?;
            self.project = Some(p);
        }
        self.check();
        Ok(())
    }

    /// The window comes back to the front: another program may have changed the files.
    pub fn focus(&mut self) {
        let mut changed = false;
        for d in &mut self.docs.list {
            if !d.changed_on_disk() {
                continue;
            }
            changed = true;
            if d.history.dirty() || d.reload().is_err() {
                self.dialog.get_or_insert(Dialog::Changed(d.id));
            }
        }
        if let Some(p) = &mut self.project {
            let before = p.assets.clone();
            let r = p.rescan();
            changed |= p.assets != before;
            self.report(r);
        }
        if changed {
            self.check();
        }
    }

    pub(super) fn check(&mut self) {
        if let Some(p) = &self.project {
            let files = p.assets.iter().map(|a| p.file(a)).collect();
            self.checker.start(&p.path, files, self.wake.clone());
        }
    }

    /// The properties of the selection; of the map without one.
    pub(super) fn properties(&mut self) {
        let Some(id) = self.active else { return };
        if let Some(o) = self.object(id) {
            let state = self.objects.remove(&id).unwrap_or_default();
            self.part_properties(id, &o, &state);
            self.objects.insert(id, state);
            return;
        }
        let Some(s) = self.scene(id) else { return };
        let state = self.maps.remove(&id).unwrap_or_default();
        self.open_properties(id, &s, &state);
        self.maps.insert(id, state);
    }

    /// Saves, then builds the game and, with `play`, starts it in the open scene: at the selected spawn, else at
    /// `start`, else at the first one.
    pub(super) fn run_map(&mut self, play: bool) {
        let Some(id) = self.active else { return };
        if self.runner.running() || !self.save_all() {
            return;
        }
        let (Some(s), Some(p), Some(d)) = (self.scene(id), &self.project, self.docs.get(id)) else {
            return;
        };
        let name = d.title.trim_end_matches(".scene").to_string();
        let selected = self.maps.get(&id).and_then(|m| match &m.selection[..] {
            [Key::Spawn(n)] => Some(n.clone()),
            _ => None,
        });
        let spawns = &s.file.spawns;
        let start = || spawns.contains_key("start").then(|| "start".to_string());
        let Some(spawn) = selected.or_else(start).or_else(|| spawns.keys().next().cloned()) else {
            self.dialog = Some(Dialog::Error("The scene has no spawn to start at".into()));
            return;
        };
        let r = run::write_project(&p.path, &name, &spawn);
        if let Some(project) = self.report(r) {
            match play {
                true => self.print(&format!("Run {name} at {spawn}")),
                false => self.print(&format!("Build {name}")),
            }
            self.building = !play;
            self.shown_panels[Panel::Console as usize] = true;
            self.front = Some(Panel::Console);
            self.runner.start(project, play.then(Vec::new), self.wake.clone());
        }
    }

    pub(super) fn poll_run(&mut self) {
        let (lines, end) = self.runner.poll();
        lines.iter().for_each(|l| self.print(l));
        match end {
            Some(Ok(())) if self.building => self.print("Build succeeded"),
            Some(Ok(())) => self.print("The game ended"),
            Some(Err(e)) if self.building => self.print(&format!("Build: {e:#}")),
            Some(Err(e)) => self.print(&format!("Run: {e:#}")),
            None => {}
        }
    }

    /// Adds a line to the console.
    fn print(&mut self, text: &str) {
        self.console.push_str(text);
        self.console.push('\n');
        if self.console.len() > MAX_CONSOLE {
            let cut = self.console.len() - MAX_CONSOLE;
            let cut = (cut..).find(|&i| self.console.is_char_boundary(i)).unwrap_or(0);
            self.console.drain(..cut);
        }
    }

    pub(super) fn poll_check(&mut self) {
        let Some((report, again)) = self.checker.poll() else { return };
        self.problems = report.problems;
        self.print(&report.log);
        if again {
            self.check();
        }
    }

    pub(super) fn request_close(&mut self, id: usize) {
        self.flush_gamestates();
        if self.docs.get(id).is_some_and(|d| d.history.dirty()) {
            self.dialog = Some(Dialog::Unsaved(After::Close(id)));
        } else {
            self.close(id);
        }
    }

    /// Closes a tab without saving.
    pub(super) fn close(&mut self, id: usize) {
        let materials = self.project.as_ref().map(|p| p.materials.clone());
        let mut r = Ok(());
        match self.docs.get_mut(id) {
            Some(d) if Some(&d.path) == materials.as_ref() => {
                d.tab = false;
                if d.history.dirty() {
                    r = d.reload();
                }
            }
            _ => self.docs.close(id),
        }
        self.report(r);
        self.views.retain(|v| v.0 != id);
        self.maps.remove(&id);
        self.objects.remove(&id);
        self.gamestates.remove(&id);
        self.cines.remove(&id);
        self.anims.remove(&id);
        self.shapes_of.remove(&id);
        if self.active == Some(id) {
            self.active = None;
        }
    }

    pub fn request_quit(&mut self) {
        self.flush_gamestates();
        if self.docs.dirty().next().is_some() {
            self.dialog = Some(Dialog::Unsaved(After::Quit));
        } else {
            self.quit = true;
        }
    }

    /// What was waiting for the unsaved changes to be saved or dropped.
    pub(super) fn after(&mut self, after: After) {
        match after {
            After::Close(id) => self.close(id),
            After::Quit => self.quit = true,
            After::OpenProject(None) => self.pick = Some(Pick::Project),
            After::OpenProject(Some(p)) => {
                let r = self.open_project(&p);
                self.report(r);
            }
        }
    }

    /// The materials, with the changes that are not saved.
    pub(super) fn materials(&self) -> Vec<(String, Material)> {
        let doc = self.project.as_ref().and_then(|p| {
            let d = self.docs.list.iter().find(|d| d.path == p.materials)?;
            match &*d.history.now {
                Content::Project(f) => f.materials.clone(),
                _ => None,
            }
        });
        doc.map(|m| m.0).unwrap_or_default()
    }

    /// Changes the materials: one step to undo in the project's tab.
    pub(super) fn edit_materials(&mut self, f: impl FnOnce(&mut Vec<(String, Material)>)) {
        let Some(p) = &self.project else { return };
        let Some(d) = self.docs.list.iter_mut().find(|d| d.path == p.materials) else { return };
        d.history.edit(|c| {
            if let Content::Project(ProjectFile { materials, .. }) = c {
                f(&mut materials.get_or_insert_with(Ordered::default).0);
            }
        });
    }

    /// An operation on the files of the project. Everything is saved, and every document is
    /// read again afterwards, those whose file is gone being closed.
    pub(super) fn file_operation(&mut self, f: impl FnOnce(&Project) -> Result<()>) -> bool {
        if !self.save_all() {
            return false;
        }
        let Some(p) = &self.project else { return false };
        let done = f(p);
        let gone: Vec<_> =
            self.docs.list.iter().filter(|d| !d.path.exists()).map(|d| d.id).collect();
        gone.into_iter().for_each(|id| self.close(id));
        let mut r = Ok(());
        for d in self.docs.list.iter_mut().filter(|d| d.changed_on_disk()) {
            r = r.and(d.reload());
        }
        let refreshed = self.refresh();
        self.report(done.and(r).and(refreshed)).is_some()
    }

    pub(super) fn open_settings(&mut self) {
        if let Some(p) = &self.project {
            let path = p.path.clone();
            let r = self.open_tab(&path);
            self.report(r);
        }
    }
}
