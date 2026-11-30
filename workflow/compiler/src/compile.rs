//! The front-end pipeline: the sources of a project → [`IrGame`].
//!
//! [`compile_sources`] checks the references between the files, reads the images and runs the
//! passes in this order: terrain materials, prefabs, texts and font, then each scene (map,
//! road graph, PVS, environment, spawns), the cutscenes, and last the shared palette with one
//! shade table per fog colour. The order is part of the output: textures, materials and meshes
//! are numbered as they are first used.

mod scenes;

use std::collections::{BTreeMap, BTreeSet, HashMap};
use std::path::Path;

use anyhow::{Context, Result, bail};

use crate::cutscene;
use crate::font;
use crate::ir::{IrCutscene, IrFont, IrGame, IrLut, IrMap, IrScene};
use crate::library::{Library, Materials};
use crate::light::Lighting;
use crate::logic;
use crate::palette;
use crate::prefab::{Prefabs, Resources};
use crate::source::errors::Errors;
use crate::source::logic::Classes;
use crate::source::material::Material;
use crate::source::project::Project;
use crate::source::scene::Scene;
use crate::source::volume::Role;
use crate::source::{Options, SceneSource, Sources};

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
    compile_with(assets_dir, &Options::default())
}

/// Same as [`compile`], with another start or other scenes.
pub fn compile_with(assets_dir: &Path, options: &Options) -> Result<Compiled> {
    compile_sources(Sources::load(assets_dir, options)?)
}

/// Checks the references between the sources, reads their images and quantizes everything
/// into the IR.
pub fn compile_sources(sources: Sources) -> Result<Compiled> {
    let Sources {
        assets_dir,
        project,
        materials: defs,
        scenes,
        start,
        at,
        roots,
        objects,
        cutscenes,
        classes,
        gamestates,
    } = sources;
    let (names, scenes): (Vec<String>, Vec<Scene>) =
        scenes.into_iter().map(|SceneSource { name, scene }| (name, scene)).unzip();
    // The start scene first: it numbers its terrain materials and its shade table first.
    let order: Vec<usize> =
        std::iter::once(start).chain((0..names.len()).filter(|&i| i != start)).collect();
    let mut res = Resources {
        materials: Materials::new(&defs),
        library: Library::new(&assets_dir)?,
        light: Lighting::new(&scenes[start].environment.sun),
    };

    // Terrain materials before the objects', so DATA_GROUND_* are the first material indices.
    let grounds = scenes::grounds(&names, &scenes, &order, &mut res)?;
    let fog_end_m = scenes[start].environment.fog.range().1;
    let prefabs = Prefabs::build(objects, fog_end_m, &mut res)?;
    let prefab_index = prefabs.index();
    let roles = roles(&project, &classes, &prefab_index)?;
    let player_prefab = roles
        .iter()
        .find(|r| r.0 == PLAYER_ROLE)
        .and_then(|r| r.1)
        .with_context(|| format!("project objects: {PLAYER_ROLE:?} has no object"))?;
    for t in &classes.texts {
        if !project.texts.contains_key(t) {
            bail!("project: the text {t:?} is missing (the game's code uses it)");
        }
    }
    let prop_keys = prop_keys(&scenes)?;
    let Texts { font, texts } = load_texts(&assets_dir, &project)?;

    let inputs = scenes::Inputs::new(&names, &scenes, &prefabs, &prop_keys, &texts);
    let mut ir_scenes = Vec::new();
    let mut pvs = Vec::new();
    let mut errors = Errors::default();
    for (si, scene) in scenes.iter().enumerate() {
        let at = at.as_ref().filter(|_| si == start);
        let built = inputs.build(si, scene, &grounds.scenes[si], at, &res.light);
        let Some((ir, stats)) = errors.take(built) else { continue };
        ir_scenes.push(ir);
        pvs.push(stats);
    }
    errors.finish()?;

    // Cutscenes of the compiled scenes, and the one the game starts with.
    let maps: Vec<(&str, &IrMap)> = ir_scenes.iter().map(|s| (s.name.as_str(), &s.map)).collect();
    let known = cutscene::Known {
        prefabs: &prefabs.list,
        player_prefab,
        font: font.as_ref(),
        scenes: &maps,
    };
    let cut = errors.take(cutscene::build_all(&cutscenes, &known));
    errors.finish()?;
    let (cutscenes, events) = cut.unwrap_or_default();
    let has_zone = |p: u16| prefabs.volumes[usize::from(p)].iter().any(|v| v.role == Role::Zone);
    let logic = logic::build(&logic::Inputs {
        names: &names,
        scenes: &scenes,
        ir_scenes: &ir_scenes,
        classes: &classes,
        gamestates: &gamestates,
        roots: &roots,
        roles: &roles,
        texts: &texts,
        prefabs: &prefab_index,
        cutscenes: &cutscenes,
        events: &events,
        has_zone: &has_zone,
    })?;
    let intro = match &scenes[start].start.cutscene {
        Some(name) => Some(intro_cutscene(name, &cutscenes, start)?),
        None => None,
    };

    // Palette, texels, material colours and shade tables.
    let Resources { materials, library: mut lib, .. } = res;
    let (pal565, used) =
        palette::palettize(&mut lib.textures, &mut lib.materials, ir_scenes[start].sky)?;
    let luts = shade_luts(&mut ir_scenes, &scenes, &order, &pal565, used);
    warn_unused(&defs, &materials, &mut lib);

    let game = IrGame {
        palette: pal565,
        palette_used: used,
        luts,
        textures: lib.textures,
        materials: lib.materials,
        meshes: prefabs.meshes,
        prefabs: prefabs.list,
        grounds: grounds.all,
        player_prefab,
        roles,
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

/// The role every game must give to an object.
const PLAYER_ROLE: &str = "player";

/// The prefab of each role of `classes.json` (none when the project gives it no object), in the
/// order of that file.
fn roles(
    project: &Project,
    classes: &Classes,
    prefabs: &HashMap<String, u16>,
) -> Result<Vec<(String, Option<u16>)>> {
    let known = |role: &str| role == PLAYER_ROLE || classes.objects.iter().any(|o| o.0 == role);
    for (role, object) in &project.objects.0 {
        if !known(role) {
            bail!("project objects: {role:?} is not a role of classes.json (\"objects\")");
        }
        if !prefabs.contains_key(object) {
            bail!("project objects: {role} {object:?} is not an object");
        }
    }
    let mut all = classes.objects.clone();
    if all.iter().all(|r| r.0 != PLAYER_ROLE) {
        all.insert(0, (PLAYER_ROLE.into(), true));
    }
    let mut out = Vec::new();
    for (role, required) in all {
        let prefab = project.objects.get(&role).map(|o| prefabs[o]);
        if required && prefab.is_none() {
            bail!("project objects: {role:?} has no object, and the game's code needs one");
        }
        out.push((role, prefab));
    }
    Ok(out)
}

/// The index in `cutscenes` of the one the game starts with, which must play in the start scene.
fn intro_cutscene(name: &str, cutscenes: &[IrCutscene], start: usize) -> Result<usize> {
    let i = cutscenes.iter().position(|c| c.name == *name).with_context(|| {
        format!("start of the scene: cutscene {name:?} is not a cutscene of the compiled scenes")
    })?;
    if usize::from(cutscenes[i].scene) != start {
        bail!("start of the scene: cutscene {name:?} does not play in the start scene");
    }
    Ok(i)
}

/// Unused textures and materials are not emitted; says so in the warnings.
fn warn_unused(defs: &BTreeMap<String, Material>, materials: &Materials, lib: &mut Library) {
    for n in lib.unused_textures() {
        lib.warnings.push(format!("texture {n:?} is not used by any material; not emitted"));
    }
    for name in defs.keys().filter(|n| !materials.used.contains(*n)) {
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
