//! The meshes and drawn volumes of an object → [`RawTri`] lists, their materials resolved
//! into the library.

use anyhow::{Context, Result, bail};

use super::Resources;
use super::mesh::RawTri;
use crate::source::object::{MeshDef, Object};
use crate::source::volume::Volume;

/// The triangles of an object's full mesh: all its meshes, then its drawn volumes.
pub fn of_object(obj: &Object, res: &mut Resources) -> Result<Vec<RawTri>> {
    let meshes: Vec<&MeshDef> = obj.meshes.iter().collect();
    let mut tris = of_meshes(&meshes, res)?;
    for (i, v) in obj.volumes.iter().enumerate() {
        let v = v.check().with_context(|| format!("volume {i}"))?;
        if v.role.drawn() {
            tris.extend(of_volume(&v, res).with_context(|| format!("volume {i}"))?);
        }
    }
    Ok(tris)
}

/// Triangulates meshes (positions in metres; texture repeats become texels later).
pub fn of_meshes(meshes: &[&MeshDef], res: &mut Resources) -> Result<Vec<RawTri>> {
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
            let (material, tex) = res.material(&f.material).with_context(ctx)?;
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

/// The faces of a drawn volume, in object space: the top, the sides, the bottom.
fn of_volume(v: &Volume, res: &mut Resources) -> Result<Vec<RawTri>> {
    let n = v.base.len();
    let p = |i: usize, y: f64| [v.base[i][0], y, v.base[i][1]];
    let mut tris = Vec::new();
    let mut push = |pts: [[f64; 3]; 3], uvs: [[f64; 2]; 3], m: &str| -> Result<()> {
        let (material, tex) = res.material(m)?;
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
