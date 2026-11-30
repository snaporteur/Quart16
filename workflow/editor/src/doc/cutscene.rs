//! Cutscenes: the operations on their tracks, what they show at a time (as `e_cutscene.c` does),
//! and what the compiler refuses.

use std::collections::HashMap;
use std::path::{Path, PathBuf};
use std::sync::Arc;

use glam::DVec3;
use serde_json::json;
use tinyengine_compiler::cutscene::{
    MAX_ACTORS, MAX_COORD_M, MAX_DURATION_S, MAX_PITCH_DEG, PLAYER_ACTOR, SUBTITLE_W, wrap,
};
use tinyengine_compiler::font;
use tinyengine_compiler::ir::IrFont;
use tinyengine_formats::cutscene::{
    Actor, ActorKey, CUTSCENE_SUFFIX, CameraKey, Cutscene, Event, Subtitle,
};
use tinyengine_formats::file::check_name;
use tinyengine_formats::object::Object;
use tinyengine_formats::tree::find;

use super::content::assets;

/// A track of the time line.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Lane {
    Camera,
    Actor(String),
    Events,
    Subtitles,
}

/// A key: its track and its number there.
pub type Key = (Lane, usize);

/// The file of a cutscene of a scene. A new one goes to the folder `cutscenes`.
pub fn file(scene: &Path, name: &str) -> PathBuf {
    let assets = assets(scene);
    find(&assets, name, CUTSCENE_SUFFIX)
        .unwrap_or_else(|| assets.join("cutscenes").join(format!("{name}{CUTSCENE_SUFFIX}")))
}

pub fn new(scene: &str) -> Cutscene {
    let c = json!({ "format": "tinyengine.cutscene", "version": 1, "scene": scene, "duration": 5 });
    serde_json::from_value(c).expect("a valid cutscene")
}

/// Times are written in milliseconds, positions in centimetres.
pub fn round_t(t: f64) -> f64 {
    (t * 1000.0).round() / 1000.0
}

fn round(v: f64) -> f64 {
    (v * 100.0).round() / 100.0
}

pub fn arr(v: DVec3) -> [f64; 3] {
    v.to_array().map(round)
}

pub fn lanes(c: &Cutscene) -> Vec<Lane> {
    let actors = c.actors.keys().map(|n| Lane::Actor(n.clone()));
    [Lane::Camera].into_iter().chain(actors).chain([Lane::Events, Lane::Subtitles]).collect()
}

/// The time of each key of a track, and how long it lasts.
pub fn keys(c: &Cutscene, lane: &Lane) -> Vec<(f64, f64)> {
    match lane {
        Lane::Camera => c.camera.iter().map(|k| (k.t, 0.0)).collect(),
        Lane::Actor(n) => {
            c.actors.get(n).iter().flat_map(|a| &a.keys).map(|k| (k.t, 0.0)).collect()
        }
        Lane::Events => c.events.iter().map(|k| (k.t, 0.0)).collect(),
        Lane::Subtitles => c.subtitles.iter().map(|k| (k.t, k.duration.unwrap_or(0.0))).collect(),
    }
}

/// Something with a time.
trait Timed: Clone {
    fn t(&mut self) -> &mut f64;
}

macro_rules! timed {
    ($($t:ty),*) => { $(impl Timed for $t { fn t(&mut self) -> &mut f64 { &mut self.t } })* };
}
timed!(CameraKey, ActorKey, Event, Subtitle);

/// Moves or copies the keys `list`, removes them, or only sorts. Returns where they are now.
fn change<T: Timed>(v: &mut Vec<T>, list: &[usize], how: Change, duration: f64) -> Vec<usize> {
    let mut all: Vec<(T, bool)> = Vec::new();
    for (i, k) in v.drain(..).enumerate() {
        let chosen = list.contains(&i);
        match how {
            Change::Remove if chosen => {}
            Change::Move(by) if chosen => {
                let mut k = k;
                *k.t() = round_t((*k.t() + by).clamp(0.0, duration.max(0.0)));
                all.push((k, true));
            }
            Change::Copy(by) if chosen => {
                let mut new = k.clone();
                *new.t() = round_t((*new.t() + by).clamp(0.0, duration.max(0.0)));
                all.push((k, false));
                all.push((new, true));
            }
            _ => all.push((k, chosen)),
        }
    }
    all.sort_by(|a, b| a.0.clone().t().total_cmp(b.0.clone().t()));
    let out = (0..all.len()).filter(|&i| all[i].1).collect();
    v.extend(all.into_iter().map(|k| k.0));
    out
}

#[derive(Debug, Clone, Copy)]
pub enum Change {
    Move(f64),
    Copy(f64),
    Remove,
}

fn change_lane(c: &mut Cutscene, lane: &Lane, list: &[usize], how: Change) -> Vec<usize> {
    let d = c.duration;
    match lane {
        Lane::Camera => change(&mut c.camera, list, how, d),
        Lane::Actor(n) => {
            c.actors.get_mut(n).map(|a| change(&mut a.keys, list, how, d)).unwrap_or_default()
        }
        Lane::Events => change(&mut c.events, list, how, d),
        Lane::Subtitles => change(&mut c.subtitles, list, how, d),
    }
}

/// Moves, copies or removes keys. Returns where they are now.
pub fn change_keys(c: &mut Cutscene, list: &[Key], how: Change) -> Vec<Key> {
    let mut out = Vec::new();
    for lane in lanes(c) {
        let mine: Vec<usize> = list.iter().filter(|k| k.0 == lane).map(|k| k.1).collect();
        if !mine.is_empty() {
            let new = change_lane(c, &lane, &mine, how);
            out.extend(new.into_iter().map(|i| (lane.clone(), i)));
        }
    }
    if matches!(how, Change::Remove) { Vec::new() } else { out }
}

/// Sorts a track after a time was written. Returns where the key went.
pub fn sort(c: &mut Cutscene, key: &Key) -> Key {
    let new = change_lane(c, &key.0, &[key.1], Change::Move(0.0));
    (key.0.clone(), new.first().copied().unwrap_or(0))
}

/// Adds a key that changes nothing to what is shown at `t`. Returns it.
pub fn add_key(c: &mut Cutscene, lane: &Lane, t: f64, at: (DVec3, DVec3)) -> Key {
    let t = round_t(t.clamp(0.0, c.duration.max(0.0)));
    let i = match lane {
        Lane::Camera => {
            let (pos, target) = camera(c, t).unwrap_or(at);
            c.camera.push(CameraKey { t, pos: arr(pos), target: arr(target), ease: None });
            c.camera.len() - 1
        }
        Lane::Actor(n) => {
            let Some(a) = c.actors.get_mut(n) else { return (lane.clone(), 0) };
            let flat = a.keys.iter().all(|k| k.pos.len() == 2);
            let k = match actor_at(a, t, |_, _| 0.0) {
                Some(p) => {
                    let [x, y, z] = arr(p.pos);
                    let pos = if flat { vec![x, z] } else { vec![x, y, z] };
                    ActorKey { t, pos, yaw: round(p.yaw), animation: None }
                }
                None => {
                    let [x, _, z] = arr(at.1);
                    ActorKey { t, pos: vec![x, z], yaw: 0.0, animation: None }
                }
            };
            a.keys.push(k);
            a.keys.len() - 1
        }
        Lane::Events => {
            c.events.push(Event { t, name: "event".into() });
            c.events.len() - 1
        }
        Lane::Subtitles => {
            let text = "Text".to_string();
            // Until the next one, two seconds at most.
            let next =
                c.subtitles.iter().map(|s| s.t).filter(|&n| n > t).fold(c.duration, f64::min);
            let duration = Some(round_t((next - t).clamp(0.1, 2.0)));
            c.subtitles.push(Subtitle { t, duration, wait: None, speaker: None, text });
            c.subtitles.len() - 1
        }
    };
    sort(c, &(lane.clone(), i))
}

pub fn set_time(c: &mut Cutscene, key: &Key, t: f64) -> Key {
    let t = round_t(t.clamp(0.0, c.duration.max(0.0)));
    let now = keys(c, &key.0).get(key.1).map_or(0.0, |k| k.0);
    let new = change_lane(c, &key.0, &[key.1], Change::Move(t - now));
    (key.0.clone(), new.first().copied().unwrap_or(0))
}

// --- what is shown at a time ------------------------------------------------------------

/// The key before `t`, and the share of the way to the next one.
fn locate(times: &[f64], t: f64) -> (usize, f64) {
    let mut i = 0;
    while i + 1 < times.len() && times[i + 1] <= t {
        i += 1;
    }
    let Some(&b) = times.get(i + 1) else { return (i, 0.0) };
    let a = times[i];
    if t <= a || b <= a { (i, 0.0) } else { (i, (t - a) / (b - a)) }
}

/// Where the camera is, and the point it looks at.
pub fn camera(c: &Cutscene, t: f64) -> Option<(DVec3, DVec3)> {
    let times: Vec<f64> = c.camera.iter().map(|k| k.t).collect();
    let (i, mut f) = locate(&times, t);
    let a = c.camera.get(i)?;
    let b = c.camera.get(i + 1).unwrap_or(a);
    match b.ease.as_deref() {
        Some("cut") => f = 0.0,
        Some("smooth") => f = f * f * (3.0 - 2.0 * f),
        _ => {}
    }
    let mix = |a: [f64; 3], b: [f64; 3]| DVec3::from(a).lerp(DVec3::from(b), f);
    Some((mix(a.pos, b.pos), mix(a.target, b.target)))
}

/// An actor at a time.
#[derive(Debug, Clone, PartialEq)]
pub struct Pose {
    pub pos: DVec3,
    pub yaw: f64,
    /// The animation, and the time into it.
    pub animation: Option<String>,
    pub clock: f64,
}

pub fn place(k: &ActorKey, ground: impl Fn(f64, f64) -> f64) -> DVec3 {
    match k.pos[..] {
        [x, y, z] => DVec3::new(x, y, z),
        [x, z] => DVec3::new(x, ground(x, z), z),
        _ => DVec3::ZERO,
    }
}

pub fn actor_at(a: &Actor, t: f64, ground: impl Fn(f64, f64) -> f64) -> Option<Pose> {
    let times: Vec<f64> = a.keys.iter().map(|k| k.t).collect();
    let (i, f) = locate(&times, t);
    let k = a.keys.get(i)?;
    let next = a.keys.get(i + 1).unwrap_or(k);
    // A key without an animation has the one before.
    let anim = |i: usize| a.keys[..=i].iter().rev().find_map(|k| k.animation.clone());
    let mut start = i;
    while start > 0 && anim(start - 1) == anim(i) {
        start -= 1;
    }
    let turn = (next.yaw - k.yaw + 180.0).rem_euclid(360.0) - 180.0;
    Some(Pose {
        pos: place(k, &ground).lerp(place(next, &ground), f),
        yaw: k.yaw + turn * f,
        animation: anim(i),
        clock: (t - a.keys[start].t).max(0.0),
    })
}

/// The subtitle on screen. One that waits is shown for a moment.
pub fn subtitle(c: &Cutscene, t: f64) -> Option<&Subtitle> {
    c.subtitles.iter().rev().find(|s| s.t <= t && t < s.t + s.duration.unwrap_or(1.5))
}

// --- what the compiler refuses ----------------------------------------------------------

/// What a cutscene can use.
#[derive(Default)]
pub struct Cast {
    pub objects: HashMap<String, Arc<Object>>,
    pub player: String,
    pub font: Option<IrFont>,
}

impl Cast {
    /// The object of an actor.
    pub fn object(&self, name: &str, a: &Actor) -> Option<&Arc<Object>> {
        let object = if name == PLAYER_ACTOR { Some(&self.player) } else { a.object.as_ref() };
        self.objects.get(object?)
    }
}

pub type Problem = (Option<Key>, String);

/// `size`: the scene's, in cells.
pub fn problems(c: &Cutscene, cast: &Cast, size: [usize; 2]) -> Vec<Problem> {
    let mut out: Vec<Problem> = Vec::new();
    if !(c.duration >= 0.001 && c.duration <= MAX_DURATION_S) {
        out.push((None, format!("the duration goes from 0.001 to {MAX_DURATION_S} s")));
    }
    for lane in lanes(c) {
        let mut before = f64::MIN;
        for (i, (t, _)) in keys(c, &lane).into_iter().enumerate() {
            let mut say = |x: String| out.push((Some((lane.clone(), i)), x));
            if !(0.0..=c.duration).contains(&t) {
                say(format!("{t} s is outside the cutscene"));
            }
            let same = t - before < 1.0 / 65536.0;
            if t < before || (same && lane != Lane::Events) {
                say(format!("two keys at {t} s"));
            }
            before = t;
        }
    }
    let far = |p: DVec3| !p.is_finite() || p.abs().max_element() > MAX_COORD_M;
    for (i, k) in c.camera.iter().enumerate() {
        let mut say = |x: String| out.push((Some((Lane::Camera, i)), x));
        let (pos, target) = (DVec3::from(k.pos), DVec3::from(k.target));
        let d = target - pos;
        if far(pos) || far(target) {
            say("the camera is out of range".into());
        } else if d.length() < 0.05 {
            say("the camera and its target are the same point".into());
        } else {
            let pitch = d.y.atan2(d.x.hypot(d.z)).to_degrees();
            if pitch.abs() > MAX_PITCH_DEG {
                say(format!("it looks {pitch:.0} degrees up or down, at most {MAX_PITCH_DEG}"));
            }
        }
        if !matches!(k.ease.as_deref(), None | Some("linear" | "smooth" | "cut")) {
            say("the transition is linear, smooth or cut".into());
        }
    }
    if c.actors.len() > MAX_ACTORS {
        out.push((None, format!("{} actors, at most {MAX_ACTORS}", c.actors.len())));
    }
    for (n, a) in &c.actors {
        let lane = Lane::Actor(n.clone());
        let object = cast.object(n, a);
        if object.is_none() {
            out.push((None, format!("{n}: choose an object")));
        }
        if check_name(n).is_err() || (n == PLAYER_ACTOR && a.object.is_some()) {
            out.push((None, format!("{n}: this name cannot have an object")));
        }
        if a.keys.is_empty() {
            out.push((None, format!("{n}: it needs a key")));
        }
        for (i, k) in a.keys.iter().enumerate() {
            let mut say = |x: String| out.push((Some((lane.clone(), i)), x));
            let [w, h] = size.map(|v| v as f64 * 2.0);
            let inside = |x: f64, z: f64| (0.0..w).contains(&x) && (0.0..h).contains(&z);
            match k.pos[..] {
                [x, z] if !inside(x, z) => say("it is outside the scene".into()),
                [_, _] => {}
                [x, y, z] if far(DVec3::new(x, y, z)) => say("it is out of range".into()),
                [_, _, _] => {}
                _ => say("a position has two or three numbers".into()),
            }
            if let (Some(anim), Some(o)) = (&k.animation, object) {
                let list = o.character.iter().flat_map(|c| &c.animations);
                if !list.map(|a| &a.name).any(|x| x == anim) {
                    say(format!("{n} has no animation {anim:?}"));
                }
            }
        }
    }
    for (i, e) in c.events.iter().enumerate() {
        if check_name(&e.name).is_err() {
            let t = "an event is named with lower-case letters, digits and _".to_string();
            out.push((Some((Lane::Events, i)), t));
        }
    }
    let mut end = 0.0;
    for (i, s) in c.subtitles.iter().enumerate() {
        let mut say = |x: String| out.push((Some((Lane::Subtitles, i)), x));
        match (s.duration, s.wait) {
            (Some(d), None) if d >= 0.001 && s.t + d <= c.duration + 1e-9 => {}
            (None, Some(true)) => {}
            (Some(_), None) => say("the subtitle must end before the cutscene".into()),
            _ => say("a subtitle has a duration, or waits for the player".into()),
        }
        if s.t + 1e-6 < end {
            say("it starts before the one before it has ended".into());
        }
        end = s.t + s.duration.unwrap_or(0.0);
        let Some(f) = &cast.font else {
            say("the project has no font".into());
            continue;
        };
        let cols = SUBTITLE_W / usize::from(f.w);
        if let Some(sp) = &s.speaker {
            if sp.is_empty() || sp.contains('\n') || sp.chars().count() > cols {
                say(format!("the speaker has 1 to {cols} characters"));
            } else if let Err(e) = font::check_text(f, sp) {
                say(format!("{e:#}"));
            }
        }
        if let Err(e) = wrap(&s.text, cols).and_then(|t| font::check_text(f, &t)) {
            say(format!("{e:#}"));
        }
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::doc::tests::assets;

    fn talk() -> Cutscene {
        let (_t, dir) = assets();
        Cutscene::read(&dir.join("cutscenes/talk.cutscene.json")).unwrap()
    }

    #[test]
    fn it_is_sampled_as_the_engine_does() {
        let c = talk();
        let at = |t| camera(&c, t).unwrap().0;
        assert_eq!(at(-1.0), DVec3::new(31.0, 3.0, 18.0));
        assert_eq!(at(1.0), DVec3::new(33.0, 3.0, 19.0), "smooth, half way");
        let f = 0.25 * 0.25 * (3.0 - 0.5);
        assert!((at(0.5).x - (31.0 + 4.0 * f)).abs() < 1e-9);
        assert_eq!(at(2.9), DVec3::new(35.0, 3.0, 20.0), "it holds until the cut");
        assert_eq!(at(3.0), DVec3::new(27.0, 4.0, 22.0));
        assert_eq!(at(9.0), DVec3::new(31.0, 3.0, 19.0));
        let p = |t| actor_at(&c.actors["player"], t, |_, _| 0.5).unwrap();
        assert_eq!(p(2.0).pos, DVec3::new(31.0, 0.5, 26.0));
        assert_eq!((p(2.0).animation.as_deref(), p(2.0).clock), (Some("walk"), 1.0));
        assert_eq!((p(3.5).animation.as_deref(), p(3.5).clock), (Some("idle"), 0.5));
        // The clock goes on through a key that keeps the animation; the turn is the short one.
        let key = |t: f64, yaw: f64, a: Option<&str>| ActorKey {
            t,
            pos: vec![0.0, 0.0],
            yaw,
            animation: a.map(str::to_string),
        };
        let a =
            Actor { object: None, keys: vec![key(0.0, 350.0, Some("walk")), key(2.0, 10.0, None)] };
        let q = actor_at(&a, 3.0, |_, _| 0.0).unwrap();
        assert_eq!((q.animation.as_deref(), q.clock), (Some("walk"), 3.0));
        assert_eq!(actor_at(&a, 1.0, |_, _| 0.0).unwrap().yaw, 360.0);
        assert_eq!(subtitle(&c, 0.6).unwrap().text, "Salut.");
        assert!(subtitle(&c, 1.6).is_none());
    }

    #[test]
    fn keys_are_added_moved_copied_and_removed() {
        let mut c = talk();
        let before = camera(&c, 1.0).unwrap();
        let k = add_key(&mut c, &Lane::Camera, 1.0, before);
        assert_eq!((k.clone(), camera(&c, 1.0).unwrap()), ((Lane::Camera, 1), before));
        let k = change_keys(&mut c, &[k], Change::Move(2.5));
        assert_eq!(k, [(Lane::Camera, 3)]);
        let k = change_keys(&mut c, &k, Change::Copy(-3.2));
        assert_eq!((k.clone(), c.camera.len()), (vec![(Lane::Camera, 1)], 6));
        assert!((c.camera[1].t - 0.3).abs() < 1e-9);
        change_keys(&mut c, &k, Change::Remove);
        assert_eq!(c.camera.len(), 5);
        // Several tracks at once, and never out of the cutscene.
        let list = [(Lane::Events, 1), (Lane::Subtitles, 0)];
        let new = change_keys(&mut c, &list, Change::Move(9.0));
        assert_eq!(new, [(Lane::Events, 1), (Lane::Subtitles, 1)]);
        assert_eq!(c.subtitles[1].t, 4.0);
        assert_eq!(set_time(&mut c, &(Lane::Events, 1), 0.2), (Lane::Events, 0));
        let k = add_key(&mut c, &Lane::Actor("vendor".into()), 2.0, before);
        assert_eq!((k.1, c.actors["vendor"].keys[1].pos.len()), (1, 2), "still on the ground");
    }
}
