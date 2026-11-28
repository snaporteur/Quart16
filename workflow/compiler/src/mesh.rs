//! Triangles → [`IrMesh`]: 8.8 quantization, shared positions, per-face normal, light and
//! horizontal flag, bounding sphere and box. Also builds the generated box LOD meshes.
//!
//! Positions are shared after quantization; texture coordinates are stored per face corner.
//! The triangles come from the object files (`object.rs`).

use anyhow::{Context, Result, bail};
use std::collections::HashMap;

use crate::ir::{
    FACE_HORIZONTAL, IrFace, IrMesh, MESH_MAX_FACES, MESH_MAX_VERTS, UV_SHIFT, m_to_8_8,
};

/// |normal.y| at or above this marks a face as horizontal (≈ 2.6°).
pub const HORIZONTAL_COS: f64 = 0.999;

#[derive(Debug, Clone, Copy)]
pub struct Lighting {
    /// Unit vector pointing toward the sun (the opposite of the light direction).
    pub to_sun: [f64; 3],
    /// Ambient light in `0.0..=1.0`.
    pub ambient: f64,
}

impl Lighting {
    /// `direction` is the direction the light travels; it does not need to be normalised.
    pub fn new(direction: [f64; 3], ambient: f64) -> Self {
        let n = norm(direction);
        Self { to_sun: [-direction[0] / n, -direction[1] / n, -direction[2] / n], ambient }
    }

    /// Light of a face with unit normal `n`, 0–255: `ambient + (1 - ambient) * max(0, n·sun)`.
    pub fn face_light(&self, n: [f64; 3]) -> u8 {
        let d = dot(n, self.to_sun).max(0.0);
        (255.0 * (self.ambient + (1.0 - self.ambient) * d)).round().clamp(0.0, 255.0) as u8
    }
}

/// Texture coordinates of a triangle's corners (texture repeats, `v` downward) and the
/// texture size.
pub type TriUv = ([[f64; 2]; 3], (u32, u32));

/// One source triangle before quantization.
#[derive(Debug, Clone, Copy)]
pub struct RawTri {
    pub p: [[f64; 3]; 3],
    /// Texture coordinates and the texture size, for textured materials.
    pub uv: Option<TriUv>,
    pub material: u8,
}

/// Quantizes and merges triangles into a mesh.
pub fn build_mesh(
    name: &str,
    tris: &[RawTri],
    light: &Lighting,
    warnings: &mut Vec<String>,
) -> Result<IrMesh> {
    let mut verts: Vec<[i16; 3]> = Vec::new();
    let mut vert_index: HashMap<[i16; 3], u16> = HashMap::new();
    let mut faces = Vec::new();
    let mut dropped = 0usize;
    for tri in tris {
        let mut v = [0u16; 3];
        for (k, p) in tri.p.iter().enumerate() {
            let q = quantize_position(*p)?;
            v[k] = match vert_index.get(&q) {
                Some(&i) => i,
                None => {
                    if verts.len() >= usize::from(u16::MAX) {
                        bail!("more than 65535 vertices");
                    }
                    verts.push(q);
                    vert_index.insert(q, (verts.len() - 1) as u16);
                    (verts.len() - 1) as u16
                }
            };
        }
        let c = cross(sub(tri.p[1], tri.p[0]), sub(tri.p[2], tri.p[0]));
        let len = norm(c);
        if v[0] == v[1] || v[1] == v[2] || v[0] == v[2] || len < 1e-9 {
            dropped += 1;
            continue;
        }
        let n = [c[0] / len, c[1] / len, c[2] / len];
        let uv = match tri.uv {
            Some((uv, (w, h))) => texel_uvs(uv, w, h)?,
            None => [[0; 2]; 3],
        };
        faces.push(IrFace {
            v,
            uv,
            material: tri.material,
            light: light.face_light(n),
            n: n.map(|c| (c * 127.0).round() as i8),
            flags: if n[1].abs() >= HORIZONTAL_COS { FACE_HORIZONTAL } else { 0 },
            area: (len * 0.5) as f32,
        });
    }
    if dropped > 0 {
        warnings.push(format!("{name}: dropped {dropped} degenerate triangle(s)"));
    }
    if faces.is_empty() {
        bail!("mesh {name:?} has no triangles");
    }
    // Keep only the vertices still referenced (a dropped face may own the last use of one).
    let mut used = vec![false; verts.len()];
    for f in &faces {
        for &i in &f.v {
            used[usize::from(i)] = true;
        }
    }
    let mut remap = vec![0u16; verts.len()];
    let mut kept = Vec::new();
    for (i, v) in verts.iter().enumerate() {
        if used[i] {
            remap[i] = kept.len() as u16;
            kept.push(*v);
        }
    }
    for f in &mut faces {
        for i in &mut f.v {
            *i = remap[usize::from(*i)];
        }
    }
    let verts = kept;
    if verts.len() > MESH_MAX_VERTS || faces.len() > MESH_MAX_FACES {
        bail!(
            "mesh {name:?} has {} vertices and {} faces; the engine accepts at most {} and {}",
            verts.len(),
            faces.len(),
            MESH_MAX_VERTS,
            MESH_MAX_FACES
        );
    }

    let mut bmin = [i16::MAX; 3];
    let mut bmax = [i16::MIN; 3];
    for v in &verts {
        for k in 0..3 {
            bmin[k] = bmin[k].min(v[k]);
            bmax[k] = bmax[k].max(v[k]);
        }
    }
    let center: [i16; 3] =
        std::array::from_fn(|k| ((i32::from(bmin[k]) + i32::from(bmax[k])) / 2) as i16);
    let mut r2max = 0f64;
    for v in &verts {
        let r2: f64 = (0..3).map(|k| (f64::from(v[k] - center[k]) / 256.0).powi(2)).sum();
        r2max = r2max.max(r2);
    }
    let radius = (r2max.sqrt() * 65536.0).ceil() as i32;
    let has_uvs = tris.iter().any(|t| t.uv.is_some());
    Ok(IrMesh { name: name.to_string(), verts, faces, has_uvs, radius, center, bmin, bmax })
}

/// A box over `bmin..bmax` (8.8 m) without its bottom face: 10 triangles of one material.
/// Returns `None` when the box is flat along an axis.
pub fn box_mesh(
    name: &str,
    bmin: [i16; 3],
    bmax: [i16; 3],
    material: u8,
    light: &Lighting,
) -> Result<Option<IrMesh>> {
    if (0..3).any(|k| bmin[k] >= bmax[k]) {
        return Ok(None);
    }
    let lo = bmin.map(|v| f64::from(v) / 256.0);
    let hi = bmax.map(|v| f64::from(v) / 256.0);
    let c = |x: bool, y: bool, z: bool| {
        [
            if x { hi[0] } else { lo[0] },
            if y { hi[1] } else { lo[1] },
            if z { hi[2] } else { lo[2] },
        ]
    };
    let mid = [(lo[0] + hi[0]) / 2.0, (lo[1] + hi[1]) / 2.0, (lo[2] + hi[2]) / 2.0];
    let quads = [
        [c(false, true, false), c(true, true, false), c(true, true, true), c(false, true, true)],
        [c(true, false, false), c(true, true, false), c(true, true, true), c(true, false, true)],
        [
            c(false, false, false),
            c(false, true, false),
            c(false, true, true),
            c(false, false, true),
        ],
        [c(false, false, true), c(true, false, true), c(true, true, true), c(false, true, true)],
        [
            c(false, false, false),
            c(true, false, false),
            c(true, true, false),
            c(false, true, false),
        ],
    ];
    let mut tris = Vec::new();
    for q in quads {
        // Order the corners counter-clockwise seen from outside.
        let centroid = [0, 1, 2].map(|k| (q[0][k] + q[2][k]) / 2.0);
        let n = cross(sub(q[1], q[0]), sub(q[2], q[0]));
        let q = if dot(n, sub(centroid, mid)) < 0.0 { [q[0], q[3], q[2], q[1]] } else { q };
        tris.push(RawTri { p: [q[0], q[1], q[2]], uv: None, material });
        tris.push(RawTri { p: [q[0], q[2], q[3]], uv: None, material });
    }
    let mut w = Vec::new();
    Ok(Some(build_mesh(name, &tris, light, &mut w)?))
}

/// Metres → 8.8 fixed point for each axis, with a clear error when out of range.
pub fn quantize_position(p: [f64; 3]) -> Result<[i16; 3]> {
    let mut q = [0i16; 3];
    for k in 0..3 {
        q[k] = m_to_8_8(p[k]).with_context(|| {
            format!(
                "vertex ({:.3}, {:.3}, {:.3}) is out of the 8.8 range (±127.99 m)",
                p[0], p[1], p[2]
            )
        })?;
    }
    Ok(q)
}

/// Texture coordinates in texture repeats (`[0, 0]` the top left corner of the image, `v`
/// downward) → texel coordinates in 12.4 fixed point. The face is shifted by whole texture
/// repeats so its minimum lies in the first repeat; the engine wraps with masks, so this
/// changes nothing on screen.
pub fn texel_uvs(uv: [[f64; 2]; 3], w: u32, h: u32) -> Result<[[i16; 2]; 3]> {
    let one = f64::from(1u32 << UV_SHIFT);
    let size = [i64::from(w) << UV_SHIFT, i64::from(h) << UV_SHIFT];
    let t: Vec<[i64; 2]> = uv
        .iter()
        .map(|c| {
            [(c[0] * f64::from(w) * one).round() as i64, (c[1] * f64::from(h) * one).round() as i64]
        })
        .collect();
    let mut out = [[0i16; 2]; 3];
    for axis in 0..2 {
        let min = t.iter().map(|c| c[axis]).min().unwrap();
        let shift = min.div_euclid(size[axis]) * size[axis];
        for k in 0..3 {
            let v = t[k][axis] - shift;
            if v > i64::from(i16::MAX) {
                bail!(
                    "a face spans more than 2047 texels of a {w}x{h} texture along {}",
                    if axis == 0 { "u" } else { "v" }
                );
            }
            out[k][axis] = v as i16;
        }
    }
    Ok(out)
}

fn sub(a: [f64; 3], b: [f64; 3]) -> [f64; 3] {
    [a[0] - b[0], a[1] - b[1], a[2] - b[2]]
}
fn cross(a: [f64; 3], b: [f64; 3]) -> [f64; 3] {
    [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]
}
fn dot(a: [f64; 3], b: [f64; 3]) -> f64 {
    a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
}
fn norm(a: [f64; 3]) -> f64 {
    dot(a, a).sqrt()
}

#[cfg(test)]
mod tests {
    use super::*;

    fn light() -> Lighting {
        Lighting::new([0.0, -1.0, 0.0], 0.25)
    }

    fn tri(p: [[f64; 3]; 3]) -> RawTri {
        RawTri { p, uv: None, material: 0 }
    }

    #[test]
    fn quantizes_to_8_8_with_rounding() {
        assert_eq!(quantize_position([1.0, -0.5, 0.25]).unwrap(), [256, -128, 64]);
        assert_eq!(quantize_position([0.001953, 0.0, 0.0]).unwrap(), [0, 0, 0]);
        assert_eq!(quantize_position([0.002, 0.0, 0.0]).unwrap(), [1, 0, 0]);
        assert_eq!(quantize_position([127.99, 0.0, -128.0]).unwrap(), [32765, 0, -32768]);
        let err = quantize_position([128.0, 0.0, 0.0]).unwrap_err().to_string();
        assert!(err.contains("out of the 8.8 range"), "{err}");
    }

    #[test]
    fn light_follows_sun() {
        let l = light();
        assert_eq!(l.face_light([0.0, 1.0, 0.0]), 255); // facing the sun
        assert_eq!(l.face_light([0.0, -1.0, 0.0]), 64); // away: ambient only
        assert_eq!(l.face_light([1.0, 0.0, 0.0]), 64); // grazing
        let s = std::f64::consts::FRAC_1_SQRT_2;
        assert_eq!(l.face_light([s, s, 0.0]), (255.0 * (0.25 + 0.75 * s)).round() as u8);
    }

    #[test]
    fn faces_get_normal_light_and_horizontal_flag() {
        // Floor triangle seen from above (CCW from +Y), and one wall facing +Z.
        let tris = [
            tri([[0.0, 0.0, 0.0], [0.0, 0.0, 1.0], [1.0, 0.0, 0.0]]),
            tri([[0.0, 0.0, 0.0], [1.0, 0.0, 0.0], [0.0, 1.0, 0.0]]),
        ];
        let mut w = Vec::new();
        let m = build_mesh("t", &tris, &light(), &mut w).unwrap();
        assert_eq!(m.verts.len(), 4); // (0,0,0) and (1,0,0) shared
        assert_eq!(m.faces.len(), 2);
        let floor = &m.faces[0];
        assert_eq!(floor.n, [0, 127, 0]);
        assert_eq!(floor.flags & FACE_HORIZONTAL, FACE_HORIZONTAL);
        assert_eq!(floor.light, 255);
        let wall = &m.faces[1];
        assert_eq!(wall.n, [0, 0, 127]);
        assert_eq!(wall.flags & FACE_HORIZONTAL, 0);
        assert_eq!(wall.light, 64);
        assert_eq!(m.bmin, [0, 0, 0]);
        assert_eq!(m.bmax, [256, 256, 256]);
        assert_eq!(m.center, [128, 128, 128]);
        // Farthest vertex is half a unit diagonal from the centre: sqrt(3)/2 m.
        assert_eq!(m.radius, (3f64.sqrt() / 2.0 * 65536.0).ceil() as i32);
    }

    #[test]
    fn degenerate_triangles_are_dropped() {
        let tris = [
            tri([[0.0, 0.0, 0.0], [0.0, 0.0, 1.0], [1.0, 0.0, 0.0]]),
            tri([[5.0, 0.0, 0.0], [5.0, 0.0, 0.0], [6.0, 0.0, 0.0]]),
            tri([[0.0, 0.0, 0.0], [0.0001, 0.0, 0.0], [0.0, 0.0, 1.0]]),
        ];
        let mut w = Vec::new();
        let m = build_mesh("t", &tris, &light(), &mut w).unwrap();
        assert_eq!(m.faces.len(), 1);
        assert_eq!(m.verts.len(), 3);
        assert!(w[0].contains("2 degenerate"));
    }

    #[test]
    fn box_mesh_faces_point_outward() {
        let m = box_mesh("b", [-256, 0, -512], [256, 768, 512], 3, &light()).unwrap().unwrap();
        assert_eq!(m.faces.len(), 10);
        assert_eq!(m.verts.len(), 8);
        for f in &m.faces {
            let c: [f64; 3] = std::array::from_fn(|k| {
                f.v.iter()
                    .map(|&i| f64::from(m.verts[usize::from(i)][k] - m.center[k]))
                    .sum::<f64>()
            });
            let d: f64 = (0..3).map(|k| c[k] * f64::from(f.n[k])).sum();
            assert!(d > 0.0, "face {f:?} points inward");
            assert_eq!(f.material, 3);
        }
        assert_eq!(m.faces.iter().filter(|f| f.n == [0, 127, 0]).count(), 2);
        assert!(box_mesh("flat", [0, 0, 0], [256, 0, 256], 0, &light()).unwrap().is_none());
    }

    #[test]
    fn texel_uvs_use_repeats_v_down_and_12_4() {
        // Full texture on a 32x32: 16 units per texel, v = 0 is the top row.
        let uv = texel_uvs([[0.0, 1.0], [1.0, 1.0], [1.0, 0.0]], 32, 32).unwrap();
        assert_eq!(uv, [[0, 512], [512, 512], [512, 0]]);
        // Repeats 3..4 are shifted back to 0..1.
        let uv = texel_uvs([[3.0, 1.0], [4.0, 1.0], [3.5, 2.0]], 16, 8).unwrap();
        assert_eq!(uv, [[0, 0], [256, 0], [128, 128]]);
        // Negative coordinates wrap too; sub-texel precision is kept.
        let uv = texel_uvs([[-0.5, 0.5], [0.0, 0.5], [0.01, 0.0]], 32, 32).unwrap();
        assert_eq!(uv, [[256, 256], [512, 256], [517, 0]]);
        // A face spanning more than 2047 texels is rejected.
        assert!(texel_uvs([[0.0, 0.0], [17.0, 0.0], [0.0, 1.0]], 128, 128).is_err());
    }
}
