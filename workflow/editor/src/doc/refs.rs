//! The references between files: one visitor finds the names a file uses, to list them or to
//! replace them.

use serde_json::{Map, Value};
use tinyengine_formats::cutscene::Cutscene;
use tinyengine_formats::logic::{Classes, Gamestate, Rule};
use tinyengine_formats::material::{Material, NO_MATERIAL};
use tinyengine_formats::object::Object;
use tinyengine_formats::profile::Profile;
use tinyengine_formats::project::{ProjectFile, RoleObjects};
use tinyengine_formats::scene::{Instance, Output, SceneFile};

use tinyengine_formats::ui::{Panel, Piece, UI_PREFIX, pieces};

use super::project::AssetKind as K;

/// Called with every name of an asset; it may change it.
type Visit<'a> = &'a mut dyn FnMut(K, &mut String);

fn value(kind: K, v: &mut Value, f: Visit) {
    if let Value::String(s) = v {
        f(kind, s);
    }
}

/// The part of a string before `sep`, when there is one.
fn before(kind: K, s: &mut String, sep: char, f: Visit) {
    if let Some((head, tail)) = s.split_once(sep) {
        let mut head = head.to_string();
        f(kind, &mut head);
        *s = format!("{head}{sep}{tail}");
    }
}

/// What names entities: a scene, or a panel and maybe one of its buttons, comes first. An output
/// may follow (`ui/title/play.OnPressed`).
fn target(s: &mut String, f: Visit) {
    let Some(rest) = s.strip_prefix(UI_PREFIX).and_then(|r| r.strip_prefix('/')) else {
        return before(K::Scene, s, '/', f);
    };
    let (path, output) = match rest.split_once('.') {
        Some((p, o)) => (p.to_string(), format!(".{o}")),
        None => (rest.to_string(), String::new()),
    };
    let mut path = path;
    if path.contains('/') {
        f(K::Button, &mut path);
    }
    let (mut panel, button) = match path.split_once('/') {
        Some((p, b)) => (p.to_string(), format!("/{b}")),
        None => (path, String::new()),
    };
    f(K::Panel, &mut panel);
    *s = format!("{UI_PREFIX}/{panel}{button}{output}");
}

/// A value of a type of `classes.json`.
fn typed(ty: &str, v: &mut Value, f: Visit) {
    match (ty.trim_end_matches('?'), v) {
        ("scene", v) => value(K::Scene, v, f),
        ("object", v) => value(K::Object, v, f),
        // Empty: none is chosen.
        ("pool_object", v) if v.as_str() != Some("") => value(K::Object, v, f),
        (t, v) if t.starts_with("pool:") && v.as_str() != Some("") => value(K::Object, v, f),
        ("text", v) => value(K::Text, v, f),
        ("cutscene", v) => value(K::Cutscene, v, f),
        ("entity" | "group", Value::String(s)) => target(s, f),
        _ => {}
    }
}

/// The parameter of a message. The class of its target is not looked up: an input of that
/// name that takes an asset is enough. A text parameter names a text of the project only
/// after `@`; anything else is the text itself.
fn param(input: &str, v: &mut Value, classes: &Classes, f: Visit) {
    for c in &classes.classes {
        if let Some(ty) = c.inputs.get(input)
            && ty.trim_end_matches('?') == "text"
        {
            if let Some(name) = v.as_str().and_then(|s| s.strip_prefix('@')) {
                let mut n = name.to_string();
                f(K::Text, &mut n);
                *v = Value::String(format!("@{n}"));
            }
            return;
        }
        if let Some(ty) = c.inputs.get(input)
            && (["scene", "object", "entity", "group", "cutscene", "text"]
                .contains(&ty.trim_end_matches('?'))
                || ty.starts_with("pool:"))
        {
            return typed(ty, v, f);
        }
    }
}

fn outputs(list: &mut [Output], classes: &Classes, f: Visit) {
    for o in list {
        target(&mut o.target, f);
        if let Some(p) = &mut o.param {
            param(&o.input, p, classes, f);
        }
    }
}

pub fn panel(p: &mut Panel, classes: &Classes, f: Visit) {
    outputs(&mut p.outputs, classes, f);
    for w in &mut p.widgets {
        outputs(&mut w.outputs, classes, f);
        if let Some(i) = &mut w.image {
            f(K::Image, i);
        }
        if let Some(Ok(list)) = w.text.as_deref().map(pieces) {
            let of = |p: Piece| match p {
                Piece::Text(t) => t,
                Piece::Value(n) => format!("{{{n}}}"),
                Piece::ValueText(n) => format!("{{@{n}}}"),
                Piece::Shown => "{@}".into(),
                Piece::Named(mut n) => {
                    f(K::Text, &mut n);
                    format!("{{text:{n}}}")
                }
            };
            w.text = Some(list.into_iter().map(of).collect());
        }
    }
}

pub fn entities(list: &mut [Instance], classes: &Classes, f: Visit) {
    for i in list {
        if !i.object.is_empty() {
            f(K::Object, &mut i.object);
        }
        if let Some(c) = i.class.as_deref().and_then(|c| classes.find(c).ok()) {
            for (k, v) in &mut i.keys {
                if let Some(key) = c.1.keys.get(k) {
                    typed(&key.ty, v, f);
                }
            }
        }
        outputs(&mut i.outputs, classes, f);
        for v in i.props.values_mut() {
            if let Value::String(s) = v
                && let Some(name) = s.strip_prefix("scene:")
            {
                let mut name = name.to_string();
                f(K::Scene, &mut name);
                *s = format!("scene:{name}");
            } else if let Value::String(s) = v
                && let Some(name) = s.strip_prefix("text:")
            {
                let mut name = name.to_string();
                f(K::Text, &mut name);
                *s = format!("text:{name}");
            }
        }
    }
}

pub fn scene(s: &mut SceneFile, classes: &Classes, f: Visit) {
    s.terrain.materials.iter_mut().for_each(|m| f(K::Material, m));
    s.start.gamestates.iter_mut().for_each(|g| f(K::Gamestate, g));
    entities(&mut s.entities, classes, f);
}

/// The name of a material, unless it is the one that hides a face.
fn material(m: &mut String, f: Visit) {
    if m != NO_MATERIAL {
        f(K::Material, m);
    }
}

pub fn object(o: &mut Object, f: Visit) {
    for face in o.meshes.iter_mut().flat_map(|m| &mut m.faces) {
        f(K::Material, &mut face.material);
    }
    if let Some(Value::Array(faces)) = o.far_mesh.as_mut().and_then(|m| m.get_mut("faces")) {
        for m in faces.iter_mut().filter_map(|x| x.get_mut("material")) {
            value(K::Material, m, f);
        }
    }
    for v in &mut o.volumes {
        match &mut v.material {
            Some(Value::String(m)) => material(m, f),
            Some(Value::Object(faces)) => {
                for m in faces.values_mut() {
                    if let Value::String(m) = m {
                        material(m, f);
                    }
                }
            }
            _ => {}
        }
    }
}

pub fn cutscene(c: &mut Cutscene, f: Visit) {
    f(K::Scene, &mut c.scene);
    for o in c.actors.values_mut().filter_map(|a| a.object.as_mut()) {
        f(K::Object, o);
    }
}

pub fn project(p: &mut ProjectFile, classes: &Classes, f: Visit) {
    f(K::Scene, &mut p.start);
    p.scenes.iter_mut().flatten().for_each(|s| f(K::Scene, s));
    p.gamestates.iter_mut().for_each(|g| f(K::Gamestate, g));
    for (role, given) in &mut p.objects.0 {
        match given {
            RoleObjects::One(o) => f(K::Object, o),
            RoleObjects::Pool(items) => {
                let kind = classes.objects.iter().find(|r| r.name == *role).and_then(|r| r.pool);
                for i in items {
                    f(K::Object, &mut i.object);
                    if let Some(kind) = kind {
                        f(K::Profile(kind), &mut i.profile);
                    }
                }
            }
        }
    }
}

pub fn profile(p: &mut Profile, f: Visit) {
    for o in [&mut p.corpse, &mut p.impact].into_iter().flatten() {
        f(K::Object, o);
    }
    if let Some(t) = &mut p.text {
        f(K::Text, t);
    }
}

pub fn material_file(m: &mut Material, f: Visit) {
    if let Some(t) = &mut m.texture {
        f(K::Texture, t);
    }
}

fn data(d: &mut Map<String, Value>, classes: &Classes, f: Visit) {
    for (k, v) in d {
        if let Some(ty) = classes.state_data.get(k) {
            typed(ty, v, f);
        }
    }
}

fn actions(list: &mut [Value], classes: &Classes, f: Visit) {
    for a in list.iter_mut().filter_map(Value::as_object_mut) {
        if let Some(Value::String(s)) = a.get_mut("send") {
            target(s, f);
        }
        let input = a.get("input").and_then(Value::as_str).unwrap_or_default().to_string();
        if let Some(p) = a.get_mut("param") {
            param(&input, p, classes, f);
        }
    }
}

fn rules(list: &mut [Rule], classes: &Classes, f: Visit) {
    for r in list {
        if let Some(o) = &mut r.output {
            target(o, f);
        }
        for c in &mut r.conds {
            for s in [&mut c.once, &mut c.never].into_iter().flatten() {
                before(K::Gamestate, s, '.', f);
            }
            if let Some(s) = &mut c.scene {
                f(K::Scene, s);
            }
        }
        actions(&mut r.actions, classes, f);
    }
}

pub fn gamestate(g: &mut Gamestate, classes: &Classes, f: Visit) {
    g.loadgroups.iter_mut().for_each(|l| before(K::Scene, l, '/', f));
    data(&mut g.data, classes, f);
    rules(&mut g.on, classes, f);
    for (_, s) in &mut g.states.0 {
        if let Some(r) = &mut s.run {
            f(K::Gamestate, r);
        }
        s.loadgroups.iter_mut().for_each(|l| before(K::Scene, l, '/', f));
        data(&mut s.data, classes, f);
        actions(&mut s.enter, classes, f);
        actions(&mut s.exit, classes, f);
        rules(&mut s.on, classes, f);
    }
}
