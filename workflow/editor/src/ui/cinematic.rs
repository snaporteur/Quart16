//! The Cinematic window: the cutscenes of a scene on a time line, and what the views show of the
//! one that is chosen.

use std::collections::HashMap;
use std::sync::Arc;

use glam::{DVec3, Mat4, Vec2, Vec3};
use imgui::{Key as K, MouseCursor, Ui};
use tinyengine_compiler::cutscene::{MAX_PITCH_DEG, PLAYER_ACTOR};
use tinyengine_compiler::font;
use tinyengine_formats::cutscene::{Actor, Cutscene};
use tinyengine_formats::object::Object;
use tinyengine_formats::project::Project as Merged;
use tinyengine_formats::write;

use super::Editor;
use super::dialogs::Dialog;
use super::map::{GRAB, outline};
use super::properties::{choose, label};
use super::shell::Panel;
use super::timeline::{Act, Timeline, Track};
use super::views::PaneInput;
use crate::doc::content::{Content, Scene};
use crate::doc::cutscene::{self as ops, Cast, Change, Key, Lane};
use crate::doc::project::AssetKind;
use crate::doc::{animation, map};
use crate::geom::camera::{Free, GAME_FOV_Y, Kind};
use crate::geom::grid::snap;
use crate::geom::mesh::Model;
use crate::view::{Layer, Lines, line};

const CAMERA: [f32; 3] = [0.35, 0.85, 1.0];
const ACTOR: [f32; 3] = [0.6, 1.0, 0.45];
const EVENT: [f32; 3] = [1.0, 0.6, 0.2];
const SUBTITLE: [f32; 3] = [0.85, 0.7, 1.0];
const CHOSEN: [f32; 3] = [1.0; 3];
const FORM: f32 = 360.0;

/// What a name is asked for.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum CutName {
    New,
    Rename(String),
    /// An actor; none: a new one.
    Actor(Option<String>),
}

/// A point of a cutscene dragged in a view.
#[derive(Debug, Clone, PartialEq)]
enum Grip {
    Pos(usize),
    Target(usize),
    Actor(String, usize),
}

struct Drag {
    slot: usize,
    from: Vec2,
    grip: Grip,
    /// Where the point was, and the cutscene.
    at: Vec3,
    before: Cutscene,
}

/// The Cinematic window of a scene.
#[derive(Default)]
pub struct CineState {
    /// The cutscene that is shown, empty for none.
    pub name: String,
    pub line: Timeline,
    /// The camera view looks through the cutscene's camera.
    pub look: bool,
    /// See [`super::gamestate::GsState`].
    draft: Option<(Arc<Content>, Cutscene)>,
    drag: Option<Drag>,
}

/// What the views show of a cutscene.
pub struct Stage {
    pub cut: Cutscene,
    pub time: f64,
    /// The camera, when the view looks through it.
    pub eye: Option<Free>,
    selection: Vec<Key>,
}

fn text(c: &Cutscene) -> String {
    write::to_text(c).unwrap_or_default()
}

fn v3(p: [f64; 3]) -> Vec3 {
    DVec3::from(p).as_vec3()
}

fn chosen(cut: &Cutscene, line: &Timeline) -> Vec<Key> {
    let lanes = ops::lanes(cut);
    line.selection.iter().filter_map(|s| Some((lanes.get(s.0)?.clone(), s.1))).collect()
}

fn choose_keys(cut: &Cutscene, line: &mut Timeline, list: &[Key]) {
    let lanes = ops::lanes(cut);
    let find = |k: &Key| Some((lanes.iter().position(|l| *l == k.0)?, k.1));
    line.selection = list.iter().filter_map(find).collect();
}

impl Editor {
    /// The objects and the font of the project, read again when they changed.
    pub(super) fn cast(&mut self) -> Arc<Cast> {
        let Some(p) = &self.project else { return Arc::default() };
        let open: HashMap<String, (usize, Arc<Content>)> = self
            .docs
            .list
            .iter()
            .filter(|d| matches!(&*d.history.now, Content::Object(_)))
            .map(|d| {
                let now = d.history.now.clone();
                let ptr = Arc::as_ptr(&now) as *const u8 as usize;
                (d.title.trim_end_matches(".object").to_string(), (ptr, now))
            })
            .collect();
        let mut stamp: Vec<usize> = open.values().map(|o| o.0).collect();
        stamp.sort_unstable();
        stamp.push(p.revision as usize);
        if let Some((at, cast)) = &self.cast_of
            && *at == stamp
        {
            return cast.clone();
        }
        let mut objects = HashMap::new();
        for a in p.assets.iter().filter(|a| a.kind == AssetKind::Object) {
            let o = match open.get(&a.name).map(|o| &*o.1) {
                Some(Content::Object(o)) => Some(o.clone()),
                _ => Object::read(&p.file(a)).ok(),
            };
            objects.extend(o.map(|o| (a.name.clone(), Arc::new(o))));
        }
        let merged = Merged::load(&p.path).ok();
        let font = merged.as_ref().and_then(|m| m.font.as_ref());
        let font = font.and_then(|f| font::load(&p.dir.join("fonts"), f).ok());
        let player = merged.and_then(|m| Some(m.objects.get("player")?.object()?.to_string()));
        let player = player.unwrap_or_default();
        let cast = Arc::new(Cast { objects, player, font });
        self.cast_of = Some((stamp, cast.clone()));
        cast
    }

    /// The cutscene that is shown, with what is being changed.
    pub(super) fn cutscene(&self, id: usize) -> Option<Cutscene> {
        let s = self.cines.get(&id)?;
        let now = &self.docs.get(id)?.history.now;
        if let Some((from, c)) = &s.draft
            && Arc::ptr_eq(from, now)
        {
            return Some(c.clone());
        }
        let Content::Scene(scene) = &**now else { return None };
        scene.cutscenes.iter().find(|c| c.0 == s.name).map(|c| c.1.clone())
    }

    fn set_draft(&mut self, id: usize, c: Cutscene) {
        let now = self.docs.get(id).map(|d| d.history.now.clone());
        if let (Some(s), Some(now)) = (self.cines.get_mut(&id), now) {
            s.draft = Some((now, c));
        }
    }

    /// Writes the changes of time lines that are not in their documents yet.
    pub(super) fn flush_timelines(&mut self) {
        let ids: Vec<usize> = self.cines.keys().copied().collect();
        for id in ids {
            self.flush_cutscene(id);
        }
        self.flush_animations();
    }

    fn flush_cutscene(&mut self, id: usize) {
        let Some(s) = self.cines.get_mut(&id) else { return };
        let Some((from, new)) = s.draft.take() else { return };
        let name = s.name.clone();
        let fresh = self.docs.get(id).is_some_and(|d| Arc::ptr_eq(&d.history.now, &from));
        let Content::Scene(old) = &*from else { return };
        let same = old.cutscenes.iter().any(|c| c.0 == name && text(&c.1) == text(&new));
        if fresh && !same {
            self.edit_scene(id, |s| {
                if let Some(c) = s.cutscenes.iter_mut().find(|c| c.0 == name) {
                    c.1 = new;
                }
            });
        }
    }

    /// What the views show, when a cutscene is chosen.
    pub(super) fn stage(&mut self, ui: &Ui, id: usize) -> Option<Stage> {
        if !self.shown_panels[Panel::Cinematic as usize] {
            return None;
        }
        let cut = self.cutscene(id)?;
        let s = self.cines.get_mut(&id)?;
        s.line.advance(ui.io().delta_time, cut.duration, false);
        let time = s.line.time;
        let through = |(pos, target): (DVec3, DVec3)| {
            Free::looking(pos.as_vec3(), target.as_vec3(), GAME_FOV_Y)
        };
        let eye = ops::camera(&cut, time).filter(|_| s.look).map(through);
        let selection = chosen(&cut, &s.line);
        Some(Stage { cut, time, eye, selection })
    }

    /// Shows a cutscene of a scene in the Cinematic window.
    pub(super) fn show_cutscene(&mut self, id: usize, name: &str) {
        self.flush_timelines();
        self.cines.entry(id).or_default().name = name.to_string();
        self.shown_panels[Panel::Cinematic as usize] = true;
        self.front = Some(Panel::Cinematic);
    }

    pub(super) fn cine_playing(&self, id: usize) -> bool {
        self.cines.get(&id).is_some_and(|s| s.line.playing)
    }

    /// The actors at the time of the play head.
    pub(super) fn actors_layer(&mut self, s: &Scene, stage: &Stage) -> Layer {
        let cast = self.cast();
        let mut layer = Layer::new();
        let Some(look) = self.look(self.active.unwrap_or(usize::MAX)) else { return layer };
        for (n, a) in &stage.cut.actors {
            let Some(o) = cast.object(n, a) else { continue };
            let ground = |x: f64, z: f64| f64::from(map::ground(s, x as f32, z as f32));
            let Some(p) = ops::actor_at(a, stage.time, ground) else { continue };
            let model = Model::new(&animation::at(o, p.animation.as_deref(), p.clock));
            let q = map::rotation(p.yaw, 0.0, 0.0);
            let m = Mat4::from_rotation_translation(q, p.pos.as_vec3());
            look.add(&mut layer, &model.tris, &model.materials, m);
            for e in &model.edges {
                let [a, b] = e.map(|p| m.transform_point3(p));
                line(&mut layer.edges, a, b, ACTOR);
            }
        }
        layer
    }

    /// The points that can be dragged.
    fn grips(s: &Scene, c: &Cutscene) -> Vec<(Grip, Vec3)> {
        let ground = |x: f64, z: f64| f64::from(map::ground(s, x as f32, z as f32));
        let mut out = Vec::new();
        for (i, k) in c.camera.iter().enumerate() {
            out.push((Grip::Pos(i), v3(k.pos)));
            out.push((Grip::Target(i), v3(k.target)));
        }
        for (n, a) in &c.actors {
            for (i, k) in a.keys.iter().enumerate() {
                out.push((Grip::Actor(n.clone(), i), ops::place(k, ground).as_vec3()));
            }
        }
        out
    }

    /// Drags a point of the cutscene in a 2D view. Returns whether the mouse is taken.
    pub(super) fn cine_drag(&mut self, ui: &Ui, id: usize, s: &Scene, p: &PaneInput) -> bool {
        if p.kind == Kind::Camera {
            return false;
        }
        let Some(cut) = self.cutscene(id) else { return false };
        let (u, v) = p.kind.axes();
        let at = p.plane();
        let flat = |q: Vec3| Vec2::new(q.dot(u), q.dot(v));
        let busy = self.cines.get(&id).is_some_and(|c| c.drag.is_some());
        if !busy {
            let r = (GRAB + 3.0) / p.ortho.zoom;
            let all = Self::grips(s, &cut);
            let near = all.into_iter().filter(|g| (flat(g.1) - at).length() < r);
            // Those of the selected keys first.
            let state = self.cines.entry(id).or_default();
            let list = chosen(&cut, &state.line);
            let rank = |g: &Grip| !list.contains(&key_of(g));
            let d = |g: &(Grip, Vec3)| (flat(g.1) - at).length();
            let hit = near.min_by(|a, b| rank(&a.0).cmp(&rank(&b.0)).then(d(a).total_cmp(&d(b))));
            let Some((grip, point)) = hit else { return false };
            if p.hovered {
                ui.set_mouse_cursor(Some(MouseCursor::Hand));
            }
            if !p.pressed {
                return false;
            }
            let key = key_of(&grip);
            choose_keys(&cut, &mut state.line, std::slice::from_ref(&key));
            state.line.time = ops::keys(&cut, &key.0).get(key.1).map_or(0.0, |k| k.0);
            state.line.playing = false;
            state.drag = Some(Drag { slot: p.slot, from: at, grip, at: point, before: cut });
            return true;
        }
        let Some(state) = self.cines.get_mut(&id) else { return false };
        let Some(d) = state.drag.as_ref().filter(|d| d.slot == p.slot) else { return true };
        if p.held {
            let o = flat(d.at);
            if (at - d.from).length() * p.ortho.zoom > 3.0 {
                let to = snap(o + at - d.from, self.grid) - o;
                let cut = moved(&d.before, &d.grip, u * to.x + v * to.y, d.at);
                self.set_draft(id, cut);
            }
        } else {
            state.drag = None;
            self.flush_cutscene(id);
        }
        true
    }

    /// The path of the camera and of the actors, over a view.
    pub(super) fn cine_overlay(s: &Scene, stage: &Stage, kind: Kind, zoom: f32, out: &mut Lines) {
        let c = &stage.cut;
        for w in c.camera.windows(2).filter(|w| w[1].ease.as_deref() != Some("cut")) {
            line(out, v3(w[0].pos), v3(w[1].pos), CAMERA);
        }
        let ground = |x: f64, z: f64| f64::from(map::ground(s, x as f32, z as f32));
        for a in c.actors.values() {
            let at: Vec<Vec3> = a.keys.iter().map(|k| ops::place(k, ground).as_vec3()).collect();
            at.windows(2).for_each(|w| line(out, w[0], w[1], ACTOR));
        }
        // The camera now, and where it looks.
        if let Some((pos, target)) = ops::camera(c, stage.time)
            && stage.eye.is_none()
        {
            line(out, pos.as_vec3(), target.as_vec3(), [1.0, 0.35, 0.3]);
        }
        for (g, p) in Self::grips(s, c) {
            let selected = stage.selection.contains(&key_of(&g));
            let color = match (&g, selected) {
                (_, true) => CHOSEN,
                (Grip::Actor(..), _) => ACTOR,
                _ => CAMERA,
            };
            let target = matches!(g, Grip::Target(_));
            if target
                && selected
                && let Grip::Target(i) = g
            {
                line(out, v3(c.camera[i].pos), p, color);
            }
            if kind != Kind::Camera {
                let (u, v) = kind.axes();
                let q = Vec2::new(p.dot(u), p.dot(v));
                let r = if target { 2.5 } else { 4.0 } / zoom;
                outline(out, kind, q - r, q + r, color);
            }
        }
    }

    // --- the window ---------------------------------------------------------------------

    pub(super) fn cinematic_panel(&mut self, ui: &Ui, scene: Option<usize>, focused: bool) {
        let Some(id) = scene else { return };
        let Some(d) = self.docs.get(id) else { return };
        let now = d.history.now.clone();
        let Content::Scene(s) = &*now else { return };
        let mut st = self.cines.remove(&id).unwrap_or_default();
        if s.cutscenes.iter().all(|c| c.0 != st.name) {
            st.name.clear();
            (st.draft, st.drag) = (None, None);
        }
        ui.set_next_item_width(170.0);
        let shown = if st.name.is_empty() { "(no cutscene)" } else { &st.name };
        let mut pick = None;
        if let Some(_c) = ui.begin_combo("##cutscene", shown) {
            let names = s.cutscenes.iter().map(|c| c.0.clone());
            for n in std::iter::once(String::new()).chain(names) {
                let text = if n.is_empty() { "(no cutscene)" } else { &n };
                if ui.selectable_config(text).selected(n == st.name).build() {
                    pick = Some(n);
                }
            }
        }
        ui.same_line();
        if small(ui, "New cutscene") {
            self.dialog = Some(Dialog::CutName(id, CutName::New, String::new()));
        }
        if let Some(n) = pick {
            self.cines.insert(id, st);
            self.flush_cutscene(id);
            let st = self.cines.entry(id).or_default();
            *st = CineState { name: n, ..CineState::default() };
            return;
        }
        let Some(saved) = s.cutscenes.iter().find(|c| c.0 == st.name).map(|c| &c.1) else {
            self.cines.insert(id, st);
            return;
        };
        let draft = st.draft.take().filter(|x| Arc::ptr_eq(&x.0, &now));
        let mut c = draft.map_or_else(|| saved.clone(), |x| x.1);
        ui.same_line();
        if small(ui, "Rename") {
            let n = st.name.clone();
            self.dialog = Some(Dialog::CutName(id, CutName::Rename(n.clone()), n));
        }
        ui.same_line();
        let delete = small(ui, "Delete");
        ui.same_line();
        st.line.buttons(ui, c.duration);
        ui.same_line();
        ui.set_next_item_width(60.0);
        ui.input_scalar("Duration", &mut c.duration).display_format("%.2f").build();
        ui.same_line();
        ui.checkbox("Look through", &mut st.look);
        #[cfg(test)]
        super::tests::record("look", ui.item_rect_min().map(|x| x + 8.0));
        ui.same_line();
        if small(ui, "Key from the free camera") {
            let key = self.camera_key(id, &mut c, s, st.line.time);
            choose_keys(&c, &mut st.line, &[key]);
        }
        let cast = self.cast();
        let mut full =
            Cast { objects: cast.objects.clone(), player: cast.player.clone(), font: None };
        full.objects.extend(s.blocks.iter().cloned());
        full.font.clone_from(&cast.font);
        let found = ops::problems(&c, &full, s.file.size);
        if let Some((key, t)) = found.first() {
            let more =
                if found.len() > 1 { format!("  (+{})", found.len() - 1) } else { String::new() };
            let place = match key {
                Some((Lane::Camera, i)) => format!("camera {}: ", i + 1),
                Some((Lane::Actor(n), i)) => format!("{n} {}: ", i + 1),
                Some((Lane::Events, i)) => format!("event {}: ", i + 1),
                Some((Lane::Subtitles, i)) => format!("subtitle {}: ", i + 1),
                None => String::new(),
            };
            let color = ui.push_style_color(imgui::StyleColor::Text, [1.0, 0.45, 0.4, 1.0]);
            if ui.selectable(format!("{place}{t}{more}"))
                && let Some(k) = key
            {
                choose_keys(&c, &mut st.line, std::slice::from_ref(k));
            }
            color.pop();
            #[cfg(test)]
            super::tests::record_item(ui, "cut problem");
        } else if let Some(s) = ops::subtitle(&c, st.line.time) {
            let who = s.speaker.as_ref().map_or(String::new(), |w| format!("{w}: "));
            ui.text_colored([0.85, 0.7, 1.0, 1.0], format!("{who}{}", s.text));
        }
        let tracks: Vec<Track> = ops::lanes(&c)
            .iter()
            .map(|l| {
                let (name, color) = match l {
                    Lane::Camera => ("Camera".to_string(), CAMERA),
                    Lane::Actor(n) => (n.clone(), ACTOR),
                    Lane::Events => ("Events".into(), EVENT),
                    Lane::Subtitles => ("Subtitles".into(), SUBTITLE),
                };
                Track { name, color, keys: ops::keys(&c, l) }
            })
            .collect();
        let width = (ui.content_region_avail()[0] - FORM - 8.0).max(200.0);
        match st.line.show(ui, width, &tracks, c.duration) {
            Some(Act::Move { by, copy }) => {
                let how = if copy { Change::Copy(by) } else { Change::Move(by) };
                let list = chosen(&c, &st.line);
                let new = ops::change_keys(&mut c, &list, how);
                choose_keys(&c, &mut st.line, &new);
            }
            Some(Act::Add { track, t }) => {
                let lane = ops::lanes(&c)[track].clone();
                let key = self.add_cut_key(id, &mut c, &lane, t);
                choose_keys(&c, &mut st.line, &[key]);
                st.line.time = t;
            }
            None => {}
        }
        ui.same_line();
        ui.child_window("key").size([0.0, 0.0]).build(|| {
            let list = chosen(&c, &st.line);
            if !list.is_empty() {
                if small(ui, "Copy to the play head") {
                    let first =
                        list.iter().map(|k| ops::keys(&c, &k.0)[k.1].0).fold(f64::MAX, f64::min);
                    let new = ops::change_keys(&mut c, &list, Change::Copy(st.line.time - first));
                    choose_keys(&c, &mut st.line, &new);
                }
                ui.same_line();
                if small(ui, "Delete keys") {
                    ops::change_keys(&mut c, &list, Change::Remove);
                    st.line.selection.clear();
                }
            }
            let list = chosen(&c, &st.line);
            match &list[..] {
                [] => self.cast_form(ui, id, &mut st, &mut c),
                [k] => self.key_form(ui, id, &mut st, &mut c, k.clone(), s, &full),
                _ => ui.text(format!("{} keys", list.len())),
            }
        });
        if focused && !ui.io().want_text_input && self.dialog.is_none() {
            if ui.is_key_pressed(K::Delete) || ui.is_key_pressed(K::Backspace) {
                let list = chosen(&c, &st.line);
                ops::change_keys(&mut c, &list, Change::Remove);
                st.line.selection.clear();
            }
            if ui.is_key_pressed_no_repeat(K::Space) {
                st.line.toggle(c.duration);
            }
        }
        let name = st.name.clone();
        let changed = text(&c) != text(saved);
        if changed {
            st.draft = Some((now.clone(), c));
        }
        self.cines.insert(id, st);
        if changed && !ui.is_any_item_active() {
            self.flush_cutscene(id);
        }
        if delete {
            self.edit_scene(id, |s| s.cutscenes.retain(|c| c.0 != name));
        }
    }

    /// A camera key where the free camera is. It looks at the ground it sees, or 5 m ahead.
    fn camera_key(&self, id: usize, c: &mut Cutscene, s: &Scene, t: f64) -> Key {
        let (pos, target) = self.free_look(id, s);
        let i = c.camera.iter().position(|k| (k.t - t).abs() < 0.0015);
        let key = match i {
            Some(i) => (Lane::Camera, i),
            None => ops::add_key(c, &Lane::Camera, t, (pos, target)),
        };
        if let Some(k) = c.camera.get_mut(key.1) {
            (k.pos, k.target) = (ops::arr(pos), ops::arr(target));
        }
        key
    }

    fn free_look(&self, id: usize, s: &Scene) -> (DVec3, DVec3) {
        let free = self.views.iter().find(|v| v.0 == id).map(|v| v.1.free());
        let Some(mut f) = free else { return (DVec3::ZERO, DVec3::X) };
        let most = (MAX_PITCH_DEG as f32 - 0.5).to_radians();
        f.pitch = f.pitch.clamp(-most, most);
        let d = f.forward();
        let below = |k: &f32| {
            let p = f.pos + d * *k;
            p.y <= map::ground(s, p.x, p.z)
        };
        let steps = (2..120).map(|k| k as f32 * 0.5);
        let far = if d.y < 0.0 { steps.into_iter().find(below) } else { None };
        (f.pos.as_dvec3(), (f.pos + d * far.unwrap_or(5.0)).as_dvec3())
    }

    fn add_cut_key(&self, id: usize, c: &mut Cutscene, lane: &Lane, t: f64) -> Key {
        let at = match self.scene(id) {
            Some(s) => self.free_look(id, &s),
            None => (DVec3::ZERO, DVec3::X),
        };
        ops::add_key(c, lane, t, at)
    }

    /// Without a key: the actors, and what can be added at the play head.
    fn cast_form(&mut self, ui: &Ui, id: usize, st: &mut CineState, c: &mut Cutscene) {
        let objects: Vec<String> = {
            let mut l: Vec<String> = self.cast().objects.keys().cloned().collect();
            l.sort();
            l
        };
        let mut add = None;
        for (text, lane) in
            [("+ Camera", Lane::Camera), ("+ Event", Lane::Events), ("+ Subtitle", Lane::Subtitles)]
        {
            if small(ui, text) {
                add = Some(lane);
            }
            ui.same_line();
        }
        ui.new_line();
        let mut gone = None;
        for (n, a) in &mut c.actors {
            let _id = ui.push_id(n.as_str());
            ui.align_text_to_frame_padding();
            ui.text(n);
            ui.same_line_with_pos(90.0);
            match &mut a.object {
                Some(o) if n != PLAYER_ACTOR => {
                    ui.set_next_item_width(110.0);
                    if let Some(_c) = ui.begin_combo("##object", o.as_str()) {
                        for x in &objects {
                            if ui.selectable_config(x).selected(x == o).build() {
                                o.clone_from(x);
                            }
                        }
                    }
                }
                _ => ui.text_disabled("the player"),
            }
            ui.same_line_with_pos(206.0);
            if ui.small_button("+ Key") {
                add = Some(Lane::Actor(n.clone()));
            }
            if n != PLAYER_ACTOR {
                ui.same_line();
                if ui.small_button("Rename") {
                    let what = CutName::Actor(Some(n.clone()));
                    self.dialog = Some(Dialog::CutName(id, what, n.clone()));
                }
            }
            ui.same_line();
            if ui.small_button("x") {
                gone = Some(n.clone());
            }
        }
        if let Some(n) = gone {
            c.actors.remove(&n);
        }
        if small(ui, "+ Actor") {
            self.dialog = Some(Dialog::CutName(id, CutName::Actor(None), String::new()));
        }
        if !c.actors.contains_key(PLAYER_ACTOR) {
            ui.same_line();
            if small(ui, "+ Player") {
                c.actors.insert(PLAYER_ACTOR.into(), Actor { object: None, keys: Vec::new() });
                add = Some(Lane::Actor(PLAYER_ACTOR.into()));
            }
        }
        if let Some(lane) = add {
            let key = self.add_cut_key(id, c, &lane, st.line.time);
            choose_keys(c, &mut st.line, &[key]);
        }
    }

    #[expect(clippy::too_many_arguments)]
    fn key_form(
        &mut self,
        ui: &Ui,
        id: usize,
        st: &mut CineState,
        c: &mut Cutscene,
        key: Key,
        s: &Scene,
        cast: &Cast,
    ) {
        let mut t = ops::keys(c, &key.0)[key.1].0;
        label(ui, "Time (s)");
        if ui.input_scalar("##t", &mut t).display_format("%.3f").enter_returns_true(true).build() {
            let new = ops::set_time(c, &key, t);
            choose_keys(c, &mut st.line, &[new]);
            return;
        }
        match &key.0 {
            Lane::Camera => {
                let k = &mut c.camera[key.1];
                label(ui, "Position");
                ui.input_scalar_n("##pos", &mut k.pos).display_format("%.2f").build();
                label(ui, "Looks at");
                ui.input_scalar_n("##target", &mut k.target).display_format("%.2f").build();
                label(ui, "Transition");
                let now = k.ease.clone().unwrap_or_else(|| "linear".into());
                if let Some(_c) = ui.begin_combo("##ease", &now) {
                    for e in ["linear", "smooth", "cut"] {
                        if ui.selectable_config(e).selected(e == now).build() && e != now {
                            k.ease = Some(e.to_string()).filter(|e| e != "linear");
                        }
                    }
                }
                if small(ui, "From the free camera") {
                    let (pos, target) = self.free_look(id, s);
                    (k.pos, k.target) = (ops::arr(pos), ops::arr(target));
                }
                ui.same_line();
                if small(ui, "Go there") {
                    let f = Free::looking(v3(k.pos), v3(k.target), crate::geom::camera::FOV_Y);
                    if let Some(v) = self.views.iter_mut().find(|v| v.0 == id) {
                        *v.1.free_mut() = f;
                    }
                }
            }
            Lane::Actor(n) => {
                let Some(a) = c.actors.get_mut(n) else { return };
                let object = cast.object(n, a).cloned();
                let k = &mut a.keys[key.1];
                label(ui, "Position");
                ui.input_scalar_n("##pos", &mut k.pos[..]).display_format("%.2f").build();
                label(ui, "On the ground");
                let mut flat = k.pos.len() == 2;
                if ui.checkbox("##ground", &mut flat) {
                    k.pos = match k.pos[..] {
                        [x, _, z] => vec![x, z],
                        [x, z] => {
                            vec![x, f64::from(map::ground(s, x as f32, z as f32)), z]
                        }
                        _ => vec![0.0, 0.0],
                    };
                }
                label(ui, "Yaw");
                ui.input_scalar("##yaw", &mut k.yaw).display_format("%.1f").build();
                let anims = object.iter().flat_map(|o| &o.character).flat_map(|c| &c.animations);
                let anims: Vec<String> = anims.map(|a| a.name.clone()).collect();
                if !anims.is_empty() || k.animation.is_some() {
                    label(ui, "Animation");
                    let shown = k.animation.clone().unwrap_or_else(|| "(as before)".into());
                    if let Some(_c) = ui.begin_combo("##animation", shown) {
                        if ui
                            .selectable_config("(as before)")
                            .selected(k.animation.is_none())
                            .build()
                        {
                            k.animation = None;
                        }
                        for x in &anims {
                            let on = k.animation.as_ref() == Some(x);
                            if ui.selectable_config(x).selected(on).build() {
                                k.animation = Some(x.clone());
                            }
                        }
                    }
                }
            }
            Lane::Events => {
                let names: std::collections::BTreeSet<String> =
                    s.cutscenes.iter().flat_map(|x| &x.1.events).map(|e| e.name.clone()).collect();
                label(ui, "Name");
                let names: Vec<String> = names.into_iter().collect();
                choose(ui, "name", &mut c.events[key.1].name, &names);
            }
            Lane::Subtitles => {
                let k = &mut c.subtitles[key.1];
                label(ui, "Waits");
                let mut wait = k.wait == Some(true);
                if ui.checkbox("for the player", &mut wait) {
                    k.wait = wait.then_some(true);
                    k.duration = (!wait).then_some(1.0);
                }
                if let Some(d) = &mut k.duration {
                    label(ui, "Duration (s)");
                    ui.input_scalar("##duration", d).display_format("%.2f").build();
                }
                label(ui, "Speaker");
                let mut who = k.speaker.clone().unwrap_or_default();
                if ui.input_text("##speaker", &mut who).build() {
                    k.speaker = Some(who).filter(|w| !w.is_empty());
                }
                ui.input_text_multiline("##text", &mut k.text, [FORM - 24.0, 46.0]).build();
            }
        }
    }

    /// The name of a dialog was accepted.
    pub(super) fn cut_named(&mut self, id: usize, what: CutName, name: &str) {
        self.flush_timelines();
        let Some(path) = self.docs.get(id).map(|d| d.path.clone()) else { return };
        let Some(s) = self.scene(id) else { return };
        let r = match &what {
            CutName::Rename(old) if old == name => return,
            CutName::New | CutName::Rename(_) => {
                let other = self.docs.list.iter().any(|d| match &*d.history.now {
                    Content::Scene(s) => s.cutscenes.iter().any(|c| c.0 == name),
                    _ => false,
                });
                // A file this scene deleted but did not save yet is in the way as well.
                match other || ops::file(&path, name).exists() {
                    true => Err(anyhow::anyhow!("there is already a cutscene named {name:?}")),
                    false => Ok(()),
                }
            }
            CutName::Actor(old) => {
                let taken = self.cutscene(id).is_some_and(|c| c.actors.contains_key(name));
                match taken && old.as_deref() != Some(name) || name == PLAYER_ACTOR {
                    true => Err(anyhow::anyhow!("there is already an actor named {name:?}")),
                    false => Ok(()),
                }
            }
        };
        if self.report(r).is_none() {
            return;
        }
        let objects = self.cast();
        let first = objects.objects.keys().min().cloned();
        let default =
            objects.objects.keys().any(|k| k == "pedestrian").then(|| "pedestrian".into());
        let shown = self.cines.get(&id).map(|c| c.name.clone()).unwrap_or_default();
        let classes = self.project.as_ref().map(|p| p.classes.clone()).unwrap_or_default();
        let at = self.free_look(id, &s).1;
        let time = self.cines.get(&id).map_or(0.0, |c| c.line.time);
        self.edit_scene(id, |s| match &what {
            CutName::New => {
                s.cutscenes.push((name.to_string(), ops::new(&s.name)));
                s.cutscenes.sort_by(|a, b| a.0.cmp(&b.0));
            }
            CutName::Rename(old) => {
                for c in s.cutscenes.iter_mut().filter(|c| c.0 == *old) {
                    c.0 = name.to_string();
                }
                s.cutscenes.sort_by(|a, b| a.0.cmp(&b.0));
                // The entities of the scene that play it.
                s.file
                    .start
                    .cutscene
                    .iter_mut()
                    .filter(|c| *c == old)
                    .for_each(|c| *c = name.into());
                let groups = s.groups.iter_mut().flat_map(|g| &mut g.1.entities);
                for i in s.file.entities.iter_mut().chain(groups) {
                    let Some(Ok(c)) = i.class.as_deref().map(|c| classes.find(c)) else { continue };
                    for (k, v) in &mut i.keys {
                        let plays = c.1.keys.get(k).is_some_and(|k| k.ty == "cutscene");
                        if plays && v == old.as_str() {
                            *v = name.into();
                        }
                    }
                }
            }
            CutName::Actor(old) => {
                let Some(c) = s.cutscenes.iter_mut().find(|c| c.0 == shown) else { return };
                match old.as_ref().and_then(|o| c.1.actors.remove(o)) {
                    Some(a) => drop(c.1.actors.insert(name.to_string(), a)),
                    None => {
                        let a = Actor { object: default.or(first), keys: Vec::new() };
                        c.1.actors.insert(name.to_string(), a);
                        let lane = Lane::Actor(name.to_string());
                        ops::add_key(&mut c.1, &lane, time, (at, at));
                    }
                }
            }
        });
        if !matches!(what, CutName::Actor(_)) {
            let st = self.cines.entry(id).or_default();
            *st = CineState { name: name.to_string(), ..CineState::default() };
        }
    }
}

fn key_of(g: &Grip) -> Key {
    match g {
        Grip::Pos(i) | Grip::Target(i) => (Lane::Camera, *i),
        Grip::Actor(n, i) => (Lane::Actor(n.clone()), *i),
    }
}

/// The cutscene with a point moved. An actor that stands on the ground stays there, unless it is
/// moved up or down.
fn moved(c: &Cutscene, g: &Grip, d: Vec3, at: Vec3) -> Cutscene {
    let mut c = c.clone();
    let d64 = d.as_dvec3();
    match g {
        Grip::Pos(i) => c.camera[*i].pos = ops::arr(DVec3::from(c.camera[*i].pos) + d64),
        Grip::Target(i) => c.camera[*i].target = ops::arr(DVec3::from(c.camera[*i].target) + d64),
        Grip::Actor(n, i) => {
            if let Some(k) = c.actors.get_mut(n).and_then(|a| a.keys.get_mut(*i)) {
                let [x, y, z] = ops::arr((at + d).as_dvec3());
                k.pos = match k.pos.len() == 2 && d.y == 0.0 {
                    true => vec![x, z],
                    false => vec![x, y, z],
                };
            }
        }
    }
    c
}

pub(super) fn small(ui: &Ui, text: &str) -> bool {
    let b = ui.button(text);
    #[cfg(test)]
    super::tests::record_item(ui, text);
    b
}

#[cfg(test)]
mod tests {
    use tinyengine_formats::cutscene::{ActorKey, CameraKey, Subtitle};

    use super::*;
    use crate::doc::tests::assets;
    use crate::settings::Settings;

    /// Every kind of mistake: what is shown is refused by the compiler, and the other way round.
    #[test]
    fn the_problems_are_those_of_the_compiler() {
        let (_t, dir) = assets();
        let mut e = Editor::new(Settings::default());
        e.open_path(&dir.join("project.json")).unwrap();
        e.open_path(&dir.join("scenes/test.scene.json")).unwrap();
        let id = e.docs.list.iter().find(|d| d.title == "test.scene").unwrap().id;
        let s = e.scene(id).unwrap();
        let cast = e.cast();
        let file = dir.join("cutscenes/talk.cutscene.json");
        let base = s.cutscenes.iter().find(|c| c.0 == "talk").unwrap().1.clone();
        let compiles = |c: &Cutscene| {
            write::save(&file, c).unwrap();
            let r = tinyengine_compiler::compile::compile_with(&dir, &crate::doc::tests::small());
            r.map(|_| ()).map_err(|e| format!("{e:#}"))
        };
        let shown = |c: &Cutscene| ops::problems(c, &cast, s.file.size);
        assert_eq!(compiles(&base), Ok(()));
        assert!(shown(&base).is_empty(), "{:?}", shown(&base));
        type Edit = fn(&mut Cutscene);
        fn vendor(c: &mut Cutscene) -> &mut Actor {
            c.actors.get_mut("vendor").unwrap()
        }
        fn sub(c: &mut Cutscene) -> &mut Subtitle {
            &mut c.subtitles[0]
        }
        fn cam(c: &mut Cutscene) -> &mut CameraKey {
            &mut c.camera[1]
        }
        fn key(c: &mut Cutscene) -> &mut ActorKey {
            &mut vendor(c).keys[0]
        }
        let bad: [(&str, Edit); 28] = [
            ("no duration", |c| c.duration = 0.0),
            ("too long", |c| c.duration = 4000.0),
            ("cut short", |c| c.duration = 3.2),
            ("same time", |c| cam(c).t = 0.0),
            ("order", |c| c.camera.swap(0, 1)),
            ("negative", |c| c.camera[0].t = -1.0),
            ("same point", |c| cam(c).target = cam(c).pos),
            ("steep", |c| cam(c).target = [35.0, 30.0, 20.1]),
            ("far", |c| cam(c).pos = [20000.0, 3.0, 0.0]),
            ("ease", |c| cam(c).ease = Some("x".into())),
            ("no object", |c| vendor(c).object = Some("nobody".into())),
            ("no object at all", |c| vendor(c).object = None),
            ("player's object", |c| {
                c.actors.get_mut("player").unwrap().object = Some("car".into())
            }),
            ("no key", |c| vendor(c).keys.clear()),
            ("animation", |c| key(c).animation = Some("fly".into())),
            ("a car that walks", |c| {
                c.actors.get_mut("van").unwrap().keys[0].animation = Some("walk".into())
            }),
            ("outside", |c| key(c).pos = vec![-3.0, 2.0]),
            ("one number", |c| key(c).pos = vec![3.0]),
            ("too far", |c| key(c).pos = vec![3.0, 17000.0, 3.0]),
            ("event", |c| c.events[0].name = "Give it".into()),
            ("event order", |c| c.events.swap(0, 1)),
            ("subtitle too long", |c| sub(c).duration = Some(8.0)),
            ("overlap", |c| sub(c).duration = Some(2.0)),
            ("wait and duration", |c| sub(c).wait = Some(true)),
            ("neither", |c| sub(c).duration = None),
            ("no text", |c| sub(c).text.clear()),
            ("long text", |c| sub(c).text = "mot ".repeat(60)),
            ("speaker", |c| sub(c).speaker = Some(String::new())),
        ];
        for (what, f) in bad {
            let mut c = base.clone();
            f(&mut c);
            assert!(compiles(&c).is_err(), "{what}: the compiler takes it");
            assert!(!shown(&c).is_empty(), "{what}: it is not shown");
        }
        let mut c = base.clone();
        c.actors = (0..13).map(|k| (format!("a{k}"), vendor(&mut base.clone()).clone())).collect();
        assert!(compiles(&c).is_err() && !shown(&c).is_empty(), "13 actors");
        let good: [(&str, Edit); 6] = [
            ("no camera", |c| c.camera.clear()),
            ("no actor", |c| c.actors.clear()),
            ("high", |c| key(c).pos = vec![-3.0, 2.0, -5.0]),
            ("two events", |c| c.events[1].t = 1.0),
            ("accents", |c| sub(c).text = "Où ça, déjà ?".into()),
            ("cut", |c| cam(c).ease = Some("cut".into())),
        ];
        for (what, f) in good {
            let mut c = base.clone();
            f(&mut c);
            assert_eq!(compiles(&c), Ok(()), "{what}");
            assert!(shown(&c).is_empty(), "{what}: {:?}", shown(&c));
        }
    }
}
