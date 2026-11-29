//! What a file holds. A scene document is several files: the scene, its terrain grids and its
//! loadgroups.

use std::path::{Path, PathBuf};
use std::sync::Arc;
use std::sync::atomic::{AtomicU64, Ordering};

use anyhow::{Context, Result, bail};
use serde::Serialize;
use tinyengine_formats::logic::Gamestate;
use tinyengine_formats::object::Object;
use tinyengine_formats::project::ProjectFile;
use tinyengine_formats::scene::{GROUP_SUFFIX, GroupFile, SCENE_SUFFIX, SceneFile};
use tinyengine_formats::terrain::TerrainGrids;
use tinyengine_formats::write;

use super::Kind;

/// Sides of a texture, in texels: powers of two in this range (`docs/formats.md` §3).
const TEXTURE_SIDES: (u32, u32) = (8, 128);

#[derive(Debug, Clone)]
pub struct Scene {
    pub file: SceneFile,
    /// Shared between the snapshots of the history.
    pub grids: Arc<TerrainGrids>,
    /// The loadgroups by name, alphabetical.
    pub groups: Vec<(String, GroupFile)>,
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
    Gamestate(Gamestate),
    Texture(Image),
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

/// The grid files of a scene file, whether they exist or not.
pub fn grid_files(scene: &Path) -> [PathBuf; 3] {
    ["ground", "heights", "flags"].map(|k| scene.with_extension(format!("{k}.pgm")))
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
            Kind::Object => Self::Object(Object::load(path)?),
            Kind::Gamestate => Self::Gamestate(Gamestate::read(path)?),
            Kind::Texture => Self::Texture(Image::load(path)?),
            Kind::Scene => {
                let file = SceneFile::read(path)?;
                let [w, h] = file.size;
                let grids = TerrainGrids::load(&path.with_extension(""), w, h)
                    .with_context(|| format!("scene {}: terrain", path.display()))?;
                let groups = group_files(path)?
                    .into_iter()
                    .map(|(name, p)| Ok((name, GroupFile::read(&p)?)))
                    .collect::<Result<_>>()?;
                Self::Scene(Scene { file, grids: Arc::new(grids), groups })
            }
        })
    }

    /// Writes the parts that differ from `old`, which is on the disk.
    pub fn save(&self, old: &Content, path: &Path) -> Result<()> {
        match (self, old) {
            (Self::Project(a), Self::Project(b)) => save_json(path, a, Some(b)),
            (Self::Object(a), Self::Object(b)) => save_json(path, a, Some(b)),
            (Self::Gamestate(a), Self::Gamestate(b)) => save_json(path, a, Some(b)),
            (Self::Texture(a), _) => write::save_bytes(path, &a.png),
            (Self::Scene(a), Self::Scene(b)) => {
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
                if a.grids != b.grids {
                    let [w, h] = a.file.size;
                    a.grids.save(&path.with_extension(""), w, h)?;
                }
                Ok(())
            }
            _ => bail!("{}: the document changed type", path.display()),
        }
    }

    /// The files this content is made of.
    pub fn files(&self, path: &Path) -> Vec<PathBuf> {
        let mut out = vec![path.to_path_buf()];
        if let Self::Scene(s) = self {
            out.extend(grid_files(path));
            out.extend(s.groups.iter().map(|g| group_path(path, &g.0)));
        }
        out
    }
}
