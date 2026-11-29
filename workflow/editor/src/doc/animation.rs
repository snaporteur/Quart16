//! The animations of a character: poses (as the engine samples them) and keys.

use std::collections::BTreeMap;

use anyhow::{Result, bail};
use glam::{DMat3, DVec3};
use tinyengine_formats::character::{AnimDef, CharacterDef, KeyDef};
use tinyengine_formats::object::Object;

pub type Angles = BTreeMap<String, [f64; 3]>;

/// Two times that are the same key.
pub const SAME: f64 = 0.0015;

/// The short way from an angle to another.
fn mix(a: f64, b: f64, f: f64) -> f64 {
    a + ((b - a + 180.0).rem_euclid(360.0) - 180.0) * f
}

/// The angles of every part `t` seconds into an animation.
pub fn sample(c: &CharacterDef, a: &AnimDef, t: f64) -> Angles {
    let t = if a.looping && a.duration > 0.0 { t.rem_euclid(a.duration) } else { t };
    let Some(first) = a.keys.first() else { return Angles::new() };
    let i = a.keys.iter().rposition(|k| k.t <= t).unwrap_or(0);
    let (k0, k1, end) = match a.keys.get(i + 1) {
        Some(n) => (&a.keys[i], n, n.t),
        None if a.looping => (&a.keys[i], first, a.duration),
        None => (&a.keys[i], &a.keys[i], a.keys[i].t),
    };
    let f = if end > k0.t { ((t - k0.t) / (end - k0.t)).clamp(0.0, 1.0) } else { 0.0 };
    let of = |n: &str| {
        let (x, y) = (k0.angles_of(n), k1.angles_of(n));
        std::array::from_fn(|k| mix(x[k], y[k], f))
    };
    c.parts.iter().map(|p| (p.name.clone(), of(&p.name))).collect()
}

/// R = Ry(yaw) Rx(pitch) Rz(roll), degrees.
pub fn rotation([pitch, yaw, roll]: [f64; 3]) -> DMat3 {
    let r = f64::to_radians;
    DMat3::from_rotation_y(r(yaw))
        * DMat3::from_rotation_x(r(pitch))
        * DMat3::from_rotation_z(r(roll))
}

/// The meshes in a pose, and where the joint of each part is.
pub fn posed(o: &Object, angles: &Angles) -> (Object, Vec<(String, DVec3)>) {
    let mut out = o.clone();
    let Some(c) = &o.character else { return (out, Vec::new()) };
    let mut done: Vec<(String, DMat3, DVec3, DVec3)> = Vec::new();
    for p in &c.parts {
        let rest = DVec3::from(p.joint);
        let above = p.parent.as_ref().and_then(|n| done.iter().find(|d| d.0 == *n));
        let (r, j) = match above {
            Some((_, r, at, rest_above)) => (*r, *at + *r * (rest - *rest_above)),
            None => (DMat3::IDENTITY, rest),
        };
        let r = r * rotation(angles.get(&p.name).copied().unwrap_or_default());
        if let Some(m) = out.meshes.iter_mut().find(|m| m.name == p.mesh) {
            for v in &mut m.vertices {
                *v = (j + r * (DVec3::from(*v) - rest)).to_array();
            }
        }
        done.push((p.name.clone(), r, j, rest));
    }
    (out, done.into_iter().map(|d| (d.0, d.2)).collect())
}

/// The object as an actor shows it.
pub fn at(o: &Object, animation: Option<&str>, t: f64) -> Object {
    let c = o.character.as_ref();
    let a = c.and_then(|c| c.animations.iter().find(|a| Some(a.name.as_str()) == animation));
    match (c, a) {
        (Some(c), Some(a)) => posed(o, &sample(c, a, t)).0,
        _ => o.clone(),
    }
}

pub fn find<'a>(o: &'a mut Object, name: &str) -> Option<&'a mut AnimDef> {
    o.character.as_mut()?.animations.iter_mut().find(|a| a.name == name)
}

pub fn add(o: &mut Object, name: &str) -> Result<()> {
    let Some(c) = &mut o.character else { bail!("the object is not a character") };
    if c.animations.iter().any(|a| a.name == name) {
        bail!("there is already an animation {name:?}");
    }
    let keys = vec![KeyDef { t: 0.0, angles: Angles::new() }];
    c.animations.push(AnimDef { name: name.into(), duration: 1.0, looping: true, keys });
    Ok(())
}

/// Renames an animation, and its uses in the sprites of the object.
pub fn rename(o: &mut Object, old: &str, new: &str) -> Result<()> {
    if old == new {
        return Ok(());
    }
    if find(o, new).is_some() {
        bail!("there is already an animation {new:?}");
    }
    if let Some(a) = find(o, old) {
        a.name = new.into();
    }
    for f in o.impostor.iter_mut().flat_map(|i| &mut i.frames) {
        if f.animation.as_deref() == Some(old) {
            f.animation = Some(new.into());
        }
    }
    Ok(())
}

/// The key at a time, made from the pose that is shown when there is none.
pub fn key_at(o: &mut Object, name: &str, t: f64) -> Option<usize> {
    let c = o.character.as_ref()?;
    let a = c.animations.iter().find(|a| a.name == name)?;
    if let Some(i) = a.keys.iter().position(|k| (k.t - t).abs() < SAME) {
        return Some(i);
    }
    let t = super::cutscene::round_t(t.clamp(0.0, a.duration.max(0.0)));
    let mut angles = sample(c, a, t);
    angles.retain(|_, v| {
        *v = v.map(|x| (x * 100.0).round() / 100.0);
        *v != [0.0; 3]
    });
    let a = find(o, name)?;
    let i = a.keys.iter().position(|k| k.t > t).unwrap_or(a.keys.len());
    a.keys.insert(i, KeyDef { t, angles });
    Some(i)
}

pub fn set_angles(k: &mut KeyDef, part: &str, v: [f64; 3]) {
    let v = v.map(|x| (x * 100.0).round() / 100.0);
    if v != [0.0; 3] || k.angles.contains_key(part) {
        k.angles.insert(part.into(), v);
    }
}

/// Moves or copies keys by a time. Returns where they are. A key that lands on another one
/// replaces it.
pub fn move_keys(a: &mut AnimDef, list: &[usize], by: f64, copy: bool) -> Vec<usize> {
    let d = a.duration.max(0.0);
    let mut all: Vec<(KeyDef, bool)> = Vec::new();
    for (i, k) in a.keys.drain(..).enumerate() {
        let chosen = list.contains(&i);
        if !chosen || copy {
            all.push((k.clone(), false));
        }
        if chosen {
            let t = super::cutscene::round_t((k.t + by).clamp(0.0, d));
            all.push((KeyDef { t, ..k }, true));
        }
    }
    let moved: Vec<f64> = all.iter().filter(|k| k.1).map(|k| k.0.t).collect();
    all.retain(|k| k.1 || moved.iter().all(|t| (t - k.0.t).abs() >= SAME));
    all.sort_by(|a, b| a.0.t.total_cmp(&b.0.t));
    all.dedup_by(|b, a| (b.0.t - a.0.t).abs() < SAME);
    let out = (0..all.len()).filter(|&i| all[i].1).collect();
    a.keys = all.into_iter().map(|k| k.0).collect();
    out
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::doc::tests::assets;

    fn player() -> Object {
        let (_t, dir) = assets();
        Object::read(&dir.join("objects/player.object.json")).unwrap()
    }

    #[test]
    fn poses_follow_the_skeleton() {
        let o = player();
        let c = o.character.as_ref().unwrap();
        let walk = c.animations.iter().find(|a| a.name == "walk").unwrap();
        assert_eq!(sample(c, walk, 0.0)["leg_l"], [25.0, 0.0, 0.0]);
        assert!(sample(c, walk, 0.2)["leg_l"][0].abs() < 1e-9);
        assert!((sample(c, walk, 0.7)["leg_l"][0] - 12.5).abs() < 1e-9, "back to the first key");
        let again = sample(c, walk, 0.85)["leg_l"][0] - sample(c, walk, 0.05)["leg_l"][0];
        assert!(again.abs() < 1e-9);
        assert_eq!(mix(170.0, -170.0, 0.5), 180.0);
        // At rest nothing moves; a raised leg goes forward, towards -Z.
        let still = posed(&o, &Angles::new()).0;
        let all = |o: &Object| {
            o.meshes.iter().flat_map(|m| m.vertices.clone()).flatten().collect::<Vec<_>>()
        };
        assert!(all(&still).iter().zip(all(&o)).all(|(a, b)| (a - b).abs() < 1e-9));
        let foot = |o: &Object| {
            let m = o.meshes.iter().find(|m| m.name == "leg_l").unwrap();
            m.vertices.iter().map(|v| v[2]).sum::<f64>()
        };
        let p = posed(&o, &Angles::from([("leg_l".into(), [30.0, 0.0, 0.0])])).0;
        assert!(foot(&p) < foot(&o) - 0.1);
        // What hangs from a part follows it.
        let (p, joints) = posed(&o, &Angles::from([("torso".into(), [0.0, 90.0, 0.0])]));
        let arm = |o: &Object| o.meshes.iter().find(|m| m.name == "arm_r").unwrap().vertices[0];
        assert!((arm(&p)[2] + arm(&o)[0]).abs() < 1e-6, "{:?} {:?}", arm(&p), arm(&o));
        assert_eq!(joints.len(), c.parts.len());
    }

    /// Milestone M8: the walk animation is rebuilt.
    #[test]
    fn the_walk_is_made_from_nothing() {
        let mut o = player();
        let old = find(&mut o, "walk").unwrap().clone();
        let c = o.character.clone().unwrap();
        add(&mut o, "walk2").unwrap();
        assert!(add(&mut o, "walk").is_err());
        find(&mut o, "walk2").unwrap().duration = old.duration;
        for k in &old.keys {
            let i = key_at(&mut o, "walk2", k.t).unwrap();
            for p in &c.parts {
                set_angles(
                    &mut find(&mut o, "walk2").unwrap().keys[i],
                    &p.name,
                    k.angles_of(&p.name),
                );
            }
        }
        let new = find(&mut o, "walk2").unwrap().clone();
        for k in 0..20 {
            let t = f64::from(k) * 0.04;
            assert_eq!(sample(&c, &new, t), sample(&c, &old, t));
        }
        o.character.as_ref().unwrap().check(&o.meshes).unwrap();
        // A key between two others shows what was there.
        let before = sample(&c, &new, 0.1);
        let i = key_at(&mut o, "walk2", 0.1).unwrap();
        assert_eq!((i, key_at(&mut o, "walk2", 0.1005)), (1, Some(1)));
        let after = sample(&c, find(&mut o, "walk2").unwrap(), 0.1);
        assert!(before.iter().all(|(n, v)| (v[0] - after[n][0]).abs() < 0.01));
        // Moved on another key, it replaces it.
        let a = find(&mut o, "walk2").unwrap();
        assert_eq!(move_keys(a, &[1], 0.3, false), [1]);
        assert_eq!(a.keys.len(), 2);
        assert_eq!(move_keys(a, &[1], -0.2, true), [1]);
        assert_eq!(a.keys.len(), 3);
        // The sprites follow a rename.
        rename(&mut o, "walk", "march").unwrap();
        let frames = &o.impostor.as_ref().unwrap().frames;
        assert!(frames.iter().any(|f| f.animation.as_deref() == Some("march")));
        assert!(frames.iter().all(|f| f.animation.as_deref() != Some("walk")));
    }
}
