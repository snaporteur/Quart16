//! The open project: its file, what it says, and the list of its assets.

use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};

use anyhow::{Context, Result};
use tinyengine_formats::file::scan;
use tinyengine_formats::logic::{Classes, GAMESTATE_SUFFIX, Gamestate};
use tinyengine_formats::object::OBJECT_SUFFIX;
use tinyengine_formats::project::{Project as Merged, ProjectFile};
use tinyengine_formats::scene::SCENE_SUFFIX;

use super::content::{Content, Image};

/// The types of assets the content browser shows.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum AssetKind {
    Scene,
    Object,
    Material,
    Texture,
    Gamestate,
}

impl AssetKind {
    pub const ALL: [AssetKind; 5] = [
        AssetKind::Scene,
        AssetKind::Object,
        AssetKind::Material,
        AssetKind::Texture,
        AssetKind::Gamestate,
    ];

    pub fn label(self) -> &'static str {
        match self {
            AssetKind::Scene => "Scenes",
            AssetKind::Object => "Objects",
            AssetKind::Material => "Materials",
            AssetKind::Texture => "Textures",
            AssetKind::Gamestate => "Gamestates",
        }
    }

    pub fn singular(self) -> &'static str {
        match self {
            AssetKind::Scene => "scene",
            AssetKind::Object => "object",
            AssetKind::Material => "material",
            AssetKind::Texture => "texture",
            AssetKind::Gamestate => "gamestate",
        }
    }

    /// Folder and file name suffix; a material has no file.
    pub fn place(self) -> Option<(&'static str, &'static str)> {
        match self {
            AssetKind::Scene => Some(("scenes", SCENE_SUFFIX)),
            AssetKind::Object => Some(("objects", OBJECT_SUFFIX)),
            AssetKind::Texture => Some(("textures", ".png")),
            AssetKind::Gamestate => Some(("gamestates", GAMESTATE_SUFFIX)),
            AssetKind::Material => None,
        }
    }
}

/// An asset of the project.
#[derive(Debug, Clone, PartialEq, Eq, Hash)]
pub struct Asset {
    pub kind: AssetKind,
    pub name: String,
}

pub struct Project {
    /// The project file.
    pub path: PathBuf,
    /// Its folder, the assets.
    pub dir: PathBuf,
    /// The file that holds the materials: the project file, or the one it extends.
    pub materials: PathBuf,
    pub classes: Classes,
    /// Every asset with a file, by type then by name. A gamestate run by another is left out.
    pub assets: Vec<Asset>,
    /// Another number each time the assets are listed: what was read from them is out of date.
    pub revision: u64,
    /// The images of the textures, by name.
    pub images: Vec<(String, Image)>,
}

impl Project {
    pub fn open(path: &Path) -> Result<Self> {
        let path =
            path.canonicalize().with_context(|| format!("cannot open {}", path.display()))?;
        Merged::load(&path)?;
        let dir = path.parent().unwrap_or(Path::new(".")).to_path_buf();
        let materials = material_file(&path)?;
        let classes = Classes::load(&dir)?;
        let mut p = Self {
            path,
            dir,
            materials,
            classes,
            assets: Vec::new(),
            revision: 0,
            images: Vec::new(),
        };
        p.rescan()?;
        Ok(p)
    }

    /// Lists the assets again.
    pub fn rescan(&mut self) -> Result<()> {
        static NEXT: AtomicU64 = AtomicU64::new(1);
        self.revision = NEXT.fetch_add(1, Ordering::Relaxed);
        self.assets.clear();
        let old = std::mem::take(&mut self.images);
        for kind in AssetKind::ALL {
            let Some((folder, suffix)) = kind.place() else { continue };
            let dir = self.dir.join(folder);
            if !dir.is_dir() {
                continue;
            }
            let found = scan(&dir, suffix)?;
            let run: Vec<String> = match kind {
                AssetKind::Gamestate => found.iter().flat_map(|f| run_by(&f.1)).collect(),
                _ => Vec::new(),
            };
            for (name, path) in found {
                if kind == AssetKind::Texture
                    && let Ok(i) = Image::load(&path)
                {
                    // The same pixels keep their key, so they are not sent to the GPU again.
                    let same = old.iter().find(|o| o.0 == name && o.1.png == i.png);
                    let i = same.map_or(i, |o| o.1.clone());
                    self.images.push((name.clone(), i));
                }
                if !run.contains(&name) {
                    self.assets.push(Asset { kind, name });
                }
            }
        }
        Ok(())
    }

    /// The file of an asset; a material is in the project file.
    pub fn file(&self, asset: &Asset) -> PathBuf {
        match asset.kind.place() {
            Some((folder, suffix)) => self.dir.join(folder).join(format!("{}{suffix}", asset.name)),
            None => self.materials.clone(),
        }
    }

    pub fn image(&self, texture: &str) -> Option<&Image> {
        self.images.iter().find(|i| i.0 == texture).map(|i| &i.1)
    }
}

/// The gamestates a gamestate file runs. A file that cannot be read runs none: the compiler
/// reports it.
fn run_by(path: &Path) -> Vec<String> {
    let states = Gamestate::read(path).map(|g| g.states.0).unwrap_or_default();
    states.into_iter().filter_map(|(_, s)| s.run).collect()
}

/// The first file of the chain of `extends` that has materials, else the last one.
fn material_file(path: &Path) -> Result<PathBuf> {
    let mut path = path.to_path_buf();
    loop {
        let Content::Project(p) = Content::load(super::Kind::Project, &path)? else {
            unreachable!()
        };
        let ProjectFile { materials, extends, .. } = p;
        match extends {
            Some(base) if materials.is_none() => path = path.with_file_name(base),
            _ => return Ok(path),
        }
    }
}

/// The project file of the assets folder a file is in.
pub fn find(file: &Path) -> Option<PathBuf> {
    let file = file.canonicalize().ok()?;
    file.ancestors().skip(1).take(3).map(|d| d.join("project.json")).find(|p| p.is_file())
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::doc::tests::assets;

    #[test]
    fn a_project_lists_its_assets() {
        let (_t, dir) = assets();
        let p = Project::open(&dir.join("test.project.json")).unwrap();
        let of = |k| {
            let l = p.assets.iter().filter(|a| a.kind == k);
            l.map(|a| a.name.as_str()).collect::<Vec<_>>()
        };
        assert_eq!(of(AssetKind::Scene), ["bends", "city", "test", "test_room"]);
        assert_eq!(of(AssetKind::Gamestate), ["story"], "the missions are run by the story");
        assert_eq!(of(AssetKind::Object).len(), 15);
        assert_eq!(of(AssetKind::Texture), ["road", "sidewalk"]);
        assert_eq!(p.materials, dir.join("project.json"), "where the materials are");
        assert_eq!(p.image("road").unwrap().size, [32, 32]);
        assert!(p.assets.iter().all(|a| p.file(a).is_file()));
        assert_eq!(find(&dir.join("objects/car.object.json")), Some(dir.join("project.json")));
    }
}
