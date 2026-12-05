//! The gamestate editor: on the left the tree of a main gamestate and the states of the one that
//! is shown, on the right a form of what is selected; under it, what the compiler would refuse.

use std::collections::HashSet;
use std::sync::Arc;

use imgui::{StyleVar, TableColumnFlags, TableColumnSetup, TableFlags, Ui};
use serde_json::{Map, Value, json};
use tinyengine_formats::logic::{Cond, Gamestate, MAX_DEPTH, Rule, State};
use tinyengine_formats::write;

use super::Editor;
use super::dialogs::{Dialog, Step, act, button};
use super::properties::{FOOTER, Names, PARAM_TEXT, choose, label, param_type, param_width, typed};
use crate::doc::content::Content;
use crate::doc::gamestate::{Gamestates, Row, What};
use crate::doc::project::{Asset, AssetKind};
use crate::doc::{Kind, files};

const TREE: f32 = 250.0;
const PROBLEMS: f32 = 96.0;
const OPS: [&str; 6] = ["==", "!=", "<", "<=", ">", ">="];
/// Most gamestates a project starts (`E_MAX_GS_STACKS`).
pub(super) const MAX_ROOTS: usize = 4;

/// The gamestate editor of a document.
#[derive(Default)]
pub struct GsState {
    /// The gamestate that is shown; the main one when it does not exist.
    pub machine: String,
    pub row: Row,
    rule: usize,
    /// What a field that is being edited has changed, and the content it was made from: one step
    /// to undo, once the field is left.
    draft: Option<(Arc<Content>, Gamestates)>,
    names: Option<(Vec<usize>, Arc<Names>)>,
}

/// What a name is asked for.
#[derive(Clone)]
pub enum NameOf {
    /// Something of the gamestate, with its name when it has one.
    Thing(What, Option<String>),
    /// A gamestate run by the state.
    Sub(String),
}

#[derive(Clone)]
pub struct GsName {
    doc: usize,
    machine: String,
    of: NameOf,
}

impl GsName {
    pub fn title(&self) -> String {
        let (verb, what) = match &self.of {
            NameOf::Sub(_) => return "New sub-gamestate".into(),
            NameOf::Thing(w, None) => ("New", w),
            NameOf::Thing(w, Some(_)) => ("Rename the", w),
        };
        let what = match what {
            What::State => "state",
            What::Var => "variable",
            What::Result => "result",
            What::Flag => "flag",
        };
        format!("{verb} {what}")
    }
}

#[derive(Clone)]
pub struct RuleForm {
    doc: usize,
    machine: String,
    row: Row,
    /// Its place and what it was, none for a new one.
    old: Option<(usize, String)>,
    pub rule: Rule,
    names: Arc<Names>,
    lists: Lists,
}

/// The names a gamestate can use.
#[derive(Clone, Default)]
struct Lists {
    states: Vec<String>,
    vars: Vec<String>,
    results: Vec<String>,
    /// Those of the sub-gamestate of the state.
    run: Option<Vec<String>>,
    flags: Vec<String>,
    /// `gamestate.result`.
    ends: Vec<String>,
}

fn strings(v: &[String]) -> Vec<String> {
    v.to_vec()
}

fn lists(all: &Gamestates, names: &Names, machine: &str, row: &Row) -> Lists {
    let Some(g) = all.get(machine) else { return Lists::default() };
    let others = names.gamestates.iter().filter(|o| all.get(&o.0).is_none());
    let every: Vec<&(String, Gamestate)> = all.files.iter().chain(others).collect();
    let state = match row {
        Row::State(n) => g.states.get(n),
        _ => None,
    };
    let results = |n: &str| every.iter().find(|x| x.0 == n).map(|x| strings(&x.1.results));
    Lists {
        states: g.states.0.iter().map(|s| s.0.clone()).collect(),
        vars: g.vars.0.iter().map(|v| v.0.clone()).collect(),
        results: strings(&g.results),
        run: state.and_then(|s| s.run.as_deref()).map(|r| results(r).unwrap_or_default()),
        flags: every.iter().flat_map(|x| strings(&x.1.flags)).collect(),
        ends: every
            .iter()
            .flat_map(|x| x.1.results.iter().map(|r| format!("{}.{r}", x.0)).collect::<Vec<_>>())
            .collect(),
    }
}

fn text(g: &Gamestates) -> String {
    g.files.iter().map(|f| f.0.clone() + &write::to_text(&f.1).unwrap_or_default()).collect()
}

fn rule_text(r: &Rule) -> String {
    serde_json::to_string(r).unwrap_or_default()
}

// --- what is read in the tables ---------------------------------------------------------

fn compared(op: &Option<String>, value: Option<i32>) -> String {
    format!("{} {}", op.as_deref().unwrap_or("=="), value.unwrap_or(0))
}

fn when(r: &Rule) -> String {
    if let Some(o) = &r.output {
        o.clone()
    } else if let Some(v) = &r.var {
        match r.op.is_some() || r.value.is_some() {
            true => format!("{v} {}", compared(&r.op, r.value)),
            false => format!("{v} is written"),
        }
    } else if let Some(x) = &r.result {
        if x == "*" { "any result".into() } else { format!("result {x}") }
    } else {
        format!("after {} s", r.after.unwrap_or(0.0))
    }
}

fn condition(c: &Cond) -> String {
    if let Some(f) = &c.flag {
        format!("{}{f}", if c.is == Some(false) { "not " } else { "" })
    } else if let Some(v) = &c.var {
        format!("{v} {}", compared(&c.op, c.value))
    } else if let Some(x) = &c.once {
        format!("once {x}")
    } else if let Some(x) = &c.never {
        format!("never {x}")
    } else {
        format!("in {}", c.scene.as_deref().unwrap_or("?"))
    }
}

fn field<'a>(a: &'a Value, k: &str) -> &'a str {
    a.get(k).and_then(Value::as_str).unwrap_or_default()
}

fn action(a: &Value) -> String {
    if let Some(s) = a.as_str() {
        return s.to_string();
    }
    let value = a.get("value").map_or("?".into(), Value::to_string);
    for (k, shown) in
        [("goto", "go to "), ("finish", "finish "), ("set_flag", "set "), ("clear_flag", "clear ")]
    {
        if a.get(k).is_some() {
            return format!("{shown}{}", field(a, k));
        }
    }
    if a.get("set").is_some() {
        return format!("{} = {value}", field(a, "set"));
    }
    if a.get("add").is_some() {
        return format!("{} += {value}", field(a, "add"));
    }
    format!("{}.{}", field(a, "send"), field(a, "input"))
}

// --- fields -----------------------------------------------------------------------------

/// A choice among names. One that does not exist stays, and is a problem.
fn pick(ui: &Ui, id: &str, value: &mut String, list: &[String], width: f32) {
    ui.set_next_item_width(width);
    if let Some(_c) = ui.begin_combo(id, value.as_str()) {
        for n in list {
            if ui.selectable_config(n).selected(n == value).build() {
                value.clone_from(n);
            }
        }
    }
}

fn pick_op(ui: &Ui, op: &mut Option<String>, value: &mut Option<i32>) {
    let mut o = op.clone().unwrap_or_else(|| "==".into());
    let before = o.clone();
    pick(ui, "##op", &mut o, &OPS.map(String::from), 60.0);
    if o != before {
        *op = Some(o);
    }
    ui.same_line();
    ui.set_next_item_width(110.0);
    let mut v = value.unwrap_or(0);
    if ui.input_int("##value", &mut v).build() || value.is_none() {
        *value = Some(v);
    }
}

/// Buttons that order a list. Returns what is asked of the item.
enum Order {
    Up,
    Down,
    Remove,
}

fn order(ui: &Ui) -> Option<Order> {
    let mut out = None;
    for (n, o) in [("Up", Order::Up), ("Down", Order::Down), ("Remove", Order::Remove)] {
        if ui.small_button(n) {
            out = Some(o);
        }
        ui.same_line();
    }
    ui.new_line();
    out
}

fn reorder<T>(list: &mut Vec<T>, i: usize, o: Order) {
    match o {
        Order::Up if i > 0 => list.swap(i, i - 1),
        Order::Down if i + 1 < list.len() => list.swap(i, i + 1),
        Order::Remove => drop(list.remove(i)),
        _ => {}
    }
}

const ACTIONS: [(&str, &str); 9] = [
    ("send", "Send"),
    ("set", "Set variable"),
    ("add", "Add to variable"),
    ("set_flag", "Set flag"),
    ("clear_flag", "Clear flag"),
    ("snapshot", "Snapshot"),
    ("goto", "Go to state"),
    ("finish", "Finish"),
    ("restore", "Restore snapshot"),
];

fn kind(a: &Value) -> &'static str {
    let is = |k: &str| a.as_str() == Some(k) || a.get(k).is_some();
    ACTIONS.iter().find(|k| is(k.0)).map_or("send", |k| k.0)
}

/// It must be the last one, and not in enter nor exit.
fn jumps(a: &Value) -> bool {
    matches!(kind(a), "goto" | "finish" | "restore")
}

fn new_action(k: &str, l: &Lists) -> Value {
    let first = |v: &[String]| v.first().cloned().unwrap_or_default();
    match k {
        "send" => json!({ "send": "", "input": "" }),
        "set" | "add" => json!({ k: first(&l.vars), "value": i32::from(k == "add") }),
        "set_flag" | "clear_flag" => json!({ k: first(&l.flags) }),
        "goto" => json!({ k: first(&l.states) }),
        "finish" => json!({ k: first(&l.results) }),
        _ => json!(k),
    }
}

fn targets(names: &Names) -> Vec<String> {
    let all = names.targets.iter().chain(&names.far).map(|t| t.0.clone());
    std::iter::once("!player".to_string()).chain(all).collect()
}

fn actions(ui: &Ui, id: &str, list: &mut Vec<Value>, l: &Lists, names: &Names, last: bool) {
    let _id = ui.push_id(id);
    let mut asked = None;
    for (i, a) in list.iter_mut().enumerate() {
        let _id = ui.push_id_usize(i);
        let k = kind(a);
        ui.set_next_item_width(140.0);
        let shown = ACTIONS.iter().find(|x| x.0 == k).map_or("", |x| x.1);
        if let Some(_c) = ui.begin_combo("##kind", shown) {
            for (n, what) in ACTIONS {
                let fits = last || !matches!(n, "goto" | "finish" | "restore");
                if fits && ui.selectable_config(what).selected(n == k).build() && n != k {
                    *a = new_action(n, l);
                }
            }
        }
        let k = kind(a);
        ui.same_line();
        if let Some(o) = a.as_object_mut() {
            match k {
                "send" => send(ui, o, names),
                _ => {
                    let from = match k {
                        "set" | "add" => &l.vars,
                        "goto" => &l.states,
                        "finish" => &l.results,
                        _ => &l.flags,
                    };
                    let mut name = o.get(k).and_then(Value::as_str).unwrap_or_default().to_string();
                    pick(ui, "##name", &mut name, from, 200.0);
                    if o.get(k).and_then(Value::as_str) != Some(&name) {
                        o.insert(k.into(), json!(name));
                    }
                    if matches!(k, "set" | "add") {
                        ui.same_line();
                        ui.set_next_item_width(110.0);
                        let mut v = o.get("value").and_then(Value::as_i64).unwrap_or(0) as i32;
                        if ui.input_int("##value", &mut v).build() {
                            o.insert("value".into(), json!(v));
                        }
                    }
                    ui.same_line();
                }
            }
        }
        if let Some(o) = order(ui) {
            asked = Some((i, o));
        }
    }
    if let Some((i, o)) = asked {
        reorder(list, i, o);
    }
    if ui.small_button("Add action") {
        // What ends the list stays at its end.
        let at = list.iter().position(jumps).unwrap_or(list.len());
        list.insert(at, new_action("send", l));
    }
}

fn send(ui: &Ui, o: &mut Map<String, Value>, names: &Names) {
    let get = |o: &Map<String, Value>, k: &str| {
        o.get(k).and_then(Value::as_str).unwrap_or_default().to_string()
    };
    let (mut target, mut input) = (get(o, "send"), get(o, "input"));
    let before = (target.clone(), input.clone());
    ui.set_next_item_width(200.0);
    choose(ui, "target", &mut target, &targets(names));
    let classes = names.classes_of(&target);
    let inputs = match classes.is_empty() {
        true => Vec::new(),
        false => names.inputs_of_classes(&classes),
    };
    ui.same_line();
    let list: Vec<String> = inputs.iter().map(|i| i.0.clone()).collect();
    pick(ui, "##input", &mut input, &list, 150.0);
    if target != before.0 {
        o.insert("send".into(), json!(target));
    }
    if input != before.1 {
        o.insert("input".into(), json!(input));
        o.remove("param");
    }
    let ty = inputs.iter().find(|i| i.0 == input).map_or("none", |i| i.1.as_str());
    ui.indent_by(24.0);
    if ty != "none" {
        let mut given = o.contains_key("param");
        if ui.checkbox("Parameter", &mut given) {
            match given {
                true => drop(o.insert("param".into(), Value::Null)),
                false => drop(o.remove("param")),
            }
        }
        ui.same_line();
        if let Some(p) = o.get_mut("param") {
            ui.set_next_item_width(param_width(ty));
            typed(ui, "param", param_type(ty), p, names, "");
            ui.same_line();
        }
    }
    let mut delay = o.get("delay").and_then(Value::as_f64).unwrap_or(0.0);
    ui.set_next_item_width(70.0);
    if ui.input_scalar("Delay (s)", &mut delay).display_format("%.2f").build() {
        match delay == 0.0 {
            true => drop(o.remove("delay")),
            false => drop(o.insert("delay".into(), json!(delay))),
        }
    }
    ui.unindent_by(24.0);
    ui.same_line();
}

fn no_cond() -> Cond {
    Cond {
        flag: None,
        is: None,
        var: None,
        op: None,
        value: None,
        once: None,
        never: None,
        scene: None,
    }
}

fn conditions(ui: &Ui, list: &mut Vec<Cond>, l: &Lists, names: &Names) {
    const KINDS: [&str; 5] = ["Flag", "Variable", "Once", "Never", "Scene"];
    let mut asked = None;
    let scenes: Vec<String> = names.scenes.keys().cloned().collect();
    for (i, c) in list.iter_mut().enumerate() {
        let _id = ui.push_id_usize(i);
        let given = [c.flag.is_some(), c.var.is_some(), c.once.is_some(), c.never.is_some()];
        let k = given.iter().position(|g| *g).unwrap_or(4);
        ui.set_next_item_width(100.0);
        if let Some(_c) = ui.begin_combo("##kind", KINDS[k]) {
            for (n, what) in KINDS.into_iter().enumerate() {
                if ui.selectable_config(what).selected(n == k).build() && n != k {
                    let first = |v: &[String]| Some(v.first().cloned().unwrap_or_default());
                    *c = match n {
                        0 => Cond { flag: first(&l.flags), ..no_cond() },
                        1 => Cond { var: first(&l.vars), value: Some(0), ..no_cond() },
                        2 => Cond { once: first(&l.ends), ..no_cond() },
                        3 => Cond { never: first(&l.ends), ..no_cond() },
                        _ => Cond { scene: first(&scenes), ..no_cond() },
                    };
                }
            }
        }
        ui.same_line();
        if let Some(f) = &mut c.flag {
            pick(ui, "##name", f, &l.flags, 220.0);
            ui.same_line();
            let mut set = c.is != Some(false);
            if ui.checkbox("is set", &mut set) {
                c.is = (!set).then_some(false);
            }
        } else if let Some(v) = &mut c.var {
            pick(ui, "##name", v, &l.vars, 160.0);
            ui.same_line();
            pick_op(ui, &mut c.op, &mut c.value);
        } else if let Some(e) = c.once.as_mut().or(c.never.as_mut()) {
            pick(ui, "##name", e, &l.ends, 260.0);
        } else {
            pick(ui, "##name", c.scene.get_or_insert_default(), &scenes, 220.0);
        }
        ui.same_line();
        if let Some(o) = order(ui) {
            asked = Some((i, o));
        }
    }
    if let Some((i, o)) = asked {
        reorder(list, i, o);
    }
    if ui.small_button("Add condition") {
        let first = l.flags.first().cloned().unwrap_or_default();
        list.push(Cond { flag: Some(first), ..no_cond() });
    }
}

fn loadgroups(ui: &Ui, list: &mut Vec<String>, names: &Names) {
    let _id = ui.push_id("loadgroups");
    let all = names.groups();
    let mut gone = None;
    for (i, g) in list.iter_mut().enumerate() {
        let _id = ui.push_id_usize(i);
        pick(ui, "##group", g, &all, 260.0);
        ui.same_line();
        if ui.small_button("Remove") {
            gone = Some(i);
        }
    }
    if let Some(i) = gone {
        list.remove(i);
    }
    let free = all.iter().find(|g| !list.contains(g)).cloned();
    let _d = ui.begin_disabled(free.is_none());
    if ui.small_button("Add loadgroup") {
        list.extend(free);
    }
}

fn data(ui: &Ui, d: &mut Map<String, Value>, names: &Names) {
    let _id = ui.push_id("data");
    for (k, ty) in &names.classes.state_data.0 {
        let _id = ui.push_id(k.as_str());
        let mut given = d.contains_key(k);
        if ui.checkbox(k, &mut given) {
            match given {
                true => drop(d.insert(k.clone(), start_value(ty))),
                false => drop(d.remove(k)),
            }
        }
        if let Some(v) = d.get_mut(k) {
            ui.same_line_with_pos(150.0);
            ui.set_next_item_width(260.0);
            typed(ui, k, ty, v, names, "");
        }
    }
}

fn start_value(ty: &str) -> Value {
    match ty {
        "int" | "fixed" => json!(0),
        "bool" => json!(false),
        _ => json!(""),
    }
}

/// A small button.
fn small(ui: &Ui, text: &str) -> bool {
    let b = ui.small_button(text);
    #[cfg(test)]
    super::tests::record_item(ui, text);
    b
}

fn title(ui: &Ui, text: &str) {
    ui.spacing();
    ui.separator();
    ui.text_colored([0.55, 0.75, 1.0, 1.0], text);
}

// --- what the compiler refuses ----------------------------------------------------------

type Problem = (String, Row, String);

fn problems(all: &Gamestates, names: &Names) -> Vec<Problem> {
    let mut out = Vec::new();
    let others = names.gamestates.iter().filter(|o| all.get(&o.0).is_none());
    let others: Vec<&(String, Gamestate)> = others.collect();
    let tree = all.tree();
    let mut flags = HashSet::new();
    let every = tree.iter().filter_map(|t| all.get(&t.1));
    for f in every.chain(others.iter().map(|o| &o.1)).flat_map(|g| &g.flags) {
        if !flags.insert(f) {
            out.push((all.main().into(), Row::General, format!("the flag {f} is declared twice")));
        }
    }
    chain(all, all.main(), &mut Vec::new(), &mut out);
    for (_, m) in &tree {
        let Some(g) = all.get(m) else { continue };
        let mut say = |row: &Row, t: String| out.push((m.clone(), row.clone(), t));
        if *m != all.main() && !g.flags.is_empty() {
            say(&Row::General, "only a main gamestate declares flags".into());
        }
        if let Some(o) = others.iter().find(|o| crate::doc::gamestate::runs(&o.1).any(|r| r == m)) {
            say(&Row::General, format!("{} runs it as well", o.0));
        }
        if g.states.get(&g.start).is_none() {
            say(&Row::General, format!("the start state {} does not exist", g.start));
        }
        groups(&g.loadgroups, &[], names, &mut |t| say(&Row::General, t));
        values(&g.data, names, &mut |t| say(&Row::General, t));
        let l = lists(all, names, m, &Row::All);
        for (i, r) in g.on.iter().enumerate() {
            rule_problems(r, &l, names, &mut |t| say(&Row::All, format!("rule {}: {t}", i + 1)));
        }
        let reached = reached(g);
        for (n, s) in &g.states.0 {
            let row = Row::State(n.clone());
            let l = lists(all, names, m, &row);
            if !reached.contains(n.as_str()) {
                say(&row, "nothing goes to this state".into());
            }
            groups(&s.loadgroups, &g.loadgroups, names, &mut |t| say(&row, t));
            values(&s.data, names, &mut |t| say(&row, t));
            for (what, list) in [("enter", &s.enter), ("exit", &s.exit)] {
                action_problems(list, &l, names, false, &mut |t| say(&row, format!("{what}: {t}")));
            }
            for (i, r) in s.on.iter().enumerate() {
                let mut say = |t| say(&row, format!("rule {}: {t}", i + 1));
                rule_problems(r, &l, names, &mut say);
            }
        }
    }
    out
}

/// The chains of gamestates that run one another.
fn chain(all: &Gamestates, name: &str, above: &mut Vec<String>, out: &mut Vec<Problem>) {
    let Some(g) = all.get(name) else { return };
    above.push(name.to_string());
    for (state, s) in &g.states.0 {
        let Some(run) = &s.run else { continue };
        let row = Row::State(state.clone());
        let say = match (above.contains(run), all.get(run)) {
            (true, _) => Some(format!("{run} ends up running itself")),
            (_, None) => Some(format!("there is no gamestate {run}")),
            _ if above.len() == MAX_DEPTH => {
                Some(format!("more than {MAX_DEPTH} gamestates run one another"))
            }
            _ => None,
        };
        match say {
            Some(t) if out.iter().all(|o| o.2 != t || o.0 != name) => {
                out.push((name.to_string(), row, t));
            }
            Some(_) => {}
            None => chain(all, run, above, out),
        }
    }
    above.pop();
}

fn reached(g: &Gamestate) -> HashSet<&str> {
    let gotos = |rules: &'_ [Rule]| -> Vec<String> {
        let all = rules.iter().flat_map(|r| &r.actions);
        all.filter_map(|a| a.get("goto")?.as_str().map(str::to_string)).collect()
    };
    let mut todo = gotos(&g.on);
    todo.push(g.start.clone());
    let mut seen = HashSet::new();
    while let Some(n) = todo.pop() {
        if let Some((name, s)) = g.states.0.iter().find(|s| s.0 == n)
            && seen.insert(name.as_str())
        {
            todo.extend(gotos(&s.on));
        }
    }
    seen
}

fn groups(list: &[String], outer: &[String], names: &Names, say: &mut dyn FnMut(String)) {
    let all = names.groups();
    for (i, g) in list.iter().enumerate() {
        if !all.contains(g) {
            say(format!("the loadgroup {g} does not exist"));
        } else if outer.contains(g) || list[..i].contains(g) {
            say(format!("the loadgroup {g} is already loaded by this gamestate"));
        }
    }
}

fn values(d: &Map<String, Value>, names: &Names, say: &mut dyn FnMut(String)) {
    for (k, v) in d {
        match names.classes.state_data.get(k) {
            None => say(format!("the data {k} is not in classes.json")),
            Some(ty) => value_problem(ty, v, names, &mut |t| say(format!("{k}: {t}"))),
        }
    }
}

fn value_problem(ty: &str, v: &Value, names: &Names, say: &mut dyn FnMut(String)) {
    let Some(s) = v.as_str() else {
        if v.is_null() {
            say("a value is missing".into());
        }
        return;
    };
    if ty == PARAM_TEXT {
        // The compiler checks the font and the length.
        match s.strip_prefix('@') {
            Some(n) if !names.texts.iter().any(|t| t == n) => {
                say(format!("the text {n:?} does not exist"));
            }
            None if s.trim().is_empty() => say("the text is empty".into()),
            _ => {}
        }
    } else if ty == "entity" {
        let n = if s.is_empty() { 0 } else { names.classes_of(s).len() };
        if n != 1 {
            say(format!("{s:?} names {n} entities, expected one"));
        }
    } else if names.list(ty, "").is_some_and(|l| ty != "spawn" && !l.iter().any(|x| x == s)) {
        say(format!("{ty} {s:?} does not exist"));
    }
}

fn known(what: &str, n: &str, list: &[String], say: &mut dyn FnMut(String)) {
    if !list.iter().any(|x| x == n) {
        say(format!("the {what} {n:?} does not exist"));
    }
}

fn rule_problems(r: &Rule, l: &Lists, names: &Names, say: &mut dyn FnMut(String)) {
    if let Some(o) = &r.output {
        match o.rsplit_once('.') {
            None => say("choose an output".into()),
            Some((t, out)) => {
                let found = names.classes_of(t);
                if found.is_empty() {
                    say(format!("no entity is named {t:?}"));
                }
                let without = found
                    .iter()
                    .find(|c| names.classes.find(c).is_ok_and(|c| c.1.outputs.get(out).is_none()));
                if let Some(c) = without {
                    say(format!("the class {c} has no output {out:?}"));
                }
            }
        }
    } else if let Some(v) = &r.var {
        known("variable", v, &l.vars, say);
    } else if let Some(x) = &r.result {
        match &l.run {
            None => say("a result needs a state that runs a gamestate".into()),
            Some(list) if x != "*" => known("result", x, list, say),
            _ => {}
        }
    } else if r.after.unwrap_or(0.0) <= 0.0 {
        say("the time must be more than 0".into());
    }
    for c in &r.conds {
        if let Some(f) = &c.flag {
            known("flag", f, &l.flags, say);
        } else if let Some(v) = &c.var {
            known("variable", v, &l.vars, say);
        } else if let Some(e) = c.once.as_ref().or(c.never.as_ref()) {
            known("result", e, &l.ends, say);
        } else if !names.scenes.contains_key(c.scene.as_deref().unwrap_or_default()) {
            say(format!("the scene {:?} does not exist", c.scene.as_deref().unwrap_or_default()));
        }
    }
    action_problems(&r.actions, l, names, true, say);
}

fn action_problems(
    list: &[Value],
    l: &Lists,
    names: &Names,
    last: bool,
    say: &mut dyn FnMut(String),
) {
    for (i, a) in list.iter().enumerate() {
        if jumps(a) && !last {
            say(format!("{}: not on enter nor on exit", action(a)));
        } else if jumps(a) && i + 1 < list.len() {
            say(format!("{}: it must be the last action", action(a)));
        }
        let k = kind(a);
        match k {
            "goto" => known("state", field(a, k), &l.states, say),
            "finish" => known("result", field(a, k), &l.results, say),
            "set" | "add" => known("variable", field(a, k), &l.vars, say),
            "set_flag" | "clear_flag" => known("flag", field(a, k), &l.flags, say),
            "send" => {
                let (t, input) = (field(a, "send"), field(a, "input"));
                let found = names.classes_of(t);
                if found.is_empty() {
                    say(format!("no entity is named {t:?}"));
                }
                let mut seen = HashSet::new();
                for c in found.into_iter().filter(|c| seen.insert(c.to_string())) {
                    let Ok((_, class)) = names.classes.find(c) else { continue };
                    match (class.inputs.get(input), a.get("param")) {
                        (None, _) => say(format!("the class {c} has no input {input:?}")),
                        (Some(ty), Some(v)) if ty == "none" => {
                            say(format!("{input} takes no parameter, {v} is given"));
                        }
                        (Some(ty), Some(v)) => {
                            value_problem(param_type(ty).trim_end_matches('?'), v, names, say);
                        }
                        (Some(ty), None) if ty != "none" && !ty.ends_with('?') => {
                            say(format!("{input} needs a parameter"));
                        }
                        _ => {}
                    }
                }
            }
            _ => {}
        }
    }
}

// --- the editor -------------------------------------------------------------------------

impl Editor {
    pub(super) fn gamestates_of(&self, id: usize) -> Option<Gamestates> {
        match &*self.docs.get(id)?.history.now {
            Content::Gamestate(g) => Some(g.clone()),
            _ => None,
        }
    }

    /// Writes what fields that are being edited have changed.
    pub(super) fn flush_gamestates(&mut self) {
        self.flush_timelines();
        self.flush_settings();
        self.flush_material();
        self.flush_profile();
        self.flush_panels();
        for (id, s) in &mut self.gamestates {
            let Some((from, g)) = s.draft.take() else { continue };
            if let Some(d) = self.docs.get_mut(*id).filter(|d| Arc::ptr_eq(&d.history.now, &from)) {
                d.history.edit(|c| *c = Content::Gamestate(g));
            }
        }
    }

    fn edit_gamestates(
        &mut self,
        id: usize,
        f: impl FnOnce(&mut Gamestates) -> anyhow::Result<()>,
    ) -> bool {
        self.flush_gamestates();
        let Some(mut g) = self.gamestates_of(id) else { return false };
        let r = f(&mut g);
        if self.report(r).is_none() {
            return false;
        }
        if let Some(d) = self.docs.get_mut(id) {
            d.history.edit(|c| *c = Content::Gamestate(g));
        }
        true
    }

    pub(super) fn show_gamestate(&mut self, id: usize, name: &str) {
        let s = self.gamestates.entry(id).or_default();
        (s.machine, s.row) = (name.to_string(), Row::General);
    }

    fn gs_names(&self, id: usize, s: &mut GsState) -> Arc<Names> {
        let mut stamp = vec![self.project.as_ref().map_or(0, |p| p.revision as usize)];
        let docs = self.docs.list.iter().filter(|d| d.kind != Kind::Texture);
        stamp.extend(docs.map(|d| Arc::as_ptr(&d.history.now) as *const u8 as usize));
        match &s.names {
            Some((at, n)) if *at == stamp => n.clone(),
            _ => {
                let n = Arc::new(Names::of_gamestate(self, id));
                s.names = Some((stamp, n.clone()));
                n
            }
        }
    }

    pub(super) fn gamestate_editor(&mut self, ui: &Ui, id: usize, [w, h]: [f32; 2]) -> String {
        let Some(d) = self.docs.get(id) else { return String::new() };
        let (now, file) = (d.history.now.clone(), d.path.clone());
        let Content::Gamestate(saved) = &*now else { return String::new() };
        let mut s = self.gamestates.remove(&id).unwrap_or_default();
        let draft = s.draft.take().filter(|x| Arc::ptr_eq(&x.0, &now));
        let mut g = draft.map_or_else(|| saved.clone(), |x| x.1);
        if g.get(&s.machine).is_none() {
            (s.machine, s.row) = (g.main().to_string(), Row::General);
        }
        let exists = |n: &str| g.get(&s.machine).is_some_and(|m| m.states.get(n).is_some());
        if matches!(&s.row, Row::State(n) if !exists(n)) {
            s.row = Row::General;
        }
        let names = self.gs_names(id, &mut s);
        let _p = ui.push_style_var(StyleVar::WindowPadding([10.0, 10.0]));
        let _i = ui.push_style_var(StyleVar::ItemSpacing([6.0, 5.0]));
        ui.child_window("tree")
            .size([TREE, h])
            .border(true)
            .build(|| self.gs_tree(ui, id, &mut s, &g));
        ui.same_line_with_spacing(0.0, 0.0);
        let found = problems(&g, &names);
        ui.child_window("right").size([(w - TREE).max(64.0), h]).build(|| {
            let bottom = if found.is_empty() { 0.0 } else { PROBLEMS };
            ui.child_window("form").size([0.0, -bottom]).always_use_window_padding(true).build(
                || match s.row.clone() {
                    Row::General => self.gs_general(ui, id, &s, &mut g, &names),
                    _ => self.gs_state(ui, id, &mut s, &mut g, &names, &file),
                },
            );
            if !found.is_empty() {
                ui.child_window("problems").border(true).build(|| {
                    for (k, (m, row, t)) in found.iter().enumerate() {
                        let place = match row {
                            Row::General => "General",
                            Row::All => "(all states)",
                            Row::State(n) => n,
                        };
                        let c = ui.push_style_color(imgui::StyleColor::Text, [1.0, 0.45, 0.4, 1.0]);
                        if ui.selectable(format!("{m} / {place}: {t}##{k}")) {
                            (s.machine, s.row) = (m.clone(), row.clone());
                        }
                        c.pop();
                        #[cfg(test)]
                        super::tests::record_item(ui, &format!("problem {k}"));
                    }
                });
            }
        });
        // A dialog a button opened may have changed the document.
        let same = self.docs.get(id).is_some_and(|d| Arc::ptr_eq(&d.history.now, &now));
        if same && text(&g) != text(saved) {
            if ui.is_any_item_active() {
                s.draft = Some((now.clone(), g));
            } else if let Some(d) = self.docs.get_mut(id) {
                d.history.edit(|c| *c = Content::Gamestate(g));
            }
        }
        let status = match &s.row {
            Row::State(n) => format!("{} > {n}", s.machine),
            _ => s.machine.clone(),
        };
        self.gamestates.insert(id, s);
        status
    }

    fn ask_name(&mut self, id: usize, machine: &str, of: NameOf) {
        let name = match &of {
            NameOf::Thing(_, Some(n)) => n.clone(),
            _ => String::new(),
        };
        let n = GsName { doc: id, machine: machine.to_string(), of };
        self.dialog = Some(Dialog::GsName(Box::new(n), name));
    }

    /// The name of a dialog was accepted.
    pub(super) fn gs_named(&mut self, n: GsName, name: &str) {
        let Some(file) = self.docs.get(n.doc).map(|d| d.path.clone()) else { return };
        let m = n.machine.clone();
        let done = self.edit_gamestates(n.doc, |g| match &n.of {
            NameOf::Thing(what, None) => g.add(&m, *what, name),
            NameOf::Thing(what, Some(old)) => g.rename(&m, *what, old, name),
            NameOf::Sub(state) => g.add_sub(&file, &m, state, name),
        });
        if !done {
            return;
        }
        let s = self.gamestates.entry(n.doc).or_default();
        match n.of {
            NameOf::Thing(What::State, _) => s.row = Row::State(name.to_string()),
            NameOf::Sub(_) => (s.machine, s.row) = (name.to_string(), Row::General),
            _ => {}
        }
    }

    fn gs_tree(&mut self, ui: &Ui, id: usize, s: &mut GsState, g: &Gamestates) {
        ui.text_disabled("Gamestates");
        for (depth, n) in g.tree() {
            let pad = "  ".repeat(depth);
            let missing = if g.get(&n).is_none() { " (no file)" } else { "" };
            let item = ui.selectable_config(format!("{pad}{n}{missing}##m{n}"));
            if item.selected(n == s.machine).disabled(!missing.is_empty()).build() {
                (s.machine, s.row) = (n, Row::General);
            }
        }
        let loose = g.unattached();
        if !loose.is_empty() {
            ui.text_disabled("Unattached");
            for n in loose {
                if ui.selectable_config(format!("  {n}##u{n}")).selected(n == s.machine).build() {
                    (s.machine, s.row) = (n, Row::General);
                }
            }
        }
        ui.separator();
        ui.text_disabled(format!("States of {}", s.machine));
        let Some(m) = g.get(&s.machine) else { return };
        let states = m.states.0.iter().map(|x| Row::State(x.0.clone()));
        let rows = [Row::General, Row::All].into_iter().chain(states);
        for (k, row) in rows.enumerate() {
            let shown = match &row {
                Row::General => "General".to_string(),
                Row::All => "(all states)".into(),
                Row::State(n) if *n == m.start => format!("{n}  (start)"),
                Row::State(n) => n.clone(),
            };
            let item = ui.selectable_config(format!("{shown}##r{k}")).selected(row == s.row);
            if item.build() {
                (s.row, s.rule) = (row.clone(), 0);
            }
            #[cfg(test)]
            super::tests::record_item(ui, &shown);
        }
        ui.spacing();
        if button(ui, "New state") {
            self.ask_name(id, &s.machine, NameOf::Thing(What::State, None));
        }
        if let Row::State(n) = s.row.clone() {
            if button(ui, "Rename") {
                self.ask_name(id, &s.machine, NameOf::Thing(What::State, Some(n.clone())));
            }
            ui.same_line();
            if button(ui, "Delete") {
                let machine = s.machine.clone();
                self.edit_gamestates(id, |g| {
                    if let Some(m) = g.get_mut(&machine) {
                        m.states.0.retain(|x| x.0 != n);
                    }
                    Ok(())
                });
            }
        }
    }

    fn gs_general(&mut self, ui: &Ui, id: usize, s: &GsState, g: &mut Gamestates, names: &Names) {
        let main = s.machine == g.main();
        let machine = s.machine.clone();
        ui.text(&machine);
        ui.same_line();
        let asset = Asset { kind: AssetKind::Gamestate, name: machine.clone() };
        if ui.small_button("Rename file") {
            self.flush_gamestates();
            self.dialog = Some(Dialog::Rename(asset.clone(), machine.clone()));
        }
        ui.same_line();
        if ui.small_button("Delete file")
            && let Some(p) = &self.project
        {
            let users = files::users(p, &asset);
            if let Some(users) = self.report(users) {
                self.dialog = Some(Dialog::Delete(asset, users));
            }
        }
        if main {
            self.gs_started(ui, &machine, names);
        }
        let Some(m) = g.get_mut(&machine) else { return };
        let states: Vec<String> = m.states.0.iter().map(|x| x.0.clone()).collect();
        label(ui, "Start state");
        pick(ui, "##start", &mut m.start, &states, 260.0);

        title(ui, "Variables");
        let mut gone = None;
        for (k, (n, v)) in m.vars.0.iter_mut().enumerate() {
            let _id = ui.push_id_usize(k);
            ui.align_text_to_frame_padding();
            ui.text(n.as_str());
            ui.same_line_with_pos(190.0);
            ui.set_next_item_width(130.0);
            ui.input_int("##value", v).build();
            #[cfg(test)]
            super::tests::record(&format!("variable {n}"), ui.item_rect_min().map(|x| x + 12.0));
            ui.same_line();
            if ui.small_button("Rename") {
                self.ask_name(id, &machine, NameOf::Thing(What::Var, Some(n.clone())));
            }
            ui.same_line();
            if ui.small_button("Remove") {
                gone = Some(k);
            }
        }
        if let Some(k) = gone {
            m.vars.0.remove(k);
        }
        if small(ui, "New variable") {
            self.ask_name(id, &machine, NameOf::Thing(What::Var, None));
        }
        let mut list = |what: What, shown: &str, new: &str, list: &mut Vec<String>| {
            title(ui, shown);
            let _id = ui.push_id(shown);
            let mut gone = None;
            for (k, n) in list.iter().enumerate() {
                let _id = ui.push_id_usize(k);
                ui.text(n);
                ui.same_line_with_pos(190.0);
                let rename = ui.small_button("Rename");
                #[cfg(test)]
                super::tests::record_item(
                    ui,
                    &format!("Rename {} {n}", new.trim_start_matches("New ")),
                );
                if rename {
                    self.ask_name(id, &machine, NameOf::Thing(what, Some(n.clone())));
                }
                ui.same_line();
                if ui.small_button("Remove") {
                    gone = Some(k);
                }
            }
            if let Some(k) = gone {
                list.remove(k);
            }
            if small(ui, new) {
                self.ask_name(id, &machine, NameOf::Thing(what, None));
            }
        };
        list(What::Result, "Results", "New result", &mut m.results);
        if main || !m.flags.is_empty() {
            list(What::Flag, "Flags (of every gamestate)", "New flag", &mut m.flags);
        }
        title(ui, "Loadgroups");
        loadgroups(ui, &mut m.loadgroups, names);
        title(ui, "Data");
        data(ui, &mut m.data, names);
    }

    /// When a main gamestate is started: with every game (the project's file), or when the game
    /// starts in some scenes (their files).
    fn gs_started(&mut self, ui: &Ui, name: &str, names: &Names) {
        let Some(list) = self.settings_file().map(|f| f.gamestates) else { return };
        let mut on = list.iter().any(|n| n == name);
        let clicked = {
            // One or the other: it would be started twice.
            let scene = names.starts.iter().any(|s| s.1.iter().any(|n| n == name));
            let _d = ui.begin_disabled(!on && (scene || list.len() >= MAX_ROOTS));
            ui.checkbox("Global: started with the game", &mut on)
        };
        #[cfg(test)]
        super::tests::record("Started with the game", ui.item_rect_min().map(|x| x + 8.0));
        if clicked {
            self.edit_settings(|p| {
                p.gamestates.retain(|n| n != name);
                p.gamestates.extend(on.then(|| name.to_string()));
            });
        }
        ui.text("Scene: started when the game starts in");
        let mut changed = None;
        for (scene, own) in &names.starts {
            let mut on = own.iter().any(|n| n == name);
            let full = !on && list.len() + own.len() >= MAX_ROOTS;
            ui.same_line();
            let _d = ui.begin_disabled(full || (!on && list.iter().any(|n| n == name)));
            if ui.checkbox(scene, &mut on) {
                changed = Some((scene.clone(), on));
            }
            #[cfg(test)]
            super::tests::record(&format!("start {scene}"), ui.item_rect_min().map(|x| x + 8.0));
        }
        let (Some((scene, on)), Some(p)) = (changed, &self.project) else { return };
        let path = p.file(&Asset { kind: AssetKind::Scene, name: scene });
        let id = self.docs.open(&path, false);
        if let Some(id) = self.report(id) {
            self.edit_scene(id, |s| {
                let list = &mut s.file.start.gamestates;
                list.retain(|n| n != name);
                list.extend(on.then(|| name.to_string()));
            });
        }
    }

    fn gs_state(
        &mut self,
        ui: &Ui,
        id: usize,
        s: &mut GsState,
        g: &mut Gamestates,
        names: &Arc<Names>,
        file: &std::path::Path,
    ) {
        let (machine, row) = (s.machine.clone(), s.row.clone());
        let l = lists(g, names, &machine, &row);
        if let Row::State(n) = &row {
            ui.text(n);
            label(ui, "Sub-gamestate");
            let run = g.get(&machine).and_then(|m| m.states.get(n)?.run.clone());
            let shown = run.clone().unwrap_or_else(|| "(none)".into());
            ui.set_next_item_width(220.0);
            let mut chosen = None;
            if let Some(_c) = ui.begin_combo("##run", shown) {
                if ui.selectable_config("(none)").selected(run.is_none()).build() {
                    chosen = Some(None);
                }
                // Not the main gamestates of other documents, nor itself.
                let others = names.gamestates.iter().filter(|o| {
                    let used = names
                        .gamestates
                        .iter()
                        .any(|x| crate::doc::gamestate::runs(&x.1).any(|r| r == o.0));
                    g.get(&o.0).is_some() || !used
                });
                let others = others.filter(|o| o.0 != machine && o.0 != g.main());
                for (o, _) in others {
                    if ui.selectable_config(o).selected(Some(o) == run.as_ref()).build() {
                        chosen = Some(Some(o.clone()));
                    }
                }
            }
            if let Some(c) = chosen {
                let r = g.set_run(file, &machine, n, c.as_deref());
                self.report(r);
            }
            ui.same_line();
            match run.filter(|r| g.get(r).is_some()) {
                Some(r) => {
                    if ui.small_button("Open") {
                        (s.machine, s.row) = (r, Row::General);
                    }
                }
                None => {
                    if small(ui, "+ Sub-gamestate") {
                        self.ask_name(id, &machine, NameOf::Sub(n.clone()));
                    }
                }
            }
            if let Some(st) = state(g, &machine, n) {
                title(ui, "Loadgroups");
                loadgroups(ui, &mut st.loadgroups, names);
                title(ui, "Data");
                data(ui, &mut st.data, names);
                title(ui, "On enter");
                actions(ui, "enter", &mut st.enter, &l, names, false);
            }
            title(ui, "Rules, before those of all states");
        } else {
            ui.text("Rules of every state, after its own");
        }
        self.gs_rules(ui, id, s, g, names, &l);
        if let Row::State(n) = &row
            && let Some(st) = state(g, &machine, n)
        {
            title(ui, "On exit");
            actions(ui, "exit", &mut st.exit, &l, names, false);
        }
    }

    fn gs_rules(
        &mut self,
        ui: &Ui,
        id: usize,
        s: &mut GsState,
        g: &mut Gamestates,
        names: &Arc<Names>,
        l: &Lists,
    ) {
        let (machine, row) = (s.machine.clone(), s.row.clone());
        let Some(rules) = g.rules(&machine, &row) else { return };
        let column = |n| {
            let mut c = TableColumnSetup::new(n);
            c.flags = TableColumnFlags::WIDTH_STRETCH;
            c
        };
        let mut open = None;
        let flags = TableFlags::BORDERS | TableFlags::RESIZABLE | TableFlags::ROW_BG;
        if let Some(_t) = ui.begin_table_header_with_flags(
            "rules",
            [column("When"), column("If"), column("Do")],
            flags,
        ) {
            for (i, r) in rules.iter().enumerate() {
                ui.table_next_row();
                ui.table_next_column();
                let item = ui.selectable_config(format!("{}##{i}", when(r)));
                let item = item.selected(i == s.rule).allow_double_click(true);
                if item.flags(imgui::SelectableFlags::SPAN_ALL_COLUMNS).build() {
                    s.rule = i;
                    if ui.is_mouse_double_clicked(imgui::MouseButton::Left) {
                        open = Some(i);
                    }
                }
                #[cfg(test)]
                super::tests::record_item(ui, &format!("rule {i}"));
                ui.table_next_column();
                ui.text_wrapped(r.conds.iter().map(condition).collect::<Vec<_>>().join(", "));
                ui.table_next_column();
                ui.text_wrapped(r.actions.iter().map(action).collect::<Vec<_>>().join(", "));
            }
        }
        let i = s.rule;
        let mut new = false;
        if button(ui, "New rule") {
            new = true;
        }
        let _d = ui.begin_disabled(i >= rules.len());
        for what in ["Edit rule", "Duplicate", "Up", "Down", "Remove"] {
            ui.same_line();
            let pressed = ui.button(what);
            #[cfg(test)]
            super::tests::record_item(ui, what);
            if !pressed || i >= rules.len() {
                continue;
            }
            match what {
                "Edit rule" => open = Some(i),
                "Duplicate" => rules.insert(i + 1, rules[i].clone()),
                "Up" => {
                    reorder(rules, i, Order::Up);
                    s.rule = i.saturating_sub(1);
                }
                "Down" => {
                    reorder(rules, i, Order::Down);
                    s.rule = (i + 1).min(rules.len() - 1);
                }
                _ => reorder(rules, i, Order::Remove),
            }
        }
        if open.is_some() || new {
            let old = open.map(|i| (i, rule_text(&rules[i])));
            let rule = open.map_or_else(
                || Rule {
                    output: Some(String::new()),
                    var: None,
                    op: None,
                    value: None,
                    result: None,
                    after: None,
                    conds: Vec::new(),
                    actions: Vec::new(),
                },
                |i| rules[i].clone(),
            );
            let names = names.clone();
            let f = RuleForm { doc: id, machine, row, old, rule, names, lists: l.clone() };
            self.dialog = Some(Dialog::Rule(Box::new(f)));
        }
    }

    pub(super) fn rule_form(&self, ui: &Ui, mut f: Box<RuleForm>) -> Step {
        if self.gamestates_of(f.doc).is_none_or(|g| g.get(&f.machine).is_none()) {
            return Step::Close;
        }
        let names = f.names.clone();
        let l = f.lists.clone();
        let mut bad = Vec::new();
        rule_problems(&f.rule, &l, &names, &mut |t| bad.push(t));
        let body = [0.0, -FOOTER];
        ui.child_window("body").size(body).horizontal_scrollbar(true).build(|| {
            let r = &mut f.rule;
            ui.text("When");
            const KINDS: [&str; 4] = ["Output", "Variable", "Result", "After"];
            let given = [r.output.is_some(), r.var.is_some(), r.result.is_some()];
            let k = given.iter().position(|g| *g).unwrap_or(3);
            ui.set_next_item_width(100.0);
            if let Some(_c) = ui.begin_combo("##when", KINDS[k]) {
                for (n, what) in KINDS.into_iter().enumerate() {
                    // A result is the sub-gamestate's.
                    let fits = n != 2 || l.run.is_some();
                    if fits && ui.selectable_config(what).selected(n == k).build() && n != k {
                        (r.output, r.var, r.op) = (None, None, None);
                        (r.value, r.result, r.after) = (None, None, None);
                        match n {
                            0 => r.output = Some(String::new()),
                            1 => r.var = Some(l.vars.first().cloned().unwrap_or_default()),
                            2 => r.result = Some("*".into()),
                            _ => r.after = Some(1.0),
                        }
                    }
                }
            }
            ui.same_line();
            if let Some(o) = &mut r.output {
                let (t, out) = o.rsplit_once('.').unwrap_or((o.as_str(), ""));
                let (mut t, mut out) = (t.to_string(), out.to_string());
                ui.set_next_item_width(240.0);
                choose(ui, "target", &mut t, &targets(&names));
                let list = match names.classes_of(&t).is_empty() {
                    true => Vec::new(),
                    false => names.outputs_of(&t),
                };
                let list: Vec<String> = list.into_iter().map(|x| x.0).collect();
                ui.same_line();
                pick(ui, "##output", &mut out, &list, 160.0);
                *o = if out.is_empty() { t } else { format!("{t}.{out}") };
            } else if let Some(v) = &mut r.var {
                pick(ui, "##var", v, &l.vars, 180.0);
                ui.same_line();
                let mut compare = r.op.is_some() || r.value.is_some();
                if ui.checkbox("compared", &mut compare) {
                    r.op = compare.then(|| "==".into());
                    r.value = compare.then_some(0);
                }
                if compare {
                    ui.same_line();
                    pick_op(ui, &mut r.op, &mut r.value);
                }
            } else if let Some(x) = &mut r.result {
                let any = std::iter::once("*".to_string());
                let list: Vec<String> = any.chain(l.run.clone().unwrap_or_default()).collect();
                pick(ui, "##result", x, &list, 180.0);
                ui.same_line();
                ui.text_disabled("*: any");
            } else {
                ui.set_next_item_width(90.0);
                let t = r.after.get_or_insert_default();
                ui.input_scalar("seconds in the state", t).display_format("%.2f").build();
            }
            title(ui, "If all of these hold");
            let _c = ui.push_id("conditions");
            conditions(ui, &mut r.conds, &l, &names);
            drop(_c);
            title(ui, "Do");
            actions(ui, "do", &mut r.actions, &l, &names, true);
        });
        match bad.first() {
            Some(t) => ui.text_colored([1.0, 0.45, 0.4, 1.0], t),
            None => ui.text_disabled(" "),
        }
        // A rule that is not finished may be kept: it stays a problem.
        if button(ui, "OK") {
            return act(move |e| e.apply_rule(*f));
        }
        ui.same_line();
        if button(ui, "Cancel") { Step::Close } else { Step::Stay(Dialog::Rule(f)) }
    }

    fn apply_rule(&mut self, f: RuleForm) {
        let unchanged = f.old.as_ref().is_some_and(|o| o.1 == rule_text(&f.rule));
        if unchanged {
            return;
        }
        self.edit_gamestates(f.doc, |g| {
            let rules = g.rules(&f.machine, &f.row).ok_or(anyhow::anyhow!("the state is gone"))?;
            match f.old {
                None => rules.push(f.rule),
                // It may have been moved meanwhile.
                Some((i, old)) => {
                    let at = [i].into_iter().chain(0..rules.len());
                    let found =
                        at.into_iter().find(|&k| rules.get(k).is_some_and(|r| rule_text(r) == old));
                    match found {
                        Some(k) => rules[k] = f.rule,
                        None => anyhow::bail!("the rule was changed or removed meanwhile"),
                    }
                }
            }
            Ok(())
        });
    }
}

fn state<'a>(g: &'a mut Gamestates, machine: &str, name: &str) -> Option<&'a mut State> {
    g.get_mut(machine)?.states.0.iter_mut().find(|s| s.0 == name).map(|s| &mut s.1)
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::doc::tests::assets;
    use crate::settings::Settings;

    /// Every kind of mistake: what is shown is refused by the compiler, and the other way round.
    #[test]
    fn the_problems_are_those_of_the_compiler() {
        let (_t, dir) = assets();
        let mut e = Editor::new(Settings::default());
        e.open_path(&dir.join("project.json")).unwrap();
        e.open_path(&dir.join("gamestates/story.gamestate.json")).unwrap();
        let id = e.docs.list.iter().find(|d| d.kind == Kind::Gamestate).unwrap().id;
        let base = e.gamestates_of(id).unwrap();
        let names = Names::of_gamestate(&e, id);
        let path = e.docs.get(id).unwrap().path.clone();
        let old = Content::Gamestate(base.clone());
        let compiles = |g: &Gamestates| {
            Content::Gamestate(g.clone()).save(&old, &path).unwrap();
            let r = tinyengine_compiler::compile::compile_with(&dir, &crate::doc::tests::small());
            for (n, f) in &base.files {
                write::save(&crate::doc::gamestate::path(&path, n), f).unwrap();
            }
            r.map(|_| ()).map_err(|e| format!("{e:#}"))
        };
        assert_eq!(compiles(&base), Ok(()));
        assert!(problems(&base, &names).is_empty(), "{:?}", problems(&base, &names));
        type Edit = fn(&mut Gamestates);
        fn m1(g: &mut Gamestates) -> &mut Gamestate {
            g.get_mut("mission_01").unwrap()
        }
        fn fight(g: &mut Gamestates) -> &mut State {
            &mut m1(g).states.0[0].1
        }
        let bad: [(&str, Edit); 33] = [
            ("start", |g| m1(g).start = "nope".into()),
            ("unreached", |g| {
                m1(g).states.0.push(("x".into(), crate::doc::gamestate::new_state()))
            }),
            ("goto", |g| fight(g).on[1].actions = vec![json!({ "goto": "nope" })]),
            ("finish", |g| m1(g).on[0].actions = vec![json!({ "finish": "nope" })]),
            ("var", |g| fight(g).on[1].var = Some("nope".into())),
            ("set", |g| fight(g).on[0].actions = vec![json!({ "set": "nope", "value": 1 })]),
            ("flag", |g| fight(g).on[0].actions = vec![json!({ "set_flag": "nope" })]),
            ("flag in a sub", |g| m1(g).flags = vec!["x".into()]),
            ("flag twice", |g| g.files[0].1.flags.push("story_done".into())),
            ("result", |g| g.files[0].1.states.0[1].1.on[0].result = Some("nope".into())),
            ("result without run", |g| g.files[0].1.states.0[1].1.run = None),
            ("run", |g| g.files[0].1.states.0[1].1.run = Some("nope".into())),
            ("loop", |g| fight(g).run = Some("story".into())),
            ("once", |g| g.files[0].1.states.0[0].1.on[1].conds[0].once = Some("a.b".into())),
            ("cond var", |g| {
                fight(g).on[0].conds =
                    vec![Cond { var: Some("x".into()), value: Some(1), ..no_cond() }]
            }),
            ("cond scene", |g| {
                fight(g).on[0].conds = vec![Cond { scene: Some("x".into()), ..no_cond() }]
            }),
            ("cond flag", |g| {
                fight(g).on[0].conds = vec![Cond { flag: Some("x".into()), ..no_cond() }]
            }),
            ("entity", |g| fight(g).on[0].output = Some("test/nobody.OnDeath".into())),
            ("output", |g| fight(g).on[0].output = Some("test/guard_*.OnNothing".into())),
            ("no output", |g| fight(g).on[0].output = Some(String::new())),
            ("after", |g| (fight(g).on[0].output, fight(g).on[0].after) = (None, Some(0.0))),
            ("jump on enter", |g| fight(g).enter = vec![json!({ "goto": "report" })]),
            ("restore on exit", |g| fight(g).exit = vec![json!("restore")]),
            ("jump first", |g| fight(g).on[1].actions.push(json!("snapshot"))),
            ("send", |g| fight(g).enter = vec![json!({ "send": "nobody", "input": "Show" })]),
            ("input", |g| {
                fight(g).enter = vec![json!({ "send": "test/text_done", "input": "Nope" })]
            }),
            ("no input", |g| {
                fight(g).enter = vec![json!({ "send": "test/text_done", "input": "" })]
            }),
            ("parameter", |g| {
                fight(g).enter = vec![json!({ "send": "!player", "input": "GiveAmmo" })]
            }),
            ("no parameter", |g| {
                fight(g).enter =
                    vec![json!({ "send": "test/text_done", "input": "Show", "param": 3 })]
            }),
            ("group", |g| fight(g).loadgroups = vec!["test/nope".into()]),
            ("group twice", |g| fight(g).loadgroups = vec!["test/mission_01".into()]),
            ("data", |g| drop(fight(g).data.insert("objective".into(), json!("nope")))),
            ("data entity", |g| drop(fight(g).data.insert("marker".into(), json!("test/guard_*")))),
        ];
        for (what, f) in bad {
            let mut g = base.clone();
            f(&mut g);
            let refused = compiles(&g);
            let shown = problems(&g, &names);
            assert!(refused.is_err(), "{what}: the compiler takes it");
            assert!(!shown.is_empty(), "{what}: {refused:?} is not shown");
        }
        // What is fine stays so.
        let good: [(&str, Edit); 6] = [
            ("any result", |g| g.files[0].1.states.0[1].1.on[0].result = Some("*".into())),
            ("without a scene", |g| fight(g).on[0].output = Some("guard_*.OnDeath".into())),
            ("a variable written", |g| (fight(g).on[1].op, fight(g).on[1].value) = (None, None)),
            ("ammo", |g| {
                fight(g).enter = vec![json!({ "send": "!player", "input": "GiveAmmo", "param": 4 })]
            }),
            ("a delay", |g| {
                fight(g).exit =
                    vec![json!({ "send": "test/text_done", "input": "Show", "delay": 2 })]
            }),
            ("flag not set", |g| {
                fight(g).on[0].conds =
                    vec![Cond { flag: Some("story_done".into()), is: Some(false), ..no_cond() }]
            }),
        ];
        for (what, f) in good {
            let mut g = base.clone();
            f(&mut g);
            assert_eq!(compiles(&g), Ok(()), "{what}");
            assert!(problems(&g, &names).is_empty(), "{what}: {:?}", problems(&g, &names));
        }
    }
}
