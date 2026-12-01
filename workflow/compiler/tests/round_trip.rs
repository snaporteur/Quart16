//! Every source file, read and written back by `tinyengine-formats`, compiles to the same C.

use std::fmt::Debug;
use std::path::{Path, PathBuf};

use serde::Serialize;
use tinyengine_compiler::compile::compile_with;
use tinyengine_compiler::emit_c;
use tinyengine_compiler::source::Options;
use tinyengine_compiler::source::cutscene::{CUTSCENE_SUFFIX, Cutscene};
use tinyengine_compiler::source::logic::{GAMESTATE_SUFFIX, Gamestate};
use tinyengine_compiler::source::material::{MATERIAL_SUFFIX, Material};
use tinyengine_compiler::source::object::{OBJECT_SUFFIX, Object};
use tinyengine_compiler::source::profile::{Profile, ProfileKind};
use tinyengine_compiler::source::project::ProjectFile;
use tinyengine_compiler::source::scene::{GROUP_SUFFIX, GroupFile, SCENE_SUFFIX, SceneFile};
use tinyengine_compiler::source::terrain::TerrainGrids;
use tinyengine_compiler::source::ui::{Panel, UI_SUFFIX};
use tinyengine_compiler::source::write;

/// The games of the test assets.
fn games() -> [Options; 4] {
    [
        Options::default(),
        Options::of("test", &["test", "test_room"]),
        Options::of("bends", &["bends"]),
        Options::of("title", &["title", "city"]),
    ]
}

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

fn files(dir: &Path, out: &mut Vec<PathBuf>) {
    for e in std::fs::read_dir(dir).unwrap() {
        let p = e.unwrap().path();
        if p.is_dir() { files(&p, out) } else { out.push(p) }
    }
}

/// Writes back what `read` gives, then checks that no value changed and that a second time
/// changes nothing.
fn rewrite<T: Serialize + Debug>(path: &Path, read: impl Fn(&Path) -> anyhow::Result<T>) {
    let file = read(path).unwrap();
    write::save(path, &file).unwrap();
    assert_eq!(format!("{:?}", read(path).unwrap()), format!("{file:?}"), "{}", path.display());
    let text = std::fs::read_to_string(path).unwrap();
    assert_eq!(write::to_text(&read(path).unwrap()).unwrap(), text, "{}", path.display());
}

/// The scene file, and the grids next to it, deleted first so that they are really written.
fn rewrite_scene(path: &Path) {
    rewrite(path, SceneFile::read);
    let [w, h] = SceneFile::read(path).unwrap().size;
    let prefix = path.with_extension("");
    let grids = TerrainGrids::load(&prefix, w, h).unwrap();
    for kind in ["ground", "heights", "flags"] {
        let _ = std::fs::remove_file(path.with_extension(format!("{kind}.pgm")));
    }
    grids.save(&prefix, w, h).unwrap();
    assert_eq!(TerrainGrids::load(&prefix, w, h).unwrap(), grids);
}

/// `data.c` and `data.h` of each project.
fn outputs(assets: &Path) -> Vec<[String; 2]> {
    games()
        .iter()
        .map(|o| {
            let c = compile_with(assets, o).unwrap();
            [emit_c::emit_data_c(&c.game), emit_c::emit_data_h(&c.game).unwrap()]
        })
        .collect()
}

#[test]
fn rewritten_files_compile_to_the_same_c() {
    let assets = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../tests/assets");
    let tmp = tempfile::tempdir().unwrap();
    copy(&assets, tmp.path());
    let mut list = Vec::new();
    files(tmp.path(), &mut list);
    let mut kinds = [0; 9];
    for p in &list {
        let name = p.file_name().unwrap().to_str().unwrap();
        let ends = |s: &str| name.ends_with(s);
        let kind = if ends(SCENE_SUFFIX) {
            rewrite_scene(p);
            0
        } else if ends(GROUP_SUFFIX) {
            rewrite(p, GroupFile::read);
            1
        } else if ends(OBJECT_SUFFIX) {
            rewrite(p, Object::load);
            2
        } else if ends(CUTSCENE_SUFFIX) {
            rewrite(p, Cutscene::read);
            3
        } else if ends(GAMESTATE_SUFFIX) {
            rewrite(p, Gamestate::read);
            4
        } else if ends("project.json") {
            rewrite(p, ProjectFile::read);
            5
        } else if ends(MATERIAL_SUFFIX) {
            rewrite(p, Material::read);
            6
        } else if ProfileKind::ALL.iter().any(|k| ends(k.suffix())) {
            rewrite(p, Profile::read);
            7
        } else if ends(UI_SUFFIX) {
            rewrite(p, Panel::read);
            8
        } else {
            // classes.json is not written by any tool; the rest is not JSON.
            assert!(name == "classes.json" || !ends(".json"), "{name} is not covered");
            continue;
        };
        kinds[kind] += 1;
    }
    assert!(kinds.iter().all(|&n| n > 0), "{kinds:?}");
    let (before, after) = (outputs(&assets), outputs(tmp.path()));
    for (k, (b, a)) in before.iter().zip(&after).enumerate() {
        assert!(b == a, "game {k} compiles to something else");
    }
}
