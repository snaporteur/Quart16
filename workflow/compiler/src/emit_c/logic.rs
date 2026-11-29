//! The entities and the gamestates (`s_logic`).

use std::fmt::Write as _;

use super::layout::{
    E_ENT, E_ENT_OUTPUT, E_GS_ACTION, E_GS_COND, E_GS_DATUM, E_GS_MACHINE, E_GS_RULE, E_GS_STATE,
    E_LOADGROUP, E_LOGIC_DATA,
};
use super::literals::{comment, fx, ptr_or_null, rows_array, struct_array};
use crate::ir::{IrGame, IrLogic};

/// Flash bytes of the logic on the device targets.
pub(super) fn size(l: &IrLogic) -> usize {
    if l.ents.is_empty() {
        return 0;
    }
    E_LOGIC_DATA.size()
        + l.ents.len() * E_ENT.size()
        + l.outputs.len() * E_ENT_OUTPUT.size()
        + l.groups.len() * E_LOADGROUP.size()
        + l.machines.len() * E_GS_MACHINE.size()
        + l.states.len() * E_GS_STATE.size()
        + l.rules.len() * E_GS_RULE.size()
        + l.conds.len() * E_GS_COND.size()
        + l.actions.len() * E_GS_ACTION.size()
        + l.data.len() * E_GS_DATUM.size()
        + (l.keys.len() + l.vars.len()) * 4
        + (l.lists.len() + l.slots.len() + l.roots.len()) * 2
}

/// `s_logic` and its tables; nothing without logic.
pub(super) fn logic(o: &mut String, g: &IrGame) {
    let l = &g.logic;
    if l.ents.is_empty() {
        return;
    }
    let _ = writeln!(o, "\n/* The numbers of the engine's classes, inputs and outputs. */");
    for (name, v) in &l.engine {
        let _ = writeln!(o, "E_STATIC_ASSERT({name} == {v}, {}_matches);", name.to_lowercase());
    }
    let _ = writeln!(o, "\n/* ===== Entities and gamestates ===== */");
    let ents: Vec<String> = l
        .ents
        .iter()
        .map(|e| {
            E_ENT.init(&[
                ("pos", format!("{{{}}}", e.pos.map(fx).join(", "))),
                ("yaw", e.yaw.to_string()),
                ("instance", e.instance.to_string()),
                ("first_key", e.first_key.to_string()),
                ("first_output", e.first_output.to_string()),
                ("slot", e.slot.to_string()),
                ("group", e.group.to_string()),
                ("cls", e.cls.to_string()),
                ("scene", e.scene.to_string()),
                ("noutputs", e.noutputs.to_string()),
                ("flags", e.flags.to_string()),
            ])
        })
        .collect();
    table(o, &E_ENT, "ents", &ents, |i| comment(&l.ents[i].name));
    let outputs: Vec<String> = l
        .outputs
        .iter()
        .map(|r| {
            E_ENT_OUTPUT.init(&[
                ("param", r.param.to_string()),
                ("delay", fx(r.delay)),
                ("target", r.target.to_string()),
                ("once", r.once.to_string()),
                ("output", r.output.to_string()),
                ("input", r.input.to_string()),
                ("to", r.to.to_string()),
                ("flags", r.flags.to_string()),
            ])
        })
        .collect();
    table(o, &E_ENT_OUTPUT, "outputs", &outputs, |i| i.to_string());
    let groups: Vec<String> = l
        .groups
        .iter()
        .map(|r| {
            E_LOADGROUP.init(&[
                ("first_ent", r.first_ent.to_string()),
                ("nents", r.nents.to_string()),
                ("scene", r.scene.to_string()),
                ("start_loaded", u8::from(r.start_loaded).to_string()),
            ])
        })
        .collect();
    table(o, &E_LOADGROUP, "groups", &groups, |i| comment(&l.groups[i].name));
    let machines: Vec<String> = l
        .machines
        .iter()
        .map(|m| {
            E_GS_MACHINE.init(&[
                ("first_state", m.states.0.to_string()),
                ("first_rule", m.rules.0.to_string()),
                ("first_group", m.groups.0.to_string()),
                ("first_datum", m.data.0.to_string()),
                ("first_var", m.vars.0.to_string()),
                ("start", m.start.to_string()),
                ("nstates", m.states.1.to_string()),
                ("nrules", m.rules.1.to_string()),
                ("ngroups", m.groups.1.to_string()),
                ("ndata", m.data.1.to_string()),
                ("nvars", m.vars.1.to_string()),
            ])
        })
        .collect();
    table(o, &E_GS_MACHINE, "machines", &machines, |i| comment(&l.machines[i].name));
    let states: Vec<String> = l
        .states
        .iter()
        .map(|s| {
            E_GS_STATE.init(&[
                ("first_rule", s.rules.0.to_string()),
                ("first_enter", s.enter.0.to_string()),
                ("first_exit", s.exit.0.to_string()),
                ("first_group", s.groups.0.to_string()),
                ("first_datum", s.data.0.to_string()),
                ("run", s.run.to_string()),
                ("nrules", s.rules.1.to_string()),
                ("nenter", s.enter.1.to_string()),
                ("nexit", s.exit.1.to_string()),
                ("ngroups", s.groups.1.to_string()),
                ("ndata", s.data.1.to_string()),
            ])
        })
        .collect();
    table(o, &E_GS_STATE, "states", &states, |i| comment(&l.states[i].name));
    let rules: Vec<String> = l
        .rules
        .iter()
        .map(|r| {
            E_GS_RULE.init(&[
                ("time", fx(r.time)),
                ("arg", r.arg.to_string()),
                ("first_cond", r.conds.0.to_string()),
                ("first_action", r.actions.0.to_string()),
                ("kind", r.kind.to_string()),
                ("nconds", r.conds.1.to_string()),
                ("nactions", r.actions.1.to_string()),
            ])
        })
        .collect();
    table(o, &E_GS_RULE, "rules", &rules, |i| i.to_string());
    let conds: Vec<String> = l
        .conds
        .iter()
        .map(|c| {
            E_GS_COND.init(&[
                ("value", c.value.to_string()),
                ("index", c.index.to_string()),
                ("op", c.op.to_string()),
                ("cmp", c.cmp.to_string()),
            ])
        })
        .collect();
    table(o, &E_GS_COND, "conds", &conds, |i| i.to_string());
    let actions: Vec<String> = l
        .actions
        .iter()
        .map(|a| {
            E_GS_ACTION.init(&[
                ("value", a.value.to_string()),
                ("delay", fx(a.delay)),
                ("target", a.target.to_string()),
                ("op", a.op.to_string()),
                ("input", a.input.to_string()),
                ("to", a.to.to_string()),
            ])
        })
        .collect();
    table(o, &E_GS_ACTION, "actions", &actions, |i| i.to_string());
    let data: Vec<String> = l
        .data
        .iter()
        .map(|(v, k)| E_GS_DATUM.init(&[("value", v.to_string()), ("key", k.to_string())]))
        .collect();
    table(o, &E_GS_DATUM, "data", &data, |i| i.to_string());
    let vars: Vec<i32> = l.vars.iter().map(|v| v.1).collect();
    numbers(o, "int32_t", "keys", &l.keys);
    numbers(o, "int32_t", "vars", &vars);
    numbers(o, "uint16_t", "lists", &l.lists);
    numbers(o, "uint16_t", "slots", &l.slots);
    numbers(o, "uint16_t", "roots", &l.roots);
    let ptr = |n: usize, what: &str| ptr_or_null(n > 0, format!("s_logic_{what}"));
    let v = E_LOGIC_DATA.init_pretty(&[
        ("ents", ptr(l.ents.len(), "ents")),
        ("outputs", ptr(l.outputs.len(), "outputs")),
        ("keys", ptr(l.keys.len(), "keys")),
        ("groups", ptr(l.groups.len(), "groups")),
        ("machines", ptr(l.machines.len(), "machines")),
        ("states", ptr(l.states.len(), "states")),
        ("rules", ptr(l.rules.len(), "rules")),
        ("conds", ptr(l.conds.len(), "conds")),
        ("actions", ptr(l.actions.len(), "actions")),
        ("data", ptr(l.data.len(), "data")),
        ("lists", ptr(l.lists.len(), "lists")),
        ("vars", ptr(l.vars.len(), "vars")),
        ("slots", ptr(l.slots.len(), "slots")),
        ("roots", ptr(l.roots.len(), "roots")),
        ("nents", l.ents.len().to_string()),
        ("ngroups", l.groups.len().to_string()),
        ("nmachines", l.machines.len().to_string()),
        ("nonce", l.nonce.to_string()),
        ("nslots", l.slots.len().to_string()),
        ("nvars", l.vars.len().to_string()),
        ("nflags", l.flags.len().to_string()),
        ("nresults", l.results.len().to_string()),
        ("nroots", l.roots.len().to_string()),
    ]);
    let _ = writeln!(o, "static const e_logic_data s_logic = {v};");
}

fn table(
    o: &mut String,
    s: &super::layout::CStruct,
    name: &str,
    rows: &[String],
    label: impl Fn(usize) -> String,
) {
    if !rows.is_empty() {
        struct_array(o, s, &format!("s_logic_{name}"), rows, label);
    }
}

fn numbers<T: ToString>(o: &mut String, ty: &str, name: &str, v: &[T]) {
    if !v.is_empty() {
        let rows: Vec<String> = v.iter().map(T::to_string).collect();
        rows_array(o, ty, &format!("s_logic_{name}"), &rows, 16);
    }
}

/// The `DATA_*` names of the logic, in `data.h`.
pub(super) fn names(g: &IrGame) -> Vec<(String, usize)> {
    let l = &g.logic;
    let up = super::literals::macro_name;
    let mut out = l.defines.clone();
    let mut add = |kind: &str, names: &mut dyn Iterator<Item = &String>| {
        for (i, n) in names.enumerate() {
            out.push((format!("DATA_{kind}_{}", up(n)), i));
        }
    };
    add("ENT", &mut l.ents.iter().map(|e| &e.name));
    add("GROUP", &mut l.groups.iter().map(|e| &e.name));
    add("GAMESTATE", &mut l.machines.iter().map(|e| &e.name));
    add("GS_STATE", &mut l.states.iter().map(|e| &e.name));
    add("VAR", &mut l.vars.iter().map(|e| &e.0));
    add("FLAG", &mut l.flags.iter());
    add("RESULT", &mut l.results.iter());
    out
}
