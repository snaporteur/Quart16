//! The open project: its file, what it says, and the list of its assets.

use std::collections::HashMap;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};

use anyhow::{Context, Result};
use tinyengine_formats::cutscene::CUTSCENE_SUFFIX;
use tinyengine_formats::file::scan;
use tinyengine_formats::logic::{Classes, GAMESTATE_SUFFIX, Gamestate};
use tinyengine_formats::material::{MATERIAL_SUFFIX, Material};
use tinyengine_formats::object::OBJECT_SUFFIX;
use tinyengine_formats::profile::ProfileKind;
use tinyengine_formats::project::{PROJECT_FILE, Project as Merged};
use tinyengine_formats::scene::SCENE_SUFFIX;
use tinyengine_formats::tree::{
    self, FOLDER_FILE, FONTS, FolderFile, IMAGE_SUFFIX, TEXTURE_SUFFIX, scan_all,
};
use tinyengine_formats::ui::UI_SUFFIX;

use super::content::Image;

/// The types of assets.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum AssetKind {
    Scene,
    Object,
    Material,
    Texture,
    Gamestate,
    Cutscene,
    /// How the vehicles, or the actors, of a pool behave.
    Profile(ProfileKind),
    /// A panel of the user interface, and an image of them.
    Panel,
    Image,
    /// A button of a panel, `<panel>/<button>`: it has no file of its own.
    Button,
    /// A text of the project file, shown by the Project Settings only.
    Text,
}

impl AssetKind {
    pub const ALL: [AssetKind; 11] = [
        AssetKind::Scene,
        AssetKind::Object,
        AssetKind::Material,
        AssetKind::Texture,
        AssetKind::Gamestate,
        AssetKind::Cutscene,
        AssetKind::Profile(ProfileKind::Vehicle),
        AssetKind::Profile(ProfileKind::Actor),
        AssetKind::Profile(ProfileKind::Weapon),
        AssetKind::Panel,
        AssetKind::Image,
    ];

    pub fn singular(self) -> &'static str {
        match self {
            AssetKind::Scene => "scene",
            AssetKind::Object => "object",
            AssetKind::Material => "material",
            AssetKind::Texture => "texture",
            AssetKind::Gamestate => "gamestate",
            AssetKind::Cutscene => "cutscene",
            AssetKind::Profile(ProfileKind::Vehicle) => "vehicle profile",
            AssetKind::Profile(ProfileKind::Actor) => "actor profile",
            AssetKind::Profile(ProfileKind::Weapon) => "weapon profile",
            AssetKind::Panel => "panel",
            AssetKind::Image => "image",
            AssetKind::Button => "button",
            AssetKind::Text => "text",
        }
    }

    /// The folder of the new ones and the file name suffix; a text has no file.
    pub fn place(self) -> Option<(&'static str, &'static str)> {
        match self {
            AssetKind::Scene => Some(("scenes", SCENE_SUFFIX)),
            AssetKind::Object => Some(("objects", OBJECT_SUFFIX)),
            AssetKind::Texture => Some(("textures", TEXTURE_SUFFIX)),
            AssetKind::Gamestate => Some(("gamestates", GAMESTATE_SUFFIX)),
            AssetKind::Cutscene => Some(("cutscenes", CUTSCENE_SUFFIX)),
            AssetKind::Material => Some(("materials", MATERIAL_SUFFIX)),
            AssetKind::Profile(k) => Some(("profiles", k.suffix())),
            AssetKind::Panel => Some(("ui", UI_SUFFIX)),
            AssetKind::Image => Some(("ui", IMAGE_SUFFIX)),
            AssetKind::Text | AssetKind::Button => None,
        }
    }
}

/// An asset of the project.
#[derive(Debug, Clone, PartialEq, Eq, Hash)]
pub struct Asset {
    pub kind: AssetKind,
    pub name: String,
}

/// A folder of the assets.
#[derive(Debug, Clone, PartialEq)]
pub struct Folder {
    pub path: PathBuf,
    /// Its settings. A folder that has none, or whose file cannot be read, is shown without.
    pub file: Option<FolderFile>,
}

pub struct Project {
    /// The project file.
    pub path: PathBuf,
    /// Its folder, the assets.
    pub dir: PathBuf,
    pub classes: Classes,
    /// Every asset with a file, by type then by name. A gamestate run by another is left out.
    pub assets: Vec<Asset>,
    /// Where every one is, those that are left out of the list included.
    files: HashMap<Asset, PathBuf>,
    /// The folders, the parents first.
    pub folders: Vec<Folder>,
    /// Where new assets go; none is the folder of their type.
    pub new_in: Option<PathBuf>,
    /// Another number each time the assets are listed: what was read from them is out of date.
    pub revision: u64,
    /// The materials on the disk, by name. One that cannot be read is left to the compiler.
    pub materials: Vec<(String, Material)>,
    /// The images of the textures, by name, and of the fonts.
    pub images: Vec<(String, Image)>,
    pub fonts: Vec<(String, Image)>,
    /// Those of the panels.
    pub ui_images: Vec<(String, Image)>,
}

impl Project {
    pub fn open(path: &Path) -> Result<Self> {
        let path =
            path.canonicalize().with_context(|| format!("cannot open {}", path.display()))?;
        Merged::load(&path)?;
        let dir = path.parent().unwrap_or(Path::new(".")).to_path_buf();
        let classes = Classes::load(&dir)?;
        let mut p = Self {
            path,
            dir,
            classes,
            assets: Vec::new(),
            files: HashMap::new(),
            folders: Vec::new(),
            new_in: None,
            revision: 0,
            materials: Vec::new(),
            images: Vec::new(),
            fonts: Vec::new(),
            ui_images: Vec::new(),
        };
        p.rescan()?;
        Ok(p)
    }

    /// Lists the assets again.
    pub fn rescan(&mut self) -> Result<()> {
        static NEXT: AtomicU64 = AtomicU64::new(1);
        self.revision = NEXT.fetch_add(1, Ordering::Relaxed);
        self.assets.clear();
        self.files.clear();
        self.materials.clear();
        let file = |path: &PathBuf| FolderFile::read(&path.join(FOLDER_FILE)).ok();
        let folders = tree::folders(&self.dir)?.into_iter();
        self.folders = folders.map(|path| Folder { file: file(&path), path }).collect();
        if self
            .new_in
            .as_ref()
            .is_some_and(|n| *n != self.dir && self.folders.iter().all(|f| f.path != *n))
        {
            self.new_in = None;
        }
        let (old, old_fonts) = (std::mem::take(&mut self.images), std::mem::take(&mut self.fonts));
        let old_ui = std::mem::take(&mut self.ui_images);
        let sheets = self.dir.join(FONTS);
        let sheets = if sheets.is_dir() { scan(&sheets, TEXTURE_SUFFIX)? } else { Vec::new() };
        for (name, path) in sheets {
            if let Ok(i) = Image::load(&path) {
                let same = old_fonts.iter().find(|o| o.0 == name && o.1.png == i.png);
                self.fonts.push((name.clone(), same.map_or(i, |o| o.1.clone())));
            }
        }
        for kind in AssetKind::ALL {
            let Some((_, suffix)) = kind.place() else { continue };
            let found = scan_all(&self.dir, suffix)?;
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
                if kind == AssetKind::Image
                    && let Ok(i) = Image::load(&path)
                {
                    let same = old_ui.iter().find(|o| o.0 == name && o.1.png == i.png);
                    self.ui_images.push((name.clone(), same.map_or(i, |o| o.1.clone())));
                }
                if kind == AssetKind::Material
                    && let Ok(m) = Material::read(&path)
                {
                    self.materials.push((name.clone(), m));
                }
                let asset = Asset { kind, name };
                if !run.contains(&asset.name) {
                    self.assets.push(asset.clone());
                }
                self.files.insert(asset, path);
            }
        }
        Ok(())
    }

    /// The file of an asset, or the one it would have; a text is in the project file.
    pub fn file(&self, asset: &Asset) -> PathBuf {
        if let Some(f) = self.files.get(asset) {
            return f.clone();
        }
        match asset.kind.place() {
            Some((folder, suffix)) => {
                let dir = self.new_in.clone().unwrap_or_else(|| self.dir.join(folder));
                dir.join(format!("{}{suffix}", asset.name))
            }
            None => self.path.clone(),
        }
    }

    /// What is wrong with the settings of the folders.
    pub fn folder_problems(&self) -> Vec<String> {
        let mut out = Vec::new();
        for (k, f) in self.folders.iter().enumerate() {
            let shown = f.path.join(FOLDER_FILE);
            match &f.file {
                None if shown.is_file() => {
                    let e = FolderFile::read(&shown).err();
                    out.extend(e.map(|e| format!("{e:#}")));
                }
                Some(x) => {
                    let same = |o: &&Folder| o.file.as_ref().is_some_and(|y| y.id == x.id);
                    if let Some(o) = self.folders[..k].iter().find(same) {
                        let (a, b) = (o.path.display(), f.path.display());
                        out.push(format!("two folders have the id {:?}: {a} and {b}", x.id));
                    }
                }
                None => {}
            }
        }
        out
    }

    /// The names of the assets of a kind, in their folder or not, alphabetical.
    pub fn names(&self, kind: AssetKind) -> Vec<String> {
        let mut out: Vec<String> =
            self.files.keys().filter(|a| a.kind == kind).map(|a| a.name.clone()).collect();
        out.sort();
        out
    }

    /// The files of a kind, `(name, path)`, alphabetical.
    pub fn files(&self, kind: AssetKind) -> Vec<(String, PathBuf)> {
        let mut out: Vec<(String, PathBuf)> = self
            .files
            .iter()
            .filter(|f| f.0.kind == kind)
            .map(|f| (f.0.name.clone(), f.1.clone()))
            .collect();
        out.sort();
        out
    }

    pub fn ui_image(&self, name: &str) -> Option<&Image> {
        self.ui_images.iter().find(|i| i.0 == name).map(|i| &i.1)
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

/// The project file of the assets folder a file is in.
pub fn find(file: &Path) -> Option<PathBuf> {
    Some(tree::assets_of(&file.canonicalize().ok()?)?.join(PROJECT_FILE))
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::doc::tests::assets;

    #[test]
    fn a_project_lists_its_assets() {
        let (_t, dir) = assets();
        let p = Project::open(&dir.join("project.json")).unwrap();
        let of = |k| {
            let l = p.assets.iter().filter(|a| a.kind == k);
            l.map(|a| a.name.as_str()).collect::<Vec<_>>()
        };
        assert_eq!(
            of(AssetKind::Scene),
            ["bends", "city", "features", "test", "test_room", "title"]
        );
        let main = ["main", "story", "wanted"];
        assert_eq!(of(AssetKind::Gamestate), main, "the others are run by these");
        assert_eq!(of(AssetKind::Panel), ["hud", "title"]);
        assert_eq!(of(AssetKind::Object).len(), 16);
        assert_eq!(of(AssetKind::Texture), ["road", "sidewalk"]);
        assert_eq!(of(AssetKind::Material).len(), 24);
        assert_eq!(p.materials.len(), 24);
        assert_eq!(p.image("road").unwrap().size, [32, 32]);
        assert!(p.assets.iter().all(|a| p.file(a).is_file()));
        assert_eq!(find(&dir.join("objects/car.object.json")), Some(dir.join("project.json")));
    }
}
