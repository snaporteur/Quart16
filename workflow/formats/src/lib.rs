//! The source files of a project: reading and checking them (`docs/formats.md`).
//!
//! [`Sources::load`] reads a project file and everything it compiles: its scenes with their
//! terrain grids, the materials, the objects and the cutscenes. Each file is checked on its own here (JSON
//! keys, `format` and `version`, names, ranges). The references between files (objects,
//! materials, textures, texts, spawns) are checked when the compiler turns the sources
//! into the IR, which also reads the images (textures and font).
//!
//! Nothing here depends on the compile passes or on the generated C. The editor reads single
//! files with the types as written ([`scene::SceneFile`], [`scene::GroupFile`],
//! [`project::ProjectFile`], [`material::Material`], [`object::Object`], [`cutscene::Cutscene`], [`logic::Gamestate`])
//! and writes them back with [`mod@write`]; the compiler uses [`Sources`].
//!
//! One file per format: [`project`], [`profile`], [`material`], [`scene`] (with the [`terrain`] grids stored as [`pgm`]
//! images and its [`traffic`]), [`object`] (with its [`volume`]s and [`character`]) , [`cutscene`] and [`ui`] (the panels); [`mod@file`]
//! holds the rules they share.

/// Cells per chunk side (`E_CHUNK_CELLS`).
pub const CHUNK_CELLS: usize = 16;
/// Far plane and full-fog depth (`E_DRAW_DISTANCE`): the last LOD distance may not exceed it.
pub const DRAW_DISTANCE_M: f64 = 26.0;
/// `E_PART_ROOT`: the parent index of a character part that follows no other.
pub const PART_ROOT: u8 = 255;

pub mod character;
pub mod cutscene;
pub mod errors;
pub mod file;
pub mod logic;
pub mod material;
pub mod object;
pub mod pgm;
pub mod profile;
pub mod project;
pub mod scene;
pub mod terrain;
pub mod traffic;
pub mod tree;
pub mod ui;
pub mod volume;
pub mod write;

use std::collections::BTreeMap;
use std::path::{Path, PathBuf};

use anyhow::{Context, Result, bail};

use self::cutscene::Cutscene;
use self::errors::Errors;
use self::logic::{Classes, Gamestate};
use self::material::Material;
use self::object::{OBJECT_SUFFIX, Object};
use self::profile::Profile;
use self::project::{PROJECT_FILE, Project};
use self::scene::{SCENE_SUFFIX, Scene, Spawn};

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

/// What a compilation changes of the project: the tests and the editor's runs start elsewhere.
#[derive(Debug, Clone, Default)]
pub struct Options {
    /// Where the game starts, instead of what the project and the scene say. Its scene is
    /// compiled too.
    pub start: Option<StartAt>,
    /// The scenes to compile instead of the project's.
    pub scenes: Option<Vec<String>>,
}

/// A scene, and a place in it: its default spawn without one.
#[derive(Debug, Clone, PartialEq)]
pub struct StartAt {
    pub scene: String,
    pub place: Place,
}

#[derive(Debug, Clone, PartialEq)]
pub enum Place {
    Default,
    Spawn(String),
    At(Spawn),
}

impl Options {
    /// A game that starts at the default spawn of `scene`, made of `scenes`.
    pub fn of(scene: &str, scenes: &[&str]) -> Self {
        Self {
            start: Some(StartAt { scene: scene.into(), place: Place::Default }),
            scenes: Some(scenes.iter().map(|s| s.to_string()).collect()),
        }
    }
}

impl std::str::FromStr for StartAt {
    type Err = anyhow::Error;

    /// `scene`, `scene:spawn`, `scene@x,z,yaw` or `scene@x,y,z,yaw` (metres, degrees).
    fn from_str(s: &str) -> Result<Self> {
        let (scene, place) = if let Some((scene, at)) = s.split_once('@') {
            let bad = || format!("{s:?}: expected scene@x,z,yaw or scene@x,y,z,yaw");
            let v: Vec<f64> = at
                .split(',')
                .map(|x| x.trim().parse::<f64>())
                .collect::<Result<_, _>>()
                .with_context(bad)?;
            if !(3..=4).contains(&v.len()) || v.iter().any(|x| !x.is_finite()) {
                bail!(bad());
            }
            let (yaw, pos) = (v[v.len() - 1], v[..v.len() - 1].to_vec());
            (scene, Place::At(Spawn { pos, yaw }))
        } else if let Some((scene, spawn)) = s.split_once(':') {
            file::check_name(spawn)?;
            (scene, Place::Spawn(spawn.into()))
        } else {
            (s, Place::Default)
        };
        file::check_name(scene)?;
        Ok(Self { scene: scene.into(), place })
    }
}

impl std::fmt::Display for StartAt {
    fn fmt(&self, f: &mut std::fmt::Formatter) -> std::fmt::Result {
        match &self.place {
            Place::Default => write!(f, "{}", self.scene),
            Place::Spawn(s) => write!(f, "{}:{s}", self.scene),
            Place::At(s) => {
                write!(f, "{}@", self.scene)?;
                s.pos.iter().try_for_each(|v| write!(f, "{v:.3},"))?;
                write!(f, "{:.3}", s.yaw)
            }
        }
    }
}

/// Every source file of a project.
#[derive(Debug, Clone)]
pub struct Sources {
    /// The assets directory: the project file, `scenes/`, `objects/`, `textures/`…
    pub assets_dir: PathBuf,
    pub project: Project,
    /// Every material file, by name.
    pub materials: BTreeMap<String, Material>,
    /// Every profile file: the vehicles by name, then the actors.
    pub profiles: Vec<(String, Profile)>,
    /// The scenes to compile (the project's `scenes` list, else every file of `scenes/`), in
    /// alphabetical order: the scene index order.
    pub scenes: Vec<SceneSource>,
    /// Index of the start scene in `scenes`.
    pub start: usize,
    /// Where the game starts, when the compilation was told a position.
    pub at: Option<Spawn>,
    /// The gamestates started with the game: the global ones, then those of the start scene.
    pub roots: Vec<String>,
    /// Every object file and every one of `objects/maps/<scene>/` for each of `scenes`, in alphabetical order: the prefab index order.
    pub objects: Vec<ObjectSource>,
    /// The cutscenes of the compiled scenes, in alphabetical order.
    pub cutscenes: Vec<CutsceneSource>,
    /// The engine's entity classes with the project's (`classes.json`).
    pub classes: Classes,
    /// The gamestates the project starts and the ones they run, by name, in the order found.
    pub gamestates: Vec<(String, Gamestate)>,
    /// Every panel of the user interface, by name.
    pub panels: Vec<(String, ui::Panel)>,
}

impl Sources {
    /// Loads and checks the project file of `assets_dir` and the files it
    /// compiles. Every invalid file is an error.
    pub fn load(assets_dir: &Path, options: &Options) -> Result<Self> {
        let mut project = Project::load(&assets_dir.join(PROJECT_FILE))?;
        if let Some(list) = &options.scenes {
            project.scenes = Some(list.clone());
        }
        if let Some(at) = &options.start {
            project.start.clone_from(&at.scene);
            if let Some(list) = project.scenes.as_mut().filter(|l| !l.contains(&at.scene)) {
                list.push(at.scene.clone());
            }
        }
        // Every file is read before giving up: each one may have its error.
        let mut errors = Errors::default();
        let classes = errors.take(Classes::load(assets_dir));
        let loaded = errors.take(load_scenes(assets_dir, &project));
        let compiled = loaded.as_ref().map(|s| &s.0[..]).unwrap_or_default();
        let materials = errors.take(material::load_all(assets_dir));
        let profiles = errors.take(profile::load_all(assets_dir));
        let panels = errors.take(ui::load_all(assets_dir));
        let objects = errors.take(load_objects(assets_dir, compiled));
        let cutscenes = match &loaded {
            Some((scenes, _)) => errors.take(cutscene::load_all(assets_dir, scenes)),
            None => None,
        };
        let own = loaded.as_ref().map(|(s, k)| s[*k].scene.start.gamestates.clone());
        let roots: Vec<String> =
            project.gamestates.iter().cloned().chain(own.unwrap_or_default()).collect();
        let gamestates = errors.take(logic::load_gamestates(assets_dir, &roots));
        errors.finish()?;
        let (Some((mut scenes, start)), Some(objects), Some(cutscenes)) =
            (loaded, objects, cutscenes)
        else {
            bail!("the project cannot be read");
        };
        let (Some(classes), Some(gamestates), Some(materials), Some(profiles), Some(panels)) =
            (classes, gamestates, materials, profiles, panels)
        else {
            bail!("the project cannot be read");
        };
        let mut at = None;
        if let Some(o) = &options.start {
            let offset = scenes[start].scene.origin.offset(scenes[start].scene.size);
            let s = &mut scenes[start].scene.start;
            match &o.place {
                Place::Default => {}
                Place::Spawn(name) => s.spawn = Some(name.clone()),
                Place::At(place) => {
                    let mut place = place.clone();
                    scene::shift_xz(&mut place.pos, offset);
                    at = Some(place);
                }
            }
        }
        let mut cutscenes = cutscenes;
        for c in &mut cutscenes {
            let sc = &scenes[c.scene].scene;
            cutscene::measure_from_corner(&mut c.cutscene, sc.origin.offset(sc.size));
        }
        assign_entities(&mut scenes);
        Ok(Self {
            assets_dir: assets_dir.to_path_buf(),
            project,
            materials,
            profiles,
            scenes,
            start,
            at,
            roots,
            objects,
            cutscenes,
            classes,
            gamestates,
            panels,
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
fn load_scenes(assets: &Path, project: &Project) -> Result<(Vec<SceneSource>, usize)> {
    let files = tree::scan_all(assets, SCENE_SUFFIX)?;
    let mut names: Vec<String> = match &project.scenes {
        Some(list) => list.clone(),
        None => files.iter().map(|f| f.0.clone()).collect(),
    };
    names.sort();
    names.dedup();
    let start = names.iter().position(|n| *n == project.start).with_context(|| {
        format!(
            "project: the start scene {:?} is not among the scenes ({})",
            project.start,
            names.join(", ")
        )
    })?;
    if names.len() > MAX_SCENES {
        bail!("more than {MAX_SCENES} scenes");
    }
    let mut scenes = Vec::new();
    let mut errors = Errors::default();
    for name in names {
        file::check_name(&name).with_context(|| format!("scene {name:?}"))?;
        if name == ui::UI_PREFIX {
            bail!("a scene cannot be called {name:?}: the panels are");
        }
        let found = files.iter().find(|f| f.0 == name);
        let found = found.with_context(|| format!("project: there is no scene {name:?}"));
        let Some((_, path)) = errors.take(found) else { continue };
        if let Some(scene) = errors.take(Scene::load(path)) {
            scenes.push(SceneSource { name, scene });
        }
    }
    errors.finish()?;
    Ok((scenes, start))
}

fn load_objects(assets: &Path, scenes: &[SceneSource]) -> Result<Vec<ObjectSource>> {
    let mut files = tree::scan_all(assets, OBJECT_SUFFIX)?;
    for s in scenes {
        let blocks = tree::blocks_dir(assets).join(&s.name);
        if blocks.is_dir() {
            files.extend(file::scan(&blocks, OBJECT_SUFFIX)?);
        }
    }
    files.sort();
    if let Some(w) = files.windows(2).find(|w| w[0].0 == w[1].0) {
        bail!("two objects are named {:?}: {} and {}", w[0].0, w[0].1.display(), w[1].1.display());
    }
    let mut errors = Errors::default();
    let mut out = Vec::new();
    for (name, path) in files {
        if let Some(object) = errors.take(Object::load(&path)) {
            out.push(ObjectSource { name, path, object });
        }
    }
    errors.finish()?;
    Ok(out)
}
