//! The source files of a project: reading and checking them (`docs/formats.md`).
//!
//! [`Sources::load`] reads a project file and everything it compiles: its scenes with their
//! terrain grids, the objects and the cutscenes. Each file is checked on its own here (JSON
//! keys, `format` and `version`, names, ranges). The references between files (objects,
//! materials, textures, texts, spawns) are checked when the compiler turns the sources
//! into the IR, which also reads the images (textures and font).
//!
//! Nothing here depends on the compile passes or on the generated C. The editor reads single
//! files with the types as written ([`scene::SceneFile`], [`scene::GroupFile`],
//! [`project::ProjectFile`], [`object::Object`], [`cutscene::Cutscene`], [`logic::Gamestate`])
//! and writes them back with [`mod@write`]; the compiler uses [`Sources`].
//!
//! One file per format: [`project`], [`scene`] (with the [`terrain`] grids stored as [`pgm`]
//! images and its [`traffic`]), [`object`] (with its [`volume`]s and [`character`]) and [`cutscene`]; [`mod@file`]
//! holds the rules they share.

/// Cells per chunk side (`E_CHUNK_CELLS`).
pub const CHUNK_CELLS: usize = 16;
/// Far plane and full-fog depth (`E_DRAW_DISTANCE`): the last LOD distance may not exceed it.
pub const DRAW_DISTANCE_M: f64 = 26.0;
/// `E_PART_ROOT`: the parent index of a character part that follows no other.
pub const PART_ROOT: u8 = 255;

pub mod character;
pub mod cutscene;
pub mod file;
pub mod logic;
pub mod object;
pub mod pgm;
pub mod project;
pub mod scene;
pub mod terrain;
pub mod traffic;
pub mod volume;
pub mod write;

use std::path::{Path, PathBuf};

use anyhow::{Context, Result, bail};

use self::cutscene::Cutscene;
use self::logic::{Classes, Gamestate};
use self::object::{MAP_BLOCKS, OBJECT_SUFFIX, Object};
use self::project::Project;
use self::scene::{SCENE_SUFFIX, Scene};

/// Most scenes of one project.
pub const MAX_SCENES: usize = 255;

/// A scene file.
#[derive(Debug, Clone)]
pub struct SceneSource {
    /// File name without `.scene.json`.
    pub name: String,
    pub scene: Scene,
}

/// An object file.
#[derive(Debug, Clone)]
pub struct ObjectSource {
    /// File name without `.object.json`.
    pub name: String,
    pub path: PathBuf,
    pub object: Object,
}

/// A cutscene file of one of the compiled scenes.
#[derive(Debug, Clone)]
pub struct CutsceneSource {
    /// File name without `.cutscene.json`.
    pub name: String,
    pub path: PathBuf,
    /// Index into [`Sources::scenes`] of the scene it plays in.
    pub scene: usize,
    pub cutscene: Cutscene,
}

/// Every source file of a project.
#[derive(Debug, Clone)]
pub struct Sources {
    /// The assets directory: the project file, `scenes/`, `objects/`, `textures/`…
    pub assets_dir: PathBuf,
    pub project: Project,
    /// The scenes to compile (the project's `scenes` list, else every file of `scenes/`), in
    /// alphabetical order: the scene index order.
    pub scenes: Vec<SceneSource>,
    /// Index of the start scene in `scenes`.
    pub start: usize,
    /// Every file of `objects/` and of `objects/maps/<scene>/` for each of `scenes`, in alphabetical order: the prefab index order.
    pub objects: Vec<ObjectSource>,
    /// The cutscenes of the compiled scenes, in alphabetical order.
    pub cutscenes: Vec<CutsceneSource>,
    /// The engine's entity classes with the project's (`classes.json`).
    pub classes: Classes,
    /// The gamestates the project starts and the ones they run, by name, in the order found.
    pub gamestates: Vec<(String, Gamestate)>,
}

impl Sources {
    /// Loads and checks the project file `project_name` of `assets_dir` and the files it
    /// compiles. The first invalid file is the error.
    pub fn load(assets_dir: &Path, project_name: &str) -> Result<Self> {
        let project = Project::load(&assets_dir.join(project_name))?;
        let (mut scenes, start) = load_scenes(&assets_dir.join("scenes"), &project)?;
        let objects = load_objects(&assets_dir.join("objects"), &scenes)?;
        let cutscenes = cutscene::load_all(assets_dir, &scenes)?;
        assign_entities(&mut scenes);
        let classes = Classes::load(assets_dir)?;
        let gamestates = logic::load_gamestates(assets_dir, &project.gamestates)?;
        Ok(Self {
            assets_dir: assets_dir.to_path_buf(),
            project,
            scenes,
            start,
            objects,
            cutscenes,
            classes,
            gamestates,
        })
    }
}

/// Numbers the entities that have a state: the player is 0, then scene after scene, in each
/// one the entities outside of the loadgroups and then each loadgroup's.
pub fn assign_entities(scenes: &mut [SceneSource]) {
    let mut next = 1u16;
    for s in scenes {
        let groups = std::iter::once(None).chain((0..s.scene.groups.len()).map(Some));
        for group in groups.collect::<Vec<_>>() {
            let Scene { instances, points, .. } = &mut s.scene;
            for i in instances.iter_mut().chain(points) {
                if i.group == group && i.is_live() {
                    next += 1;
                    i.entity = next;
                }
            }
        }
    }
}

/// The scenes the project compiles, and the index of its start scene.
fn load_scenes(dir: &Path, project: &Project) -> Result<(Vec<SceneSource>, usize)> {
    let mut names: Vec<String> = match &project.scenes {
        Some(list) => list.clone(),
        None => file::scan(dir, SCENE_SUFFIX)?.into_iter().map(|(n, _)| n).collect(),
    };
    names.sort();
    names.dedup();
    let start = names.iter().position(|n| *n == project.start.scene).with_context(|| {
        format!(
            "project: the start scene {:?} is not among the scenes ({})",
            project.start.scene,
            names.join(", ")
        )
    })?;
    if names.len() > MAX_SCENES {
        bail!("more than {MAX_SCENES} scenes");
    }
    let mut scenes = Vec::new();
    for name in names {
        file::check_name(&name).with_context(|| format!("scene {name:?}"))?;
        let scene = Scene::load(&dir.join(format!("{name}{SCENE_SUFFIX}")))?;
        scenes.push(SceneSource { name, scene });
    }
    Ok((scenes, start))
}

fn load_objects(dir: &Path, scenes: &[SceneSource]) -> Result<Vec<ObjectSource>> {
    let mut files = file::scan(dir, OBJECT_SUFFIX)?;
    for s in scenes {
        let blocks = dir.join(MAP_BLOCKS).join(&s.name);
        if blocks.is_dir() {
            files.extend(file::scan(&blocks, OBJECT_SUFFIX)?);
        }
    }
    files.sort();
    if let Some(w) = files.windows(2).find(|w| w[0].0 == w[1].0) {
        bail!("two objects are named {:?}: {} and {}", w[0].0, w[0].1.display(), w[1].1.display());
    }
    files
        .into_iter()
        .map(|(name, path)| {
            let object = Object::load(&path)?;
            Ok(ObjectSource { name, path, object })
        })
        .collect()
}
