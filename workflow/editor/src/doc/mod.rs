//! The open documents and the open project. Everything that changes data goes through here.
//!
//! - [`content`]: what a file holds, read from and written to the disk.
//! - [`cutscene`], [`animation`]: the time lines.
//! - [`history`]: undo and redo, one history per document.
//! - [`gamestate`]: a main gamestate and those it runs.
//! - [`map`]: the operations on a scene.
//! - [`shapes`]: the blocks of a scene, and its zones, edited like the meshes of an object.
//! - [`terrain`]: shaping and painting the ground of a scene.
//! - [`traffic`]: the nodes and the roads the cars follow.
//! - [`object`]: modelling, collisions.
//! - [`panel`]: the widgets of a panel of the user interface.
//! - [`project`]: the open project and the list of its assets.
//! - [`refs`]: the references between files.
//! - [`files`]: creating, duplicating, renaming and deleting assets.

pub mod animation;
pub mod content;
pub mod cutscene;
pub mod files;
pub mod gamestate;
pub mod history;
pub mod map;
pub mod object;
pub mod panel;
pub mod project;
pub mod refs;
pub mod shapes;
pub mod terrain;
pub mod traffic;

use std::path::{Path, PathBuf};
use std::time::SystemTime;

use anyhow::{Context, Result};

use content::Content;
use history::History;

/// What a file holds, which picks its editor.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Kind {
    Project,
    Scene,
    Object,
    Gamestate,
    Material,
    Profile,
    Texture,
    /// A menu or an overlay.
    Panel,
}

impl Kind {
    /// The kind of a file and the title of its tab, from its name.
    pub fn of(file: &str) -> Option<(Kind, String)> {
        if file == "project.json" {
            return Some((Kind::Project, "Project Settings".into()));
        }
        for (suffix, kind, short) in [
            (".scene.json", Kind::Scene, ".scene"),
            (".object.json", Kind::Object, ".object"),
            (".gamestate.json", Kind::Gamestate, ".gamestate"),
            (".material.json", Kind::Material, ".material"),
            (".vehicle.json", Kind::Profile, ".vehicle"),
            (".actor.json", Kind::Profile, ".actor"),
            (".weapon.json", Kind::Profile, ".weapon"),
            (".ui.json", Kind::Panel, ".ui"),
            (".image.png", Kind::Texture, ".image.png"),
            (".png", Kind::Texture, ".png"),
        ] {
            if let Some(name) = file.strip_suffix(suffix).filter(|n| !n.is_empty()) {
                return Some((kind, format!("{name}{short}")));
            }
        }
        None
    }

    /// It is edited in the four views.
    pub fn has_views(self) -> bool {
        matches!(self, Kind::Scene | Kind::Object)
    }
}

/// The state of a file on the disk, to notice that another program changed it.
type Stamp = Vec<(PathBuf, Option<(SystemTime, u64)>)>;

fn stamp(path: &Path, content: &Content) -> Stamp {
    content
        .files(path)
        .into_iter()
        .map(|p| {
            let s = p.metadata().ok().and_then(|m| Some((m.modified().ok()?, m.len())));
            (p, s)
        })
        .collect()
}

/// An open file.
pub struct Document {
    /// Unique and never reused: identifies the tab.
    pub id: usize,
    pub kind: Kind,
    /// Title of the tab, e.g. `city.scene`.
    pub title: String,
    pub path: PathBuf,
    /// It has a tab. The project file is open even without one.
    pub tab: bool,
    pub history: History,
    stamp: Stamp,
}

impl Document {
    /// Another program changed the file since it was read or written.
    pub fn changed_on_disk(&self) -> bool {
        stamp(&self.path, &self.history.saved) != self.stamp
    }

    /// Keeps the document as it is although the file changed on the disk.
    pub fn ignore_disk(&mut self) {
        self.stamp = stamp(&self.path, &self.history.saved);
    }

    /// Reads the file again and forgets the history.
    pub fn reload(&mut self) -> Result<()> {
        let content = Content::load(self.kind, &self.path)?;
        self.stamp = stamp(&self.path, &content);
        self.history = History::new(content);
        Ok(())
    }

    pub fn save(&mut self) -> Result<()> {
        self.history.now.save(&self.history.saved, &self.path)?;
        self.history.mark_saved();
        self.ignore_disk();
        Ok(())
    }
}

/// The open documents, in the order of the tabs.
#[derive(Default)]
pub struct Documents {
    pub list: Vec<Document>,
    next_id: usize,
}

impl Documents {
    /// Opens a file, or finds it when it is already open. Returns its document.
    pub fn open(&mut self, path: &Path, tab: bool) -> Result<usize> {
        let path =
            path.canonicalize().with_context(|| format!("cannot open {}", path.display()))?;
        if let Some(d) = self.list.iter_mut().find(|d| d.path == path) {
            d.tab |= tab;
            return Ok(d.id);
        }
        let file = path.file_name().and_then(|f| f.to_str()).unwrap_or_default();
        let (kind, title) = Kind::of(file).with_context(|| {
            format!("{}: the editor does not open this type of file", path.display())
        })?;
        let content = Content::load(kind, &path)?;
        let stamp = stamp(&path, &content);
        let id = self.next_id;
        self.next_id += 1;
        let history = History::new(content);
        self.list.push(Document { id, kind, title, path, tab, history, stamp });
        Ok(id)
    }

    pub fn get(&self, id: usize) -> Option<&Document> {
        self.list.iter().find(|d| d.id == id)
    }

    pub fn get_mut(&mut self, id: usize) -> Option<&mut Document> {
        self.list.iter_mut().find(|d| d.id == id)
    }

    pub fn close(&mut self, id: usize) {
        self.list.retain(|d| d.id != id);
    }

    pub fn dirty(&self) -> impl Iterator<Item = &Document> {
        self.list.iter().filter(|d| d.history.dirty())
    }
}

#[cfg(test)]
pub mod tests {
    use super::*;

    /// The game that starts in the scene `test` of the test assets.
    pub fn small() -> tinyengine_formats::Options {
        tinyengine_formats::Options::of("test", &["test", "test_room"])
    }

    /// A copy of the test assets.
    pub fn assets() -> (tempfile::TempDir, PathBuf) {
        fn copy(src: &Path, dst: &Path) {
            std::fs::create_dir_all(dst).unwrap();
            for e in std::fs::read_dir(src).unwrap() {
                let p = e.unwrap().path();
                let to = dst.join(p.file_name().unwrap());
                if p.is_dir() {
                    copy(&p, &to);
                } else {
                    std::fs::copy(&p, &to).unwrap();
                }
            }
        }
        let tmp = tempfile::tempdir().unwrap();
        copy(&Path::new(env!("CARGO_MANIFEST_DIR")).join("../../tests/assets"), tmp.path());
        let dir = tmp.path().canonicalize().unwrap();
        (tmp, dir)
    }

    #[test]
    fn the_name_gives_the_kind_and_the_title() {
        let of = |f| Kind::of(f).map(|(k, t)| (k, t.to_string()));
        assert_eq!(of("city.scene.json"), Some((Kind::Scene, "city.scene".into())));
        assert_eq!(of("car.object.json"), Some((Kind::Object, "car.object".into())));
        assert_eq!(of("a.gamestate.json"), Some((Kind::Gamestate, "a.gamestate".into())));
        assert_eq!(of("road.material.json"), Some((Kind::Material, "road.material".into())));
        assert_eq!(of("sedan.vehicle.json"), Some((Kind::Profile, "sedan.vehicle".into())));
        assert_eq!(of("walker.actor.json"), Some((Kind::Profile, "walker.actor".into())));
        assert_eq!(of("rifle.weapon.json"), Some((Kind::Profile, "rifle.weapon".into())));
        assert_eq!(of("road.png"), Some((Kind::Texture, "road.png".into())));
        assert_eq!(of("project.json"), Some((Kind::Project, "Project Settings".into())));
        assert_eq!(of("hud.ui.json"), Some((Kind::Panel, "hud.ui".into())));
        assert_eq!(of("logo.image.png"), Some((Kind::Texture, "logo.image.png".into())));
        assert_eq!(of("classes.json"), None);
        assert_eq!(of(".png"), None);
    }

    #[test]
    fn a_file_is_open_once_and_ids_are_not_reused() {
        let (_t, dir) = assets();
        let mut docs = Documents::default();
        let a = docs.open(&dir.join("scenes/city.scene.json"), true).unwrap();
        let b = docs.open(&dir.join("objects/../scenes/city.scene.json"), true).unwrap();
        assert_eq!((a, b, docs.list.len()), (0, 0, 1));
        docs.close(0);
        assert_eq!(docs.open(&dir.join("objects/car.object.json"), true).unwrap(), 1);
        assert!(docs.open(&dir.join("classes.json"), true).is_err());
        assert!(docs.open(&dir.join("scenes/none.scene.json"), true).is_err());
    }

    #[test]
    fn saving_writes_only_what_changed() {
        let (_t, dir) = assets();
        let mut docs = Documents::default();
        let path = dir.join("scenes/test.scene.json");
        let group = dir.join("scenes/test.mission_01.group.json");
        let before = std::fs::read(&group).unwrap();
        let id = docs.open(&path, true).unwrap();
        let d = docs.get_mut(id).unwrap();
        d.history.edit(|c| {
            let Content::Scene(s) = c else { panic!() };
            s.file.entities[0].pos[0] = 7.5;
        });
        assert!(d.history.dirty());
        d.save().unwrap();
        assert!(!d.history.dirty() && !d.changed_on_disk());
        assert_eq!(std::fs::read(&group).unwrap(), before, "a loadgroup nobody changed");
        let Content::Scene(s) = Content::load(Kind::Scene, &path).unwrap() else { panic!() };
        assert_eq!(s.file.entities[0].pos[0], 7.5);
        assert_eq!(s.groups.len(), 2);
    }

    #[test]
    fn a_change_made_by_another_program_is_noticed() {
        let (_t, dir) = assets();
        let mut docs = Documents::default();
        let path = dir.join("gamestates/story.gamestate.json");
        let id = docs.open(&path, true).unwrap();
        let d = docs.get_mut(id).unwrap();
        assert!(!d.changed_on_disk());
        let text = std::fs::read_to_string(&path).unwrap();
        std::fs::write(&path, text + "\n\n").unwrap();
        assert!(d.changed_on_disk());
        d.reload().unwrap();
        assert!(!d.changed_on_disk());
    }
}
