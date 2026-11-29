//! An object → the meshes, the character and the sprites of one prefab.

use std::collections::{BTreeSet, HashMap};

use anyhow::{Context, Result, bail};

use crate::color::Rgb;
use crate::ir::{IrMesh, MAT_NO_FOG, MAT_UNLIT, MaterialKind, PART_ROOT};
use crate::library::Library;
use crate::mesh::{self, Lighting, RawTri};
use crate::source::character::{CharacterDef, KeyDef};
use crate::source::object::{MeshDef, Object};
use crate::source::project::Material;
use crate::source::volume::Volume;

/// Widest object footprint (X or Z extent of its full mesh) without a warning, in metres.
pub const MAX_OBJECT_SIZE_M: f64 = 16.0;

/// The faces of a drawn volume, as raw triangles in object space.
pub fn volume_triangles(
    v: &Volume,
    mats: &mut Materials,
    lib: &mut Library,
) -> Result<Vec<RawTri>> {
    let n = v.base.len();
    let p = |i: usize, y: f64| [v.base[i][0], y, v.base[i][1]];
    let mut tris = Vec::new();
    let mut push = |pts: [[f64; 3]; 3], uvs: [[f64; 2]; 3], m: &str| -> Result<()> {
        let (material, tex) = mats.get(m, lib)?;
        let uv = tex.map(|size| (uvs, size));
        tris.push(RawTri { p: pts, uv, material });
        Ok(())
    };
    let s = v.uv_scale;
    let cap_uv = |q: [f64; 3]| [q[0] / s, q[2] / s];
    if let Some(m) = &v.materials[0] {
        for i in 1..n - 1 {
            let q = [p(0, v.top[0]), p(i, v.top[i]), p(i + 1, v.top[i + 1])];
            push(q, q.map(cap_uv), m)?;
        }
    }
    if let Some(m) = &v.materials[1] {
        let mut along = 0.0;
        for i in 0..n {
            let j = (i + 1) % n;
            let len = ((v.base[j][0] - v.base[i][0]).powi(2)
                + (v.base[j][1] - v.base[i][1]).powi(2))
            .sqrt();
            let (ab, bb, bt, at) =
                (p(i, v.bottom[i]), p(j, v.bottom[j]), p(j, v.top[j]), p(i, v.top[i]));
            let uv = |q: [f64; 3], u: f64| [u / s, -q[1] / s];
            let (u0, u1) = (along, along + len);
            push([ab, bb, bt], [uv(ab, u0), uv(bb, u1), uv(bt, u1)], m)?;
            push([ab, bt, at], [uv(ab, u0), uv(bt, u1), uv(at, u0)], m)?;
            along = u1;
        }
    }
    if let Some(m) = &v.materials[2] {
        for i in 1..n - 1 {
            let q = [p(0, v.bottom[0]), p(i + 1, v.bottom[i + 1]), p(i, v.bottom[i])];
            push(q, q.map(cap_uv), m)?;
        }
    }
    Ok(tris)
}

/// What an object needs from the project: its materials, resolved into the library on first
/// use.
pub struct Materials<'a> {
    pub defs: &'a std::collections::BTreeMap<String, Material>,
    resolved: HashMap<String, (u8, Option<(u32, u32)>)>,
    /// Names resolved at least once.
    pub used: BTreeSet<String>,
}

impl<'a> Materials<'a> {
    pub fn new(defs: &'a std::collections::BTreeMap<String, Material>) -> Self {
        Self { defs, resolved: HashMap::new(), used: BTreeSet::new() }
    }

    /// Library material index of the material `name`, and its texture size when textured.
    pub fn get(&mut self, name: &str, lib: &mut Library) -> Result<(u8, Option<(u32, u32)>)> {
        if let Some(&r) = self.resolved.get(name) {
            return Ok(r);
        }
        let def = self
            .defs
            .get(name)
            .with_context(|| format!("material {name:?} is not in the project's \"materials\""))?;
        let flags = if def.unlit { MAT_UNLIT } else { 0 } | if def.no_fog { MAT_NO_FOG } else { 0 };
        let r = match (&def.texture, &def.color) {
            (Some(t), _) => {
                let ti = lib.texture(t).with_context(|| format!("material {name:?}"))?;
                let size = (lib.textures[ti].width, lib.textures[ti].height);
                (lib.material(MaterialKind::Texture(ti), flags, name)?, Some(size))
            }
            (None, Some(c)) => {
                let c = Rgb::parse_hex(c).with_context(|| format!("material {name:?}"))?;
                (lib.material(MaterialKind::Flat(c), flags, name)?, None)
            }
            (None, None) => unreachable!("validated by the project"),
        };
        self.resolved.insert(name.to_string(), r);
        self.used.insert(name.to_string());
        Ok(r)
    }
}

/// Triangulates meshes into raw triangles (metres, texture repeats resolved to texels later).
pub fn triangles(
    meshes: &[&MeshDef],
    mats: &mut Materials,
    lib: &mut Library,
) -> Result<Vec<RawTri>> {
    let mut tris = Vec::new();
    for m in meshes {
        for (fi, f) in m.faces.iter().enumerate() {
            let ctx = || format!("mesh {:?}, face {fi}", m.name);
            if f.v.len() < 3 {
                bail!("{}: a face needs at least 3 vertices, it has {}", ctx(), f.v.len());
            }
            if let Some(&bad) = f.v.iter().find(|&&i| i >= m.vertices.len()) {
                bail!("{}: vertex {bad} does not exist (the mesh has {})", ctx(), m.vertices.len());
            }
            let (material, tex) = mats.get(&f.material, lib).with_context(ctx)?;
            let uv = match (tex, &f.uv) {
                (Some(size), Some(uv)) => {
                    if uv.len() != f.v.len() {
                        bail!("{}: {} uv for {} vertices", ctx(), uv.len(), f.v.len());
                    }
                    Some((uv, size))
                }
                (Some(_), None) => {
                    bail!("{}: material {:?} is textured, the face needs \"uv\"", ctx(), f.material)
                }
                (None, _) => None,
            };
            let mut push = |a: usize, b: usize, c: usize| {
                let p = [m.vertices[f.v[a]], m.vertices[f.v[b]], m.vertices[f.v[c]]];
                let uv = uv.map(|(uv, size)| ([uv[a], uv[b], uv[c]], size));
                tris.push(RawTri { p, uv, material });
            };
            for i in 1..f.v.len() - 1 {
                push(0, i, i + 1);
            }
            if f.double_sided {
                for i in 1..f.v.len() - 1 {
                    push(0, i + 1, i);
                }
            }
        }
    }
    Ok(tris)
}

/// The parts of a character object: each part's mesh around its joint (pushed to `meshes`)
/// and its animations, quantized.
pub fn character(
    name: &str,
    obj: &Object,
    mats: &mut Materials,
    lib: &mut Library,
    light: &Lighting,
    meshes: &mut Vec<IrMesh>,
) -> Result<Option<crate::ir::IrCharacter>> {
    use crate::ir::{IrAnim, IrCharacter, IrPart, m_to_8_8};
    let Some(c) = &obj.character else { return Ok(None) };
    let parents = c.check(&obj.meshes)?;
    let mut parts = Vec::new();
    for (i, p) in c.parts.iter().enumerate() {
        let def = obj.meshes.iter().find(|m| m.name == p.mesh).unwrap();
        let mut local = def.clone();
        for v in &mut local.vertices {
            for (c, j) in v.iter_mut().zip(p.joint) {
                *c -= j;
            }
        }
        let tris = triangles(&[&local], mats, lib)?;
        let m = mesh::build_mesh(&format!("{name} {}", p.name), &tris, light, &mut lib.warnings)?;
        let base =
            if parents[i] == PART_ROOT { [0.0; 3] } else { c.parts[usize::from(parents[i])].joint };
        let mut joint = [0i16; 3];
        for k in 0..3 {
            joint[k] = m_to_8_8(p.joint[k] - base[k])
                .with_context(|| format!("part {:?}: joint out of range", p.name))?;
        }
        parts.push(IrPart {
            name: p.name.clone(),
            mesh: meshes.len() as u16,
            joint,
            parent: parents[i],
        });
        meshes.push(m);
    }
    let anims: Vec<IrAnim> = c
        .animations
        .iter()
        .map(|a| {
            let mut angles = Vec::new();
            for key in &a.keys {
                for p in &c.parts {
                    let ang = key.angles_of(&p.name);
                    angles.extend(ang.map(crate::ir::degrees_to_angle));
                }
            }
            IrAnim {
                name: a.name.clone(),
                times: a.keys.iter().map(|k| (k.t * 1000.0).round() as u16).collect(),
                angles,
                duration: crate::ir::to_fx(a.duration),
                looping: a.looping,
            }
        })
        .collect();
    Ok(Some(IrCharacter { parts, anims }))
}

/// Renders the impostor sprites of an object (a character posed for each frame, else its
/// full mesh) into an atlas texture and an unlit material.
pub fn impostor(
    name: &str,
    obj: &Object,
    mats: &mut Materials,
    lib: &mut Library,
    light: &Lighting,
) -> Result<Option<crate::ir::IrImpostor>> {
    use crate::impostor::render;
    use crate::ir::{IrImpostor, MaterialKind, to_fx};
    let Some(im) = &obj.impostor else { return Ok(None) };
    let animations = obj.character.as_ref().map_or(&[][..], |c| &c.animations[..]);
    // The frames, sorted by animation then time; anim 255 is the rest pose.
    let mut frames: Vec<(u8, u16, f64, Option<usize>)> = if im.frames.is_empty() {
        vec![(255, 0, 0.0, None)]
    } else {
        im.frames
            .iter()
            .map(|f| match &f.animation {
                None => (255, 0, 0.0, None),
                Some(a) => {
                    let k = animations.iter().position(|x| &x.name == a).unwrap();
                    (k as u8, (f.t * 1000.0).round() as u16, f.t, Some(k))
                }
            })
            .collect()
    };
    frames.sort_by(|a, b| (a.0, a.1).cmp(&(b.0, b.1)));
    if frames.len() > 255 {
        bail!("an impostor has at most 255 frames");
    }
    let poses = match &obj.character {
        Some(c) => character_poses(c, obj, &frames, mats, lib)?,
        None => {
            let rest = full_triangles(obj, mats, lib)?;
            vec![rest; frames.len()]
        }
    };
    let dirs = im.directions as usize;
    let stored = if im.mirror { dirs / 2 + 1 } else { dirs };
    let size = (im.size[0] as usize, im.size[1] as usize);
    let s = render(name, &poses, dirs, stored, size, lib, light)?;
    let ti = lib.add_texture(s.atlas)?;
    let material =
        lib.material(MaterialKind::Texture(ti), crate::ir::MAT_UNLIT, &format!("{name} sprites"))?;
    Ok(Some(IrImpostor {
        material,
        ndirs: dirs as u8,
        mirror: im.mirror,
        frames: frames.iter().map(|f| (f.0, f.1)).collect(),
        width: to_fx(s.width),
        height: to_fx(s.height),
        bottom: to_fx(s.bottom),
        sprite_w: s.sprite.0 as u8,
        sprite_h: s.sprite.1 as u8,
        cols: s.cols as u8,
    }))
}

/// The triangles of a character in the pose of each frame (`(anim, ms, seconds, animation)`).
fn character_poses(
    c: &CharacterDef,
    obj: &Object,
    frames: &[(u8, u16, f64, Option<usize>)],
    mats: &mut Materials,
    lib: &mut Library,
) -> Result<Vec<Vec<RawTri>>> {
    use crate::impostor::{PosePart, posed};
    let parents = c.check(&obj.meshes)?;
    // The parts around their joints, the joints from their parents (in metres).
    let mut parts = Vec::new();
    for (i, p) in c.parts.iter().enumerate() {
        let def = obj.meshes.iter().find(|m| m.name == p.mesh).unwrap();
        let mut local = def.clone();
        for v in &mut local.vertices {
            for (x, j) in v.iter_mut().zip(p.joint) {
                *x -= j;
            }
        }
        let base =
            if parents[i] == PART_ROOT { [0.0; 3] } else { c.parts[usize::from(parents[i])].joint };
        parts.push(PosePart {
            tris: triangles(&[&local], mats, lib)?,
            joint: std::array::from_fn(|k| p.joint[k] - base[k]),
            parent: parents[i],
        });
    }
    let poses = frames
        .iter()
        .map(|&(_, _, t, k)| {
            let angles: Vec<[f64; 3]> = match k {
                None => vec![[0.0; 3]; c.parts.len()],
                Some(k) => {
                    let a = &c.animations[k];
                    // The keys around t, interpolated like the engine (no wrap needed: t is
                    // within the duration; after the last key a looping animation heads back
                    // to its first).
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
            };
            posed(&parts, &angles)
        })
        .collect();
    Ok(poses)
}

/// The triangles of an object's full mesh: all its meshes, then its drawn volumes.
fn full_triangles(obj: &Object, mats: &mut Materials, lib: &mut Library) -> Result<Vec<RawTri>> {
    let meshes: Vec<&MeshDef> = obj.meshes.iter().collect();
    let mut tris = triangles(&meshes, mats, lib)?;
    for (i, v) in obj.volumes.iter().enumerate() {
        let v = v.check().with_context(|| format!("volume {i}"))?;
        if v.role.drawn() {
            tris.extend(volume_triangles(&v, mats, lib).with_context(|| format!("volume {i}"))?);
        }
    }
    Ok(tris)
}

/// Builds the full mesh of an object (all its meshes merged), with the size warning.
pub fn full_mesh(
    name: &str,
    obj: &Object,
    mats: &mut Materials,
    lib: &mut Library,
    light: &Lighting,
) -> Result<IrMesh> {
    let tris = full_triangles(obj, mats, lib)?;
    let m = mesh::build_mesh(name, &tris, light, &mut lib.warnings)?;
    let size = |k: usize| f64::from(i32::from(m.bmax[k]) - i32::from(m.bmin[k])) / 256.0;
    if size(0) > MAX_OBJECT_SIZE_M || size(2) > MAX_OBJECT_SIZE_M {
        lib.warnings.push(format!(
            "object {name:?} is {:.1} x {:.1} m; keep objects within {MAX_OBJECT_SIZE_M} m \
             (culling and fog work per chunk)",
            size(0),
            size(2)
        ));
    }
    Ok(m)
}
