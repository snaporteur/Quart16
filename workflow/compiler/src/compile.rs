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
use crate::ir::{IrFont, IrGame, IrLut, IrMap, IrPool, IrPoolItem, IrProfile, IrScene, NO_PREFAB};
use crate::library::{Library, Materials};
use crate::light::Lighting;
use crate::logic;
use crate::palette;
use crate::prefab::{Prefabs, Resources};
use crate::source::errors::Errors;
use crate::source::logic::{ObjectRole, PLAYER_ROLE};
use crate::source::material::Material;
use crate::source::profile::{Profile, ProfileKind};
use crate::source::project::{Project, RoleObjects};
use crate::source::scene::Scene;
use crate::source::volume::Role;
use crate::source::{Options, SceneSource, Sources};
use crate::ui;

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
    let all_roles = classes.roles();
    let roles = roles(&project, &all_roles, &prefab_index)?;
    let pools = pools(&project, &all_roles, &profiles, &prefab_index)?;
    warn_animations(&pools, &prefabs, &mut res.library);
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
    let Texts { font, mut texts } = load_texts(&assets_dir, &project)?;
    let profiles = profile_values(&profiles, &prefab_index, &texts)?;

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

    // Cutscenes of the compiled scenes.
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
        panels: &panels,
        roots: &roots,
        pools: &pools,
        texts: &texts,
        font: font.as_ref(),
        prefabs: &prefab_index,
        cutscenes: &cutscenes,
        events: &events,
        has_zone: &has_zone,
    })?;
    // The texts written in parameters follow the project's, without a name.
    texts.extend(logic.lines.iter().map(|l| (String::new(), l.clone())));
    if texts.len() > usize::from(i16::MAX as u16) {
        bail!("{} texts, with the ones written in parameters: more than 32767", texts.len());
    }
    let first_ent = logic.ents.len() - logic.ui_ents;
    let ui = ui::build(&ui::Inputs {
        assets: &assets_dir,
        panels: &panels,
        values: &classes.ui_values,
        texts: &texts,
        font: font.as_ref(),
        first_ent,
    })?;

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
        pools,
        profiles,
        font,
        texts,
        cutscenes,
        events,
        logic,
        ui,
        scenes: ir_scenes,
        start,
    };
    Ok(Compiled { game, project, scenes, warnings: lib.warnings, pvs })
}

/// The prefab of each role of `classes.json` that takes one object (none when the project gives it
/// no object), in the order of that file.
fn roles(
    project: &Project,
    roles: &[ObjectRole],
    prefabs: &HashMap<String, u16>,
) -> Result<Vec<(String, Option<u16>)>> {
    for (name, given) in &project.objects.0 {
        let Some(role) = roles.iter().find(|r| r.name == *name) else {
            bail!("project objects: {name:?} is not a role of classes.json (\"objects\")");
        };
        match (given, role.pool) {
            (RoleObjects::One(_), Some(_)) => {
                bail!("project objects: {name:?} is a pool: it takes a list of objects")
            }
            (RoleObjects::Pool(_), None) => {
                bail!("project objects: {name:?} is not a pool: it takes one object")
            }
            _ => {}
        }
        let objects = given.items().iter().map(|i| i.object.as_str()).chain(given.object());
        for object in objects {
            if !prefabs.contains_key(object) {
                bail!("project objects: {name} {object:?} is not an object");
            }
        }
    }
    let mut out = Vec::new();
    for role in roles.iter().filter(|r| r.pool.is_none()) {
        let given = project.objects.get(&role.name).and_then(RoleObjects::object);
        let prefab = given.map(|o| prefabs[o]);
        if role.required && prefab.is_none() {
            bail!("project objects: {:?} has no object, and the game's code needs one", role.name);
        }
        out.push((role.name.clone(), prefab));
    }
    Ok(out)
}

/// The pools of the project, in the order of `classes.json`; an empty one for a role without
/// objects.
fn pools(
    project: &Project,
    roles: &[ObjectRole],
    profiles: &[(String, Profile)],
    prefabs: &HashMap<String, u16>,
) -> Result<Vec<IrPool>> {
    let mut out = Vec::new();
    for role in roles {
        let Some(kind) = role.pool else { continue };
        let mut items = Vec::new();
        let given = project.objects.get(&role.name).map_or(&[][..], RoleObjects::items);
        if given.len() > kind.max_pool() {
            bail!(
                "project objects: {}: {} objects, more than {} in a pool of {}",
                role.name,
                given.len(),
                kind.max_pool(),
                kind.pool_name()
            );
        }
        for i in given {
            if !profiles.iter().any(|p| p.1.kind == kind && p.0 == i.profile) {
                bail!(
                    "project objects: {} {:?}: there is no file {}{}",
                    role.name,
                    i.object,
                    i.profile,
                    kind.suffix()
                );
            }
            items.push(IrPoolItem {
                object: i.object.clone(),
                prefab: prefabs[&i.object],
                profile: i.profile.clone(),
                weight: i.weight,
            });
        }
        out.push(IrPool { name: role.name.clone(), items });
    }
    Ok(out)
}

/// The numbers of the profiles, for the code of the game.
fn profile_values(
    profiles: &[(String, Profile)],
    prefabs: &HashMap<String, u16>,
    texts: &[(String, String)],
) -> Result<Vec<IrProfile>> {
    let object = |name: &str, what: &str, o: &Option<String>| -> Result<i32> {
        Ok(match o {
            Some(o) => (*prefabs
                .get(o)
                .with_context(|| format!("profile {name:?}: the {what} {o:?} is not an object"))?)
            .into(),
            None => NO_PREFAB.into(),
        })
    };
    let mut out = Vec::new();
    for (name, p) in profiles {
        let mut values: Vec<(String, i32)> = Vec::new();
        for (f, &v) in p.kind.fields().iter().zip(&p.values) {
            values.push((f.name.into(), f.compiled(v)));
        }
        match p.kind {
            ProfileKind::Vehicle => {}
            ProfileKind::Actor => {
                values.push(("corpse".into(), object(name, "corpse", &p.corpse)?))
            }
            ProfileKind::Weapon => {
                values.push(("impact".into(), object(name, "impact", &p.impact)?));
                let text = match &p.text {
                    Some(t) => texts.iter().position(|x| x.0 == *t).with_context(|| {
                        format!("profile {name:?}: the text {t:?} is not in the project")
                    })? as i32,
                    None => -1,
                };
                values.push(("text".into(), text));
            }
        }
        out.push(IrProfile { kind: p.kind.macro_name(), name: name.clone(), values });
    }
    Ok(out)
}

/// The characters of one pool are animated by the same code: says which lack an animation.
fn warn_animations(pools: &[IrPool], prefabs: &Prefabs, lib: &mut Library) {
    let anims = |i: &IrPoolItem| {
        let c = prefabs.list[usize::from(i.prefab)].character.as_ref();
        c.map(|c| c.anims.iter().map(|a| a.name.as_str()).collect::<Vec<_>>())
    };
    for pool in pools {
        let Some(first) = pool.items.iter().find_map(anims) else { continue };
        for i in &pool.items {
            let Some(own) = anims(i) else { continue };
            for a in first.iter().filter(|a| !own.contains(a)) {
                lib.warnings.push(format!(
                    "pool {:?}: {:?} has no animation {a:?}, unlike the first character",
                    pool.name, i.object
                ));
            }
        }
    }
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
