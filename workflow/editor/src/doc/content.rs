//! What a file holds. A scene document is several files: the scene, its terrain grids, its
//! traffic and its loadgroups.

use std::path::{Path, PathBuf};
use std::sync::Arc;
use std::sync::atomic::{AtomicU64, Ordering};

use anyhow::{Context, Result, bail};
use serde::Serialize;
use tinyengine_formats::cutscene::{CUTSCENE_SUFFIX, Cutscene};
use tinyengine_formats::file::scan;
use tinyengine_formats::material::Material;
use tinyengine_formats::object::{OBJECT_SUFFIX, Object};
use tinyengine_formats::profile::Profile;
use tinyengine_formats::project::ProjectFile;
use tinyengine_formats::scene::{GROUP_SUFFIX, GroupFile, SCENE_SUFFIX, SceneFile};
use tinyengine_formats::terrain::TerrainGrids;
use tinyengine_formats::traffic::Traffic;
use tinyengine_formats::tree::{assets_of, blocks_dir, scan_all};
use tinyengine_formats::ui::{Panel, SCREEN};
use tinyengine_formats::write;

use super::Kind;
use super::cutscene;
use super::gamestate::{self, Gamestates};

/// Sides of a texture, in texels: powers of two in this range (`docs/formats.md` §3).
const TEXTURE_SIDES: (u32, u32) = (8, 128);

#[derive(Debug, Clone)]
pub struct Scene {
    pub file: SceneFile,
    /// Shared between the snapshots of the history.
    pub grids: Arc<TerrainGrids>,
    /// Where the cars drive, shared likewise.
    pub traffic: Arc<Traffic>,
    /// The loadgroups by name, alphabetical.
    pub groups: Vec<(String, GroupFile)>,
    /// Its name, which the names of its blocks start with.
    pub name: String,
    /// The objects drawn in the map, alphabetical. Each belongs to one entity.
    pub blocks: Vec<(String, Arc<Object>)>,
    /// The cutscenes that play in it, alphabetical.
    pub cutscenes: Vec<(String, Cutscene)>,
}

/// The assets folder a file is in.
pub fn assets(file: &Path) -> PathBuf {
    assets_of(file).unwrap_or_else(|| file.parent().unwrap_or(Path::new(".")).to_path_buf())
}

/// The cutscenes of a scene. One that cannot be read is left to the compiler.
fn cutscenes(scene: &Path, name: &str) -> Vec<(String, Cutscene)> {
    let files = scan_all(&assets(scene), CUTSCENE_SUFFIX).unwrap_or_default();
    let read = files.into_iter().filter_map(|(n, p)| Some((n, Cutscene::read(&p).ok()?)));
    read.filter(|c| c.1.scene == name).collect()
}

/// The folder of the blocks of a scene file.
pub fn block_dir(scene: &Path) -> PathBuf {
    let file = scene.file_name().and_then(|f| f.to_str()).unwrap_or_default();
    blocks_dir(&assets(scene)).join(file.trim_end_matches(SCENE_SUFFIX))
}

/// The files of the blocks of a scene file, `(name, path)`.
pub fn block_files(scene: &Path) -> Result<Vec<(String, PathBuf)>> {
    let dir = block_dir(scene);
    if dir.is_dir() { scan(&dir, OBJECT_SUFFIX) } else { Ok(Vec::new()) }
}

fn block_path(scene: &Path, block: &str) -> PathBuf {
    block_dir(scene).join(format!("{block}{OBJECT_SUFFIX}"))
}

/// A PNG image, with its pixels.
#[derive(Debug, Clone)]
pub struct Image {
    /// Identifies these pixels: another image has another number.
    pub key: u64,
    pub png: Arc<Vec<u8>>,
    pub size: [u32; 2],
    pub rgba: Arc<Vec<u8>>,
}

impl Image {
    pub fn load(path: &Path) -> Result<Self> {
        let png = std::fs::read(path).with_context(|| format!("cannot read {}", path.display()))?;
        let img = image::load_from_memory_with_format(&png, image::ImageFormat::Png)
            .with_context(|| format!("{} is not a PNG image", path.display()))?
            .to_rgba8();
        static NEXT: AtomicU64 = AtomicU64::new(1);
        Ok(Self {
            key: NEXT.fetch_add(1, Ordering::Relaxed),
            png: Arc::new(png),
            size: img.dimensions().into(),
            rgba: Arc::new(img.into_raw()),
        })
    }

    /// Checks that a panel can show it.
    pub fn check_ui(&self) -> Result<()> {
        let [w, h] = self.size;
        if w as i32 > SCREEN[0] || h as i32 > SCREEN[1] {
            bail!("the image is {w} x {h}: the screen is {} x {}", SCREEN[0], SCREEN[1]);
        }
        Ok(())
    }

    /// Checks that it can be a texture.
    pub fn check_texture(&self) -> Result<()> {
        let [w, h] = self.size;
        let (lo, hi) = TEXTURE_SIDES;
        if [w, h].iter().any(|s| !s.is_power_of_two() || !(lo..=hi).contains(s)) {
            bail!(
                "the image is {w} x {h}: a texture has sides that are powers of two, {lo} to {hi}"
            );
        }
        Ok(())
    }
}

#[derive(Debug, Clone)]
pub enum Content {
    Project(ProjectFile),
    Scene(Scene),
    Object(Object),
    Gamestate(Gamestates),
    Material(Material),
    Profile(Profile),
    Texture(Image),
    Panel(Panel),
}

/// The loadgroup files of a scene file, `(name, path)`, alphabetical.
pub fn group_files(scene: &Path) -> Result<Vec<(String, PathBuf)>> {
    let file = scene.file_name().and_then(|f| f.to_str()).unwrap_or_default();
    let prefix = format!("{}.", file.trim_end_matches(SCENE_SUFFIX));
    let dir = scene.parent().unwrap_or(Path::new("."));
    let mut out = Vec::new();
    for e in std::fs::read_dir(dir).with_context(|| format!("cannot read {}", dir.display()))? {
        let p = e?.path();
        let f = p.file_name().and_then(|f| f.to_str()).unwrap_or_default();
        if let Some(name) = f.strip_prefix(&prefix).and_then(|f| f.strip_suffix(GROUP_SUFFIX)) {
            out.push((name.to_string(), p.clone()));
        }
    }
    out.sort();
    Ok(out)
}

/// The grid and traffic files of a scene file, whether they exist or not.
pub fn grid_files(scene: &Path) -> [PathBuf; 5] {
    ["ground.pgm", "heights.pgm", "flags.pgm", "walk.pgm", "traffic.bin"]
        .map(|k| scene.with_extension(k))
}

fn group_path(scene: &Path, group: &str) -> PathBuf {
    let file = scene.file_name().and_then(|f| f.to_str()).unwrap_or_default();
    let name = file.trim_end_matches(SCENE_SUFFIX);
    scene.with_file_name(format!("{name}.{group}{GROUP_SUFFIX}"))
}

/// Writes `new` unless it is what `old` wrote.
fn save_json<T: Serialize>(path: &Path, new: &T, old: Option<&T>) -> Result<()> {
    if let Some(old) = old
        && write::to_text(old)? == write::to_text(new)?
    {
        return Ok(());
    }
    write::save(path, new)
}

impl Content {
    pub fn load(kind: Kind, path: &Path) -> Result<Self> {
        Ok(match kind {
            Kind::Project => Self::Project(ProjectFile::read(path)?),
            Kind::Object => Self::Object(Object::read(path)?),
            Kind::Gamestate => Self::Gamestate(Gamestates::load(path)?),
            Kind::Material => Self::Material(Material::read(path)?),
            Kind::Profile => Self::Profile(Profile::read(path)?),
            Kind::Texture => Self::Texture(Image::load(path)?),
            Kind::Panel => Self::Panel(Panel::read(path)?),
            Kind::Scene => {
                let file = SceneFile::read(path)?;
                let [w, h] = file.size;
                let grids = TerrainGrids::load(&path.with_extension(""), w, h)
                    .with_context(|| format!("scene {}: terrain", path.display()))?;
                let traffic = Traffic::load(&path.with_extension(""))?;
                let groups = group_files(path)?
                    .into_iter()
                    .map(|(name, p)| Ok((name, GroupFile::read(&p)?)))
                    .collect::<Result<_>>()?;
                let blocks = block_files(path)?
                    .into_iter()
                    .map(|(name, p)| Ok((name, Arc::new(Object::read(&p)?))))
                    .collect::<Result<_>>()?;
                let name = path.file_name().and_then(|f| f.to_str()).unwrap_or_default();
                let name = name.trim_end_matches(SCENE_SUFFIX).to_string();
                let cutscenes = cutscenes(path, &name);
                Self::Scene(Scene {
                    file,
                    grids: Arc::new(grids),
                    traffic: Arc::new(traffic),
                    groups,
                    name,
                    blocks,
                    cutscenes,
                })
            }
        })
    }

    /// Writes the parts that differ from `old`, which is on the disk.
    pub fn save(&self, old: &Content, path: &Path) -> Result<()> {
        match (self, old) {
            (Self::Project(a), Self::Project(b)) => save_json(path, a, Some(b)),
            (Self::Object(a), Self::Object(b)) => save_json(path, a, Some(b)),
            (Self::Material(a), Self::Material(b)) => save_json(path, a, Some(b)),
            (Self::Profile(a), Self::Profile(b)) => save_json(path, a, Some(b)),
            (Self::Panel(a), Self::Panel(b)) => save_json(path, a, Some(b)),
            (Self::Gamestate(a), Self::Gamestate(b)) => {
                for (name, g) in &a.files {
                    let old = b.get(name);
                    save_json(&gamestate::path(path, name), g, old)?;
                }
                Ok(())
            }
            (Self::Texture(a), _) => write::save_bytes(path, &a.png),
            (Self::Scene(a), Self::Scene(b)) => {
                // What the scene names is there before it, and goes after it.
                for (name, o) in &a.blocks {
                    let old = b.blocks.iter().find(|x| x.0 == *name).map(|x| &x.1);
                    if old.is_none_or(|old| !Arc::ptr_eq(old, o)) {
                        std::fs::create_dir_all(block_dir(path))?;
                        save_json(&block_path(path, name), &**o, old.map(|o| &**o))?;
                    }
                }
                save_json(path, &a.file, Some(&b.file))?;
                for (name, g) in &a.groups {
                    let old = b.groups.iter().find(|o| o.0 == *name).map(|o| &o.1);
                    save_json(&group_path(path, name), g, old)?;
                }
                for (name, _) in b.groups.iter().filter(|o| a.groups.iter().all(|g| g.0 != o.0)) {
                    let file = group_path(path, name);
                    std::fs::remove_file(&file)
                        .with_context(|| format!("cannot delete {}", file.display()))?;
                }
                for (name, _) in b.blocks.iter().filter(|o| a.blocks.iter().all(|x| x.0 != o.0)) {
                    let file = block_path(path, name);
                    std::fs::remove_file(&file)
                        .with_context(|| format!("cannot delete {}", file.display()))?;
                }
                for (name, c) in &a.cutscenes {
                    let old = b.cutscenes.iter().find(|o| o.0 == *name).map(|o| &o.1);
                    let file = cutscene::file(path, name);
                    std::fs::create_dir_all(file.parent().unwrap_or(Path::new(".")))?;
                    save_json(&file, c, old)?;
                }
                let gone = |o: &&(String, Cutscene)| a.cutscenes.iter().all(|c| c.0 != o.0);
                for (name, _) in b.cutscenes.iter().filter(gone) {
                    let file = cutscene::file(path, name);
                    std::fs::remove_file(&file)
                        .with_context(|| format!("cannot delete {}", file.display()))?;
                }
                if a.grids != b.grids {
                    let [w, h] = a.file.size;
                    a.grids.save(&path.with_extension(""), w, h)?;
                }
                if a.traffic != b.traffic {
                    a.traffic.save(&path.with_extension(""))?;
                }
                Ok(())
            }
            _ => bail!("{}: the document changed type", path.display()),
        }
    }

    /// The files this content is made of.
    pub fn files(&self, path: &Path) -> Vec<PathBuf> {
        let mut out = vec![path.to_path_buf()];
        if let Self::Gamestate(g) = self {
            out = g.files.iter().map(|f| gamestate::path(path, &f.0)).collect();
        }
        if let Self::Scene(s) = self {
            out.extend(grid_files(path));
            out.extend(s.groups.iter().map(|g| group_path(path, &g.0)));
            out.extend(s.cutscenes.iter().map(|c| cutscene::file(path, &c.0)));
            out.extend(s.blocks.iter().map(|b| block_path(path, &b.0)));
        }
        out
    }
}
