//! The limbed character of an object (`docs/formats.md` §5.5): its parts, each a mesh around
//! its joint, with their animations, and the poses its sprites are rendered from.
//!
//! Poses follow the engine's rules: R = Ry(yaw) Rx(pitch) Rz(roll) per part, down the
//! skeleton.

use anyhow::{Context, Result};

use super::mesh::{self, RawTri};
use super::{Resources, triangles};
use crate::ir::{
    IrAnim, IrCharacter, IrMesh, IrPart, PART_ROOT, degrees_to_angle, m_to_8_8, to_fx,
};
use crate::source::character::{AnimDef, CharacterDef, KeyDef};
use crate::source::object::{MeshDef, Object};

type M3 = [[f64; 3]; 3];

/// A part of the source character in its own space.
struct LocalPart {
    /// The part's mesh, measured from its joint.
    mesh: MeshDef,
    /// The joint, metres from the parent's joint (from the origin for a root).
    joint: [f64; 3],
    /// Parent part index, or [`PART_ROOT`].
    parent: u8,
}

/// The parts of `c`, a character of `obj`, around their joints.
fn local_parts(c: &CharacterDef, obj: &Object) -> Result<Vec<LocalPart>> {
    let parents = c.check(&obj.meshes)?;
    let parts = c.parts.iter().zip(&parents).map(|(p, &parent)| {
        let def = obj.meshes.iter().find(|m| m.name == p.mesh).expect("checked with the character");
        let mut mesh = def.clone();
        for v in &mut mesh.vertices {
            for (x, j) in v.iter_mut().zip(p.joint) {
                *x -= j;
            }
        }
        let base = if parent == PART_ROOT { [0.0; 3] } else { c.parts[usize::from(parent)].joint };
        LocalPart { mesh, joint: std::array::from_fn(|k| p.joint[k] - base[k]), parent }
    });
    Ok(parts.collect())
}

/// The character of an object, if it has one: each part's mesh around its joint (appended to
/// `meshes`) and its animations, quantized.
pub fn build(
    name: &str,
    obj: &Object,
    res: &mut Resources,
    meshes: &mut Vec<IrMesh>,
) -> Result<Option<IrCharacter>> {
    let Some(c) = &obj.character else { return Ok(None) };
    let mut parts = Vec::new();
    for (p, local) in c.parts.iter().zip(local_parts(c, obj)?) {
        let tris = triangles::of_meshes(&[&local.mesh], res)?;
        let name_of_part = format!("{name} {}", p.name);
        let m = mesh::build_mesh(&name_of_part, &tris, &res.light, &mut res.library.warnings)?;
        let mut joint = [0i16; 3];
        for (q, metres) in joint.iter_mut().zip(local.joint) {
            *q = m_to_8_8(metres)
                .with_context(|| format!("part {:?}: joint out of range", p.name))?;
        }
        parts.push(IrPart {
            name: p.name.clone(),
            mesh: meshes.len() as u16,
            joint,
            parent: local.parent,
        });
        meshes.push(m);
    }
    let anims = c.animations.iter().map(|a| animation(a, c)).collect();
    Ok(Some(IrCharacter { parts, anims }))
}

/// An animation of `c`: the angles of every part at every key.
fn animation(a: &AnimDef, c: &CharacterDef) -> IrAnim {
    let angles = a
        .keys
        .iter()
        .flat_map(|key| c.parts.iter().flat_map(|p| key.angles_of(&p.name).map(degrees_to_angle)))
        .collect();
    IrAnim {
        name: a.name.clone(),
        times: a.keys.iter().map(|k| (k.t * 1000.0).round() as u16).collect(),
        angles,
        duration: to_fx(a.duration),
        looping: a.looping,
    }
}

/// The triangles of the character of `obj` in each pose: `(animation index, seconds)`, or
/// `None` for the rest pose.
pub fn poses(
    c: &CharacterDef,
    obj: &Object,
    wanted: &[Option<(usize, f64)>],
    res: &mut Resources,
) -> Result<Vec<Vec<RawTri>>> {
    let mut parts = Vec::new();
    for local in local_parts(c, obj)? {
        parts.push(PosePart {
            tris: triangles::of_meshes(&[&local.mesh], res)?,
            joint: local.joint,
            parent: local.parent,
        });
    }
    let poses = wanted
        .iter()
        .map(|pose| {
            let angles = match *pose {
                None => vec![[0.0; 3]; c.parts.len()],
                Some((animation, t)) => angles_at(c, &c.animations[animation], t),
            };
            posed(&parts, &angles)
        })
        .collect();
    Ok(poses)
}

/// The angles of every part `t` seconds into `a`, interpolated between the keys around `t`
/// like the engine does (no wrap needed: `t` is within the duration; after the last key a
/// looping animation heads back to its first).
fn angles_at(c: &CharacterDef, a: &AnimDef, t: f64) -> Vec<[f64; 3]> {
    let i = a.keys.iter().rposition(|key| key.t <= t).unwrap_or(0);
    let (k0, k1, t1) = match a.keys.get(i + 1) {
        Some(n) => (&a.keys[i], n, n.t),
        None if a.looping => (&a.keys[i], &a.keys[0], a.duration),
        None => (&a.keys[i], &a.keys[i], a.keys[i].t),
    };
    let f = if t1 > k0.t { (t - k0.t) / (t1 - k0.t) } else { 0.0 };
    c.parts
        .iter()
        .map(|p| {
            let g = |k: &KeyDef| k.angles_of(&p.name);
            let (x, y) = (g(k0), g(k1));
            std::array::from_fn(|n| x[n] + (y[n] - x[n]) * f)
        })
        .collect()
}

/// A part ready to be posed.
struct PosePart {
    /// Its triangles around its joint.
    tris: Vec<RawTri>,
    /// The joint, from the parent's joint.
    joint: [f64; 3],
    /// Parent part index, or [`PART_ROOT`].
    parent: u8,
}

fn mul(a: &M3, b: &M3) -> M3 {
    std::array::from_fn(|i| std::array::from_fn(|j| (0..3).map(|k| a[i][k] * b[k][j]).sum()))
}

fn apply(m: &M3, v: [f64; 3]) -> [f64; 3] {
    std::array::from_fn(|i| (0..3).map(|k| m[i][k] * v[k]).sum())
}

/// R = Ry(yaw) Rx(pitch) Rz(roll), angles in degrees, right-handed about each axis.
fn ypr(yaw: f64, pitch: f64, roll: f64) -> M3 {
    let (sy, cy) = yaw.to_radians().sin_cos();
    let (sp, cp) = pitch.to_radians().sin_cos();
    let (sr, cr) = roll.to_radians().sin_cos();
    let ry = [[cy, 0.0, sy], [0.0, 1.0, 0.0], [-sy, 0.0, cy]];
    let rx = [[1.0, 0.0, 0.0], [0.0, cp, -sp], [0.0, sp, cp]];
    let rz = [[cr, -sr, 0.0], [sr, cr, 0.0], [0.0, 0.0, 1.0]];
    mul(&mul(&ry, &rx), &rz)
}

/// The triangles of every part in the pose `angles` (`[pitch, yaw, roll]` degrees per part),
/// in character space, each with its source material. Parents come before their children.
fn posed(parts: &[PosePart], angles: &[[f64; 3]]) -> Vec<RawTri> {
    let mut rot: Vec<M3> = Vec::new();
    let mut joint: Vec<[f64; 3]> = Vec::new();
    let ident = ypr(0.0, 0.0, 0.0);
    let mut out = Vec::new();
    for (i, p) in parts.iter().enumerate() {
        let (pr, pj) = if p.parent == PART_ROOT {
            (ident, [0.0; 3])
        } else {
            (rot[usize::from(p.parent)], joint[usize::from(p.parent)])
        };
        let [pitch, yaw, roll] = angles[i];
        let r = mul(&pr, &ypr(yaw, pitch, roll));
        let j0 = apply(&pr, p.joint);
        let j = [pj[0] + j0[0], pj[1] + j0[1], pj[2] + j0[2]];
        for t in &p.tris {
            let mut q = *t;
            for v in &mut q.p {
                let w = apply(&r, *v);
                *v = [j[0] + w[0], j[1] + w[1], j[2] + w[2]];
            }
            out.push(q);
        }
        rot.push(r);
        joint.push(j);
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn ypr_matches_the_engine_conventions() {
        // Pitch > 0 raises the -Z front: (0, 0, -1) goes up.
        let p = apply(&ypr(0.0, 30.0, 0.0), [0.0, 0.0, -1.0]);
        assert!(p[1] > 0.4 && p[2] < 0.0);
        // Yaw 90 (counter-clockwise from above) takes +X to -Z.
        let p = apply(&ypr(90.0, 0.0, 0.0), [1.0, 0.0, 0.0]);
        assert!(p[0].abs() < 1e-12 && (p[2] + 1.0).abs() < 1e-12);
        // Roll > 0 raises the +X side.
        let p = apply(&ypr(0.0, 0.0, 30.0), [1.0, 0.0, 0.0]);
        assert!(p[1] > 0.4);
    }
}
