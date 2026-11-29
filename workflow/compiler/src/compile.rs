//! The front-end pipeline: the sources of a project → [`IrGame`].
//!
//! [`compile_sources`] checks the references between the files, reads the images and runs the
//! passes in this order: terrain materials, prefabs, texts and font, then each scene (map,
//! road graph, PVS, environment, spawns), the cutscenes, and last the shared palette with one
//! shade table per fog colour. The order is part of the output: textures, materials and meshes
//! are numbered as they are first used.

mod scenes;

use std::collections::BTreeSet;
use std::path::Path;

use anyhow::{Context, Result, bail};

use crate::cutscene;
use crate::font;
use crate::ir::{IrCutscene, IrFont, IrGame, IrLut, IrMap, IrScene, to_fx};
use crate::library::{Library, Materials};
use crate::light::Lighting;
use crate::logic;
use crate::palette;
use crate::prefab::{Prefabs, Resources};
use crate::source::project::{DEFAULT_PROJECT, Project};
use crate::source::scene::Scene;
use crate::source::volume::Role;
use crate::source::{SceneSource, Sources};

pub use crate::pvs::PvsStats;

/// The result of a compilation.
pub struct Compiled {
    pub game: IrGame,
    pub project: Project,
    /// The source scenes, like `game.scenes`.
    pub scenes: Vec<Scene>,
    /// Problems that do not stop the compilation, in the order the passes found them.
    pub warnings: Vec<String>,
    /// PVS statistics of each scene (all zero when a scene disables the PVS).
    pub pvs: Vec<PvsStats>,
}

/// Loads, validates and quantizes everything under `assets_dir` (which holds `project.json`).
pub fn compile(assets_dir: &Path) -> Result<Compiled> {
    compile_project(assets_dir, DEFAULT_PROJECT)
}

/// Same as [`compile`] with another project file of `assets_dir` (e.g. `test.project.json`,
/// which `extends` the game's with another start scene).
pub fn compile_project(assets_dir: &Path, project_name: &str) -> Result<Compiled> {
    compile_sources(Sources::load(assets_dir, project_name)?)
}

/// Checks the references between the sources, reads their images and quantizes everything
/// into the IR.
pub fn compile_sources(sources: Sources) -> Result<Compiled> {
    let Sources { assets_dir, project, scenes, start, objects, cutscenes, classes, gamestates } =
        sources;
    let (names, scenes): (Vec<String>, Vec<Scene>) =
        scenes.into_iter().map(|SceneSource { name, scene }| (name, scene)).unzip();
    // The start scene first: it numbers its terrain materials and its shade table first.
    let order: Vec<usize> =
        std::iter::once(start).chain((0..names.len()).filter(|&i| i != start)).collect();
    let mut res = Resources {
        materials: Materials::new(&project.materials),
        library: Library::new(assets_dir.join("textures")),
        light: Lighting::new(project.sun.direction, project.sun.ambient),
    };

    // Terrain materials before the objects', so DATA_GROUND_* are the first material indices.
    let grounds = scenes::grounds(&names, &scenes, &order, &mut res)?;
    let fog_end_m = scenes[start].environment.fog.range().1;
    let prefabs = Prefabs::build(objects, fog_end_m, &mut res)?;
    let prefab_index = prefabs.index();
    let player_prefab = *prefab_index.get(&project.player).with_context(|| {
        format!("project: player {:?} is not an object of objects/", project.player)
    })?;
    let prop_keys = prop_keys(&scenes)?;
    let Texts { font, texts } = load_texts(&assets_dir, &project)?;

    let inputs = scenes::Inputs::new(&names, &scenes, &prefabs, &prop_keys, &texts, &res.light);
    let mut ir_scenes = Vec::new();
    let mut pvs = Vec::new();
    for (si, scene) in scenes.iter().enumerate() {
        let start_spawn = (si == start).then_some(project.start.spawn.as_str());
        let (ir, stats) = inputs.build(si, scene, &grounds.scenes[si], start_spawn)?;
        ir_scenes.push(ir);
        pvs.push(stats);
    }

    // Cutscenes of the compiled scenes, and the one the game starts with.
    let maps: Vec<(&str, &IrMap)> = ir_scenes.iter().map(|s| (s.name.as_str(), &s.map)).collect();
    let known = cutscene::Known {
        prefabs: &prefabs.list,
        player_prefab,
        font: font.as_ref(),
        scenes: &maps,
    };
    let (cutscenes, events) = cutscene::build_all(&cutscenes, &known)?;
    let has_zone = |p: u16| prefabs.volumes[usize::from(p)].iter().any(|v| v.role == Role::Zone);
    let logic = logic::build(&logic::Inputs {
        names: &names,
        scenes: &scenes,
        ir_scenes: &ir_scenes,
        classes: &classes,
        gamestates: &gamestates,
        roots: &project.gamestates,
        texts: &texts,
        prefabs: &prefab_index,
        cutscenes: &cutscenes,
        events: &events,
        has_zone: &has_zone,
    })?;
    let intro = intro_cutscene(&project, &cutscenes, start)?;

    // Palette, texels, material colours and shade tables.
    let Resources { materials, library: mut lib, light } = res;
    let (pal565, used) =
        palette::palettize(&mut lib.textures, &mut lib.materials, ir_scenes[start].sky)?;
    let luts = shade_luts(&mut ir_scenes, &scenes, &order, &pal565, used);
    warn_unused(&project, &materials, &mut lib);

    let game = IrGame {
        palette: pal565,
        palette_used: used,
        luts,
        sun_dir: light.to_sun.map(to_fx),
        ambient: (project.sun.ambient * 255.0).round() as u8,
        textures: lib.textures,
        materials: lib.materials,
        meshes: prefabs.meshes,
        prefabs: prefabs.list,
        grounds: grounds.all,
        player_prefab,
        font,
        texts,
        cutscenes,
        events,
        intro,
        logic,
        scenes: ir_scenes,
        start,
    };
    Ok(Compiled { game, project, scenes, warnings: lib.warnings, pvs })
}

/// The index in `cutscenes` of the cutscene the game starts with (`start.cutscene`), which
/// must play in the start scene.
fn intro_cutscene(
    project: &Project,
    cutscenes: &[IrCutscene],
    start: usize,
) -> Result<Option<usize>> {
    let Some(name) = &project.start.cutscene else { return Ok(None) };
    let i = cutscenes.iter().position(|c| c.name == *name).with_context(|| {
        format!(
            "project start: cutscene {name:?} is not a cutscene of the compiled scenes \
             (cutscenes/<name>.cutscene.json)"
        )
    })?;
    if usize::from(cutscenes[i].scene) != start {
        bail!("project start: cutscene {name:?} does not play in the start scene");
    }
    Ok(Some(i))
}

/// Unused textures and materials are not emitted; says so in the warnings.
fn warn_unused(project: &Project, materials: &Materials, lib: &mut Library) {
    for n in lib.unused_textures() {
        lib.warnings.push(format!("texture {n:?} is not used by any material; not emitted"));
    }
    for name in project.materials.keys().filter(|n| !materials.used.contains(*n)) {
        lib.warnings.push(format!("material {name:?} is not used; not emitted"));
    }
}

/// The instance prop keys of every scene, alphabetical (`DATA_PROP_<KEY>` is the index).
fn prop_keys(scenes: &[Scene]) -> Result<Vec<String>> {
    let keys: BTreeSet<String> = scenes
        .iter()
        .flat_map(|s| s.instances.iter().flat_map(|i| i.props.keys().cloned()))
        .collect();
    if keys.len() > 256 {
        bail!("more than 256 prop keys");
    }
    Ok(keys.into_iter().collect())
}

/// The project's font and text table.
struct Texts {
    font: Option<IrFont>,
    /// `(name, text)`, alphabetical.
    texts: Vec<(String, String)>,
}

/// Reads the project's font and checks its texts: every character must have a glyph.
fn load_texts(assets_dir: &Path, project: &Project) -> Result<Texts> {
    let font = match &project.font {
        Some(def) => Some(font::load(&assets_dir.join("fonts"), def)?),
        None => None,
    };
    let texts: Vec<(String, String)> =
        project.texts.iter().map(|(n, t)| (n.clone(), t.clone())).collect();
    for (name, text) in &texts {
        let f = font.as_ref().context("`texts` needs a `font`")?;
        font::check_text(f, text).with_context(|| format!("project: text {name:?}"))?;
    }
    if texts.len() > usize::from(u16::MAX) {
        bail!("too many texts");
    }
    Ok(Texts { font, texts })
}

/// One shade table per distinct fog colour, in the order of `order`; sets each scene's
/// `lut`. A scene without fog never uses the fog rows, so it shares the first table (the
/// start scene's).
fn shade_luts(
    ir_scenes: &mut [IrScene],
    scenes: &[Scene],
    order: &[usize],
    palette: &[u16],
    ncolors: usize,
) -> Vec<IrLut> {
    let mut luts: Vec<IrLut> = Vec::new();
    for &si in order {
        let fogless = !scenes[si].environment.fog.enabled && !luts.is_empty();
        let sc = &mut ir_scenes[si];
        sc.lut = match luts.iter().position(|l| l.fog == sc.fog_color) {
            _ if fogless => 0,
            Some(i) => i,
            None => {
                luts.push(IrLut {
                    fog: sc.fog_color,
                    lut: palette::build_shade_lut(palette, ncolors, sc.fog_color),
                });
                luts.len() - 1
            }
        };
    }
    luts
}
