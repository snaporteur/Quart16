//! The Animation window: the animations of a character on a time line. While one is chosen the
//! views show its pose, and turn its parts.

use std::sync::Arc;

use glam::{DVec3, Vec2, Vec3};
use imgui::{Key as K, MouseCursor, Ui};
use tinyengine_formats::object::Object;
use tinyengine_formats::write;

use super::Editor;
use super::cinematic::small;
use super::dialogs::Dialog;
use super::object::triangles;
use super::shell::Panel;
use super::timeline::{Act, Timeline, Track};
use super::views::PaneInput;
use crate::doc::animation as ops;
use crate::doc::content::Content;
use crate::doc::object::{self as parts, Face, Part};
use crate::geom::camera::Kind;
use crate::geom::pick::Ray;
use crate::view::{Layer, Lines, line};

const FORM: f32 = 360.0;
const KEY: [f32; 3] = [0.35, 0.85, 1.0];
/// Degrees a drag turns by.
const TURN: f64 = 5.0;

struct Drag {
    slot: usize,
    from: Vec2,
    part: String,
    joint: Vec3,
    angles: [f64; 3],
    before: Object,
}

/// The Animation window of an object.
#[derive(Default)]
pub struct AnimState {
    /// The animation that is shown, empty for none: the object at rest.
    pub name: String,
    pub line: Timeline,
    pub part: String,
    /// See [`super::gamestate::GsState`].
    draft: Option<(Arc<Content>, Object)>,
    drag: Option<Drag>,
}

fn text(o: &Object) -> String {
    write::to_text(o).unwrap_or_default()
}

impl Editor {
    /// The object with what its Animation window is changing.
    fn animated(&self, id: usize) -> Option<Object> {
        let now = &self.docs.get(id)?.history.now;
        let draft = self.anims.get(&id).and_then(|s| s.draft.as_ref());
        match draft.filter(|d| Arc::ptr_eq(&d.0, now)) {
            Some((_, o)) => Some(o.clone()),
            None => self.object(id),
        }
    }

    pub(super) fn flush_animations(&mut self) {
        let ids: Vec<usize> = self.anims.keys().copied().collect();
        ids.into_iter().for_each(|id| self.flush_animation(id));
    }

    fn flush_animation(&mut self, id: usize) {
        let Some((from, new)) = self.anims.get_mut(&id).and_then(|s| s.draft.take()) else {
            return;
        };
        let Some(d) = self.docs.get_mut(id).filter(|d| Arc::ptr_eq(&d.history.now, &from)) else {
            return;
        };
        if let Content::Object(old) = &*from
            && text(old) != text(&new)
        {
            d.history.edit(|c| *c = Content::Object(new));
        }
    }

    /// The pose the views show in place of the object, when an animation is chosen.
    pub(super) fn posing(&mut self, ui: &Ui, id: usize) -> Option<(Object, Vec<(String, DVec3)>)> {
        if !self.shown_panels[Panel::Animation as usize] {
            return None;
        }
        let o = self.animated(id)?;
        let s = self.anims.get_mut(&id)?;
        let c = o.character.as_ref()?;
        let a = c.animations.iter().find(|a| a.name == s.name)?;
        s.line.advance(ui.io().delta_time, a.duration, a.looping);
        // The end of a loop is its start.
        let t = s.line.time.min(if a.looping { a.duration - 1e-6 } else { a.duration });
        Some(ops::posed(&o, &ops::sample(c, a, t)))
    }

    pub(super) fn anim_playing(&self, id: usize) -> bool {
        self.anims.get(&id).is_some_and(|s| s.line.playing)
    }

    pub(super) fn pose_layer(&self, o: &Object) -> Layer {
        let mut layer = Layer::new();
        let Some(look) = self.look(self.active.unwrap_or(usize::MAX)) else { return layer };
        for (_, t, m) in triangles(o) {
            look.add(&mut layer, &[t], &[m], glam::Mat4::IDENTITY);
        }
        for i in 0..o.meshes.len() {
            for e in parts::edges(o, Part::Mesh(i)) {
                let [a, b] = e.map(|p| p.as_vec3());
                line(&mut layer.edges, a, b, [0.91; 3]);
            }
        }
        layer
    }

    /// Chooses a part, and turns it around its joint by a drag in a 2D view.
    pub(super) fn pose_tool(
        &mut self,
        ui: &Ui,
        id: usize,
        posed: &Object,
        joints: &[(String, DVec3)],
        p: &PaneInput,
    ) {
        let Some(c) = &posed.character else { return };
        let part_of = |mesh: usize| {
            let n = &posed.meshes.get(mesh)?.name;
            c.parts.iter().find(|p| p.mesh == *n).map(|p| p.name.clone())
        };
        if p.kind == Kind::Camera {
            if p.pressed {
                let ray = Ray::through(p.free.matrix(p.size), p.size, p.mouse);
                let hits = triangles(posed).into_iter().filter_map(|(f, t, _)| match f {
                    Face::Mesh(i, _) => Some((ray.triangle(&t)?, i)),
                    Face::Volume(..) => None,
                });
                let hit = hits.min_by(|a, b| a.0.total_cmp(&b.0)).and_then(|h| part_of(h.1));
                if let (Some(s), Some(n)) = (self.anims.get_mut(&id), hit) {
                    s.part = n;
                }
            }
            return;
        }
        let (u, v) = p.kind.axes();
        let at = p.plane();
        let flat = |q: DVec3| Vec2::new(q.as_vec3().dot(u), q.as_vec3().dot(v));
        let under = || {
            let grab = 4.0 / p.ortho.zoom;
            let size = |i: usize| {
                let (a, b) = parts::bounds(posed, &[Part::Mesh(i)])?;
                let (a, b) = (flat(a), flat(b));
                let (lo, hi) = (a.min(b), a.max(b));
                let inside = at.cmpge(lo - grab).all() && at.cmple(hi + grab).all();
                inside.then(|| (hi - lo).max(Vec2::splat(grab)).element_product())
            };
            let all = (0..posed.meshes.len()).filter_map(|i| Some((size(i)?, i)));
            all.min_by(|a, b| a.0.total_cmp(&b.0)).and_then(|x| part_of(x.1))
        };
        let Some(s) = self.anims.get(&id) else { return };
        if s.drag.is_none() {
            let Some(hit) = under() else { return };
            if p.hovered {
                ui.set_mouse_cursor(Some(MouseCursor::Hand));
            }
            if !p.pressed {
                return;
            }
            let (name, time) = (s.name.clone(), s.line.time);
            let Some(o) = self.animated(id) else { return };
            let c = o.character.as_ref();
            let a = c.and_then(|c| Some((c, c.animations.iter().find(|a| a.name == name)?)));
            let Some((c, a)) = a else { return };
            let angles = ops::sample(c, a, time).get(&hit).copied().unwrap_or_default();
            let joint = joints.iter().find(|j| j.0 == hit).map_or(Vec3::ZERO, |j| j.1.as_vec3());
            let Some(s) = self.anims.get_mut(&id) else { return };
            s.part.clone_from(&hit);
            s.line.playing = false;
            let d = Drag { slot: p.slot, from: at, part: hit, joint, angles, before: o };
            s.drag = Some(d);
            return;
        }
        let now = self.docs.get(id).map(|d| d.history.now.clone());
        let Some(s) = self.anims.get_mut(&id) else { return };
        let Some(d) = s.drag.as_ref().filter(|d| d.slot == p.slot) else { return };
        if !p.held {
            s.drag = None;
            self.flush_animation(id);
            return;
        }
        let c = Vec2::new(d.joint.dot(u), d.joint.dot(v));
        let turn = (at - c).to_angle() - (d.from - c).to_angle();
        let turn = (f64::from(turn.to_degrees()) + 180.0).rem_euclid(360.0) - 180.0;
        let turn = (turn / TURN).round() * TURN;
        if turn == 0.0 && s.draft.is_none() {
            return;
        }
        // The axis of the view, in the order pitch, yaw, roll.
        let axis = u.cross(v);
        let k = if axis.x.abs() > 0.5 {
            0
        } else if axis.y.abs() > 0.5 {
            1
        } else {
            2
        };
        let mut angles = d.angles;
        angles[k] += turn * f64::from(axis.x + axis.y + axis.z);
        let mut o = d.before.clone();
        if let Some(i) = ops::key_at(&mut o, &s.name, s.line.time)
            && let Some(key) = ops::find(&mut o, &s.name).and_then(|a| a.keys.get_mut(i))
        {
            ops::set_angles(key, &d.part, angles);
        }
        s.draft = now.map(|n| (n, o));
    }

    /// The joints, and the edges of the part that is chosen.
    pub(super) fn pose_overlay(
        &self,
        id: usize,
        posed: &Object,
        joints: &[(String, DVec3)],
        out: &mut Lines,
    ) {
        let part = self.anims.get(&id).map(|s| s.part.clone()).unwrap_or_default();
        for (n, j) in joints {
            let c = if *n == part { [1.0, 0.35, 0.3] } else { KEY };
            for d in [Vec3::X, Vec3::Y, Vec3::Z] {
                line(out, j.as_vec3() - d * 0.04, j.as_vec3() + d * 0.04, c);
            }
        }
        let mesh = posed.character.iter().flat_map(|c| &c.parts).find(|p| p.name == part);
        let i = mesh.and_then(|p| posed.meshes.iter().position(|m| m.name == p.mesh));
        for e in i.iter().flat_map(|&i| parts::edges(posed, Part::Mesh(i))) {
            line(out, e[0].as_vec3(), e[1].as_vec3(), [1.0, 0.35, 0.3]);
        }
    }

    pub(super) fn animation_panel(&mut self, ui: &Ui, focused: bool) {
        let Some(id) = self.active else { return };
        let Some(Content::Object(saved)) = self.docs.get(id).map(|d| (*d.history.now).clone())
        else {
            return;
        };
        let Some(now) = self.docs.get(id).map(|d| d.history.now.clone()) else { return };
        let Some(ch) = &saved.character else {
            ui.text_disabled("The object is not a character (Object properties, Character)");
            return;
        };
        let mut st = self.anims.remove(&id).unwrap_or_default();
        if ch.animations.iter().all(|a| a.name != st.name) {
            st.name.clear();
            (st.draft, st.drag) = (None, None);
        }
        ui.set_next_item_width(150.0);
        let shown = if st.name.is_empty() { "(at rest)" } else { &st.name };
        let mut pick = None;
        if let Some(_c) = ui.begin_combo("##animation", shown) {
            let names = ch.animations.iter().map(|a| a.name.clone());
            for n in std::iter::once(String::new()).chain(names) {
                let text = if n.is_empty() { "(at rest)" } else { &n };
                if ui.selectable_config(text).selected(n == st.name).build() {
                    pick = Some(n);
                }
            }
        }
        ui.same_line();
        if small(ui, "New animation") {
            self.dialog = Some(Dialog::AnimName(id, None, String::new()));
        }
        if let Some(n) = pick {
            self.anims.insert(id, st);
            self.flush_animation(id);
            self.anims.insert(id, AnimState { name: n, ..AnimState::default() });
            return;
        }
        if st.name.is_empty() {
            self.anims.insert(id, st);
            return;
        }
        let draft = st.draft.take().filter(|x| Arc::ptr_eq(&x.0, &now));
        let mut o = draft.map_or_else(|| saved.clone(), |x| x.1);
        ui.same_line();
        if small(ui, "Rename") {
            let n = st.name.clone();
            self.dialog = Some(Dialog::AnimName(id, Some(n.clone()), n));
        }
        ui.same_line();
        if small(ui, "Delete")
            && let Some(c) = &mut o.character
        {
            c.animations.retain(|a| a.name != st.name);
        }
        let names: Vec<String> =
            o.character.iter().flat_map(|c| &c.parts).map(|p| p.name.clone()).collect();
        if let Some(a) = ops::find(&mut o, &st.name) {
            ui.same_line();
            st.line.buttons(ui, a.duration);
            ui.same_line();
            ui.set_next_item_width(60.0);
            ui.input_scalar("Duration", &mut a.duration).display_format("%.2f").build();
            ui.same_line();
            ui.checkbox("Loop", &mut a.looping);
        }
        let problem = o.character.as_ref().and_then(|c| c.check(&o.meshes).err());
        if let Some(e) = problem {
            ui.text_colored([1.0, 0.45, 0.4, 1.0], format!("{e:#}"));
        }
        if let Some(a) = ops::find(&mut o, &st.name) {
            let keys = a.keys.iter().map(|k| (k.t, 0.0)).collect();
            let track = Track { name: "Poses".into(), color: KEY, keys };
            let width = (ui.content_region_avail()[0] - FORM - 8.0).max(200.0);
            let duration = a.duration;
            match st.line.show(ui, width, &[track], duration) {
                Some(Act::Move { by, copy }) => {
                    let list: Vec<usize> = st.line.selection.iter().map(|s| s.1).collect();
                    let new = ops::move_keys(a, &list, by, copy);
                    st.line.selection = new.into_iter().map(|i| (0, i)).collect();
                }
                Some(Act::Add { t, .. }) => {
                    st.line.time = t;
                    if let Some(i) = ops::key_at(&mut o, &st.name, t) {
                        st.line.selection = vec![(0, i)];
                    }
                }
                None => {}
            }
        }
        ui.same_line();
        ui.child_window("pose").size([0.0, 0.0]).build(|| {
            if small(ui, "Key here")
                && let Some(i) = ops::key_at(&mut o, &st.name, st.line.time)
            {
                st.line.selection = vec![(0, i)];
            }
            let list: Vec<usize> = st.line.selection.iter().map(|s| s.1).collect();
            if !list.is_empty() {
                ui.same_line();
                if small(ui, "Copy to the play head")
                    && let Some(a) = ops::find(&mut o, &st.name)
                {
                    let first = list.iter().map(|&i| a.keys[i].t).fold(f64::MAX, f64::min);
                    let new = ops::move_keys(a, &list, st.line.time - first, true);
                    st.line.selection = new.into_iter().map(|i| (0, i)).collect();
                }
                ui.same_line();
                if small(ui, "Delete keys") {
                    remove(&mut o, &mut st);
                }
            }
            self.pose_form(ui, &mut o, &mut st, &names);
        });
        if focused && !ui.io().want_text_input && self.dialog.is_none() {
            if ui.is_key_pressed(K::Delete) || ui.is_key_pressed(K::Backspace) {
                remove(&mut o, &mut st);
            }
            if ui.is_key_pressed_no_repeat(K::Space) {
                let d = ops::find(&mut o, &st.name).map_or(0.0, |a| a.duration);
                st.line.toggle(d);
            }
        }
        let changed = text(&o) != text(&saved);
        if changed {
            st.draft = Some((now, o));
        }
        self.anims.insert(id, st);
        if changed && !ui.is_any_item_active() {
            self.flush_animation(id);
        }
    }

    /// The angles of every part at the play head. Writing one makes a key there.
    fn pose_form(&self, ui: &Ui, o: &mut Object, st: &mut AnimState, names: &[String]) {
        let Some(c) = &o.character else { return };
        let Some(a) = c.animations.iter().find(|a| a.name == st.name) else { return };
        let here = a.keys.iter().position(|k| (k.t - st.line.time).abs() < ops::SAME);
        ui.text_disabled(match here {
            Some(_) => "Key: pitch, yaw, roll (degrees)",
            None => "Between keys: a change makes a key",
        });
        let mut pose = ops::sample(c, a, st.line.time);
        // A key shows what it says, not what comes after a loop.
        if let Some(k) = here.map(|i| &a.keys[i]) {
            pose = names.iter().map(|n| (n.clone(), k.angles_of(n))).collect();
        }
        for n in names {
            let _id = ui.push_id(n.as_str());
            if ui.selectable_config(n).selected(*n == st.part).size([80.0, 0.0]).build() {
                st.part.clone_from(n);
            }
            ui.same_line_with_pos(90.0);
            ui.set_next_item_width(240.0);
            let mut v = pose.get(n).copied().unwrap_or_default();
            let edited = ui.input_scalar_n("##angles", &mut v).display_format("%.1f").build();
            #[cfg(test)]
            super::tests::record(&format!("angles {n}"), ui.item_rect_min().map(|x| x + 10.0));
            if edited
                && let Some(i) = ops::key_at(o, &st.name, st.line.time)
                && let Some(k) = ops::find(o, &st.name).and_then(|a| a.keys.get_mut(i))
            {
                ops::set_angles(k, n, v);
            }
        }
    }

    /// The name of a dialog was accepted.
    pub(super) fn anim_named(&mut self, id: usize, old: Option<String>, name: &str) {
        self.flush_animations();
        let done = self.edit_object(id, |o| match &old {
            Some(old) => ops::rename(o, old, name),
            None => ops::add(o, name),
        });
        if done.is_some() {
            self.anims.insert(id, AnimState { name: name.to_string(), ..AnimState::default() });
        }
    }
}

fn remove(o: &mut Object, st: &mut AnimState) {
    if let Some(a) = ops::find(o, &st.name) {
        let mut i = 0;
        a.keys.retain(|_| {
            i += 1;
            !st.line.selection.contains(&(0, i - 1))
        });
    }
    st.line.selection.clear();
}
