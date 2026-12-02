//! The entity classes (`classes.json`, `docs/formats.md` §9) and the gamestates
//! (`gamestates/<name>.gamestate.json`, §10) as written.

use std::path::Path;

use anyhow::{Context, Result, bail};
use serde::{Deserialize, Serialize};
use serde_json::{Map, Value};

use super::file::{Ordered, check_header, check_name, read_json};
use super::profile::ProfileKind;
use super::tree::find;

/// The classes of the engine, in the order of `E_CLASS_*` (the file `e_assets.h` refers to).
const ENGINE_CLASSES: &str = include_str!("../../compiler/src/classes.json");

pub const CLASSES_FORMAT: &str = "tinyengine.classes";
pub const GAMESTATE_FORMAT: &str = "tinyengine.gamestate";
pub const GAMESTATE_SUFFIX: &str = ".gamestate.json";

/// A key of a class: the type of its value, required without a default.
#[derive(Debug, Clone, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Key {
    #[serde(rename = "type")]
    pub ty: String,
    pub default: Option<Value>,
}

/// An entity class. Types of inputs and outputs: `none`, `int`, `fixed`, `bool`, `text`...; an
/// input type ending with `?` may be left without a value (0).
#[derive(Debug, Clone, Default, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Class {
    pub name: String,
    /// Its entities have a 32-bit value in RAM.
    #[serde(default)]
    pub value: bool,
    /// Its entities need a zone (their own or their object's).
    #[serde(default)]
    pub zone: bool,
    /// Its entities need an object.
    #[serde(default)]
    pub object: bool,
    #[serde(default)]
    pub keys: Ordered<Key>,
    /// How many of its keys are the engine's (`E_KEY_*`): the game's follow them.
    #[serde(skip)]
    pub engine_keys: usize,
    #[serde(default)]
    pub inputs: Ordered<String>,
    #[serde(default)]
    pub outputs: Ordered<String>,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Base {
    inputs: Ordered<String>,
    outputs: Ordered<String>,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct EngineFile {
    #[serde(default)]
    enums: Ordered<Vec<String>>,
    base: Base,
    classes: Vec<Class>,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct GameFile {
    format: String,
    version: u32,
    #[serde(default)]
    enums: Ordered<Vec<String>>,
    #[serde(default)]
    state_data: Ordered<String>,
    #[serde(default)]
    objects: Ordered<String>,
    #[serde(default)]
    texts: Vec<String>,
    #[serde(default)]
    ui_values: Vec<String>,
    #[serde(default)]
    classes: Vec<Class>,
}

/// The role every game gives to an object.
pub const PLAYER_ROLE: &str = "player";

/// What the C code wants objects of the project for.
#[derive(Debug, Clone, PartialEq)]
pub struct ObjectRole {
    pub name: String,
    /// It must have an object.
    pub required: bool,
    /// It takes a pool of objects, with profiles of this kind, instead of one.
    pub pool: Option<ProfileKind>,
}

/// Every class, with the numbers of the inputs and outputs.
#[derive(Debug, Clone, Default)]
pub struct Classes {
    pub classes: Vec<Class>,
    /// Each name once, in the order found: the index is its number (`E_IN_*`, `DATA_IN_*`).
    pub inputs: Vec<String>,
    pub outputs: Vec<String>,
    /// How many of each are the engine's.
    pub engine: (usize, usize, usize),
    pub enums: Ordered<Vec<String>>,
    /// The keys of the `data` of states and machines, with their types.
    pub state_data: Ordered<String>,
    /// The roles the C code gives to objects of the project, in the order of the file.
    pub objects: Vec<ObjectRole>,
    /// The texts the C code names: the project must have them.
    pub texts: Vec<String>,
    /// The values the C code gives to the panels (`e_ui_set`): the index is their number.
    pub ui_values: Vec<String>,
}

fn add_names(list: &mut Vec<String>, names: &Ordered<String>) {
    for (n, _) in &names.0 {
        if !list.contains(n) {
            list.push(n.clone());
        }
    }
}

impl Classes {
    /// The engine's classes and those of `classes.json`, when there is one. A class of the
    /// game with the name of an engine's one adds to it (keys, inputs and outputs).
    pub fn load(assets_dir: &Path) -> Result<Self> {
        let path = assets_dir.join("classes.json");
        let game: Option<GameFile> = path.is_file().then(|| read_json(&path)).transpose()?;
        if let Some(g) = &game {
            check_header(&g.format, g.version, CLASSES_FORMAT)
                .with_context(|| path.display().to_string())?;
        }
        Self::build(game).with_context(|| path.display().to_string())
    }

    fn build(game: Option<GameFile>) -> Result<Self> {
        let engine: EngineFile = serde_json::from_str(ENGINE_CLASSES)?;
        let mut c = Self { enums: engine.enums, ..Self::default() };
        add_names(&mut c.inputs, &engine.base.inputs);
        add_names(&mut c.outputs, &engine.base.outputs);
        for mut class in engine.classes {
            add_names(&mut c.inputs, &class.inputs);
            add_names(&mut c.outputs, &class.outputs);
            class.inputs.0.extend(engine.base.inputs.0.iter().cloned());
            class.outputs.0.extend(engine.base.outputs.0.iter().cloned());
            class.engine_keys = class.keys.0.len();
            c.classes.push(class);
        }
        c.engine = (c.classes.len(), c.inputs.len(), c.outputs.len());
        let Some(game) = game else { return Ok(c) };
        for (name, values) in game.enums.0 {
            if c.enums.get(&name).is_some() {
                bail!("enums: {name:?} is the engine's");
            }
            c.enums.0.push((name, values));
        }
        c.state_data = game.state_data;
        for (role, need) in game.objects.0 {
            check_name(&role).context("objects")?;
            let pool = match need.as_str() {
                "required" | "optional" => None,
                n => match ProfileKind::ALL.into_iter().find(|k| k.pool_name() == n) {
                    Some(k) => Some(k),
                    None => bail!(
                        "objects: {role:?} must be \"required\", \"optional\", \"vehicles\", \
                         \"actors\" or \"weapons\""
                    ),
                },
            };
            if pool.is_some() && role == PLAYER_ROLE {
                bail!("objects: {role:?} cannot be a pool");
            }
            c.objects.push(ObjectRole { name: role, required: need == "required", pool });
        }
        c.texts = game.texts;
        for (i, v) in game.ui_values.iter().enumerate() {
            check_name(v).context("ui_values")?;
            if game.ui_values[..i].contains(v) {
                bail!("ui_values: {v:?} is there twice");
            }
        }
        if game.ui_values.len() > super::ui::MAX_VALUES {
            bail!("ui_values: more than {}", super::ui::MAX_VALUES);
        }
        c.ui_values = game.ui_values;
        for mut class in game.classes {
            check_name(&class.name).context("class")?;
            add_names(&mut c.inputs, &class.inputs);
            add_names(&mut c.outputs, &class.outputs);
            let n = c.classes.iter().position(|k| k.name == class.name);
            if let Some(old) = n.map(|n| &mut c.classes[n]) {
                let merge = |a: &mut Ordered<String>, b: Ordered<String>| -> Result<()> {
                    for (name, ty) in b.0 {
                        if a.get(&name).is_some() {
                            bail!("class {:?}: {name:?} already exists", class.name);
                        }
                        a.0.push((name, ty));
                    }
                    Ok(())
                };
                merge(&mut old.inputs, class.inputs)?;
                merge(&mut old.outputs, class.outputs)?;
                for (name, key) in class.keys.0 {
                    if old.keys.get(&name).is_some() {
                        bail!("class {:?}: key {name:?} already exists", class.name);
                    }
                    old.keys.0.push((name, key));
                }
            } else {
                class.inputs.0.extend(engine.base.inputs.0.iter().cloned());
                class.outputs.0.extend(engine.base.outputs.0.iter().cloned());
                c.classes.push(class);
            }
        }
        if c.classes.len() > 255 || c.inputs.len() > 255 || c.outputs.len() > 255 {
            bail!("more than 255 classes, inputs or outputs");
        }
        Ok(c)
    }

    /// The roles, with the player's even when the file does not list it.
    pub fn roles(&self) -> Vec<ObjectRole> {
        let mut all = self.objects.clone();
        if all.iter().all(|r| r.name != PLAYER_ROLE) {
            let player = ObjectRole { name: PLAYER_ROLE.into(), required: true, pool: None };
            all.insert(0, player);
        }
        all
    }

    pub fn find(&self, name: &str) -> Result<(u8, &Class)> {
        let i = self.classes.iter().position(|c| c.name == name).with_context(|| {
            let known: Vec<&str> = self.classes.iter().map(|c| c.name.as_str()).collect();
            format!("unknown class {name:?} (known: {})", known.join(", "))
        })?;
        Ok((i as u8, &self.classes[i]))
    }

    /// The number of an input and of an output that some class has.
    pub fn input(&self, name: &str) -> Option<u8> {
        self.inputs.iter().position(|n| n == name).map(|i| i as u8)
    }
    pub fn output(&self, name: &str) -> Option<u8> {
        self.outputs.iter().position(|n| n == name).map(|i| i as u8)
    }
}

/// A state machine.
#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct Gamestate {
    pub format: String,
    pub version: u32,
    /// Flags shared by every gamestate; only a root may declare them.
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub flags: Vec<String>,
    /// How it can end.
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub results: Vec<String>,
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub loadgroups: Vec<String>,
    #[serde(default, skip_serializing_if = "Ordered::is_empty")]
    pub vars: Ordered<i32>,
    #[serde(default, skip_serializing_if = "Map::is_empty")]
    pub data: Map<String, Value>,
    pub start: String,
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub on: Vec<Rule>,
    pub states: Ordered<State>,
}

impl Gamestate {
    /// Reads a gamestate file alone; its references are checked by the compiler.
    pub fn read(path: &Path) -> Result<Self> {
        let g: Self = read_json(path)?;
        check_header(&g.format, g.version, GAMESTATE_FORMAT)
            .with_context(|| path.display().to_string())?;
        Ok(g)
    }
}

/// A state of a [`Gamestate`].
#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct State {
    /// A gamestate run while in this state.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub run: Option<String>,
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub loadgroups: Vec<String>,
    #[serde(default, skip_serializing_if = "Map::is_empty")]
    pub data: Map<String, Value>,
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub enter: Vec<Value>,
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub exit: Vec<Value>,
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub on: Vec<Rule>,
}

/// One of `output`, `var` (with `op` and `value`), `result` or `after`.
#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct Rule {
    #[serde(skip_serializing_if = "Option::is_none")]
    pub output: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub var: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub op: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub value: Option<i32>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub result: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub after: Option<f64>,
    #[serde(default, rename = "if", skip_serializing_if = "Vec::is_empty")]
    pub conds: Vec<Cond>,
    #[serde(rename = "do")]
    pub actions: Vec<Value>,
}

/// One of `flag` (with `is`), `var` (with `op` and `value`), `once`, `never` or `scene`.
#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct Cond {
    #[serde(skip_serializing_if = "Option::is_none")]
    pub flag: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub is: Option<bool>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub var: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub op: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub value: Option<i32>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub once: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub never: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub scene: Option<String>,
}

/// Deepest chain of gamestates running one another (`E_MAX_GS_DEPTH`).
pub const MAX_DEPTH: usize = 4;

/// Loads the gamestates `roots` and the ones they run.
pub(crate) fn load_gamestates(
    assets_dir: &Path,
    roots: &[String],
) -> Result<Vec<(String, Gamestate)>> {
    let mut out: Vec<(String, Gamestate)> = Vec::new();
    for r in roots {
        let n = out.len();
        load_one(assets_dir, r, &mut Vec::new(), &mut out)?;
        let reached = reach(&out, r);
        for other in roots.iter().take_while(|o| *o != r) {
            // A machine has one set of variables: it cannot be on two stacks.
            if let Some(m) = reach(&out, other).into_iter().find(|m| reached.contains(m)) {
                bail!("gamestate {m:?} is run by both {other:?} and {r:?}");
            }
        }
        if out.len() == n {
            bail!("gamestate {r:?} is listed twice");
        }
    }
    Ok(out)
}

/// Loads `name`, run by the chain `above`.
fn load_one(
    dir: &Path,
    name: &str,
    above: &mut Vec<String>,
    out: &mut Vec<(String, Gamestate)>,
) -> Result<()> {
    check_name(name).context("gamestate")?;
    if above.iter().any(|n| n == name) {
        bail!("gamestate {name:?} ends up running itself ({})", above.join(" -> "));
    }
    if above.len() == MAX_DEPTH {
        bail!("gamestates run one another more than {MAX_DEPTH} deep ({})", above.join(" -> "));
    }
    let known = out.iter().position(|(n, _)| n == name);
    let g = match known {
        Some(i) => out[i].1.clone(),
        None => {
            let path = find(dir, name, GAMESTATE_SUFFIX)
                .with_context(|| format!("there is no gamestate {name:?}"))?;
            let g = Gamestate::read(&path)?;
            if !above.is_empty() && !g.flags.is_empty() {
                bail!("gamestate {name:?}: flags are declared by the gamestates of the project");
            }
            out.push((name.to_string(), g.clone()));
            g
        }
    };
    above.push(name.to_string());
    for (_, s) in &g.states.0 {
        if let Some(run) = &s.run {
            load_one(dir, run, above, out)?;
        }
    }
    above.pop();
    Ok(())
}

/// `name` and every gamestate it runs.
fn reach(all: &[(String, Gamestate)], name: &str) -> Vec<String> {
    let mut out = vec![name.to_string()];
    let mut i = 0;
    while i < out.len() {
        if let Some((_, g)) = all.iter().find(|(n, _)| *n == out[i]) {
            for run in g.states.0.iter().filter_map(|(_, s)| s.run.clone()) {
                if !out.contains(&run) {
                    out.push(run);
                }
            }
        }
        i += 1;
    }
    out
}
