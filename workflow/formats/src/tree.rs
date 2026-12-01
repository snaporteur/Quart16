//! The files of an assets folder, wherever they are in it (`docs/formats.md` §2): the suffix of
//! a file says what it is and its name is unique among the files of its type.

use std::path::{Path, PathBuf};

use anyhow::{Context, Result, bail};
use serde::{Deserialize, Serialize};

use super::file::{check_header, check_name, read_json};
use super::object::MAP_BLOCKS;

/// File name suffix of a texture. Those of [`FONTS`] are glyph sheets.
pub const TEXTURE_SUFFIX: &str = ".png";

/// File name suffix of an image of the panels, which is no texture.
pub const IMAGE_SUFFIX: &str = ".image.png";

/// Folder of the assets folder that holds the glyph sheets.
pub const FONTS: &str = "fonts";

/// The file that holds the settings of a folder, for the editor.
pub const FOLDER_FILE: &str = "folder.json";
pub const FOLDER_FORMAT: &str = "tinyengine.folder";

/// The settings of a folder. The compiler does not read them.
#[derive(Debug, Clone, PartialEq, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct FolderFile {
    pub format: String,
    pub version: u32,
    /// Unique in the project; it stays when the folder is renamed or moved.
    pub id: String,
    /// Its colour in the content browser, `#rrggbb`.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub color: Option<String>,
}

impl FolderFile {
    pub fn new(id: String) -> Self {
        Self { format: FOLDER_FORMAT.into(), version: 1, id, color: None }
    }

    pub fn read(path: &Path) -> Result<Self> {
        let f: Self = read_json(path)?;
        check_header(&f.format, f.version, FOLDER_FORMAT)
            .with_context(|| format!("invalid folder {}", path.display()))?;
        check_name(&f.id).with_context(|| format!("id of the folder {}", path.display()))?;
        Ok(f)
    }
}

/// The folder where the blocks drawn in the scenes are, one subfolder per scene.
pub fn blocks_dir(assets: &Path) -> PathBuf {
    assets.join("objects").join(MAP_BLOCKS)
}

/// Every folder of the assets folder, without it, the parents first. The hidden ones and those
/// of the map blocks are left out.
pub fn folders(assets: &Path) -> Result<Vec<PathBuf>> {
    let blocks = blocks_dir(assets);
    let mut out = Vec::new();
    let mut todo = vec![assets.to_path_buf()];
    while let Some(dir) = todo.pop() {
        let rd =
            std::fs::read_dir(&dir).with_context(|| format!("cannot read {}", dir.display()))?;
        for e in rd {
            let e = e?;
            let p = e.path();
            // A link to a folder could lead back here.
            let real = e.file_type()?.is_dir();
            if real && p != blocks && !e.file_name().to_string_lossy().starts_with('.') {
                out.push(p.clone());
                todo.push(p);
            }
        }
    }
    out.sort();
    Ok(out)
}

/// The files with the suffix `suffix` (e.g. `.object.json`) in the assets folder, as
/// `(name, path)` sorted by name: the compiler assigns indices in this order. The map blocks
/// are left out, like the glyph sheets among the textures.
pub fn scan_all(assets: &Path, suffix: &str) -> Result<Vec<(String, PathBuf)>> {
    let out = list(assets, suffix)?;
    for (name, path) in &out {
        check_name(name).with_context(|| format!("file {}", path.display()))?;
    }
    if let Some(w) = out.windows(2).find(|w| w[0].0 == w[1].0) {
        bail!("two files are named {:?}: {} and {}", w[0].0, w[0].1.display(), w[1].1.display());
    }
    Ok(out)
}

/// Same as [`scan_all`], without any check.
fn list(assets: &Path, suffix: &str) -> Result<Vec<(String, PathBuf)>> {
    let fonts = assets.join(FONTS);
    let mut dirs = folders(assets)?;
    dirs.push(assets.to_path_buf());
    if suffix == TEXTURE_SUFFIX {
        dirs.retain(|d| !d.starts_with(&fonts));
    }
    let mut out = Vec::new();
    for dir in dirs {
        for e in
            std::fs::read_dir(&dir).with_context(|| format!("cannot read {}", dir.display()))?
        {
            let p = e?.path();
            let Some(file) = p.file_name().and_then(|f| f.to_str()) else { continue };
            if let Some(name) = file.strip_suffix(suffix)
                && !name.is_empty()
                && !name.starts_with('.')
                && (suffix != TEXTURE_SUFFIX || !file.ends_with(IMAGE_SUFFIX))
                && p.is_file()
            {
                out.push((name.to_string(), p));
            }
        }
    }
    out.sort();
    Ok(out)
}

/// The file `<name><suffix>` of the assets folder, when there is one.
pub fn find(assets: &Path, name: &str, suffix: &str) -> Option<PathBuf> {
    list(assets, suffix).ok()?.into_iter().find(|f| f.0 == name).map(|f| f.1)
}

/// The assets folder a file is in: the nearest one above it that holds a project file.
pub fn assets_of(file: &Path) -> Option<PathBuf> {
    file.ancestors().skip(1).find(|d| d.join("project.json").is_file()).map(Path::to_path_buf)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn files_are_found_in_any_folder() {
        let t = tempfile::tempdir().unwrap();
        let file = |p: &str| {
            let p = t.path().join(p);
            std::fs::create_dir_all(p.parent().unwrap()).unwrap();
            std::fs::write(p, "").unwrap();
        };
        for p in [
            "project.json",
            "b.object.json",
            "city/shops/a.object.json",
            "city/t.png",
            "ui/logo.image.png",
            "fonts/f.png",
            "fonts/sub/g.png",
            ".git/c.object.json",
            "objects/maps/city/city_block_001.object.json",
        ] {
            file(p);
        }
        let names = |s| scan_all(t.path(), s).unwrap().into_iter().map(|f| f.0).collect::<Vec<_>>();
        assert_eq!(names(".object.json"), ["a", "b"]);
        assert_eq!(names(".png"), ["t"]);
        assert_eq!(names(IMAGE_SUFFIX), ["logo"]);
        assert_eq!(
            find(t.path(), "a", ".object.json"),
            Some(t.path().join("city/shops/a.object.json"))
        );
        assert_eq!(assets_of(&t.path().join("city/shops/x")), Some(t.path().to_path_buf()));
        file("other/a.object.json");
        let e = scan_all(t.path(), ".object.json").unwrap_err().to_string();
        assert!(e.contains("two files are named \"a\"") && e.contains("other"), "{e}");
    }

    #[test]
    fn folders_have_settings() {
        let t = tempfile::tempdir().unwrap();
        let path = t.path().join(FOLDER_FILE);
        let f = FolderFile { color: Some("#5b8c3a".into()), ..FolderFile::new("shops".into()) };
        crate::write::save(&path, &f).unwrap();
        assert_eq!(FolderFile::read(&path).unwrap(), f);
        std::fs::write(&path, r#"{"format":"tinyengine.folder","version":2,"id":"a"}"#).unwrap();
        assert!(FolderFile::read(&path).is_err());
    }
}
