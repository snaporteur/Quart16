//! What the menus, the shortcuts and the dialogs do.

use std::path::{Path, PathBuf};

use anyhow::{Context, Result};
use imgui::Ui;
use quart16_formats::cutscene::Cutscene;
use quart16_formats::material::Material;
use quart16_formats::project::ProjectFile;
use quart16_formats::scene::Spawn;
use quart16_formats::tree::IMAGE_SUFFIX;
use quart16_formats::{Options, Place, StartAt};

use super::dialogs::{After, Dialog};
use super::map::Tool;
use super::shell::Panel;
use super::{Editor, Keys, Pick};
use crate::check::{Problem, run};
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
        // A field being typed in takes Undo, Cut... itself: `app` gave it the keys.
        if let Some(a) = keys.menu
            && !(a.is_text_edit() && ui.io().want_text_input)
        {
            self.menu_action(a);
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
        if keys.run_game {
            self.run_game();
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
        if file == "project.json" {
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
        self.settings_ui = Default::default();
        self.material_draft = None;
        self.profile_draft = None;
        self.panels.clear();
        self.docs.open(&p.path, false)?;
        self.settings.add_recent(&p.path);
        self.project = Some(p);
        self.show_folder(None);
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
        let file = p.file(asset);
        if asset.kind == AssetKind::Cutscene {
            let scene =
                Cutscene::read(&file).map(|c| Asset { kind: AssetKind::Scene, name: c.scene });
            if let Some(scene) = self.report(scene) {
                let path = self.project.as_ref().map(|p| p.file(&scene)).unwrap_or_default();
                let r = self.open_tab(&path);
                if self.report(r).is_some()
                    && let Some(id) = self.select
                {
                    self.show_cutscene(id, &asset.name);
                }
            }
            return;
        }
        let r = self.open_tab(&file);
        self.report(r);
    }

    /// A file the system's dialog gave.
    pub fn picked(&mut self, pick: Pick, path: &Path) {
        let r = match pick {
            Pick::Project => self.open_project(path),
            Pick::ImportTexture => self.import_image(path, AssetKind::Texture),
            Pick::ImportImage => self.import_image(path, AssetKind::Image),
            Pick::ImportFont => self.import_font(path),
            Pick::NewProject => self.new_project(path),
            Pick::ReplaceTexture(id) => self.replace_texture(id, path),
        };
        self.report(r);
    }

    fn import_image(&mut self, path: &Path, kind: AssetKind) -> Result<()> {
        let Some(p) = &self.project else { return Ok(()) };
        let asset = files::import_image(p, path, kind)?;
        self.refresh()?;
        self.open_asset(&asset);
        Ok(())
    }

    fn import_font(&mut self, path: &Path) -> Result<()> {
        let Some(p) = &self.project else { return Ok(()) };
        files::import_font(p, path)?;
        self.refresh()
    }

    pub(super) fn ask_new_project(&mut self) {
        self.flush_gamestates();
        match self.docs.dirty().next() {
            Some(_) => self.dialog = Some(Dialog::Unsaved(After::NewProject)),
            None => self.pick = Some(Pick::NewProject),
        }
    }

    /// Makes a project in an empty folder of the engine's, and opens it.
    pub(super) fn new_project(&mut self, dir: &Path) -> Result<()> {
        run::root(dir).context("a project is made in the folder of the engine")?;
        let path = files::new_project(dir)?;
        self.open_project(&path)?;
        self.open_asset(&Asset { kind: AssetKind::Scene, name: "main".into() });
        Ok(())
    }

    /// Another image under the same name. It is written when the document is saved.
    fn replace_texture(&mut self, id: usize, path: &Path) -> Result<()> {
        let image = Image::load(path)?;
        let ui = self.docs.get(id).is_some_and(|d| d.title.ends_with(IMAGE_SUFFIX));
        if ui {
            image.check_ui()?
        } else {
            image.check_texture()?
        }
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
            // The classes may have changed as well.
            let (images, new_in) = (p.images.clone(), p.new_in.clone());
            let mut p = Project::open(&p.path)?;
            (p.images, p.new_in) = (images, new_in);
            p.rescan()?;
            self.docs.open(&p.path, false)?;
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
            let before = (p.assets.clone(), p.materials.clone());
            let r = p.rescan();
            changed |= (&p.assets, &p.materials) != (&before.0, &before.1);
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
        if self.is_panel(id) {
            return self.show_properties();
        }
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

    /// Saves, then builds the game of the project as it is and starts it.
    pub(super) fn run_game(&mut self) {
        if self.project.is_some() && !self.runner.running() && self.save_all() {
            self.print("Run the game");
            self.launch(None, true);
        }
    }

    /// Saves, then builds the game and, with `play`, starts it in the open scene: at the selected
    /// spawn, else at the default one.
    pub(super) fn run_map(&mut self, play: bool) {
        let Some(id) = self.active else { return };
        if self.runner.running() || !self.save_all() {
            return;
        }
        let Some(s) = self.scene(id) else { return };
        let selected = self.maps.get(&id).and_then(|m| match &m.selection[..] {
            [Key::Spawn(n)] => Some(n.clone()),
            _ => None,
        });
        if s.file.spawns.is_empty() {
            self.dialog = Some(Dialog::Error("The scene has no spawn to start at".into()));
            return;
        }
        let place = selected.map_or(Place::Default, Place::Spawn);
        let start = StartAt { scene: s.name.clone(), place };
        self.print(&format!("{} {start}", if play { "Run" } else { "Build" }));
        self.launch(Some(start), play);
    }

    /// Same as Run map, with the player under the free camera.
    pub(super) fn run_camera(&mut self) {
        let Some(id) = self.active else { return };
        let Some(s) = self.scene(id) else { return };
        if self.runner.running() {
            return;
        }
        let Some(v) = self.views.iter().find(|v| v.0 == id) else { return };
        let free = v.1.free();
        let (eye, ahead) = (free.pos, free.forward());
        let yaw = (-ahead.x).atan2(-ahead.z);
        let [w, h] = s.file.size.map(|v| v as f32 * 2.0);
        let o = crate::doc::map::origin(&s);
        if !(0.0..w).contains(&(eye.x + o.x)) || !(0.0..h).contains(&(eye.z + o.y)) {
            self.dialog = Some(Dialog::Error("The camera is outside of the map".into()));
            return;
        }
        if !self.save_all() {
            return;
        }
        let pos = vec![f64::from(eye.x), f64::from(eye.z)];
        let place = Place::At(Spawn { pos, yaw: f64::from(yaw.to_degrees()).rem_euclid(360.0) });
        let start = StartAt { scene: s.name.clone(), place };
        self.print(&format!("Run {start}"));
        self.launch(Some(start), true);
    }

    fn launch(&mut self, start: Option<StartAt>, play: bool) {
        let Some(p) = &self.project else { return };
        // Every scene: a door of the open one may lead to a scene the game does not have.
        let scenes = start.as_ref().map(|_| p.names(AssetKind::Scene));
        let game = run::Game { project: p.path.clone(), options: Options { start, scenes } };
        self.building = !play;
        self.shown_panels[Panel::Console as usize] = true;
        self.front = Some(Panel::Console);
        self.runner.start(game, play.then(Vec::new), self.wake.clone());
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
        let folders = self.project.iter().flat_map(|p| p.folder_problems());
        let problem = |text| Problem { error: false, text, file: None, entity: None, cell: None };
        self.problems.extend(folders.map(problem));
        self.settings_ui.size = report.size;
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
        let project = self.project.as_ref().map(|p| p.path.clone());
        let mut r = Ok(());
        match self.docs.get_mut(id) {
            Some(d) if Some(&d.path) == project.as_ref() => {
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
        self.material_draft.take_if(|x| x.0 == id);
        self.profile_draft.take_if(|x| x.0 == id);
        self.panels.remove(&id);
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
            After::NewProject => self.pick = Some(Pick::NewProject),
            After::OpenProject(None) => self.pick = Some(Pick::Project),
            After::OpenProject(Some(p)) => {
                let r = self.open_project(&p);
                self.report(r);
            }
        }
    }

    /// The project file, with the changes that are not saved.
    pub(super) fn settings_file(&self) -> Option<ProjectFile> {
        let p = self.project.as_ref()?;
        let d = self.docs.list.iter().find(|d| d.path == p.path)?;
        match &*d.history.now {
            Content::Project(f) => Some(f.clone()),
            _ => None,
        }
    }

    /// Changes the project file: one step to undo in its tab.
    pub(super) fn edit_settings(&mut self, f: impl FnOnce(&mut ProjectFile)) {
        let Some(p) = &self.project else { return };
        let Some(d) = self.docs.list.iter_mut().find(|d| d.path == p.path) else { return };
        d.history.edit(|c| {
            if let Content::Project(p) = c {
                f(p);
            }
        });
    }

    /// The materials by name, with the changes that are not saved.
    pub(super) fn materials(&self) -> Vec<(String, Material)> {
        let Some(p) = &self.project else { return Vec::new() };
        let mut out = p.materials.clone();
        for d in self.docs.list.iter() {
            let Content::Material(m) = &*d.history.now else { continue };
            let name = d.title.trim_end_matches(".material");
            let draft = self.material_draft.as_ref().filter(|x| x.0 == d.id);
            let m = draft.map_or(m, |x| &x.2);
            match out.iter_mut().find(|x| x.0 == name) {
                Some(x) => x.1.clone_from(m),
                None => out.push((name.to_string(), m.clone())),
            }
        }
        out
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
