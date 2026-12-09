//! Operations on the files of a project: creating, duplicating, renaming and deleting assets.
//! They work on the disk and cannot be undone: nothing may be unsaved when they run.

use std::path::{Path, PathBuf};

use anyhow::{Context, Result, bail};
use quart16_formats::cutscene::Cutscene;
use quart16_formats::file::check_name;
use quart16_formats::logic::Gamestate;
use quart16_formats::material::{Material, NO_MATERIAL};
use quart16_formats::object::{OBJECT_SUFFIX, Object};
use quart16_formats::profile::{Profile, ProfileKind};
use quart16_formats::project::ProjectFile;
use quart16_formats::scene::{GroupFile, SceneFile};
use quart16_formats::terrain::TerrainGrids;
use quart16_formats::tree::{FOLDER_FILE, FONTS, FolderFile, assets_of, blocks_dir};
use quart16_formats::ui::{Panel, PanelType};
use quart16_formats::write;
use serde_json::json;

use super::content::{Image, block_dir, block_files, grid_files, group_files};
use super::project::{Asset, AssetKind, Project};
use super::refs;

/// Height of the ground of a new scene: 4 m, which leaves room to dig.
const NEW_GROUND: u8 = 16;

/// Colour of a new material.
const NEW_COLOR: &str = "#808080";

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
    for (_, path) in p.files(AssetKind::Scene) {
        for (_, g) in group_files(&path)? {
            file!(g, GroupFile::read, |c: &mut GroupFile, f| refs::entities(
                &mut c.entities,
                &p.classes,
                f
            ));
        }
        for (_, block) in block_files(&path)? {
            file!(block, Object::read, refs::object);
        }
        file!(path, SceneFile::read, |c, f| refs::scene(c, &p.classes, f));
    }
    for (_, path) in p.files(AssetKind::Object) {
        file!(path, Object::read, refs::object);
    }
    for (_, path) in p.files(AssetKind::Cutscene) {
        file!(path, Cutscene::read, refs::cutscene);
    }
    for (_, path) in p.files(AssetKind::Gamestate) {
        file!(path, Gamestate::read, |c, f| refs::gamestate(c, &p.classes, f));
    }
    for (_, path) in p.files(AssetKind::Panel) {
        file!(path, Panel::read, |c, f| refs::panel(c, &p.classes, f));
    }
    for (_, path) in p.files(AssetKind::Material) {
        file!(path, Material::read, refs::material_file);
    }
    for kind in ProfileKind::ALL {
        for (_, path) in p.files(AssetKind::Profile(kind)) {
            file!(path, Profile::read, refs::profile);
        }
    }
    file!(p.path.clone(), ProjectFile::read, |c, f| refs::project(c, &p.classes, f));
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
    let (old, new) = (p.file(from), beside(p, from, to));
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
    let rename = |list: &mut Vec<quart16_formats::scene::Instance>| {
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
        AssetKind::Text => {
            ProjectFile::read(&p.path)?.texts.is_some_and(|t| t.get(&asset.name).is_some())
        }
        AssetKind::Button => button(p, &asset.name)?.1.is_some(),
        AssetKind::Object => p.file(asset).exists() || is_block(p, &asset.name)?,
        _ => p.file(asset).exists(),
    })
}

/// The panel of `<panel>/<button>`, and the place of the button in it.
fn button(p: &Project, name: &str) -> Result<(PathBuf, Option<usize>)> {
    let (panel, id) = name.split_once('/').context("a button is in a panel")?;
    let path = p.file(&Asset { kind: AssetKind::Panel, name: panel.into() });
    let file = Panel::read(&path)?;
    Ok((path, file.widgets.iter().position(|w| w.id.as_deref() == Some(id))))
}

/// Checks the name of a new asset.
fn check_new(p: &Project, asset: &Asset) -> Result<()> {
    check_name(match asset.kind {
        AssetKind::Button => asset.name.split_once('/').map_or("", |n| n.1),
        _ => &asset.name,
    })?;
    if asset.kind == AssetKind::Material && asset.name == NO_MATERIAL {
        bail!("\"none\" is reserved");
    }
    if exists(p, asset)? {
        bail!("there is already a {} named {:?}", asset.kind.singular(), asset.name);
    }
    Ok(())
}

/// The file an asset has under another name, in the same folder.
fn beside(p: &Project, asset: &Asset, to: &Asset) -> PathBuf {
    let suffix = asset.kind.place().map_or("", |k| k.1);
    p.file(asset).with_file_name(format!("{}{suffix}", to.name))
}

/// The files of an asset and where they go under another name.
fn moves(p: &Project, asset: &Asset, to: &Asset) -> Result<Vec<(PathBuf, PathBuf)>> {
    let (from, dest) = (p.file(asset), beside(p, asset, to));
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
    // A button stays in its panel.
    let panel = asset.name.split_once('/').filter(|_| asset.kind == AssetKind::Button);
    let name = &panel.map_or(name.to_string(), |(p, _)| format!("{p}/{name}"));
    let to = Asset { kind: asset.kind, name: name.clone() };
    check_new(p, &to)?;
    let moves = match asset.kind {
        AssetKind::Text | AssetKind::Button => Vec::new(),
        _ => moves(p, asset, &to)?,
    };
    each_file(p, true, |_, kind, n| {
        if kind == asset.kind && *n == asset.name {
            *n = name.to_string();
        }
    })?;
    if asset.kind == AssetKind::Button
        && let (path, Some(i)) = button(p, &asset.name)?
    {
        let mut file = Panel::read(&path)?;
        file.widgets[i].id = name.split_once('/').map(|n| n.1.to_string());
        write::save(&path, &file)?;
    }
    if asset.kind == AssetKind::Text {
        if p.classes.texts.contains(&asset.name) {
            bail!("the game's code uses the text {:?}", asset.name);
        }
        let mut file = ProjectFile::read(&p.path)?;
        for (n, _) in file.texts.iter_mut().flat_map(|t| &mut t.0) {
            if *n == asset.name {
                *n = name.to_string();
            }
        }
        write::save(&p.path, &file)?;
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

/// Copies an asset.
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
    if asset.kind == AssetKind::Text {
        bail!("a text is deleted through its document");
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
                "format": "quart16.scene", "version": 5, "size": [w, h],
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
                "format": "quart16.object", "version": 1,
                "volumes": [{ "role": "solid", "base": [[-1, -1], [1, -1], [1, 1], [-1, 1]],
                              "bottom": 0, "top": 2, "material": material }] }))?;
            write::save(&path, &file)
        }
        AssetKind::Gamestate => {
            let file: Gamestate = serde_json::from_value(json!({
                "format": "quart16.gamestate", "version": 1,
                "start": "start", "states": { "start": {} } }))?;
            write::save(&path, &file)
        }
        AssetKind::Material => write::save(&path, &Material::flat(NEW_COLOR)),
        AssetKind::Profile(kind) => write::save(&path, &Profile::new(kind)),
        AssetKind::Panel => write::save(&path, &Panel::new(PanelType::Menu)),
        AssetKind::Texture
        | AssetKind::Image
        | AssetKind::Cutscene
        | AssetKind::Button
        | AssetKind::Text => {
            bail!("a {} is not created from nothing", asset.kind.singular())
        }
    }
}

/// Creates a panel without a widget.
pub fn create_panel(p: &Project, asset: &Asset, kind: PanelType) -> Result<()> {
    create(p, asset, "")?;
    write::save(&p.file(asset), &Panel::new(kind))
}

/// Copies an image into the textures of the project, or into the images of its panels. Returns
/// its name.
pub fn import_image(p: &Project, file: &Path, kind: AssetKind) -> Result<Asset> {
    let image = Image::load(file)?;
    match kind {
        AssetKind::Image => image.check_ui()?,
        _ => image.check_texture()?,
    }
    let name = file.file_stem().and_then(|f| f.to_str()).unwrap_or_default();
    let name = name.trim_end_matches(".image").to_string();
    let asset = Asset { kind, name };
    check_new(p, &asset)?;
    let path = p.file(&asset);
    if let Some(dir) = path.parent() {
        std::fs::create_dir_all(dir)?;
    }
    write::save_bytes(&path, &image.png)?;
    Ok(asset)
}

/// Copies a glyph sheet into the fonts of the project. Returns its name.
pub fn import_font(p: &Project, file: &Path) -> Result<String> {
    let image = Image::load(file)?;
    let name = file.file_stem().and_then(|f| f.to_str()).unwrap_or_default().to_string();
    check_name(&name)?;
    let dir = p.dir.join(FONTS);
    let path = dir.join(format!("{name}.png"));
    if path.exists() {
        bail!("there is already a font named {name:?}");
    }
    std::fs::create_dir_all(dir)?;
    write::save_bytes(&path, &image.png)?;
    Ok(name)
}

/// What a new project starts with, taken from the demo: the C code is the same.
const CLASSES: &str = include_str!("../../../../tests/assets/classes.json");
const FONT: &[u8] = include_bytes!("../../../../tests/assets/fonts/default.png");
/// The health and the weapon on screen, with the texts it names.
const HUD: &str = include_str!("../../../../tests/assets/ui/hud.ui.json");
const TEMPLATE: &str = include_str!("../../../../tests/assets/project.json");

/// Makes a project in an empty folder: a flat scene, a player, and what the C code needs.
/// Hidden entries do not count (`.git`, `.gitignore`, `.DS_Store`): a game is often a git
/// repository of its own, made before its project, and the project writes no hidden file.
/// Returns its file.
pub fn new_project(dir: &Path) -> Result<PathBuf> {
    if assets_of(&dir.join("x")).is_some() {
        bail!("{} is in the folder of another project", dir.display());
    }
    std::fs::create_dir_all(dir).with_context(|| format!("cannot create {}", dir.display()))?;
    for e in std::fs::read_dir(dir)? {
        let name = e?.file_name();
        if !name.to_string_lossy().starts_with('.') {
            bail!("{} is not empty ({})", dir.display(), name.to_string_lossy());
        }
    }
    let mut file: ProjectFile = serde_json::from_str(TEMPLATE)?;
    let game: serde_json::Value = serde_json::from_str(CLASSES)?;
    let needed = |name: &str| game["texts"].as_array().is_some_and(|t| t.iter().any(|n| n == name));
    if let Some(t) = &mut file.texts {
        t.0.retain(|t| needed(&t.0) || HUD.contains(&format!("{{text:{}}}", t.0)));
    }
    // The game is named after its folder (projects/<name>), when that is a valid name.
    file.name = dir
        .file_name()
        .and_then(|n| n.to_str())
        .filter(|n| {
            (1..=16).contains(&n.len())
                && n.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'_' || b == b'-')
        })
        .map(str::to_owned);
    file.start = "main".into();
    file.scenes = None;
    file.gamestates.clear();
    file.objects.0.retain(|o| o.0 == "player");
    write::save_bytes(&dir.join("classes.json"), CLASSES.as_bytes())?;
    std::fs::create_dir_all(dir.join(FONTS))?;
    write::save_bytes(&dir.join(FONTS).join("default.png"), FONT)?;
    let path = dir.join("project.json");
    write::save(&path, &file)?;
    let mut p = Project::open(&path)?;
    for name in
        ["scenes", "objects", "materials", "textures", "gamestates", "cutscenes", "profiles", "ui"]
    {
        create_folder(&p, &p.dir.clone(), name)?;
        p.rescan()?;
    }
    set_color(&p, &p.dir.join(FONTS), None)?;
    write::save_bytes(&p.dir.join("ui").join("hud.ui.json"), HUD.as_bytes())?;
    let (h, t) = (0.25, 1.8);
    let player: Object = serde_json::from_value(json!({
        "format": "quart16.object", "version": 1,
        "volumes": [{ "role": "solid", "base": [[-h, -h], [h, -h], [h, h], [-h, h]],
                      "bottom": 0, "top": t, "material": "player" }] }))?;
    let asset = |kind, name: &str| Asset { kind, name: name.into() };
    for (name, color) in [("ground", "#5b8c3a"), ("player", "#cc261f")] {
        write::save(&p.file(&asset(AssetKind::Material, name)), &Material::flat(color))?;
    }
    write::save(&p.file(&asset(AssetKind::Object, "player")), &player)?;
    create(&p, &asset(AssetKind::Scene, "main"), "ground")?;
    Ok(path)
}

/// An asset or a folder, to move.
#[derive(Debug, Clone, PartialEq)]
pub enum Item {
    Asset(Asset),
    Folder(PathBuf),
}

/// The folder `name` of another one, with its settings. Its id is new in the project.
pub fn create_folder(p: &Project, parent: &Path, name: &str) -> Result<PathBuf> {
    check_name(name)?;
    let path = parent.join(name);
    if path.exists() {
        bail!("{} already exists", path.display());
    }
    std::fs::create_dir_all(&path).with_context(|| format!("cannot create {}", path.display()))?;
    save_folder(&path, &FolderFile::new(new_id(p, name)))?;
    Ok(path)
}

/// An id no folder has, made from a name.
fn new_id(p: &Project, name: &str) -> String {
    let taken = |id: &str| p.folders.iter().any(|f| f.file.as_ref().is_some_and(|x| x.id == id));
    let mut names = std::iter::once(name.to_string()).chain((2..).map(|k| format!("{name}_{k}")));
    names.find(|id| !taken(id)).unwrap_or_default()
}

fn save_folder(path: &Path, file: &FolderFile) -> Result<()> {
    write::save(&path.join(FOLDER_FILE), file)
}

/// The folders that are a place of the format: they keep their name and their place.
fn is_fixed(p: &Project, path: &Path) -> bool {
    path == p.dir.join(FONTS) || blocks_dir(&p.dir).starts_with(path)
}

/// Changes the colour of a folder. One without settings gets them.
pub fn set_color(p: &Project, path: &Path, color: Option<String>) -> Result<()> {
    let known = p.folders.iter().find(|f| f.path == path).and_then(|f| f.file.clone());
    let name = path.file_name().and_then(|f| f.to_str()).unwrap_or_default();
    let name = if check_name(name).is_ok() { name } else { "folder" };
    let mut file = known.unwrap_or_else(|| FolderFile::new(new_id(p, name)));
    file.color = color;
    save_folder(path, &file)
}

/// Renames or moves a folder with all it holds. Its assets keep their names: nothing that names
/// them changes.
fn move_folder(p: &Project, from: &Path, to: &Path) -> Result<()> {
    if is_fixed(p, from) {
        bail!("{} stays where it is: the format needs it there", from.display());
    }
    if to.starts_with(from) {
        bail!("a folder cannot go into itself");
    }
    if to.exists() {
        bail!("{} already exists", to.display());
    }
    std::fs::rename(from, to).with_context(|| format!("cannot move {}", from.display()))
}

pub fn rename_folder(p: &Project, path: &Path, name: &str) -> Result<()> {
    check_name(name)?;
    move_folder(p, path, &path.with_file_name(name))
}

/// Moves an asset or a folder into a folder. Returns what moved, and where.
pub fn move_into(p: &Project, item: &Item, folder: &Path) -> Result<Vec<(PathBuf, PathBuf)>> {
    if folder.starts_with(p.dir.join(FONTS)) {
        bail!("the folder \"fonts\" only holds the glyph sheets");
    }
    if folder.starts_with(blocks_dir(&p.dir)) {
        bail!("this folder only holds the blocks of the maps");
    }
    match item {
        Item::Folder(path) => {
            let to = folder.join(path.file_name().context("a folder has a name")?);
            if to == *path {
                return Ok(Vec::new());
            }
            move_folder(p, path, &to)?;
            Ok(vec![(path.clone(), to)])
        }
        Item::Asset(asset) => {
            let from = p.file(asset);
            if from.parent() == Some(folder) {
                return Ok(Vec::new());
            }
            let mut files = vec![from.clone()];
            if asset.kind == AssetKind::Scene {
                files.extend(grid_files(&from).into_iter().filter(|f| f.exists()));
                files.extend(group_files(&from)?.into_iter().map(|g| g.1));
            }
            let to = |f: &Path| folder.join(f.file_name().unwrap_or_default());
            let moves: Vec<_> = files.into_iter().map(|f| (f.clone(), to(&f))).collect();
            if let Some((_, b)) = moves.iter().find(|m| m.1.exists()) {
                bail!("{} already exists", b.display());
            }
            for (k, (a, b)) in moves.iter().enumerate() {
                if let Err(e) = std::fs::rename(a, b) {
                    // All or nothing: the parts of a scene stay together.
                    for (a, b) in &moves[..k] {
                        let _ = std::fs::rename(b, a);
                    }
                    return Err(e).with_context(|| format!("cannot move {}", a.display()));
                }
            }
            Ok(moves)
        }
    }
}

/// Deletes a folder that holds nothing but its settings.
pub fn delete_folder(p: &Project, path: &Path) -> Result<()> {
    if is_fixed(p, path) {
        bail!("the format needs this folder");
    }
    for e in std::fs::read_dir(path)? {
        let name = e?.file_name();
        if name != FOLDER_FILE && name != ".DS_Store" {
            bail!("the folder is not empty ({})", name.to_string_lossy());
        }
    }
    for f in [FOLDER_FILE, ".DS_Store"] {
        let f = path.join(f);
        if f.exists() {
            std::fs::remove_file(&f)?;
        }
    }
    std::fs::remove_dir(path).with_context(|| format!("cannot delete {}", path.display()))
}

#[cfg(test)]
mod tests {
    use quart16_compiler::compile::compile_with;
    use quart16_compiler::emit_c;

    use super::*;
    use crate::doc::tests::{assets, small};

    fn asset(kind: AssetKind, name: &str) -> Asset {
        Asset { kind, name: name.into() }
    }

    /// The generated C, with every form of the name replaced: a rename may change nothing else.
    fn compiled(dir: &Path) -> String {
        let c = compile_with(dir, &small()).unwrap();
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
            (AssetKind::Cutscene, "intro", "introx"),
            (AssetKind::Text, "obj_goal", "obj_goalx"),
            (AssetKind::Material, "concrete", "concretex"),
            (AssetKind::Material, "lamp_light", "lamp_lightx"),
            (AssetKind::Profile(ProfileKind::Vehicle), "sedan", "sedanx"),
            (AssetKind::Profile(ProfileKind::Actor), "walker", "walkerx"),
            (AssetKind::Profile(ProfileKind::Weapon), "rifle", "riflex"),
            (AssetKind::Text, "weapon_rifle", "weapon_riflex"),
            (AssetKind::Object, "rifle", "riflex"),
            (AssetKind::Panel, "title", "titlex"),
            (AssetKind::Button, "title/play", "playx"),
            (AssetKind::Text, "hud_health", "hud_healthx"),
            (AssetKind::Object, "car", "carx"),
        ] {
            let (_t, dir) = assets();
            let p = Project::open(&dir.join("project.json")).unwrap();
            let (from, to) = (asset(kind, old), asset(kind, new));
            assert!(!users(&p, &from).unwrap().is_empty(), "{old} is used");
            rename(&p, &from, new).unwrap_or_else(|e| panic!("{old}: {e:#}"));
            let to = match kind {
                AssetKind::Button => asset(kind, "title/playx"),
                _ => to,
            };
            let p = Project::open(&dir.join("project.json")).unwrap();
            assert!(users(&p, &from).unwrap().is_empty(), "{old} is still named");
            assert!(!users(&p, &to).unwrap().is_empty() && exists(&p, &to).unwrap());
            assert!(!exists(&p, &from).unwrap());
            let mut o = small();
            if kind == AssetKind::Scene {
                for s in
                    o.scenes.iter_mut().flatten().chain(o.start.iter_mut().map(|s| &mut s.scene))
                {
                    if s == old {
                        *s = new.into();
                    }
                }
            }
            let c = compile_with(&dir, &o);
            assert!(c.is_ok(), "{old}: {:#}", c.err().unwrap());
        }
    }

    #[test]
    fn renaming_a_material_does_not_change_the_compiled_data() {
        let (_t, dir) = assets();
        let before = compiled(&dir);
        let p = Project::open(&dir.join("project.json")).unwrap();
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
        let p = Project::open(&dir.join("project.json")).unwrap();
        for (kind, name) in [
            (AssetKind::Scene, "fresh"),
            (AssetKind::Object, "fresh"),
            (AssetKind::Gamestate, "fresh"),
            (AssetKind::Material, "fresh"),
            (AssetKind::Panel, "fresh"),
            (AssetKind::Profile(ProfileKind::Vehicle), "fresh"),
            (AssetKind::Profile(ProfileKind::Actor), "fresh"),
            (AssetKind::Profile(ProfileKind::Weapon), "fresh"),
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
        file.gamestates.push("fresh".into());
        write::save(&p.path, &file).unwrap();
        compile_with(&dir, &small()).unwrap();
    }

    #[test]
    fn deleting_a_scene_deletes_its_grids_and_loadgroups() {
        let (_t, dir) = assets();
        let p = Project::open(&dir.join("project.json")).unwrap();
        let test = asset(AssetKind::Scene, "test");
        assert!(users(&p, &test).unwrap().contains(&"cutscenes/talk.cutscene.json".to_string()));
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
            assert_eq!(import_image(&p, &file, AssetKind::Texture).is_ok(), ok, "{name}");
        }
        assert!(dir.join("textures/good.png").is_file());
        for (name, w, ok) in [("logo", 33, true), ("wide", 321, false)] {
            let file = tmp.path().join(format!("{name}.png"));
            image::RgbaImage::new(w, 30).save(&file).unwrap();
            assert_eq!(import_image(&p, &file, AssetKind::Image).is_ok(), ok, "{name}");
        }
        assert!(dir.join("ui/logo.image.png").is_file());
    }
}
