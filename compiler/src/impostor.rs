//! Sprite impostors of limbed characters (`docs/formats.md` §5.5, `e_impostor`).
//!
//! The character is posed for each frame (an animation at a time, or the rest pose) with the
//! engine's rules (R = Ry(yaw) Rx(pitch) Rz(roll) per part, down the skeleton) and drawn
//! from `directions` horizontal directions around it with an orthographic camera: direction
//! `d` puts the camera `d * 360 / directions` degrees counter-clockwise from the character's
//! front, seen from above. Each sprite is rasterized at 4 x 4 samples per texel with a depth
//! buffer and the faces' light (the sun of the project, the character facing north), rounded
//! to the engine's 8 light levels; a texel is opaque when at least half of its samples are
//! covered, with their most frequent colour (no blends: the sprites add few colours to the
//! shared palette).
//! The sprites go into one atlas texture, row by row, frame after frame.

use anyhow::{Result, bail};

use crate::color::Rgb;
use crate::ir::{IrTexture, MAT_UNLIT};
use crate::library::Library;
use crate::mesh::{Lighting, RawTri};

/// Samples per texel along each axis.
const SS: usize = 4;
/// Largest atlas side (`E_TEXTURE_MAX_LOG2`).
const ATLAS_MAX: usize = 128;

/// A part ready to be posed: its triangles around its joint, its joint (from the parent's
/// joint) and its parent (255 for a root).
pub struct PosePart {
    pub tris: Vec<RawTri>,
    pub joint: [f64; 3],
    pub parent: u8,
}

/// The sprites and their placement.
pub struct Sprites {
    pub atlas: IrTexture,
    /// Sprite size in texels, sprites per atlas row.
    pub sprite: (usize, usize),
    pub cols: usize,
    /// Quad width, height and bottom above the origin, metres.
    pub width: f64,
    pub height: f64,
    pub bottom: f64,
}

type M3 = [[f64; 3]; 3];

fn mul(a: &M3, b: &M3) -> M3 {
    std::array::from_fn(|i| std::array::from_fn(|j| (0..3).map(|k| a[i][k] * b[k][j]).sum()))
}

fn apply(m: &M3, v: [f64; 3]) -> [f64; 3] {
    std::array::from_fn(|i| (0..3).map(|k| m[i][k] * v[k]).sum())
}

/// R = Ry(yaw) Rx(pitch) Rz(roll), angles in degrees, right-handed about each axis.
pub fn ypr(yaw: f64, pitch: f64, roll: f64) -> M3 {
    let (sy, cy) = yaw.to_radians().sin_cos();
    let (sp, cp) = pitch.to_radians().sin_cos();
    let (sr, cr) = roll.to_radians().sin_cos();
    let ry = [[cy, 0.0, sy], [0.0, 1.0, 0.0], [-sy, 0.0, cy]];
    let rx = [[1.0, 0.0, 0.0], [0.0, cp, -sp], [0.0, sp, cp]];
    let rz = [[cr, -sr, 0.0], [sr, cr, 0.0], [0.0, 0.0, 1.0]];
    mul(&mul(&ry, &rx), &rz)
}

/// The triangles of every part in the pose `angles` (`[pitch, yaw, roll]` degrees per part),
/// in character space, each with its source material.
pub fn posed(parts: &[PosePart], angles: &[[f64; 3]]) -> Vec<RawTri> {
    let mut rot: Vec<M3> = Vec::new();
    let mut joint: Vec<[f64; 3]> = Vec::new();
    let ident = ypr(0.0, 0.0, 0.0);
    let mut out = Vec::new();
    for (i, p) in parts.iter().enumerate() {
        let (pr, pj) = if p.parent == 255 {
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

/// Renders the poses (one triangle list per frame) from `dirs` directions (the first
/// `stored` of them) into an atlas of `size` sprites.
pub fn render(
    name: &str,
    poses: &[Vec<RawTri>],
    dirs: usize,
    stored: usize,
    size: (usize, usize),
    lib: &Library,
    light: &Lighting,
) -> Result<Sprites> {
    let (sw, sh) = size;
    // The quad: wide enough for any pose seen from any side, from the lowest to the highest
    // point.
    let mut radius: f64 = 0.0;
    let (mut ymin, mut ymax) = (f64::INFINITY, f64::NEG_INFINITY);
    for p in poses.iter().flatten().flat_map(|t| t.p.iter()) {
        radius = radius.max((p[0] * p[0] + p[2] * p[2]).sqrt());
        ymin = ymin.min(p[1]);
        ymax = ymax.max(p[1]);
    }
    if poses.iter().all(|p| p.is_empty()) || ymax <= ymin || radius <= 0.0 {
        bail!("impostor of {name:?}: the character has no extent");
    }
    let (width, height) = (2.0 * radius, ymax - ymin);

    let count = poses.len() * stored;
    let cols = (ATLAS_MAX / sw).min(count).max(1);
    let rows = count.div_ceil(cols);
    let aw = (cols * sw).next_power_of_two().max(8);
    let ah = (rows * sh).next_power_of_two().max(8);
    if aw > ATLAS_MAX || ah > ATLAS_MAX {
        bail!(
            "impostor of {name:?}: {count} sprites of {sw}x{sh} do not fit in a \
             {ATLAS_MAX}x{ATLAS_MAX} atlas; use fewer frames or directions, or smaller sprites"
        );
    }
    let mut rgba = vec![[0u8; 4]; aw * ah];

    let (w, h) = (sw * SS, sh * SS);
    for (f, tris) in poses.iter().enumerate() {
        for d in 0..stored {
            let th = (d as f64 * 360.0 / dirs as f64).to_radians();
            let right = [-th.cos(), 0.0, th.sin()];
            let view = [th.sin(), 0.0, th.cos()]; // from the camera towards the character
            let mut depth = vec![f64::INFINITY; w * h];
            let mut color = vec![[0f64; 3]; w * h];
            for t in tris {
                let e1 = sub(t.p[1], t.p[0]);
                let e2 = sub(t.p[2], t.p[0]);
                let n = cross(e1, e2);
                let len = dot(n, n).sqrt();
                if len < 1e-12 || dot(n, view) >= 0.0 {
                    continue; // degenerate or facing away
                }
                let n = [n[0] / len, n[1] / len, n[2] / len];
                let mat = &lib.materials[usize::from(t.material)];
                let lit = if mat.flags & MAT_UNLIT != 0 { 255 } else { light.face_light(n) };
                let c: Rgb = mat.source_color(&lib.textures);
                // The engine's light levels: level l scales by (l + 1) / 8.
                let k = f64::from((lit >> 5) + 1) / 8.0;
                let rgb = [f64::from(c.r) * k, f64::from(c.g) * k, f64::from(c.b) * k];
                // Sample space: x right, y down.
                let s = t.p.map(|p| {
                    [
                        (dot(p, right) + radius) / width * w as f64,
                        (ymax - p[1]) / height * h as f64,
                        dot(p, view),
                    ]
                });
                raster(&s, w, h, &mut depth, &mut color, rgb);
            }
            // Down-sample into the atlas cell.
            let cell = f * stored + d;
            let (cx, cy) = ((cell % cols) * sw, (cell / cols) * sh);
            for ty in 0..sh {
                for tx in 0..sw {
                    let q = |v: f64| v.round().clamp(0.0, 255.0) as u8;
                    let mut seen: Vec<([u8; 3], usize)> = Vec::new();
                    let mut n = 0usize;
                    for sy in 0..SS {
                        for sx in 0..SS {
                            let i = (ty * SS + sy) * w + tx * SS + sx;
                            if depth[i].is_finite() {
                                n += 1;
                                let c = color[i].map(q);
                                match seen.iter_mut().find(|e| e.0 == c) {
                                    Some(e) => e.1 += 1,
                                    None => seen.push((c, 1)),
                                }
                            }
                        }
                    }
                    if n * 2 >= SS * SS {
                        let c = seen.iter().max_by_key(|e| e.1).unwrap().0;
                        rgba[(cy + ty) * aw + cx + tx] = [c[0], c[1], c[2], 255];
                    }
                }
            }
        }
    }
    let atlas = crate::texture::from_rgba(&format!("{name} impostor"), aw as u32, ah as u32, rgba)?;
    Ok(Sprites { atlas, sprite: size, cols, width, height, bottom: ymin })
}

/// Fills the samples whose centre is inside the triangle (x, y, depth), nearest first.
fn raster(
    s: &[[f64; 3]; 3],
    w: usize,
    h: usize,
    depth: &mut [f64],
    color: &mut [[f64; 3]],
    rgb: [f64; 3],
) {
    let area =
        (s[1][0] - s[0][0]) * (s[2][1] - s[0][1]) - (s[1][1] - s[0][1]) * (s[2][0] - s[0][0]);
    if area.abs() < 1e-12 {
        return;
    }
    let x0 = s.iter().map(|p| p[0]).fold(f64::INFINITY, f64::min).floor().max(0.0) as usize;
    let x1 = (s.iter().map(|p| p[0]).fold(f64::NEG_INFINITY, f64::max).ceil() as usize).min(w);
    let y0 = s.iter().map(|p| p[1]).fold(f64::INFINITY, f64::min).floor().max(0.0) as usize;
    let y1 = (s.iter().map(|p| p[1]).fold(f64::NEG_INFINITY, f64::max).ceil() as usize).min(h);
    for y in y0..y1 {
        for x in x0..x1 {
            let (px, py) = (x as f64 + 0.5, y as f64 + 0.5);
            let edge = |a: [f64; 3], b: [f64; 3]| {
                (b[0] - a[0]) * (py - a[1]) - (b[1] - a[1]) * (px - a[0])
            };
            let w0 = edge(s[1], s[2]) / area;
            let w1 = edge(s[2], s[0]) / area;
            let w2 = edge(s[0], s[1]) / area;
            if w0 < 0.0 || w1 < 0.0 || w2 < 0.0 {
                continue;
            }
            let z = w0 * s[0][2] + w1 * s[1][2] + w2 * s[2][2];
            let i = y * w + x;
            if z < depth[i] {
                depth[i] = z;
                color[i] = rgb;
            }
        }
    }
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
