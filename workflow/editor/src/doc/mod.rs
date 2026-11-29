//! The open documents: one per tab. The prototype knows their names, not their content.

use std::path::{Path, PathBuf};

use anyhow::{Context, Result, bail};

/// What a file holds, which picks its editor.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Kind {
    Scene,
    Object,
    Gamestate,
    Texture,
}

impl Kind {
    /// The kind of a file and the title of its tab, from its name.
    fn of(file: &str) -> Option<(Kind, String)> {
        for (suffix, kind, short) in [
            (".scene.json", Kind::Scene, ".scene"),
            (".object.json", Kind::Object, ".object"),
            (".gamestate.json", Kind::Gamestate, ".gamestate"),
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

/// An open file.
#[derive(Debug)]
pub struct Document {
    /// Unique and never reused: identifies the tab.
    pub id: usize,
    pub kind: Kind,
    /// Title of the tab, e.g. `city.scene`.
    pub title: String,
    pub path: PathBuf,
}

/// The open documents, in the order of the tabs.
#[derive(Debug, Default)]
pub struct Documents {
    pub list: Vec<Document>,
    next_id: usize,
}

impl Documents {
    /// Opens a file, or does nothing when it is already open.
    pub fn open(&mut self, path: &Path) -> Result<()> {
        let path =
            path.canonicalize().with_context(|| format!("cannot open {}", path.display()))?;
        let file = path.file_name().and_then(|f| f.to_str()).unwrap_or_default();
        let Some((kind, title)) = Kind::of(file) else {
            bail!("{}: the editor does not open this type of file", path.display());
        };
        if self.list.iter().all(|d| d.path != path) {
            self.list.push(Document { id: self.next_id, kind, title, path });
            self.next_id += 1;
        }
        Ok(())
    }

    pub fn close(&mut self, id: usize) {
        self.list.retain(|d| d.id != id);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_name_gives_the_kind_and_the_title() {
        assert_eq!(Kind::of("city.scene.json"), Some((Kind::Scene, "city.scene".into())));
        assert_eq!(Kind::of("car.object.json"), Some((Kind::Object, "car.object".into())));
        assert_eq!(Kind::of("a.gamestate.json"), Some((Kind::Gamestate, "a.gamestate".into())));
        assert_eq!(Kind::of("road.png"), Some((Kind::Texture, "road.png".into())));
        assert_eq!(Kind::of("project.json"), None);
        assert_eq!(Kind::of(".png"), None);
    }

    #[test]
    fn a_file_has_one_tab_and_ids_are_not_reused() {
        let root = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../tests/assets");
        let mut docs = Documents::default();
        docs.open(&root.join("scenes/city.scene.json")).unwrap();
        docs.open(&root.join("objects/../scenes/city.scene.json")).unwrap();
        assert_eq!(docs.list.len(), 1);
        docs.close(0);
        docs.open(&root.join("objects/car.object.json")).unwrap();
        assert_eq!((docs.list.len(), docs.list[0].id), (1, 1));
        assert!(docs.open(&root.join("project.json")).is_err());
        assert!(docs.open(&root.join("scenes/none.scene.json")).is_err());
    }
}
