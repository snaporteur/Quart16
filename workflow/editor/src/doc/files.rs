//! Operations on the files of a project: creating, duplicating, renaming and deleting assets.
//! They work on the disk and cannot be undone: nothing may be unsaved when they run.

use std::path::{Path, PathBuf};

use anyhow::{Context, Result, bail};
use serde_json::json;
use tinyengine_formats::cutscene::{CUTSCENE_SUFFIX, Cutscene};
use tinyengine_formats::file::{check_name, scan};
use tinyengine_formats::logic::{GAMESTATE_SUFFIX, Gamestate};
use tinyengine_formats::object::{OBJECT_SUFFIX, Object};
use tinyengine_formats::project::ProjectFile;
use tinyengine_formats::scene::{GroupFile, SCENE_SUFFIX, SceneFile};
use tinyengine_formats::terrain::TerrainGrids;
use tinyengine_formats::write;

use super::content::{Image, block_dir, block_files, grid_files, group_files};
use super::project::{Asset, AssetKind, Project};
use super::refs;

/// Height of the ground of a new scene: 4 m, which leaves room to dig.
const NEW_GROUND: u8 = 16;

/// Every file of the project that may name an asset, with what `visit` found in it. A file is
/// written back when `visit` changed it and `save` is set.
fn each_file(
    p: &Project,
    save: bool,
    mut visit: impl FnMut(&Path, AssetKind, &mut String),
) -> Result<()> {
    // Everything is read and changed before anything is written.
    let mut texts: Vec<(PathBuf, String)> = Vec::new();
    macro_rules! file {
        ($path:expr, $read:expr, $refs:expr) => {{
            let path: PathBuf = $path;
            let mut content = $read(&path)?;
            let before = write::to_text(&content)?;
            $refs(&mut content, &mut |k, s| visit(&path, k, s));
            let after = write::to_text(&content)?;
            if before != after {
                texts.push((path, after));
            }
        }};
    }
    let files = |folder: &str, suffix: &str| {
        let dir = p.dir.join(folder);
        if dir.is_dir() { scan(&dir, suffix) } else { Ok(Vec::new()) }
    };
    for (_, path) in files("scenes", SCENE_SUFFIX)? {
        for (_, g) in group_files(&path)? {
            file!(g, GroupFile::read, |c: &mut GroupFile, f| refs::entities(
                &mut c.entities,
                &p.classes,
                f
            ));
        }
        file!(path, SceneFile::read, |c, f| refs::scene(c, &p.classes, f));
    }
    for (_, path) in files("objects", OBJECT_SUFFIX)? {
        file!(path, Object::read, refs::object);
    }
    for (_, scene) in files("scenes", SCENE_SUFFIX)? {
        for (_, path) in block_files(&scene)? {
            file!(path, Object::read, refs::object);
        }
    }
    for (_, path) in files("cutscenes", CUTSCENE_SUFFIX)? {
        file!(path, Cutscene::read, refs::cutscene);
    }
    for (_, path) in files("gamestates", GAMESTATE_SUFFIX)? {
        file!(path, Gamestate::read, |c, f| refs::gamestate(c, &p.classes, f));
    }
    for e in std::fs::read_dir(&p.dir)? {
        let path = e?.path();
        let name = path.file_name().and_then(|f| f.to_str()).unwrap_or_default();
        if name == "project.json" || (name.ends_with(".project.json") && !name.starts_with('.')) {
            file!(path, ProjectFile::read, refs::project);
        }
    }
    if save {
        for (path, text) in texts {
            write::save_bytes(&path, text.as_bytes())?;
        }
    }
    Ok(())
}

/// The files that name an asset, relative to the assets folder.
pub fn users(p: &Project, asset: &Asset) -> Result<Vec<String>> {
    let mut out: Vec<String> = Vec::new();
    each_file(p, false, |path, kind, name| {
        let file = path.strip_prefix(&p.dir).unwrap_or(path).display().to_string();
        if kind == asset.kind && *name == asset.name && !out.contains(&file) {
            out.push(file);
        }
    })?;
    Ok(out)
}

/// A block of a scene has this name.
fn is_block(p: &Project, name: &str) -> Result<bool> {
    let scenes = p.assets.iter().filter(|a| a.kind == AssetKind::Scene);
    for s in scenes {
        if block_files(&p.file(s))?.iter().any(|b| b.0 == name) {
            return Ok(true);
        }
    }
    Ok(false)
}

/// Copies the blocks of a scene for the one it was renamed or copied to: their names start with
/// the scene's.
fn copy_blocks(p: &Project, from: &Asset, to: &Asset) -> Result<()> {
    let (old, new) = (p.file(from), p.file(to));
    let mut names = Vec::new();
    for (name, path) in block_files(&old)? {
        let rest = name.strip_prefix(&from.name).unwrap_or(&name).trim_start_matches('_');
        let copy = format!("{}_{rest}", to.name);
        std::fs::create_dir_all(block_dir(&new))?;
        let file = block_dir(&new).join(format!("{copy}{OBJECT_SUFFIX}"));
        std::fs::copy(&path, &file).with_context(|| format!("cannot copy {}", path.display()))?;
        names.push((name, copy));
    }
    if names.is_empty() {
        return Ok(());
    }
    let rename = |list: &mut Vec<tinyengine_formats::scene::Instance>| {
        for i in list {
            if let Some((_, n)) = names.iter().find(|n| n.0 == i.object) {
                i.object = n.clone();
            }
        }
    };
    let mut s = SceneFile::read(&new)?;
    rename(&mut s.entities);
    write::save(&new, &s)?;
    for (_, path) in group_files(&new)? {
        let mut g = GroupFile::read(&path)?;
        rename(&mut g.entities);
        write::save(&path, &g)?;
    }
    Ok(())
}

fn delete_blocks(scene: &Path) -> Result<()> {
    for (_, f) in block_files(scene)? {
        std::fs::remove_file(&f).with_context(|| format!("cannot delete {}", f.display()))?;
    }
    // Only when it is empty.
    let _ = std::fs::remove_dir(block_dir(scene));
    Ok(())
}

fn exists(p: &Project, asset: &Asset) -> Result<bool> {
    Ok(match asset.kind {
        AssetKind::Material => {
            ProjectFile::read(&p.materials)?.materials.is_some_and(|m| m.get(&asset.name).is_some())
        }
        AssetKind::Object => p.file(asset).exists() || is_block(p, &asset.name)?,
        _ => p.file(asset).exists(),
    })
}

/// Checks the name of a new asset.
fn check_new(p: &Project, asset: &Asset) -> Result<()> {
    check_name(&asset.name)?;
    if asset.kind == AssetKind::Material && asset.name == "none" {
        bail!("\"none\" is reserved");
    }
    if exists(p, asset)? {
        bail!("there is already a {} named {:?}", asset.kind.singular(), asset.name);
    }
    Ok(())
}

/// The files of an asset and where they go under another name.
fn moves(p: &Project, asset: &Asset, to: &Asset) -> Result<Vec<(PathBuf, PathBuf)>> {
    let (from, dest) = (p.file(asset), p.file(to));
    let mut out = Vec::new();
    if asset.kind == AssetKind::Scene {
        for (a, b) in grid_files(&from).into_iter().zip(grid_files(&dest)) {
            if a.exists() {
                out.push((a, b));
            }
        }
        for (_, path) in group_files(&from)? {
            let file = path.file_name().and_then(|f| f.to_str()).unwrap_or_default();
            let rest = file.strip_prefix(&asset.name).unwrap_or(file);
            out.push((path.clone(), path.with_file_name(format!("{}{rest}", to.name))));
        }
    }
    out.push((from, dest));
    if let Some((_, b)) = out.iter().find(|m| m.1.exists()) {
        bail!("{} already exists", b.display());
    }
    Ok(out)
}

/// Renames an asset and everything that names it.
pub fn rename(p: &Project, asset: &Asset, name: &str) -> Result<()> {
    let to = Asset { kind: asset.kind, name: name.to_string() };
    check_new(p, &to)?;
    let moves = match asset.kind {
        AssetKind::Material => Vec::new(),
        _ => moves(p, asset, &to)?,
    };
    each_file(p, true, |_, kind, n| {
        if kind == asset.kind && *n == asset.name {
            *n = name.to_string();
        }
    })?;
    if asset.kind == AssetKind::Material {
        let mut file = ProjectFile::read(&p.materials)?;
        for (n, _) in file.materials.iter_mut().flat_map(|m| &mut m.0) {
            if *n == asset.name {
                *n = name.to_string();
            }
        }
        write::save(&p.materials, &file)?;
    }
    for (a, b) in moves {
        std::fs::rename(&a, &b).with_context(|| format!("cannot rename {}", a.display()))?;
    }
    if asset.kind == AssetKind::Scene {
        copy_blocks(p, asset, &to)?;
        delete_blocks(&p.file(asset))?;
    }
    Ok(())
}

/// Copies an asset. A material is copied through its document instead.
pub fn duplicate(p: &Project, asset: &Asset, name: &str) -> Result<()> {
    let to = Asset { kind: asset.kind, name: name.to_string() };
    check_new(p, &to)?;
    for (a, b) in moves(p, asset, &to)? {
        std::fs::copy(&a, &b).with_context(|| format!("cannot copy {}", a.display()))?;
    }
    if asset.kind == AssetKind::Scene {
        copy_blocks(p, asset, &to)?;
    }
    Ok(())
}

/// Deletes the files of an asset. What names it is left as it is: the compiler reports it.
pub fn delete(p: &Project, asset: &Asset) -> Result<()> {
    if asset.kind == AssetKind::Material {
        bail!("a material is deleted through its document");
    }
    let path = p.file(asset);
    let mut files = vec![path.clone()];
    if asset.kind == AssetKind::Scene {
        files.extend(grid_files(&path).into_iter().filter(|f| f.exists()));
        files.extend(group_files(&path)?.into_iter().map(|g| g.1));
        delete_blocks(&path)?;
    }
    for f in files {
        std::fs::remove_file(&f).with_context(|| format!("cannot delete {}", f.display()))?;
    }
    Ok(())
}

/// Creates an asset with the least a valid one needs. `material` is used by what is drawn.
pub fn create(p: &Project, asset: &Asset, material: &str) -> Result<()> {
    check_new(p, asset)?;
    let path = p.file(asset);
    if let Some(dir) = path.parent() {
        std::fs::create_dir_all(dir)?;
    }
    match asset.kind {
        AssetKind::Scene => {
            let (w, h) = (32, 32);
            let file: SceneFile = serde_json::from_value(json!({
                "format": "tinyengine.scene", "version": 3, "size": [w, h],
                "terrain": { "materials": [material] },
                "spawns": { "start": { "pos": [w, h] } } }))?;
            let grids = TerrainGrids {
                ground: vec![0; w * h],
                corners: vec![[NEW_GROUND; 4]; w * h],
                flags: vec![0; w * h],
                walk: vec![0; w * h],
            };
            grids.save(&path.with_extension(""), w, h)?;
            write::save(&path, &file)
        }
        AssetKind::Object => {
            let file: Object = serde_json::from_value(json!({
                "format": "tinyengine.object", "version": 1,
                "volumes": [{ "role": "solid", "base": [[-1, -1], [1, -1], [1, 1], [-1, 1]],
                              "bottom": 0, "top": 2, "material": material }] }))?;
            write::save(&path, &file)
        }
        AssetKind::Gamestate => {
            let file: Gamestate = serde_json::from_value(json!({
                "format": "tinyengine.gamestate", "version": 1,
                "start": "start", "states": { "start": {} } }))?;
            write::save(&path, &file)
        }
        AssetKind::Material | AssetKind::Texture => {
            bail!("a {} is not created from nothing", asset.kind.singular())
        }
    }
}

/// Copies an image into the textures of the project. Returns its name.
pub fn import_texture(p: &Project, file: &Path) -> Result<Asset> {
    let image = Image::load(file)?;
    image.check_texture()?;
    let name = file.file_stem().and_then(|f| f.to_str()).unwrap_or_default().to_string();
    let asset = Asset { kind: AssetKind::Texture, name };
    check_new(p, &asset)?;
    let path = p.file(&asset);
    if let Some(dir) = path.parent() {
        std::fs::create_dir_all(dir)?;
    }
    write::save_bytes(&path, &image.png)?;
    Ok(asset)
}

#[cfg(test)]
mod tests {
    use tinyengine_compiler::compile::compile_project;
    use tinyengine_compiler::emit_c;

    use super::*;
    use crate::doc::tests::assets;

    fn asset(kind: AssetKind, name: &str) -> Asset {
        Asset { kind, name: name.into() }
    }

    /// The generated C, with every form of the name replaced: a rename may change nothing else.
    fn compiled(dir: &Path) -> String {
        let c = compile_project(dir, "test.project.json").unwrap();
        emit_c::emit_data_c(&c.game)
    }

    #[test]
    fn a_renamed_asset_is_renamed_everywhere() {
        // The new names sort like the old ones, so that the compiled data is the same.
        for (kind, old, new) in [
            (AssetKind::Object, "door", "doorway"),
            (AssetKind::Object, "player", "playerx"),
            (AssetKind::Object, "pedestrian", "pedestrianx"),
            (AssetKind::Scene, "test", "testx"),
            (AssetKind::Scene, "test_room", "test_roomx"),
            (AssetKind::Gamestate, "mission_01", "mission_01x"),
            (AssetKind::Gamestate, "story", "storyx"),
            (AssetKind::Texture, "road", "roadx"),
            (AssetKind::Material, "concrete", "concretex"),
            (AssetKind::Material, "lamp_light", "lamp_lightx"),
        ] {
            let (_t, dir) = assets();
            let p = Project::open(&dir.join("test.project.json")).unwrap();
            let (from, to) = (asset(kind, old), asset(kind, new));
            assert!(!users(&p, &from).unwrap().is_empty(), "{old} is used");
            rename(&p, &from, new).unwrap_or_else(|e| panic!("{old}: {e:#}"));
            assert!(users(&p, &from).unwrap().is_empty(), "{old} is still named");
            assert!(!users(&p, &to).unwrap().is_empty() && exists(&p, &to).unwrap());
            assert!(!exists(&p, &from).unwrap());
            let c = compile_project(&dir, "test.project.json");
            assert!(c.is_ok(), "{old}: {:#}", c.err().unwrap());
        }
    }

    #[test]
    fn renaming_a_material_does_not_change_the_compiled_data() {
        let (_t, dir) = assets();
        let before = compiled(&dir);
        let p = Project::open(&dir.join("test.project.json")).unwrap();
        rename(&p, &asset(AssetKind::Material, "concrete"), "concretex").unwrap();
        let after = compiled(&dir);
        assert!(after.replace("concretex", "concrete") == before);
    }

    #[test]
    fn bad_names_change_nothing() {
        let (_t, dir) = assets();
        let p = Project::open(&dir.join("project.json")).unwrap();
        let before = std::fs::read(dir.join("scenes/city.scene.json")).unwrap();
        let car = asset(AssetKind::Object, "building_a");
        for name in ["", "Upper", "a b", "../x", "building_b", "building_a"] {
            assert!(rename(&p, &car, name).is_err(), "{name:?}");
            assert!(duplicate(&p, &car, name).is_err(), "{name:?}");
        }
        assert!(rename(&p, &asset(AssetKind::Material, "grass"), "none").is_err());
        assert_eq!(std::fs::read(dir.join("scenes/city.scene.json")).unwrap(), before);
    }

    #[test]
    fn created_assets_are_valid_and_a_scene_is_copied_whole() {
        let (_t, dir) = assets();
        let p = Project::open(&dir.join("test.project.json")).unwrap();
        for (kind, name) in [
            (AssetKind::Scene, "fresh"),
            (AssetKind::Object, "fresh"),
            (AssetKind::Gamestate, "fresh"),
        ] {
            create(&p, &asset(kind, name), "grass").unwrap();
            assert!(create(&p, &asset(kind, name), "grass").is_err());
        }
        duplicate(&p, &asset(AssetKind::Scene, "test"), "copy").unwrap();
        for f in ["copy.mission_01.group.json", "copy.scene.flags.pgm", "copy.scene.json"] {
            assert!(dir.join("scenes").join(f).is_file(), "{f}");
        }
        let mut file = ProjectFile::read(&p.path).unwrap();
        file.scenes.as_mut().unwrap().extend(["fresh".into(), "copy".into()]);
        file.gamestates.as_mut().unwrap().push("fresh".into());
        write::save(&p.path, &file).unwrap();
        compile_project(&dir, "test.project.json").unwrap();
    }

    #[test]
    fn deleting_a_scene_deletes_its_grids_and_loadgroups() {
        let (_t, dir) = assets();
        let p = Project::open(&dir.join("project.json")).unwrap();
        let test = asset(AssetKind::Scene, "test");
        assert!(users(&p, &test).unwrap().contains(&"test.project.json".to_string()));
        delete(&p, &test).unwrap();
        let left: Vec<_> = std::fs::read_dir(dir.join("scenes"))
            .unwrap()
            .map(|e| e.unwrap().file_name().into_string().unwrap())
            .filter(|f| f.starts_with("test."))
            .collect();
        assert_eq!(left, [""; 0]);
        assert!(dir.join("scenes/test_room.scene.json").is_file());
    }

    #[test]
    fn imported_textures_are_checked() {
        let (_t, dir) = assets();
        let p = Project::open(&dir.join("project.json")).unwrap();
        let tmp = tempfile::tempdir().unwrap();
        for (name, w, ok) in [("good", 64, true), ("bad", 33, false), ("Big", 64, false)] {
            let file = tmp.path().join(format!("{name}.png"));
            image::RgbaImage::new(w, 32).save(&file).unwrap();
            assert_eq!(import_texture(&p, &file).is_ok(), ok, "{name}");
        }
        assert!(dir.join("textures/good.png").is_file());
    }
}
