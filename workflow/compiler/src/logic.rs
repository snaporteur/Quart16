//! The entities of the scenes and the gamestates → [`IrLogic`] (`docs/formats.md` §9 and §10).
//!
//! Names become indices here: a message with a `*` or with a name that several entities share
//! becomes one message per entity, and a gamestate that listens to an output is one more
//! message of that entity. Every class, input, output, key, parameter and limit is checked.

use std::cell::RefCell;
use std::collections::HashMap;

use anyhow::{Context, Result, bail};
use serde_json::{Map, Value};

use crate::cutscene::{SUBTITLE_W, wrap};
use crate::font;
use crate::ir::{
    IrAction, IrCond, IrCutscene, IrEnt, IrFont, IrGroup, IrLogic, IrMachine, IrOutput, IrPool,
    IrRule, IrScene, IrState, LOGIC_NONE, degrees_to_angle, to_fx,
};
use crate::source::errors::Errors;
use crate::source::logic::{Class, Classes, Cond, Gamestate, Rule};
use crate::source::scene::{Instance, Output, Scene};
use crate::source::ui::{BUTTON_CLASS, PANEL_CLASS, Panel, UI_PREFIX, WidgetType};

/// The limits of `core/e_config.h`.
const MAX_ENTS: usize = 512;
const MAX_VALUES: usize = 128;
const MAX_ONCE: usize = 1024;
const MAX_VARS: usize = 64;
const MAX_FLAGS: usize = 64;
const MAX_RESULTS: usize = 256;
const MAX_GROUPS: usize = 64;
const MAX_ROOTS: usize = 4;

/// Longest delay or time, in seconds (16.16).
const MAX_SECONDS: f64 = 32767.0;

const START_DISABLED: u8 = 1;
const RESET: u8 = 2;
const HAS_PARAM: u8 = 1;
const TO_ENTITY: u8 = 0;
const TO_ACTIVATOR: u8 = 1;
const TO_CALLER: u8 = 2;
const TO_MACHINE: u8 = 3;
const NO_SCENE: u8 = 0xFF;

/// The enum of the vehicles: one whose role has no object cannot be placed.
const VEHICLE_TYPES: &str = "vehicle_type";

/// The class of entity 0.
const PLAYER_CLASS: u8 = 1;

/// What the pass reads.
pub struct Inputs<'a> {
    pub names: &'a [String],
    pub scenes: &'a [Scene],
    pub ir_scenes: &'a [IrScene],
    pub classes: &'a Classes,
    pub gamestates: &'a [(String, Gamestate)],
    pub panels: &'a [(String, Panel)],
    pub roots: &'a [String],
    /// The pools of the project.
    pub pools: &'a [IrPool],
    pub texts: &'a [(String, String)],
    /// The project's font: the texts written in a parameter are checked and cut with it.
    pub font: Option<&'a IrFont>,
    pub prefabs: &'a HashMap<String, u16>,
    pub cutscenes: &'a [IrCutscene],
    pub events: &'a [String],
    /// Whether each object has a zone.
    pub has_zone: &'a dyn Fn(u16) -> bool,
}

/// A live entity while its names are resolved.
struct Ent<'a> {
    /// Index of its scene, none for the player, the panels and the buttons.
    scene: Option<usize>,
    name: String,
    id: String,
    src: Option<&'a Instance>,
    outputs: &'a [Output],
    disabled: bool,
    cls: u8,
}

struct Pass<'a> {
    inp: &'a Inputs<'a>,
    ents: Vec<Ent<'a>>,
    /// `<scene>/<name>` of each group.
    groups: Vec<String>,
    /// Messages of each entity.
    rows: Vec<Vec<IrOutput>>,
    /// The texts written in parameters, numbered after the project's.
    lines: RefCell<Vec<String>>,
    ir: IrLogic,
}

/// The entities and gamestates of the game. Without any, only the constants of the classes.
pub fn build(inp: &Inputs) -> Result<IrLogic> {
    let mut p = Pass {
        inp,
        ents: Vec::new(),
        groups: Vec::new(),
        rows: Vec::new(),
        lines: RefCell::new(Vec::new()),
        ir: IrLogic::default(),
    };
    p.collect()?;
    p.names();
    if p.ents.len() == 1 && inp.gamestates.is_empty() {
        return Ok(p.ir);
    }
    p.entities()?;
    let mut errors = Errors::default();
    errors.take(p.messages());
    errors.take(p.machines());
    errors.finish()?;
    p.finish()?;
    p.ir.lines = p.lines.into_inner();
    Ok(p.ir)
}

/// `OnUser1` → `ON_USER1`.
fn snake(name: &str) -> String {
    let mut o = String::new();
    for (i, c) in name.chars().enumerate() {
        if c.is_ascii_uppercase() && i > 0 {
            o.push('_');
        }
        o.push(c.to_ascii_uppercase());
    }
    o
}

/// Whether `name` matches `pattern`, whose `*` stand for anything.
fn glob(pattern: &str, name: &str) -> bool {
    match pattern.split_once('*') {
        None => pattern == name,
        Some((head, tail)) => {
            let Some(rest) = name.strip_prefix(head) else { return false };
            (0..=rest.len()).any(|k| rest.is_char_boundary(k) && glob(tail, &rest[k..]))
        }
    }
}

fn seconds(v: f64) -> Result<i32> {
    if !(0.0..=MAX_SECONDS).contains(&v) {
        bail!("{v} s is not in 0..={MAX_SECONDS}");
    }
    Ok(to_fx(v))
}

/// First index and count of what was added to a table since it had `first` items.
fn span(first: usize, end: usize) -> Result<(u16, u8)> {
    let n = u8::try_from(end - first).ok().context("more than 255 items in one list")?;
    Ok((u16::try_from(first).ok().context("a table has more than 65535 items")?, n))
}

impl<'a> Pass<'a> {
    /// Lists the entities and the groups, in the order of `source::assign_entities`.
    fn collect(&mut self) -> Result<()> {
        self.ents.push(Ent {
            scene: None,
            name: "!player".into(),
            id: "player".into(),
            src: None,
            outputs: &[],
            disabled: false,
            cls: PLAYER_CLASS,
        });
        for (si, s) in self.inp.scenes.iter().enumerate() {
            let mut live: Vec<&Instance> =
                s.instances.iter().chain(&s.points).filter(|i| i.entity != 0).collect();
            live.sort_by_key(|i| i.entity);
            for (gi, g) in s.groups.iter().enumerate() {
                let of = |i: &&&Instance| i.group == Some(gi);
                let n = live.iter().filter(of).count();
                let first = live.iter().find(of).map_or(0, |i| i.entity - 1);
                self.groups.push(format!("{}/{}", self.inp.names[si], g.name));
                self.ir.groups.push(IrGroup {
                    name: format!("{}_{}", self.inp.names[si], g.name),
                    first_ent: first,
                    nents: n as u16,
                    scene: si as u8,
                    start_loaded: g.start_loaded,
                });
            }
            for i in live {
                let class = i.class.as_deref().unwrap_or("prop_static");
                let (cls, _) =
                    self.inp.classes.find(class).with_context(|| {
                        format!("scene {}: entity {:?}", self.inp.names[si], i.id)
                    })?;
                if cls == PLAYER_CLASS {
                    bail!(
                        "scene {}: entity {:?}: the player is always there (`!player`)",
                        self.inp.names[si],
                        i.id
                    );
                }
                self.ents.push(Ent {
                    scene: Some(si),
                    name: i.target_name().to_string(),
                    id: i.id.clone(),
                    src: Some(i),
                    outputs: &i.outputs,
                    disabled: i.disabled,
                    cls,
                });
            }
        }
        // The panels, each followed by its buttons: named `ui/title`, `ui/title/play`.
        let (panel_cls, button_cls) =
            (self.inp.classes.find(PANEL_CLASS)?.0, self.inp.classes.find(BUTTON_CLASS)?.0);
        let before = self.ents.len();
        let inp = self.inp;
        for (name, p) in inp.panels {
            let mut add = |name: String, outputs, disabled, cls| {
                let id = name.replace('/', "_");
                self.ents.push(Ent { scene: None, name, id, src: None, outputs, disabled, cls });
            };
            let panel = format!("{UI_PREFIX}/{name}");
            add(panel.clone(), &p.outputs[..], false, panel_cls);
            for w in p.widgets.iter().filter(|w| w.kind == WidgetType::Button) {
                let id = w.id.as_deref().unwrap_or_default();
                add(format!("{panel}/{id}"), &w.outputs[..], w.disabled, button_cls);
            }
        }
        self.ir.ui_ents = self.ents.len() - before;
        for (what, n, max) in
            [("entities", self.ents.len(), MAX_ENTS), ("loadgroups", self.groups.len(), MAX_GROUPS)]
        {
            if n > max {
                bail!("{n} {what}, more than {max} (E_MAX_*, core/e_config.h)");
            }
        }
        Ok(())
    }

    /// The constants of `data.h` and the ones to check.
    fn names(&mut self) {
        let c = self.inp.classes;
        let (nc, ni, no) = c.engine;
        let kinds = [
            ("CLASS", c.classes.iter().map(|k| k.name.to_uppercase()).collect::<Vec<_>>(), nc),
            ("IN", c.inputs.iter().map(|n| snake(n)).collect(), ni),
            ("OUT", c.outputs.iter().map(|n| snake(n)).collect(), no),
        ];
        for (kind, names, engine) in kinds {
            for (i, n) in names.into_iter().enumerate() {
                if i < engine {
                    self.ir.engine.push((format!("E_{kind}_{n}"), i));
                } else {
                    self.ir.defines.push((format!("DATA_{kind}_{n}"), i));
                }
            }
            self.ir.engine.push((format!("E_{kind}_GAME"), engine));
        }
        for k in &c.classes {
            for (i, (key, _)) in k.keys.0.iter().enumerate().skip(k.engine_keys) {
                self.ir.defines.push((
                    format!("DATA_KEY_{}_{}", k.name.to_uppercase(), key.to_uppercase()),
                    i,
                ));
            }
        }
        for (name, values) in &c.enums.0 {
            for (i, v) in values.iter().enumerate() {
                self.ir
                    .defines
                    .push((format!("DATA_{}_{}", name.to_uppercase(), v.to_uppercase()), i));
            }
        }
        for (i, (key, _)) in c.state_data.0.iter().enumerate() {
            self.ir.defines.push((format!("DATA_STATE_{}", key.to_uppercase()), i));
        }
        self.ir.engine.extend(
            [
                ("MAX_ENTS", MAX_ENTS),
                ("MAX_ENT_VALUES", MAX_VALUES),
                ("MAX_ONCE", MAX_ONCE),
                ("MAX_GS_VARS", MAX_VARS),
                ("MAX_GS_FLAGS", MAX_FLAGS),
                ("MAX_GS_RESULTS", MAX_RESULTS),
                ("MAX_GROUPS", MAX_GROUPS),
                ("MAX_GS_STACKS", MAX_ROOTS),
                ("MAX_GS_DEPTH", crate::source::logic::MAX_DEPTH),
            ]
            .map(|(n, v)| (format!("E_{n}"), v)),
        );
    }

    fn scene_index(&self, name: &str) -> Result<usize> {
        self.inp.names.iter().position(|n| n == name).with_context(|| {
            format!("scene {name:?} is not compiled (scenes: {})", self.inp.names.join(", "))
        })
    }

    /// A value of type `ty` (keys, parameters, state data). `scene` is where it is written,
    /// `others` the keys next to it.
    fn value(
        &self,
        ty: &str,
        v: &Value,
        scene: Option<usize>,
        others: Option<&Map<String, Value>>,
    ) -> Result<i32> {
        let text = || v.as_str().with_context(|| format!("{v} is not a name ({ty})"));
        let index = |mut list: &mut dyn Iterator<Item = &str>, name: &str| -> Result<i32> {
            let i = Iterator::position(&mut list, |n| n == name);
            Ok(i.with_context(|| format!("{ty} {name:?} does not exist"))? as i32)
        };
        Ok(match ty {
            "int" => v
                .as_i64()
                .and_then(|n| i32::try_from(n).ok())
                .with_context(|| format!("{v} is not a 32-bit integer"))?,
            "fixed" => {
                let x = v.as_f64().with_context(|| format!("{v} is not a number"))?;
                if x.abs() > MAX_SECONDS {
                    bail!("{x} is out of range");
                }
                to_fx(x)
            }
            "bool" => i32::from(v.as_bool().with_context(|| format!("{v} is not a boolean"))?),
            "text" => index(&mut self.inp.texts.iter().map(|t| t.0.as_str()), text()?)?,
            "scene" => self.scene_index(text()?)? as i32,
            "cutscene" => index(&mut self.inp.cutscenes.iter().map(|c| c.name.as_str()), text()?)?,
            "event" => index(&mut self.inp.events.iter().map(String::as_str), text()?)?,
            "object" => {
                let n = text()?;
                i32::from(*self.inp.prefabs.get(n).with_context(|| format!("no object {n:?}"))?)
            }
            // 1 + its place in the pool of the key `type`; 0 to draw one.
            "pool_object" => match text()? {
                "" => 0,
                name => {
                    let role = others.and_then(|m| m.get("type")).and_then(Value::as_str);
                    let pool = self.inp.pools.iter().find(|p| Some(p.name.as_str()) == role);
                    let pool = pool.with_context(|| {
                        format!(
                            "{:?} is not a pool: it has no object to choose",
                            role.unwrap_or("")
                        )
                    })?;
                    let i = pool.items.iter().position(|i| i.object == name);
                    let i = i.with_context(|| {
                        format!("{name:?} is not an object of the pool {:?}", pool.name)
                    })?;
                    i as i32 + 1
                }
            },
            // 1 + its place in the pool of that role; empty: 0.
            _ if ty.starts_with("pool:") => {
                let role = &ty["pool:".len()..];
                let pool = self.inp.pools.iter().find(|p| p.name == role);
                let pool =
                    pool.with_context(|| format!("{role:?} is not a pool of classes.json"))?;
                match text()? {
                    "" => 0,
                    name => {
                        let i = pool.items.iter().position(|i| i.object == name);
                        i.with_context(|| {
                            format!("{name:?} is not an object of the pool {role:?}")
                        })? as i32
                            + 1
                    }
                }
            }
            "group" => i32::from(self.group(text()?)?),
            // Empty, in a key: none (-1).
            "entity" if others.is_some() && text()?.is_empty() => -1,
            "entity" => {
                let found = self.find(text()?, scene)?;
                if found.len() != 1 {
                    bail!("{v} names {} entities, expected one", found.len());
                }
                found[0] as i32
            }
            // In the scene of the key next to it that names one, else in its own.
            "spawn" => {
                let of = others.and_then(|m| m.get("scene")).and_then(Value::as_str);
                let s = match of {
                    Some(n) => Some(self.scene_index(n)?),
                    None => scene,
                }
                .context("a spawn needs a scene")?;
                let spawns = &self.inp.ir_scenes[s].spawns;
                index(&mut spawns.iter().map(|s| s.0.as_str()), text()?)?
            }
            _ => {
                let name =
                    ty.strip_prefix("enum:").with_context(|| format!("unknown type {ty:?}"))?;
                let values = self.inp.classes.enums.get(name).with_context(|| {
                    format!("the enum {name:?} is not in classes.json (\"enums\")")
                })?;
                let pool = self.inp.pools.iter().find(|p| p.name == text().unwrap_or_default());
                if name == VEHICLE_TYPES && pool.is_some_and(|p| p.items.is_empty()) {
                    bail!("no object of the project has the role {v}");
                }
                index(&mut values.iter().map(String::as_str), text()?)?
            }
        })
    }

    fn group(&self, name: &str) -> Result<u16> {
        let i = self.groups.iter().position(|g| g == name).with_context(|| {
            format!("loadgroup {name:?} does not exist (known: {})", self.groups.join(", "))
        })?;
        Ok(i as u16)
    }

    /// The entities `pattern` names: `!player`, `<name>` or `<scene>/<name>`, with `*`s. Without
    /// a scene it looks in `scene`, or everywhere when there is none (gamestates, panels). The
    /// panels and the buttons are only found as `ui/<panel>` and `ui/<panel>/<button>`.
    fn find(&self, pattern: &str, scene: Option<usize>) -> Result<Vec<usize>> {
        let ui = pattern.strip_prefix(UI_PREFIX).is_some_and(|p| p.starts_with('/'));
        let depth = |s: &str| s.matches('/').count();
        let (scene, pat) = match pattern.split_once('/') {
            _ if ui => (None, pattern),
            Some((s, p)) => (Some(self.scene_index(s)?), p),
            None => (scene, pattern),
        };
        let found: Vec<usize> = (0..self.ents.len())
            .filter(|&i| {
                let e = &self.ents[i];
                if ui {
                    glob(pat, &e.name) && depth(pat) == depth(&e.name)
                } else if pat == "!player" {
                    i == 0
                } else {
                    e.src.is_some() && (scene.is_none() || e.scene == scene) && glob(pat, &e.name)
                }
            })
            .collect();
        if found.is_empty() {
            bail!("no entity is named {pattern:?}");
        }
        Ok(found)
    }

    fn class(&self, ent: usize) -> &'a Class {
        &self.inp.classes.classes[usize::from(self.ents[ent].cls)]
    }

    fn entities(&mut self) -> Result<()> {
        let mut errors = Errors::default();
        for i in 0..self.ents.len() {
            let at = self.place(i);
            let r = self.entity(i);
            errors.take(r.with_context(|| at));
        }
        errors.finish()
    }

    fn entity(&mut self, i: usize) -> Result<()> {
        let class = self.class(i);
        let (scene, src) = (self.ents[i].scene, self.ents[i].src);
        let none = Map::new();
        let keys = src.map_or(&none, |s| &s.keys);
        for k in keys.keys() {
            if class.keys.get(k).is_none() {
                bail!("class {} has no key {k:?}", class.name);
            }
        }
        let first_key = self.ir.keys.len() as u16;
        for (name, key) in &class.keys.0 {
            let err = || format!("key {name:?}");
            let v = keys.get(name).or(key.default.as_ref());
            let v = v.with_context(|| format!("class {} needs the key {name:?}", class.name))?;
            self.ir.keys.push(self.value(&key.ty, v, scene, Some(keys)).with_context(err)?);
        }
        let slot = if class.value {
            self.ir.slots.push(i as u16);
            (self.ir.slots.len() - 1) as u16
        } else {
            LOGIC_NONE
        };
        let (mut pos, mut yaw, mut instance, mut group, mut flags) =
            ([0; 3], 0, LOGIC_NONE, LOGIC_NONE, 0);
        if let Some(s) = src {
            let si = scene.expect("only the player has no scene");
            if class.object && s.object.is_empty() {
                bail!("class {} needs an `object`", class.name);
            }
            let zone = s.zone.is_some()
                || self.inp.prefabs.get(&s.object).is_some_and(|&p| (self.inp.has_zone)(p));
            if class.zone && !zone {
                bail!("class {} needs a `zone`, or an object with one", class.name);
            }
            pos = s.pos.map(|v| if v.is_nan() { 0 } else { to_fx(v) });
            yaw = degrees_to_angle(s.yaw);
            let ids = &self.inp.ir_scenes[si].map.instance_ids;
            if !s.object.is_empty() {
                instance = ids.iter().find(|(id, _)| *id == s.id).map_or(LOGIC_NONE, |x| x.1);
            }
            if let Some(g) = s.group {
                let name = format!("{}/{}", self.inp.names[si], self.inp.scenes[si].groups[g].name);
                group = self.group(&name)?;
            }
            if s.reset {
                flags |= RESET;
            }
        }
        if self.ents[i].disabled {
            flags |= START_DISABLED;
        }
        let name = match scene {
            Some(si) => format!("{}_{}", self.inp.names[si], self.ents[i].id),
            None => self.ents[i].id.clone(),
        };
        self.ir.ents.push(IrEnt {
            name,
            pos,
            yaw,
            instance,
            first_key,
            first_output: 0,
            slot,
            group,
            cls: self.ents[i].cls,
            scene: scene.map_or(NO_SCENE, |s| s as u8),
            noutputs: 0,
            flags,
        });
        self.rows.push(Vec::new());
        Ok(())
    }

    /// The parameter of `input` of class `class` when sent with `param` by an output of type
    /// `from` (`none` without one), and whether it is given.
    fn param(
        &self,
        class: &Class,
        input: &str,
        param: Option<&Value>,
        from: &str,
        scene: Option<usize>,
    ) -> Result<(i32, bool)> {
        let ty = class.inputs.get(input).with_context(|| {
            let known: Vec<&str> = class.inputs.0.iter().map(|x| x.0.as_str()).collect();
            format!("class {} has no input {input:?} (inputs: {})", class.name, known.join(", "))
        })?;
        let (base, optional) = match ty.strip_suffix('?') {
            Some(t) => (t, true),
            None => (ty.as_str(), false),
        };
        match param {
            Some(_) if base == "none" => bail!("input {input:?} takes no parameter"),
            Some(v) if base == "text" => Ok((self.line(v)?, true)),
            Some(v) => Ok((self.value(base, v, scene, None)?, true)),
            // No text: none, not the first text of the project.
            None if base == "text" && optional => Ok((-1, true)),
            // The value of the output goes along.
            None if base == from && base != "none" => Ok((0, false)),
            None if base == "none" || optional => Ok((0, true)),
            None => bail!("input {input:?} needs a parameter ({base})"),
        }
    }

    /// A text parameter: `"@name"` is a text of the project, anything else the text itself,
    /// cut into lines like a subtitle and numbered after the project's texts (once each).
    fn line(&self, v: &Value) -> Result<i32> {
        let s = v.as_str().with_context(|| format!("{v} is not a text"))?;
        if let Some(name) = s.strip_prefix('@') {
            let i = self.inp.texts.iter().position(|t| t.0 == name);
            return Ok(i.with_context(|| format!("the project has no text {name:?}"))? as i32);
        }
        let font = self.inp.font.context("a text needs the project's `font`")?;
        let text =
            wrap(s, SUBTITLE_W / usize::from(font.w)).with_context(|| format!("text {s:?}"))?;
        font::check_text(font, &text).with_context(|| format!("text {s:?}"))?;
        let mut lines = self.lines.borrow_mut();
        let i = match lines.iter().position(|l| *l == text) {
            Some(i) => i,
            None => {
                lines.push(text);
                lines.len() - 1
            }
        };
        Ok((self.inp.texts.len() + i) as i32)
    }

    /// The targets of a message: `(to, entity)`.
    fn targets(&self, target: &str, me: Option<usize>) -> Result<Vec<(u8, usize)>> {
        Ok(match target {
            "!activator" => vec![(TO_ACTIVATOR, usize::from(LOGIC_NONE))],
            "!caller" if me.is_some() => vec![(TO_CALLER, usize::from(LOGIC_NONE))],
            "!self" if me.is_some() => vec![(TO_ENTITY, me.unwrap_or_default())],
            _ => {
                let scene = me.and_then(|m| self.ents[m].scene);
                self.find(target, scene)?.into_iter().map(|t| (TO_ENTITY, t)).collect()
            }
        })
    }

    /// The class that receives a message: the activator is the player or not known yet, and
    /// the caller of a message is the entity that sends it.
    fn receiver(&self, to: u8, ent: usize, me: Option<usize>) -> &'a Class {
        match to {
            TO_ENTITY => self.class(ent),
            TO_CALLER => self.class(me.unwrap_or_default()),
            _ => self.class(0),
        }
    }

    /// `scene test: entity "door"`.
    fn place(&self, i: usize) -> String {
        let e = &self.ents[i];
        match e.scene {
            Some(s) => format!("scene {}: entity {:?}", self.inp.names[s], e.id),
            None if e.name.contains('/') => {
                let panel = e.name.split('/').nth(1).unwrap_or_default();
                format!("panel {panel:?}: {:?}", e.name)
            }
            None => format!("entity {:?}", e.id),
        }
    }

    fn messages(&mut self) -> Result<()> {
        let mut errors = Errors::default();
        for i in 1..self.ents.len() {
            let sent = self.messages_of(i);
            errors.take(sent);
        }
        errors.finish()
    }

    fn messages_of(&mut self, i: usize) -> Result<()> {
        {
            let outputs = self.ents[i].outputs;
            for o in outputs {
                let place = self.place(i);
                let err = || format!("{place}: output {} -> {}.{}", o.on, o.target, o.input);
                let class = self.class(i);
                let from = class
                    .outputs
                    .get(&o.on)
                    .with_context(|| format!("class {} has no such output", class.name))
                    .with_context(err)?;
                for (to, ent) in self.targets(&o.target, Some(i)).with_context(err)? {
                    let recv = self.receiver(to, ent, Some(i));
                    let scene = self.ents[i].scene;
                    let (param, given) = self
                        .param(recv, &o.input, o.param.as_ref(), from, scene)
                        .with_context(err)?;
                    let once = if o.once {
                        self.ir.nonce += 1;
                        self.ir.nonce - 1
                    } else {
                        LOGIC_NONE
                    };
                    self.rows[i].push(IrOutput {
                        param,
                        delay: seconds(o.delay).with_context(err)?,
                        target: ent as u16,
                        once,
                        output: self.inp.classes.output(&o.on).expect("a class has it"),
                        input: self.inp.classes.input(&o.input).expect("a class has it"),
                        to,
                        flags: if given { HAS_PARAM } else { 0 },
                    });
                }
            }
        }
        Ok(())
    }

    fn machines(&mut self) -> Result<()> {
        let inp = self.inp;
        // What the machines refer to by name, all of it first.
        for (name, g) in inp.gamestates {
            for f in &g.flags {
                if self.ir.flags.contains(f) {
                    bail!("gamestate {name:?}: the flag {f:?} is declared twice");
                }
                self.ir.flags.push(f.clone());
            }
            for r in &g.results {
                self.ir.results.push(format!("{name}_{r}"));
            }
        }
        let mut first_state = Vec::new();
        let mut n = 0usize;
        for (_, g) in inp.gamestates {
            first_state.push(n);
            n += g.states.0.len();
        }
        // States of a machine are contiguous.
        let mut errors = Errors::default();
        for (m, (name, g)) in inp.gamestates.iter().enumerate() {
            let r = self.machine(m, name, g, first_state[m]);
            errors.take(r.with_context(|| format!("gamestate {name:?}")));
        }
        errors.finish()?;
        for r in inp.roots {
            let m = inp.gamestates.iter().position(|(n, _)| n == r).expect("every root is loaded");
            self.ir.roots.push(m as u16);
        }
        Ok(())
    }

    fn machine(&mut self, m: usize, name: &str, g: &Gamestate, first_state: usize) -> Result<()> {
        let mut sc =
            Scope { m, name, g, first_state, first_var: self.ir.vars.len(), listen: Vec::new() };
        for (v, init) in &g.vars.0 {
            self.ir.vars.push((format!("{name}_{v}"), *init));
        }
        let start = g
            .states
            .position(&g.start)
            .with_context(|| format!("start: there is no state {:?}", g.start))?;
        self.reachable(g, start)?;
        let groups = self.group_list(&g.loadgroups, &[])?;
        let data = self.state_data(&g.data)?;
        let rules = self.rules(&mut sc, &g.on, None)?;
        for (sname, s) in &g.states.0 {
            let err = || format!("state {sname:?}");
            let run = match &s.run {
                Some(r) => {
                    self.inp.gamestates.iter().position(|(n, _)| n == r).expect("loaded") as u16
                }
                None => LOGIC_NONE,
            };
            let st = IrState {
                name: format!("{name}_{sname}"),
                groups: self.group_list(&s.loadgroups, &g.loadgroups).with_context(err)?,
                data: self.state_data(&s.data).with_context(err)?,
                enter: self.actions(&sc, &s.enter, false).with_context(err)?,
                exit: self.actions(&sc, &s.exit, false).with_context(err)?,
                rules: self.rules(&mut sc, &s.on, s.run.as_deref()).with_context(err)?,
                run,
            };
            self.ir.states.push(st);
        }
        self.listeners(&sc)?;
        self.ir.machines.push(IrMachine {
            name: name.to_string(),
            states: span(first_state, first_state + g.states.0.len())?,
            rules,
            groups,
            data,
            vars: span(sc.first_var, self.ir.vars.len())?,
            start: (first_state + start) as u16,
        });
        Ok(())
    }

    /// Every state must be entered by the start or by a `goto`.
    fn reachable(&self, g: &Gamestate, start: usize) -> Result<()> {
        let gotos = |rules: &[Rule]| -> Vec<String> {
            rules
                .iter()
                .flat_map(|r| &r.actions)
                .filter_map(|a| a.get("goto").and_then(Value::as_str).map(str::to_string))
                .collect()
        };
        let mut seen = vec![false; g.states.0.len()];
        let mut todo = vec![start];
        todo.extend(gotos(&g.on).iter().filter_map(|n| g.states.position(n)));
        while let Some(s) = todo.pop() {
            if !std::mem::replace(&mut seen[s], true) {
                todo.extend(gotos(&g.states.0[s].1.on).iter().filter_map(|n| g.states.position(n)));
            }
        }
        match seen.iter().position(|s| !s) {
            Some(i) => bail!("nothing goes to the state {:?}", g.states.0[i].0),
            None => Ok(()),
        }
    }

    /// `names` may not repeat a group of `outer`, which is loaded already.
    fn group_list(&mut self, names: &[String], outer: &[String]) -> Result<(u16, u8)> {
        let first = self.ir.lists.len();
        for (i, n) in names.iter().enumerate() {
            if outer.contains(n) || names[..i].contains(n) {
                bail!("loadgroup {n:?} is already loaded by this gamestate");
            }
            let g = self.group(n)?;
            self.ir.lists.push(g);
        }
        span(first, self.ir.lists.len())
    }

    fn state_data(&mut self, data: &Map<String, Value>) -> Result<(u16, u8)> {
        let first = self.ir.data.len();
        for (k, v) in data {
            let known = &self.inp.classes.state_data;
            let key = known
                .position(k)
                .with_context(|| format!("data {k:?} is not in classes.json (\"state_data\")"))?;
            let value = self
                .value(&known.0[key].1, v, None, Some(data))
                .with_context(|| format!("data {k:?}"))?;
            self.ir.data.push((value, key as u8));
        }
        span(first, self.ir.data.len())
    }

    fn rules(&mut self, sc: &mut Scope, rules: &[Rule], run: Option<&str>) -> Result<(u16, u8)> {
        let mut out = Vec::new();
        for (i, r) in rules.iter().enumerate() {
            out.push(self.rule(sc, r, run).with_context(|| format!("rule {}", i + 1))?);
        }
        let first = self.ir.rules.len();
        self.ir.rules.extend(out);
        span(first, self.ir.rules.len())
    }

    fn rule(&mut self, sc: &mut Scope, r: &Rule, run: Option<&str>) -> Result<IrRule> {
        let n = [r.output.is_some(), r.var.is_some(), r.result.is_some(), r.after.is_some()];
        if n.iter().filter(|x| **x).count() != 1 {
            bail!("a rule has one of `output`, `var`, `result` or `after`");
        }
        if r.var.is_none() && (r.op.is_some() || r.value.is_some()) {
            bail!("`op` and `value` go with `var`");
        }
        let first_cond = self.ir.conds.len();
        let (mut time, mut arg) = (0, 0u16);
        let kind = if let Some(o) = &r.output {
            arg = sc.listen_id(o)?;
            0
        } else if let Some(v) = &r.var {
            arg = sc.var(v)?;
            if r.op.is_some() || r.value.is_some() {
                let c = compare(1, arg, r.op.as_deref(), r.value)?;
                self.ir.conds.push(c);
            }
            1
        } else if let Some(res) = &r.result {
            let run = run.context("`result` needs a state with `run`")?;
            arg = if res == "*" { LOGIC_NONE } else { self.result(run, res)? };
            2
        } else {
            time = seconds(r.after.unwrap_or_default())?;
            if time == 0 {
                bail!("`after` must be more than 0");
            }
            3
        };
        for c in &r.conds {
            let c = self.cond(sc, c)?;
            self.ir.conds.push(c);
        }
        let conds = span(first_cond, self.ir.conds.len())?;
        Ok(IrRule { time, arg, kind, conds, actions: self.actions(sc, &r.actions, true)? })
    }

    fn cond(&self, sc: &Scope, c: &Cond) -> Result<IrCond> {
        let n = [
            c.flag.is_some(),
            c.var.is_some(),
            c.once.is_some(),
            c.never.is_some(),
            c.scene.is_some(),
        ];
        if n.iter().filter(|x| **x).count() != 1 {
            bail!("a condition has one of `flag`, `var`, `once`, `never` or `scene`");
        }
        if c.flag.is_none() && c.is.is_some() {
            bail!("`is` goes with `flag`");
        }
        if c.var.is_none() && (c.op.is_some() || c.value.is_some()) {
            bail!("`op` and `value` go with `var`");
        }
        if let Some(v) = &c.var {
            return compare(1, sc.var(v)?, c.op.as_deref(), c.value);
        }
        let eq = |op: u8, index: u16, value: i32| IrCond { value, index, op, cmp: 0 };
        if let Some(f) = &c.flag {
            return Ok(eq(0, self.flag(f)?, i32::from(c.is.unwrap_or(true))));
        }
        for (r, want) in [(&c.once, 1), (&c.never, 0)] {
            if let Some(r) = r {
                let (m, res) = r
                    .split_once('.')
                    .with_context(|| format!("{r:?} is not <gamestate>.<result>"))?;
                return Ok(eq(2, self.result(m, res)?, want));
            }
        }
        let scene = self.scene_index(c.scene.as_deref().unwrap_or_default())?;
        Ok(eq(3, 0, scene as i32))
    }

    fn flag(&self, name: &str) -> Result<u16> {
        let i = self.ir.flags.iter().position(|f| f == name);
        Ok(i.with_context(|| format!("the flag {name:?} is not declared"))? as u16)
    }

    fn result(&self, machine: &str, result: &str) -> Result<u16> {
        let mut n = 0;
        for (name, g) in self.inp.gamestates {
            if name == machine {
                let i =
                    g.results.iter().position(|r| r == result).with_context(|| {
                        format!("gamestate {machine:?} has no result {result:?}")
                    })?;
                return Ok((n + i) as u16);
            }
            n += g.results.len();
        }
        bail!("no gamestate {machine:?} is run by the project")
    }

    /// A list of actions; `jumps` when it may end with one that changes the state.
    fn actions(&mut self, sc: &Scope, list: &[Value], jumps: bool) -> Result<(u16, u8)> {
        let first = self.ir.actions.len();
        for (i, a) in list.iter().enumerate() {
            let err = || format!("action {a}");
            let done = self.action(sc, a).with_context(err)?;
            if done.iter().any(|x| x.op >= 6) {
                if !jumps {
                    bail!("{}: not in `enter` or `exit`", err());
                }
                if i + 1 < list.len() {
                    bail!("{}: it must be the last one", err());
                }
            }
            self.ir.actions.extend(done);
        }
        span(first, self.ir.actions.len())
    }

    fn action(&self, sc: &Scope, a: &Value) -> Result<Vec<IrAction>> {
        let simple = |op: u8, target: u16, value: i32| {
            vec![IrAction { value, delay: 0, target, op, input: 0, to: 0 }]
        };
        match a.as_str() {
            Some("snapshot") => return Ok(simple(5, 0, 0)),
            Some("restore") => return Ok(simple(8, 0, 0)),
            Some(s) => bail!("unknown action {s:?}"),
            None => {}
        }
        let o = a.as_object().context("an action is a name or an object")?;
        let name = |k: &str| o[k].as_str().with_context(|| format!("{k:?} takes a name"));
        let keys: Vec<&str> = o.keys().map(String::as_str).collect();
        let int = || {
            let v = o.get("value").and_then(Value::as_i64).and_then(|v| i32::try_from(v).ok());
            v.context("`value` must be a 32-bit integer")
        };
        // The keys in alphabetical order (serde_json).
        match keys.as_slice() {
            ["goto"] => {
                let s = name("goto")?;
                let i = sc.g.states.position(s).with_context(|| format!("no state {s:?}"))?;
                Ok(simple(6, (sc.first_state + i) as u16, 0))
            }
            ["finish"] => Ok(simple(7, self.result(sc.name, name("finish")?)?, 0)),
            ["set_flag"] => Ok(simple(3, self.flag(name("set_flag")?)?, 0)),
            ["clear_flag"] => Ok(simple(4, self.flag(name("clear_flag")?)?, 0)),
            ["set", "value"] => Ok(simple(1, sc.var(name("set")?)?, int()?)),
            ["add", "value"] => Ok(simple(2, sc.var(name("add")?)?, int()?)),
            _ if o.contains_key("send") => {
                if let Some(k) =
                    keys.iter().find(|k| !["send", "input", "param", "delay"].contains(k))
                {
                    bail!("unknown key {k:?}");
                }
                let input = o.get("input").and_then(Value::as_str).context("`input` is missing")?;
                let delay = o.get("delay").map_or(Some(0.0), Value::as_f64);
                let delay = seconds(delay.context("`delay` is not a number")?)?;
                let mut out = Vec::new();
                for (to, ent) in self.targets(name("send")?, None)? {
                    let recv = self.receiver(to, ent, None);
                    let (value, _) = self.param(recv, input, o.get("param"), "none", None)?;
                    out.push(IrAction {
                        value,
                        delay,
                        target: ent as u16,
                        op: 0,
                        input: self.inp.classes.input(input).expect("a class has it"),
                        to,
                    });
                }
                Ok(out)
            }
            _ => bail!("unknown action"),
        }
    }

    /// One message per entity and output the machine listens to.
    fn listeners(&mut self, sc: &Scope) -> Result<()> {
        for (id, spec) in sc.listen.iter().enumerate() {
            let err = || format!("output {spec:?}");
            let (target, output) = spec.rsplit_once('.').with_context(err)?;
            for ent in self.find(target, None).with_context(err)? {
                let class = self.class(ent);
                if class.outputs.get(output).is_none() {
                    bail!("{}: class {} has no output {output:?}", err(), class.name);
                }
                self.rows[ent].push(IrOutput {
                    param: 0,
                    delay: 0,
                    target: sc.m as u16,
                    once: LOGIC_NONE,
                    output: self.inp.classes.output(output).expect("a class has it"),
                    input: id as u8,
                    to: TO_MACHINE,
                    flags: 0,
                });
            }
        }
        Ok(())
    }

    /// Lays the messages out and checks the limits.
    fn finish(&mut self) -> Result<()> {
        for (ent, rows) in self.ir.ents.iter_mut().zip(&self.rows) {
            let first = self.ir.outputs.len();
            self.ir.outputs.extend(rows.iter().cloned());
            let (f, n) = span(first, self.ir.outputs.len())
                .with_context(|| format!("entity {:?}: messages", ent.name))?;
            (ent.first_output, ent.noutputs) = (f, n);
        }
        let l = &self.ir;
        for (what, n, max) in [
            ("entities with a value", l.slots.len(), MAX_VALUES),
            ("messages sent once", usize::from(l.nonce), MAX_ONCE),
            ("variables", l.vars.len(), MAX_VARS),
            ("flags", l.flags.len(), MAX_FLAGS),
            ("results", l.results.len(), MAX_RESULTS),
            ("gamestates of the project", l.roots.len(), MAX_ROOTS),
            ("keys", l.keys.len(), usize::from(u16::MAX)),
        ] {
            if n > max {
                bail!("{n} {what}, more than {max} (E_MAX_*, core/e_config.h)");
            }
        }
        Ok(())
    }
}

/// `index op value`.
fn compare(op: u8, index: u16, cmp: Option<&str>, value: Option<i32>) -> Result<IrCond> {
    let cmp = cmp.unwrap_or("==");
    let i = ["==", "!=", "<", "<=", ">", ">="].iter().position(|c| *c == cmp);
    let i = i.with_context(|| format!("unknown comparison {cmp:?}"))?;
    let value = value.context("`value` is missing")?;
    Ok(IrCond { value, index, op, cmp: i as u8 })
}

/// The machine whose rules are being read.
struct Scope<'a> {
    m: usize,
    name: &'a str,
    g: &'a Gamestate,
    first_state: usize,
    first_var: usize,
    /// The outputs it listens to: the index is the listen id.
    listen: Vec<String>,
}

impl Scope<'_> {
    fn var(&self, name: &str) -> Result<u16> {
        let i = self.g.vars.position(name);
        let i = i.with_context(|| format!("the variable {name:?} is not declared"))?;
        Ok((self.first_var + i) as u16)
    }

    fn listen_id(&mut self, spec: &str) -> Result<u16> {
        let i = self.listen.iter().position(|s| s == spec).unwrap_or_else(|| {
            self.listen.push(spec.to_string());
            self.listen.len() - 1
        });
        if i > 255 {
            bail!("a gamestate listens to more than 256 outputs");
        }
        Ok(i as u16)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn patterns_match() {
        assert!(glob("guard_*", "guard_1") && glob("*", "x") && glob("a*c*", "abcd"));
        assert!(!glob("guard", "guard_1") && !glob("a*c", "abcd") && glob("*_a", "x_a"));
    }

    #[test]
    fn names_become_constants() {
        assert_eq!(snake("FireUser1"), "FIRE_USER1");
        assert_eq!(snake("OutValue"), "OUT_VALUE");
    }
}
