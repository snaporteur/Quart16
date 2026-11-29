//! Modelling: what can be done to the meshes and the volumes of an object.
//!
//! Every face of a mesh stays convex and planar: what an operation bends is cut in triangles.
//! A volume stays what the engine knows, an upright prism with a convex base of 3 to 8 points
//! and flat caps that may be slanted. A cut that would make something else makes two prisms,
//! so any convex collision can be cut out of a box.

use anyhow::{Context, Result, bail};
use glam::{DMat3, DVec2, DVec3};
use serde_json::{Value, json};
use tinyengine_formats::object::{FaceDef, MeshDef, Object};
use tinyengine_formats::volume::{Volume, VolumeDef};

/// Tolerance of the geometry, metres.
const EPS: f64 = 1e-4;
/// Metres per texture repeat of a new face.
pub const SCALE: f64 = 2.0;
/// Most points of a volume's base.
const MAX_BASE: usize = 8;
/// Sides of a cylinder.
const SIDES: usize = 8;

/// A part of an object: an index into its meshes, or into its volumes.
#[derive(Debug, Clone, Copy, PartialEq, Eq, PartialOrd, Ord, Hash)]
pub enum Part {
    Mesh(usize),
    Volume(usize),
}

/// A face that takes a material: one of a mesh, or the top (0), the sides (1) or the bottom
/// (2) of a volume.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Face {
    Mesh(usize, usize),
    Volume(usize, usize),
}

/// A vertex of a part. Those of a volume are its bottom points, then its top points.
pub type Vertex = (Part, usize);

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Shape {
    Box,
    Wedge,
    Cylinder,
}

impl Shape {
    pub const ALL: [(Shape, &str); 3] =
        [(Shape::Box, "box"), (Shape::Wedge, "wedge"), (Shape::Cylinder, "cylinder")];
}

/// Files hold 1/10 mm: no noise of the computations.
fn round(v: f64) -> f64 {
    let r = (v * 1e4).round() / 1e4;
    if r == 0.0 { 0.0 } else { r }
}

fn arr(v: DVec3) -> [f64; 3] {
    v.to_array().map(round)
}

fn p3(m: &MeshDef, i: usize) -> DVec3 {
    DVec3::from(m.vertices[i])
}

// --- polygons ---------------------------------------------------------------------------

#[derive(Debug, Clone)]
struct Poly {
    /// The points, with their texture coordinates when the face has some.
    pts: Vec<(DVec3, DVec2)>,
    uv: bool,
    material: String,
    double_sided: bool,
}

fn normal(pts: &[DVec3]) -> DVec3 {
    // Newell's method: right for any planar polygon, concave ones included.
    (0..pts.len())
        .map(|i| pts[i].cross(pts[(i + 1) % pts.len()]))
        .sum::<DVec3>()
        .normalize_or_zero()
}

fn planar(pts: &[DVec3]) -> bool {
    let n = normal(pts);
    let c = pts.iter().sum::<DVec3>() / pts.len() as f64;
    n != DVec3::ZERO && pts.iter().all(|p| n.dot(*p - c).abs() < 1e-3)
}

fn convex(pts: &[DVec3]) -> bool {
    let n = normal(pts);
    let k = pts.len();
    (0..k).all(|i| {
        let (a, b, c) = (pts[i], pts[(i + 1) % k], pts[(i + 2) % k]);
        (b - a).cross(c - b).dot(n) > -EPS * EPS
    })
}

/// Cuts a polygon in triangles, by its ears. Returns indices.
fn triangulate(pts: &[DVec3]) -> Vec<[usize; 3]> {
    let n = normal(pts);
    let mut left: Vec<usize> = (0..pts.len()).collect();
    let mut out = Vec::new();
    let area = |a: usize, b: usize, c: usize| (pts[b] - pts[a]).cross(pts[c] - pts[a]).dot(n);
    while left.len() > 3 {
        let k = left.len();
        let ear = (0..k).find(|&i| {
            let (a, b, c) = (left[i], left[(i + 1) % k], left[(i + 2) % k]);
            let inside = |p: usize| {
                area(a, b, p) > EPS * EPS && area(b, c, p) > EPS * EPS && area(c, a, p) > EPS * EPS
            };
            area(a, b, c) > EPS * EPS
                && !left.iter().any(|&p| p != a && p != b && p != c && inside(p))
        });
        // Points on a line have no ear: any will do.
        let i = ear.unwrap_or(0);
        out.push([left[i], left[(i + 1) % k], left[(i + 2) % k]]);
        left.remove((i + 1) % k);
    }
    if left.len() == 3 {
        out.push([left[0], left[1], left[2]]);
    }
    out
}

impl Poly {
    fn points(&self) -> Vec<DVec3> {
        self.pts.iter().map(|p| p.0).collect()
    }

    /// The part on the side of the plane where `n . p <= d`.
    fn cut(&self, n: DVec3, d: f64) -> Option<Poly> {
        let k = self.pts.len();
        let mut pts = Vec::new();
        for i in 0..k {
            let (a, b) = (self.pts[i], self.pts[(i + 1) % k]);
            let (da, db) = (n.dot(a.0) - d, n.dot(b.0) - d);
            if da <= EPS {
                pts.push(a);
            }
            if (da > EPS && db < -EPS) || (da < -EPS && db > EPS) {
                let t = da / (da - db);
                pts.push((a.0.lerp(b.0, t), a.1.lerp(b.1, t)));
            }
        }
        let inside = pts.iter().any(|p| n.dot(p.0) - d < -EPS);
        (pts.len() >= 3 && inside).then(|| Poly { pts, ..self.clone() })
    }
}

fn polys(m: &MeshDef) -> Vec<Poly> {
    m.faces
        .iter()
        .map(|f| {
            let uv = f.uv.as_ref().filter(|u| u.len() == f.v.len());
            let at = |k: usize| uv.map_or(DVec2::ZERO, |u| DVec2::from(u[k]));
            Poly {
                pts: f.v.iter().enumerate().map(|(k, &i)| (p3(m, i), at(k))).collect(),
                uv: uv.is_some(),
                material: f.material.clone(),
                double_sided: f.double_sided,
            }
        })
        .collect()
}

/// A mesh of polygons, which share the points at the same place. The ones that are bent or
/// concave are cut in triangles, the ones without area are dropped.
fn mesh(name: &str, list: &[Poly]) -> MeshDef {
    let mut m = MeshDef { name: name.into(), vertices: Vec::new(), faces: Vec::new() };
    for p in list {
        let mut pts: Vec<(DVec3, DVec2)> = Vec::new();
        for &(q, uv) in &p.pts {
            if pts.last().is_none_or(|l| l.0.distance(q) > EPS) {
                pts.push((q, uv));
            }
        }
        while pts.len() > 1 && pts[0].0.distance(pts[pts.len() - 1].0) <= EPS {
            pts.pop();
        }
        let points: Vec<DVec3> = pts.iter().map(|p| p.0).collect();
        if points.len() < 3 {
            continue;
        }
        let whole = planar(&points) && convex(&points);
        let pieces: Vec<Vec<usize>> = match whole {
            true => vec![(0..points.len()).collect()],
            false => triangulate(&points).into_iter().map(Vec::from).collect(),
        };
        for piece in pieces {
            let corner: Vec<DVec3> = piece.iter().map(|&k| points[k]).collect();
            if normal(&corner) == DVec3::ZERO {
                continue;
            }
            let v = corner
                .iter()
                .map(|&q| {
                    let found = m.vertices.iter().position(|x| DVec3::from(*x).distance(q) <= EPS);
                    found.unwrap_or_else(|| {
                        m.vertices.push(arr(q));
                        m.vertices.len() - 1
                    })
                })
                .collect();
            let uv = piece.iter().map(|&k| pts[k].1.to_array().map(round)).collect();
            m.faces.push(FaceDef {
                v,
                material: p.material.clone(),
                uv: p.uv.then_some(uv),
                double_sided: p.double_sided,
            });
        }
    }
    m
}

// --- texture coordinates ----------------------------------------------------------------

/// How a face is textured, as in Hammer's face sheet.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Mapping {
    /// Metres per repeat.
    pub scale: [f64; 2],
    /// Repeats.
    pub shift: [f64; 2],
    /// Degrees.
    pub angle: f64,
}

impl Default for Mapping {
    fn default() -> Self {
        Self { scale: [SCALE; 2], shift: [0.0; 2], angle: 0.0 }
    }
}

/// The plane coordinates of a point seen along the main axis of a normal: the image is upright
/// and not mirrored, seen from outside.
fn project(p: DVec3, n: DVec3) -> DVec2 {
    let a = n.abs();
    if a.y >= a.x && a.y >= a.z {
        DVec2::new(p.x, if n.y > 0.0 { p.z } else { -p.z })
    } else if a.x >= a.z {
        DVec2::new(if n.x > 0.0 { -p.z } else { p.z }, -p.y)
    } else {
        DVec2::new(if n.z > 0.0 { p.x } else { -p.x }, -p.y)
    }
}

fn map_uv(pts: &[DVec3], m: &Mapping) -> Vec<[f64; 2]> {
    let n = normal(pts);
    let r = DVec2::from_angle(m.angle.to_radians());
    pts.iter()
        .map(|&p| {
            let q = r.rotate(project(p, n)) / DVec2::from(m.scale) + DVec2::from(m.shift);
            q.to_array().map(round)
        })
        .collect()
}

fn face_points(m: &MeshDef, f: &FaceDef) -> Vec<DVec3> {
    f.v.iter().map(|&i| p3(m, i)).collect()
}

/// Gives texture coordinates to the faces of a textured material that have none.
pub fn complete(o: &mut Object, textured: impl Fn(&str) -> bool) {
    for m in &mut o.meshes {
        for k in 0..m.faces.len() {
            let f = &m.faces[k];
            if textured(&f.material) && f.uv.as_ref().is_none_or(|u| u.len() != f.v.len()) {
                let uv = map_uv(&face_points(m, f), &Mapping::default());
                m.faces[k].uv = Some(uv);
            }
        }
    }
}

pub fn material(o: &Object, f: Face) -> Option<String> {
    match f {
        Face::Mesh(m, k) => Some(o.meshes.get(m)?.faces.get(k)?.material.clone()),
        Face::Volume(v, k) => o.volumes.get(v)?.check().ok()?.materials[k].clone(),
    }
}

pub fn set_material(o: &mut Object, f: Face, name: &str) {
    match f {
        Face::Mesh(m, k) => {
            if let Some(f) = o.meshes.get_mut(m).and_then(|m| m.faces.get_mut(k)) {
                f.material = name.into();
            }
        }
        Face::Volume(v, k) => {
            let Some(v) = o.volumes.get_mut(v) else { return };
            let Ok(c) = v.check() else { return };
            if !c.role.drawn() {
                return;
            }
            let mut all = c.materials.map(|m| m.unwrap_or_else(|| "none".into()));
            all[k] = name.into();
            let [top, sides, bottom] = all;
            v.material = Some(if top == sides && sides == bottom {
                json!(top)
            } else {
                json!({ "top": top, "sides": sides, "bottom": bottom })
            });
        }
    }
}

/// Projects the texture on faces. A volume only has a scale.
pub fn set_mapping(o: &mut Object, f: Face, m: &Mapping) {
    match f {
        Face::Mesh(i, k) => {
            let Some(mesh) = o.meshes.get_mut(i).filter(|m| k < m.faces.len()) else { return };
            let uv = map_uv(&face_points(mesh, &mesh.faces[k]), m);
            mesh.faces[k].uv = Some(uv);
        }
        Face::Volume(v, _) => {
            if let Some(v) = o.volumes.get_mut(v) {
                v.uv_scale = Some(m.scale[0]).filter(|s| *s != SCALE);
            }
        }
    }
}

/// Stretches the image over the face, once.
pub fn fit(o: &mut Object, f: Face) {
    let Face::Mesh(i, k) = f else { return };
    let Some(mesh) = o.meshes.get_mut(i).filter(|m| k < m.faces.len()) else { return };
    let pts = face_points(mesh, &mesh.faces[k]);
    let n = normal(&pts);
    let flat: Vec<DVec2> = pts.iter().map(|&p| project(p, n)).collect();
    let lo = flat.iter().copied().reduce(DVec2::min).unwrap_or_default();
    let hi = flat.iter().copied().reduce(DVec2::max).unwrap_or_default();
    let size = (hi - lo).max(DVec2::splat(EPS));
    mesh.faces[k].uv =
        Some(flat.iter().map(|&p| ((p - lo) / size).to_array().map(round)).collect());
}

// --- parts ------------------------------------------------------------------------------

pub fn parts(o: &Object) -> Vec<Part> {
    let meshes = (0..o.meshes.len()).map(Part::Mesh);
    meshes.chain((0..o.volumes.len()).map(Part::Volume)).collect()
}

pub fn exists(o: &Object, p: Part) -> bool {
    match p {
        Part::Mesh(i) => i < o.meshes.len(),
        Part::Volume(i) => i < o.volumes.len(),
    }
}

/// The points of a volume: those of the bottom, then those of the top.
fn volume_points(v: &VolumeDef) -> Vec<DVec3> {
    let n = v.base.len();
    let h = |x: &Value, i: usize| {
        x.as_f64().or_else(|| x.get(i).and_then(Value::as_f64)).unwrap_or_default()
    };
    let at = |x: &Value, i: usize| DVec3::new(v.base[i][0], h(x, i), v.base[i][1]);
    (0..n).map(|i| at(&v.bottom, i)).chain((0..n).map(|i| at(&v.top, i))).collect()
}

/// One height when they are all the same.
fn heights(h: &[f64]) -> Value {
    let h: Vec<f64> = h.iter().map(|&v| round(v)).collect();
    if h.iter().all(|v| *v == h[0]) { json!(h[0]) } else { json!(h) }
}

fn set_volume_points(v: &mut VolumeDef, pts: &[DVec3]) {
    let n = pts.len() / 2;
    v.base = pts[..n].iter().map(|p| [round(p.x), round(p.z)]).collect();
    let y = |r: &[DVec3]| heights(&r.iter().map(|p| p.y).collect::<Vec<_>>());
    (v.bottom, v.top) = (y(&pts[..n]), y(&pts[n..]));
}

pub fn points(o: &Object, p: Part) -> Vec<DVec3> {
    match p {
        Part::Mesh(i) => o.meshes[i].vertices.iter().map(|&v| DVec3::from(v)).collect(),
        Part::Volume(i) => volume_points(&o.volumes[i]),
    }
}

/// The edges of a part.
pub fn edges(o: &Object, p: Part) -> Vec<[DVec3; 2]> {
    match p {
        Part::Mesh(i) => {
            let m = &o.meshes[i];
            let mut seen = std::collections::BTreeSet::new();
            let mut out = Vec::new();
            for f in &m.faces {
                for k in 0..f.v.len() {
                    let (a, b) = (f.v[k], f.v[(k + 1) % f.v.len()]);
                    if seen.insert((a.min(b), a.max(b))) {
                        out.push([p3(m, a), p3(m, b)]);
                    }
                }
            }
            out
        }
        Part::Volume(i) => {
            let p = volume_points(&o.volumes[i]);
            let n = p.len() / 2;
            (0..n)
                .flat_map(|i| {
                    let j = (i + 1) % n;
                    [[p[i], p[j]], [p[n + i], p[n + j]], [p[i], p[n + i]]]
                })
                .collect()
        }
    }
}

pub fn bounds(o: &Object, list: &[Part]) -> Option<(DVec3, DVec3)> {
    let all = || list.iter().flat_map(|&p| points(o, p));
    Some((all().reduce(DVec3::min)?, all().reduce(DVec3::max)?))
}

/// A name no mesh has.
fn free_name(o: &Object, base: &str) -> String {
    let free = |n: &String| o.meshes.iter().all(|m| m.name != *n);
    let first = std::iter::once(base.to_string());
    let more = (2..).map(|k| format!("{base}_{k}"));
    first.chain(more).find(free).unwrap_or_default()
}

/// The faces of a block, outside first.
fn block(shape: Shape, a: DVec3, b: DVec3) -> Vec<Vec<DVec3>> {
    let (c, r) = ((a + b) * 0.5, (b - a) * 0.5);
    let base: Vec<DVec2> = match shape {
        Shape::Cylinder => (0..SIDES)
            .map(|k| {
                let t = (k as f64 + 0.5) / SIDES as f64 * std::f64::consts::TAU;
                // The circle touches the box.
                let p = DVec2::from_angle(t) / (std::f64::consts::PI / SIDES as f64).cos();
                DVec2::new(c.x + p.x * r.x, c.z + p.y * r.z)
            })
            .collect(),
        _ => vec![
            DVec2::new(a.x, a.z),
            DVec2::new(b.x, a.z),
            DVec2::new(b.x, b.z),
            DVec2::new(a.x, b.z),
        ],
    };
    let at = |p: DVec2, y: f64| DVec3::new(p.x, y, p.y);
    let n = base.len();
    let mut faces: Vec<Vec<DVec3>> = match shape {
        // It rises towards the front, -Z.
        Shape::Wedge => {
            let [p, q, s, t] = [0, 1, 2, 3].map(|k| at(base[k], a.y));
            let [u, v] = [0, 1].map(|k| at(base[k], b.y));
            vec![vec![p, q, s, t], vec![p, q, v, u], vec![u, v, s, t], vec![p, t, u], vec![q, s, v]]
        }
        _ => {
            let mut f = vec![
                base.iter().map(|&p| at(p, a.y)).collect::<Vec<_>>(),
                base.iter().map(|&p| at(p, b.y)).collect(),
            ];
            f.extend((0..n).map(|i| {
                let (p, q) = (base[i], base[(i + 1) % n]);
                vec![at(p, a.y), at(q, a.y), at(q, b.y), at(p, b.y)]
            }));
            f
        }
    };
    let c = faces.iter().flatten().sum::<DVec3>() / faces.iter().flatten().count() as f64;
    for f in &mut faces {
        let m = f.iter().sum::<DVec3>() / f.len() as f64;
        if normal(f).dot(m - c) < 0.0 {
            f.reverse();
        }
    }
    faces
}

/// Adds a block as a mesh.
pub fn add_mesh(o: &mut Object, shape: Shape, a: DVec3, b: DVec3, material: &str) -> Part {
    let list: Vec<Poly> = block(shape, a.min(b), a.max(b))
        .into_iter()
        .map(|f| Poly {
            pts: f.into_iter().map(|p| (p, DVec2::ZERO)).collect(),
            uv: false,
            material: material.into(),
            double_sided: false,
        })
        .collect();
    let m = mesh(&free_name(o, "block"), &list);
    o.meshes.push(m);
    Part::Mesh(o.meshes.len() - 1)
}

fn volume(role: &str, material: &str) -> VolumeDef {
    let drawn = matches!(role, "solid" | "detail");
    VolumeDef {
        role: role.into(),
        tag: (role == "zone").then(|| "zone".into()),
        base: Vec::new(),
        bottom: json!(0),
        top: json!(0),
        material: drawn.then(|| json!(material)),
        uv_scale: None,
    }
}

/// Adds a block as a volume.
pub fn add_volume(
    o: &mut Object,
    shape: Shape,
    (a, b): (DVec3, DVec3),
    role: &str,
    material: &str,
) -> Part {
    let (a, b) = (a.min(b), a.max(b));
    let mut v = volume(role, material);
    // The base of the block is its lowest face.
    let faces = block(if shape == Shape::Cylinder { shape } else { Shape::Box }, a, b);
    let low = faces.into_iter().find(|f| f.iter().all(|p| p.y == a.y)).unwrap_or_default();
    let n = low.len();
    let mut pts = low.clone();
    pts.extend(low.iter().map(|p| {
        let high = shape != Shape::Wedge || p.z == a.z;
        DVec3::new(p.x, if high { b.y } else { a.y }, p.z)
    }));
    debug_assert!(n <= MAX_BASE);
    set_volume_points(&mut v, &pts);
    o.volumes.push(v);
    Part::Volume(o.volumes.len() - 1)
}

/// Changes a volume's role, and what depends on it.
pub fn set_role(v: &mut VolumeDef, role: &str, default_material: &str) {
    let new = volume(role, default_material);
    v.material = new.material.map(|m| v.material.take().unwrap_or(m));
    v.tag = new.tag.map(|t| v.tag.take().unwrap_or(t));
    if v.material.is_none() {
        v.uv_scale = None;
    }
    v.role = role.into();
}

pub fn remove(o: &mut Object, list: &[Part]) {
    let mut i = 0;
    let gone: Vec<String> = list
        .iter()
        .filter_map(|p| match p {
            Part::Mesh(i) => o.meshes.get(*i).map(|m| m.name.clone()),
            _ => None,
        })
        .collect();
    o.meshes.retain(|m| !gone.contains(&m.name));
    o.volumes.retain(|_| {
        i += 1;
        !list.contains(&Part::Volume(i - 1))
    });
}

pub fn duplicate(o: &mut Object, list: &[Part], d: DVec3) -> Vec<Part> {
    let new: Vec<Part> = list
        .iter()
        .map(|&p| match p {
            Part::Mesh(i) => {
                let mut m = o.meshes[i].clone();
                m.name = free_name(o, base_name(&m.name));
                o.meshes.push(m);
                Part::Mesh(o.meshes.len() - 1)
            }
            Part::Volume(i) => {
                o.volumes.push(o.volumes[i].clone());
                Part::Volume(o.volumes.len() - 1)
            }
        })
        .collect();
    transform(o, &new, |p| p + d);
    new
}

fn base_name(n: &str) -> &str {
    match n.rsplit_once('_') {
        Some((b, k)) if !b.is_empty() && k.bytes().all(|c| c.is_ascii_digit()) => b,
        _ => n,
    }
}

/// The meshes and the volumes of a selection, to paste in any object.
#[derive(Debug, Clone, Default)]
pub struct Clip {
    meshes: Vec<MeshDef>,
    volumes: Vec<VolumeDef>,
}

impl Clip {
    pub fn is_empty(&self) -> bool {
        self.meshes.is_empty() && self.volumes.is_empty()
    }
}

pub fn copy(o: &Object, list: &[Part]) -> Clip {
    let mut c = Clip::default();
    for p in list {
        match *p {
            Part::Mesh(i) => c.meshes.extend(o.meshes.get(i).cloned()),
            Part::Volume(i) => c.volumes.extend(o.volumes.get(i).cloned()),
        }
    }
    c
}

pub fn paste(o: &mut Object, c: &Clip, d: DVec3) -> Vec<Part> {
    let (m, v) = (o.meshes.len(), o.volumes.len());
    for x in &c.meshes {
        let name = free_name(o, base_name(&x.name));
        o.meshes.push(MeshDef { name, ..x.clone() });
    }
    o.volumes.extend(c.volumes.iter().cloned());
    let new: Vec<Part> =
        (m..o.meshes.len()).map(Part::Mesh).chain((v..o.volumes.len()).map(Part::Volume)).collect();
    transform(o, &new, |p| p + d);
    new
}

/// Moves every point of parts. A transformation that mirrors must be followed by [`reverse`].
pub fn transform(o: &mut Object, list: &[Part], f: impl Fn(DVec3) -> DVec3) {
    for &p in list {
        match p {
            Part::Mesh(i) => o.meshes[i].vertices.iter_mut().for_each(|v| {
                *v = arr(f(DVec3::from(*v)));
            }),
            Part::Volume(i) => {
                let v = &mut o.volumes[i];
                let pts: Vec<DVec3> = volume_points(v).into_iter().map(&f).collect();
                set_volume_points(v, &pts);
            }
        }
    }
}

/// Turns the faces inside out.
fn reverse(m: &mut MeshDef) {
    for f in &mut m.faces {
        f.v.reverse();
        if let Some(u) = &mut f.uv {
            u.reverse();
        }
    }
}

/// Mirrors parts along an axis (0: X, 1: Y, 2: Z) through the middle of their box.
pub fn mirror(o: &mut Object, list: &[Part], axis: usize) {
    let Some((a, b)) = bounds(o, list) else { return };
    let volume_y = |p: &Part| axis == 1 && matches!(p, Part::Volume(_));
    let list: Vec<Part> = list.iter().copied().filter(|p| !volume_y(p)).collect();
    transform(o, &list, |mut p| {
        p[axis] = a[axis] + b[axis] - p[axis];
        p
    });
    for p in &list {
        if let Part::Mesh(i) = p {
            reverse(&mut o.meshes[*i]);
        }
    }
}

/// Turns parts around an axis (0: X, 1: Y, 2: Z) through a point, degrees, right-handed. A
/// volume only turns around Y.
pub fn rotate(o: &mut Object, list: &[Part], axis: usize, pivot: DVec3, angle: f64) {
    let r = match axis {
        0 => DMat3::from_rotation_x(angle.to_radians()),
        1 => DMat3::from_rotation_y(angle.to_radians()),
        _ => DMat3::from_rotation_z(angle.to_radians()),
    };
    let can = |p: &Part| axis == 1 || matches!(p, Part::Mesh(_));
    let list: Vec<Part> = list.iter().copied().filter(can).collect();
    transform(o, &list, |p| r * (p - pivot) + pivot);
}

/// Stretches parts from a box to another.
pub fn resize(o: &mut Object, list: &[Part], from: (DVec3, DVec3), to: (DVec3, DVec3)) {
    let (size, new) = (from.1 - from.0, to.1 - to.0);
    transform(o, list, |p| {
        let mut q = p;
        for k in 0..3 {
            if size[k] > EPS {
                q[k] = to.0[k] + (p[k] - from.0[k]) / size[k] * new[k];
            }
        }
        q
    });
}

// --- cutting ----------------------------------------------------------------------------

/// The loops of the edges a cut left open, as polygons facing `n`.
fn caps(list: &[Poly], n: DVec3, d: f64) -> Vec<Vec<DVec3>> {
    let on = |p: DVec3| (n.dot(p) - d).abs() <= 2.0 * EPS;
    let mut open: Vec<[DVec3; 2]> = Vec::new();
    for p in list {
        let pts = p.points();
        // A face that lies in the plane closes the cut already.
        if pts.iter().all(|&q| on(q)) {
            continue;
        }
        for i in 0..pts.len() {
            let (a, b) = (pts[i], pts[(i + 1) % pts.len()]);
            if on(a) && on(b) && a.distance(b) > EPS {
                // The cap goes the other way along this edge.
                open.push([b, a]);
            }
        }
    }
    let mut out = Vec::new();
    while let Some([first, mut end]) = open.pop() {
        let mut points = vec![first];
        while end.distance(first) > 2.0 * EPS {
            points.push(end);
            let next = open.iter().position(|e| e[0].distance(end) <= 2.0 * EPS);
            match next {
                Some(i) => end = open.remove(i)[1],
                None => {
                    points.clear();
                    break;
                }
            }
        }
        if points.len() >= 3 {
            out.push(points);
        }
    }
    out
}

/// The part of a mesh where `n . p <= d`, closed if the mesh was.
fn cut_mesh(m: &MeshDef, n: DVec3, d: f64) -> Option<MeshDef> {
    let all = polys(m);
    let mut list: Vec<Poly> = all.iter().filter_map(|p| p.cut(n, d)).collect();
    if list.is_empty() {
        return None;
    }
    let crosses = all.iter().flat_map(|p| &p.pts).any(|p| n.dot(p.0) - d > EPS);
    if crosses {
        let like = list[0].clone();
        for pts in caps(&list, n, d) {
            let pts = pts.into_iter().map(|p| (p, DVec2::ZERO)).collect();
            list.push(Poly {
                pts,
                uv: false,
                double_sided: false,
                material: like.material.clone(),
            });
        }
    }
    Some(mesh(&m.name, &list))
}

/// A point of a volume's base with its two heights.
#[derive(Clone, Copy)]
struct Column {
    p: DVec2,
    bottom: f64,
    top: f64,
}

/// The part of a base where `f >= 0`.
fn cut_base(base: &[Column], f: impl Fn(&Column) -> f64) -> Vec<Column> {
    let n = base.len();
    let mut out = Vec::new();
    for i in 0..n {
        let (a, b) = (base[i], base[(i + 1) % n]);
        let (fa, fb) = (f(&a), f(&b));
        if fa >= -EPS {
            out.push(a);
        }
        if (fa > EPS && fb < -EPS) || (fa < -EPS && fb > EPS) {
            let t = fa / (fa - fb);
            out.push(Column {
                p: a.p.lerp(b.p, t),
                bottom: a.bottom + (b.bottom - a.bottom) * t,
                top: a.top + (b.top - a.top) * t,
            });
        }
    }
    out
}

fn columns(v: &Volume) -> Vec<Column> {
    (0..v.base.len())
        .map(|i| Column { p: v.base[i].into(), bottom: v.bottom[i], top: v.top[i] })
        .collect()
}

/// The part of a volume where `n . p <= d`: no prism, one or two.
fn cut_volume(v: &VolumeDef, n: DVec3, d: f64) -> Result<Vec<VolumeDef>> {
    let base = columns(&v.check()?);
    let mut pieces: Vec<Vec<Column>> = Vec::new();
    if n.y.abs() < 1e-6 {
        pieces.push(cut_base(&base, |c| d - n.x * c.p.x - n.z * c.p.y));
    } else {
        let h = |c: &Column| (d - n.x * c.p.x - n.z * c.p.y) / n.y;
        if n.y > 0.0 {
            // Below the plane: untouched where it passes over, else up to it.
            pieces.push(cut_base(&base, |c| h(c) - c.top));
            let under = cut_base(&base, |c| c.top - h(c));
            let mut part = cut_base(&under, |c| h(c) - c.bottom);
            part.iter_mut().for_each(|c| c.top = h(c).clamp(c.bottom, c.top));
            pieces.push(part);
        } else {
            pieces.push(cut_base(&base, |c| c.bottom - h(c)));
            let over = cut_base(&base, |c| h(c) - c.bottom);
            let mut part = cut_base(&over, |c| c.top - h(c));
            part.iter_mut().for_each(|c| c.bottom = h(c).clamp(c.bottom, c.top));
            pieces.push(part);
        }
    }
    let mut out = Vec::new();
    for p in pieces {
        let k = p.len();
        let area: f64 = (0..k).map(|i| p[i].p.perp_dot(p[(i + 1) % k].p)).sum::<f64>().abs();
        if k < 3 || area < EPS || p.iter().all(|c| c.top - c.bottom < EPS) {
            continue;
        }
        if k > MAX_BASE {
            bail!("a collision has at most {MAX_BASE} sides: cut it in two first");
        }
        let at = |c: &Column, y: f64| DVec3::new(c.p.x, y, c.p.y);
        let pts: Vec<DVec3> =
            p.iter().map(|c| at(c, c.bottom)).chain(p.iter().map(|c| at(c, c.top))).collect();
        let mut new = v.clone();
        set_volume_points(&mut new, &pts);
        new.check()?;
        // A flat piece made by the two halves of the test touching.
        out.push(new);
    }
    Ok(out)
}

/// Which sides of a cut are kept.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Keep {
    Front,
    Back,
    Both,
}

/// Cuts parts by the plane `n . p = d`. The front is the side `n` points away from. Returns
/// the parts that result.
pub fn cut(o: &mut Object, list: &[Part], n: DVec3, d: f64, keep: Keep) -> Result<Vec<Part>> {
    let sides: &[(DVec3, f64)] = match keep {
        Keep::Front => &[(n, d)],
        Keep::Back => &[(-n, -d)],
        Keep::Both => &[(n, d), (-n, -d)],
    };
    let mut new = o.clone();
    let (mut meshes, mut volumes) = (Vec::new(), Vec::new());
    for &p in list {
        for (k, &(n, d)) in sides.iter().enumerate() {
            match p {
                Part::Mesh(i) => {
                    let Some(mut m) = cut_mesh(&o.meshes[i], n, d) else { continue };
                    // The second half is another mesh.
                    if k > 0 && meshes.iter().any(|x: &MeshDef| x.name == m.name) {
                        let taken =
                            |n: &str| o.meshes.iter().chain(&meshes).any(|x: &MeshDef| x.name == n);
                        let base = base_name(&m.name).to_string();
                        let name = (2..).map(|k| format!("{base}_{k}")).find(|n| !taken(n));
                        m.name = name.unwrap_or_default();
                    }
                    meshes.push(m);
                }
                Part::Volume(i) => volumes.extend(cut_volume(&o.volumes[i], n, d)?),
            }
        }
    }
    if meshes.is_empty() && volumes.is_empty() {
        bail!("nothing would be left");
    }
    remove(&mut new, list);
    let (m, v) = (new.meshes.len(), new.volumes.len());
    new.meshes.extend(meshes);
    new.volumes.extend(volumes);
    *o = new;
    Ok((m..o.meshes.len()).map(Part::Mesh).chain((v..o.volumes.len()).map(Part::Volume)).collect())
}

// --- vertices and faces -----------------------------------------------------------------

/// Moves vertices. The faces they bend are cut in triangles; a volume that would not be a
/// prism any more is refused.
pub fn move_vertices(o: &mut Object, list: &[Vertex], d: DVec3) -> Result<()> {
    let mut new = o.clone();
    for (i, m) in new.meshes.iter_mut().enumerate() {
        let moved: Vec<usize> = list.iter().filter(|v| v.0 == Part::Mesh(i)).map(|v| v.1).collect();
        if moved.is_empty() {
            continue;
        }
        for k in moved {
            m.vertices[k] = arr(p3(m, k) + d);
        }
        *m = mesh(&m.name, &polys(m));
        if m.faces.is_empty() {
            bail!("the mesh would be flat");
        }
    }
    for (i, v) in new.volumes.iter_mut().enumerate() {
        let moved: Vec<usize> =
            list.iter().filter(|x| x.0 == Part::Volume(i)).map(|x| x.1).collect();
        if moved.is_empty() {
            continue;
        }
        let mut pts = volume_points(v);
        let n = pts.len() / 2;
        for k in moved {
            pts[k].y += d.y;
            // The two ends of a column stay one above the other.
            for c in [k % n, k % n + n] {
                (pts[c].x, pts[c].z) = {
                    let p = volume_points(v)[c];
                    (p.x + d.x, p.z + d.z)
                };
            }
        }
        set_volume_points(v, &pts);
        v.check().context(
            "a collision is an upright prism: its base must stay convex, its top and bottom flat",
        )?;
    }
    *o = new;
    Ok(())
}

/// Joins vertices of a mesh where the last one is.
pub fn weld(o: &mut Object, list: &[Vertex]) -> Result<()> {
    let Some(&(Part::Mesh(i), last)) = list.last() else { bail!("only meshes are welded") };
    let m = &mut o.meshes[i];
    let target = m.vertices[last];
    for (p, k) in list {
        if *p == Part::Mesh(i) {
            m.vertices[*k] = target;
        }
    }
    let new = mesh(&m.name, &polys(m));
    if new.faces.is_empty() {
        bail!("the mesh would be flat");
    }
    *m = new;
    Ok(())
}

/// Adds a face through vertices of a mesh, around their middle. It faces away from the mesh's
/// own middle.
pub fn create_face(o: &mut Object, list: &[Vertex], material: &str) -> Result<Face> {
    let Some(&(Part::Mesh(i), _)) = list.first() else { bail!("choose vertices of a mesh") };
    let m = &mut o.meshes[i];
    let mut v: Vec<usize> = list.iter().filter(|x| x.0 == Part::Mesh(i)).map(|x| x.1).collect();
    v.dedup();
    if v.len() < 3 {
        bail!("a face needs at least three vertices of the same mesh");
    }
    let pts: Vec<DVec3> = v.iter().map(|&k| p3(m, k)).collect();
    let c = pts.iter().sum::<DVec3>() / pts.len() as f64;
    let plane = (1..pts.len() - 1)
        .map(|k| (pts[k] - pts[0]).cross(pts[k + 1] - pts[0]))
        .max_by(|a, b| a.length().total_cmp(&b.length()))
        .unwrap_or_default()
        .normalize_or_zero();
    let x = (pts[0] - c).normalize_or_zero();
    let y = plane.cross(x);
    let angle = |k: &usize| {
        let d = p3(m, *k) - c;
        d.dot(y).atan2(d.dot(x))
    };
    v.sort_by(|a, b| angle(a).total_cmp(&angle(b)));
    let sorted: Vec<DVec3> = v.iter().map(|&k| p3(m, k)).collect();
    if !planar(&sorted) || !convex(&sorted) {
        bail!("these vertices do not make a flat convex face");
    }
    let middle =
        m.vertices.iter().map(|&p| DVec3::from(p)).sum::<DVec3>() / m.vertices.len().max(1) as f64;
    if normal(&sorted).dot(c - middle) < 0.0 {
        v.reverse();
    }
    m.faces.push(FaceDef { v, material: material.into(), uv: None, double_sided: false });
    Ok(Face::Mesh(i, m.faces.len() - 1))
}

/// Deletes faces of meshes, and the vertices nothing uses any more.
pub fn delete_faces(o: &mut Object, list: &[Face]) {
    for (i, m) in o.meshes.iter_mut().enumerate() {
        let mut k = 0;
        let before = m.faces.len();
        m.faces.retain(|_| {
            k += 1;
            !list.contains(&Face::Mesh(i, k - 1))
        });
        if m.faces.len() != before {
            *m = mesh(&m.name, &polys(m));
        }
    }
    o.meshes.retain(|m| !m.faces.is_empty());
}

pub fn flip_faces(o: &mut Object, list: &[Face]) {
    for f in list {
        if let Face::Mesh(i, k) = *f
            && let Some(f) = o.meshes.get_mut(i).and_then(|m| m.faces.get_mut(k))
        {
            f.v.reverse();
            if let Some(u) = &mut f.uv {
                u.reverse();
            }
        }
    }
}

pub fn set_double_sided(o: &mut Object, list: &[Face], on: bool) {
    for f in list {
        if let Face::Mesh(i, k) = *f
            && let Some(f) = o.meshes.get_mut(i).and_then(|m| m.faces.get_mut(k))
        {
            f.double_sided = on;
        }
    }
}

/// Pushes a face out, with sides between its old place and the new one. The face keeps its
/// number.
pub fn extrude(o: &mut Object, f: Face, by: f64) {
    let Face::Mesh(i, k) = f else { return };
    let Some(m) = o.meshes.get_mut(i).filter(|m| k < m.faces.len()) else { return };
    let old = m.faces[k].clone();
    let n = normal(&face_points(m, &old));
    let first = m.vertices.len();
    for &v in &old.v {
        let p = arr(p3(m, v) + n * by);
        m.vertices.push(p);
    }
    let count = old.v.len();
    for a in 0..count {
        let b = (a + 1) % count;
        m.faces.push(FaceDef {
            v: vec![old.v[a], old.v[b], first + b, first + a],
            uv: None,
            material: old.material.clone(),
            double_sided: old.double_sided,
        });
    }
    m.faces[k].v = (first..first + count).collect();
}

// --- collisions -------------------------------------------------------------------------

/// The meshes a collision is made for: the selected ones, else all of them.
fn shapes(o: &Object, list: &[Part]) -> Vec<Part> {
    let chosen: Vec<Part> = list.iter().copied().filter(|p| matches!(p, Part::Mesh(_))).collect();
    if chosen.is_empty() { (0..o.meshes.len()).map(Part::Mesh).collect() } else { chosen }
}

/// Adds a box of collision around each mesh, or around all of them.
pub fn collision_boxes(o: &mut Object, list: &[Part], each: bool) -> Vec<Part> {
    let list = shapes(o, list);
    let groups: Vec<Vec<Part>> =
        if each { list.into_iter().map(|p| vec![p]).collect() } else { vec![list] };
    let boxes: Vec<_> = groups.iter().filter_map(|g| bounds(o, g)).collect();
    let solid = |b: &(DVec3, DVec3)| (b.1 - b.0).min_element() > EPS;
    boxes.into_iter().filter(solid).map(|b| add_volume(o, Shape::Box, b, "collision", "")).collect()
}

/// The convex hull of points, counter-clockwise.
pub fn hull(mut pts: Vec<DVec2>) -> Vec<DVec2> {
    pts.sort_by(|a, b| a.x.total_cmp(&b.x).then(a.y.total_cmp(&b.y)));
    pts.dedup_by(|a, b| a.distance(*b) < EPS);
    if pts.len() < 3 {
        return pts;
    }
    let half = |it: &mut dyn Iterator<Item = DVec2>| {
        let mut h: Vec<DVec2> = Vec::new();
        for p in it {
            while h.len() >= 2 {
                let (a, b) = (h[h.len() - 2], h[h.len() - 1]);
                if (b - a).perp_dot(p - a) > EPS * EPS {
                    break;
                }
                h.pop();
            }
            h.push(p);
        }
        h.pop();
        h
    };
    let mut out = half(&mut pts.iter().copied());
    out.extend(half(&mut pts.iter().rev().copied()));
    out
}

/// The outline of points: their hull, with at most the 8 corners a prism can have.
pub fn outline(pts: Vec<DVec2>) -> Vec<DVec2> {
    let mut base = hull(pts);
    while base.len() > MAX_BASE {
        // The corner that takes the least away.
        let n = base.len();
        let area = |i: usize| {
            let (p, q, r) = (base[(i + n - 1) % n], base[i], base[(i + 1) % n]);
            (q - p).perp_dot(r - p).abs()
        };
        let i = (0..n).min_by(|&i, &j| area(i).total_cmp(&area(j))).unwrap_or(0);
        base.remove(i);
    }
    base
}

/// Adds the collision of a mesh: the mesh itself when it is an upright prism, whose top and
/// bottom may slope, else its outline.
pub fn collision_of(o: &mut Object, i: usize) {
    let pts = points(o, Part::Mesh(i));
    let base = hull(pts.iter().map(|p| DVec2::new(p.x, p.z)).collect());
    let column = |b: &DVec2| {
        let on = pts.iter().filter(|p| DVec2::new(p.x, p.z).distance(*b) < 1e-3).map(|p| p.y);
        (on.clone().fold(f64::MAX, f64::min), on.fold(f64::MIN, f64::max))
    };
    let ends: Vec<(f64, f64)> = base.iter().map(column).collect();
    let low = |y: &f64| ends.iter().any(|e| e.0 <= y + EPS);
    let high = |y: &f64| ends.iter().any(|e| e.1 >= y - EPS);
    let whole = pts.iter().all(|p| low(&p.y) && high(&p.y));
    if (3..=MAX_BASE).contains(&base.len()) && whole {
        let at = |k: usize, y: f64| DVec3::new(base[k].x, y, base[k].y);
        let bottom = ends.iter().enumerate().map(|(k, e)| at(k, e.0));
        let top = ends.iter().enumerate().map(|(k, e)| at(k, e.1));
        let mut v = volume("collision", "");
        set_volume_points(&mut v, &bottom.chain(top).collect::<Vec<_>>());
        if v.check().is_ok() {
            o.volumes.push(v);
            return;
        }
    }
    // A flat mesh has none.
    let _ = collision_hull(o, &[Part::Mesh(i)]);
}

/// Adds a collision that follows the outline of the meshes seen from above, with at most 8
/// sides.
pub fn collision_hull(o: &mut Object, list: &[Part]) -> Result<Part> {
    let list = shapes(o, list);
    let (a, b) = bounds(o, &list).context("there is no mesh")?;
    let all = list.iter().flat_map(|&p| points(o, p));
    let base = outline(all.map(|p| DVec2::new(p.x, p.z)).collect());
    let at = |y: f64| base.iter().map(move |p| DVec3::new(p.x, y, p.y));
    let mut v = volume("collision", "");
    set_volume_points(&mut v, &at(a.y).chain(at(b.y)).collect::<Vec<_>>());
    v.check()?;
    o.volumes.push(v);
    Ok(Part::Volume(o.volumes.len() - 1))
}

/// Renames a mesh and the part of the character that uses it.
pub fn rename_mesh(o: &mut Object, i: usize, name: &str) {
    let old = std::mem::replace(&mut o.meshes[i].name, name.into());
    for p in o.character.iter_mut().flat_map(|c| &mut c.parts) {
        if p.mesh == old {
            p.mesh = name.into();
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const A: DVec3 = DVec3::new(-1.0, 0.0, -2.0);
    const B: DVec3 = DVec3::new(1.0, 3.0, 2.0);

    fn empty() -> Object {
        serde_json::from_value(json!({ "format": "tinyengine.object", "version": 1 })).unwrap()
    }

    /// Every face is flat and convex, and the mesh is closed and faces outside.
    fn sound(m: &MeshDef) {
        let mut edges = std::collections::BTreeMap::new();
        for f in &m.faces {
            let p = face_points(m, f);
            assert!(planar(&p) && convex(&p), "{f:?}");
            for k in 0..f.v.len() {
                *edges.entry((f.v[k], f.v[(k + 1) % f.v.len()])).or_insert(0) += 1;
            }
        }
        for (a, b) in edges.keys() {
            assert!(edges.contains_key(&(*b, *a)), "open along {a} {b} in {}", m.name);
        }
        assert!(volume_of(m) > 0.0, "inside out");
    }

    fn volume_of(m: &MeshDef) -> f64 {
        polys(m)
            .iter()
            .flat_map(|p| {
                let q = p.points();
                (1..q.len() - 1).map(move |k| q[0].dot(q[k].cross(q[k + 1])) / 6.0)
            })
            .sum()
    }

    /// The volume of a prism, by the mean height over the triangles of its base.
    fn prism(v: &VolumeDef) -> f64 {
        let c = columns(&v.check().unwrap());
        (1..c.len() - 1)
            .map(|k| {
                let t = [c[0], c[k], c[k + 1]];
                let area = (t[1].p - t[0].p).perp_dot(t[2].p - t[0].p).abs() * 0.5;
                area * t.iter().map(|c| c.top - c.bottom).sum::<f64>() / 3.0
            })
            .sum()
    }

    fn close(a: f64, b: f64) {
        assert!((a - b).abs() < 1e-2, "{a} != {b}");
    }

    #[test]
    fn blocks_are_closed_and_fill_their_box() {
        for (shape, part) in [(Shape::Box, 1.0), (Shape::Wedge, 0.5), (Shape::Cylinder, 0.82843)] {
            let mut o = empty();
            let p = add_mesh(&mut o, shape, B, A, "wall");
            sound(&o.meshes[0]);
            close(volume_of(&o.meshes[0]), 24.0 * part);
            let (lo, hi) = bounds(&o, &[p]).unwrap();
            assert!(lo.distance(A) < 0.1 && hi.distance(B) < 0.1, "{shape:?} {lo} {hi}");
            let v = add_volume(&mut o, shape, (A, B), "collision", "");
            close(prism(&o.volumes[0]), 24.0 * part);
            assert_eq!(v, Part::Volume(0));
        }
    }

    #[test]
    fn cutting_a_mesh_makes_two_closed_halves() {
        for n in [DVec3::X, DVec3::Y, DVec3::new(1.0, 1.0, 0.3), DVec3::new(-0.2, 1.0, -0.7)] {
            let n = n.normalize();
            let d = n.dot(DVec3::new(0.2, 1.4, 0.1));
            let mut o = empty();
            let p = add_mesh(&mut o, Shape::Box, A, B, "wall");
            let new = cut(&mut o, &[p], n, d, Keep::Both).unwrap();
            assert_eq!(new.len(), 2);
            o.meshes.iter().for_each(sound);
            close(o.meshes.iter().map(volume_of).sum(), 24.0);
            assert_ne!(o.meshes[0].name, o.meshes[1].name);
        }
        let mut o = empty();
        let p = add_mesh(&mut o, Shape::Box, A, B, "wall");
        assert!(cut(&mut o, &[p], DVec3::X, -5.0, Keep::Front).is_err(), "nothing left");
        assert_eq!(o.meshes.len(), 1);
        cut(&mut o, &[p], DVec3::X, 5.0, Keep::Front).unwrap();
        close(volume_of(&o.meshes[0]), 24.0);
    }

    /// Any cut of a collision gives prisms that fill exactly what is left.
    #[test]
    fn cutting_a_collision_gives_valid_prisms() {
        for n in [
            DVec3::X,
            DVec3::Y,
            DVec3::NEG_Y,
            DVec3::new(1.0, 1.0, 0.0),
            DVec3::new(0.3, 1.0, 0.8),
            DVec3::new(2.0, -1.0, 0.5),
            DVec3::new(1.0, 0.0, 1.0),
        ] {
            let n = n.normalize();
            for c in [0.3, 1.2, 2.6] {
                let d = n.dot(DVec3::new(0.1, c, -0.4));
                let mut o = empty();
                let v = add_volume(&mut o, Shape::Box, (A, B), "collision", "");
                let m = add_mesh(&mut o, Shape::Box, A, B, "wall");
                cut(&mut o, &[v, m], n, d, Keep::Front).unwrap();
                let sum: f64 = o.volumes.iter().map(prism).sum();
                close(sum, volume_of(&o.meshes[0]));
                assert!(o.volumes.len() <= 2, "{}", o.volumes.len());
                o.volumes.iter().for_each(|v| drop(v.check().unwrap()));
            }
        }
    }

    #[test]
    fn moved_vertices_keep_flat_faces() {
        let mut o = empty();
        add_mesh(&mut o, Shape::Box, A, B, "wall");
        let top = |o: &Object| {
            let v = &o.meshes[0].vertices;
            (0..v.len()).filter(|&i| v[i][1] > 2.0).map(|i| (Part::Mesh(0), i)).collect::<Vec<_>>()
        };
        let all = top(&o);
        move_vertices(&mut o, &all, DVec3::Y).unwrap();
        assert_eq!(o.meshes[0].faces.len(), 6, "still a box");
        let one = top(&o)[0];
        move_vertices(&mut o, &[one], DVec3::new(0.5, 1.0, 0.0)).unwrap();
        assert!(o.meshes[0].faces.len() > 6, "bent faces are cut in triangles");
        sound(&o.meshes[0]);
        let list = top(&o);
        assert!(weld(&mut o, &list).is_ok());
        sound(&o.meshes[0]);
        assert_eq!(top(&o).len(), 1, "a pyramid");
    }

    #[test]
    fn a_collision_stays_a_prism_or_the_move_is_refused() {
        let mut o = empty();
        add_volume(&mut o, Shape::Box, (A, B), "collision", "");
        // Two top points of the same side: a slanted roof.
        let tops: Vec<Vertex> = points(&o, Part::Volume(0))
            .iter()
            .enumerate()
            .filter(|(_, p)| p.y > 2.0 && p.x > 0.0)
            .map(|(i, _)| (Part::Volume(0), i))
            .collect();
        move_vertices(&mut o, &tops, DVec3::Y * -1.0).unwrap();
        close(prism(&o.volumes[0]), 20.0);
        let before = format!("{:?}", o.volumes);
        assert!(move_vertices(&mut o, &tops[..1], DVec3::Y).is_err(), "not flat");
        assert_eq!(format!("{:?}", o.volumes), before);
        // Sideways, the two ends of a column go together. (Along Z: the roof stays flat.)
        let z = points(&o, Part::Volume(0))[tops[0].1].z;
        let at =
            |o: &Object, z: f64| points(o, Part::Volume(0)).iter().filter(|p| p.z == z).count();
        move_vertices(&mut o, &tops[..1], DVec3::Z * z).unwrap();
        assert_eq!(at(&o, 2.0 * z), 2);
        // Both ends selected move once.
        let n = points(&o, Part::Volume(0)).len() / 2;
        let k = tops[0].1 % n;
        let column = [(Part::Volume(0), k), (Part::Volume(0), k + n)];
        move_vertices(&mut o, &column, DVec3::Z * z).unwrap();
        assert_eq!(at(&o, 3.0 * z), 2);
    }

    #[test]
    fn faces_are_extruded_flipped_deleted_and_made_again() {
        let mut o = empty();
        add_mesh(&mut o, Shape::Box, A, B, "wall");
        let up = |o: &Object| {
            let m = &o.meshes[0];
            let f = m.faces.iter().position(|f| normal(&face_points(m, f)).y > 0.9);
            Face::Mesh(0, f.unwrap())
        };
        let f = up(&o);
        extrude(&mut o, f, 1.0);
        close(volume_of(&o.meshes[0]), 32.0);
        assert_eq!(up(&o), f);
        let Face::Mesh(_, k) = f else { panic!() };
        let v: Vec<Vertex> = o.meshes[0].faces[k].v.iter().map(|&i| (Part::Mesh(0), i)).collect();
        let pts: Vec<_> = v.iter().map(|v| o.meshes[0].vertices[v.1]).collect();
        delete_faces(&mut o, &[f]);
        let v: Vec<Vertex> = pts
            .iter()
            .map(|p| (Part::Mesh(0), o.meshes[0].vertices.iter().position(|x| x == p).unwrap()))
            .collect();
        let new = create_face(&mut o, &v, "roof").unwrap();
        sound(&o.meshes[0]);
        assert_eq!(material(&o, new).as_deref(), Some("roof"));
        flip_faces(&mut o, &[new]);
        assert!(normal(&face_points(&o.meshes[0], o.meshes[0].faces.last().unwrap())).y < 0.0);
        assert!(create_face(&mut o, &v[..2], "roof").is_err());
    }

    #[test]
    fn parts_are_resized_turned_mirrored_and_copied() {
        let mut o = empty();
        let p = add_mesh(&mut o, Shape::Wedge, A, B, "wall");
        let v = add_volume(&mut o, Shape::Wedge, (A, B), "solid", "wall");
        let both = [p, v];
        resize(&mut o, &both, (A, B), (A, B + DVec3::new(2.0, 0.0, 0.0)));
        assert_eq!(bounds(&o, &both).unwrap().1.x, 3.0);
        sound(&o.meshes[0]);
        mirror(&mut o, &both, 2);
        sound(&o.meshes[0]);
        o.volumes[0].check().unwrap();
        close(prism(&o.volumes[0]), volume_of(&o.meshes[0]));
        rotate(&mut o, &both, 1, DVec3::ZERO, 90.0);
        sound(&o.meshes[0]);
        o.volumes[0].check().unwrap();
        let before = points(&o, v);
        rotate(&mut o, &both, 0, DVec3::ZERO, 90.0);
        assert_eq!(points(&o, v), before, "a collision stays upright");
        let new = duplicate(&mut o, &both, DVec3::X * 10.0);
        assert_eq!((o.meshes.len(), o.volumes.len()), (2, 2));
        assert_eq!(o.meshes[1].name, "block_2");
        let clip = copy(&o, &new);
        assert_eq!(paste(&mut o, &clip, DVec3::ZERO).len(), 2);
        assert_eq!(o.meshes[2].name, "block_3");
        remove(&mut o, &both);
        assert_eq!((o.meshes.len(), o.volumes.len()), (2, 2));
    }

    #[test]
    fn textures_are_projected_upright_and_fitted() {
        let mut o = empty();
        add_mesh(&mut o, Shape::Box, A, B, "wall");
        complete(&mut o, |m| m == "wall");
        let m = &o.meshes[0];
        for f in &m.faces {
            let uv = f.uv.as_ref().unwrap();
            let pts = face_points(m, f);
            // Seen from outside, the image is not mirrored: same turn as the points, with v
            // growing downward.
            let turn: f64 = (0..uv.len())
                .map(|k| DVec2::from(uv[k]).perp_dot(uv[(k + 1) % uv.len()].into()))
                .sum();
            assert!(turn < 0.0, "{:?}", normal(&pts));
            if normal(&pts).y.abs() < 0.5 {
                let high = (0..4).max_by(|&a, &b| pts[a].y.total_cmp(&pts[b].y)).unwrap();
                let low = (0..4).min_by(|&a, &b| pts[a].y.total_cmp(&pts[b].y)).unwrap();
                close(uv[low][1] - uv[high][1], 1.5);
            }
        }
        fit(&mut o, Face::Mesh(0, 3));
        let uv = o.meshes[0].faces[3].uv.clone().unwrap();
        assert!(uv.iter().flatten().all(|&v| v == 0.0 || v == 1.0), "{uv:?}");
        let m = Mapping { scale: [1.0, 1.0], shift: [0.25, 0.0], angle: 0.0 };
        set_mapping(&mut o, Face::Mesh(0, 3), &m);
        assert_ne!(o.meshes[0].faces[3].uv, Some(uv));
    }

    #[test]
    fn collisions_are_made_from_the_meshes() {
        let mut o = empty();
        add_mesh(&mut o, Shape::Box, A, B, "wall");
        add_mesh(&mut o, Shape::Cylinder, A + DVec3::X * 6.0, B + DVec3::X * 6.0, "wall");
        assert_eq!(collision_boxes(&mut o, &[], true).len(), 2);
        assert_eq!(collision_boxes(&mut o, &[Part::Mesh(0)], true).len(), 1);
        close(prism(&o.volumes[2]), 24.0);
        assert_eq!(collision_boxes(&mut o, &[], false).len(), 1);
        close(prism(&o.volumes[3]), 8.0 * 4.0 * 3.0);
        let h = collision_hull(&mut o, &[Part::Mesh(1)]).unwrap();
        let Part::Volume(h) = h else { panic!() };
        close(prism(&o.volumes[h]), volume_of(&o.meshes[1]));
        assert!(o.volumes.iter().all(|v| v.role == "collision" && v.material.is_none()));
        collision_hull(&mut o, &[]).unwrap();
        set_role(&mut o.volumes[0], "solid", "wall");
        set_material(&mut o, Face::Volume(0, 0), "roof");
        assert_eq!(material(&o, Face::Volume(0, 0)).as_deref(), Some("roof"));
        assert_eq!(material(&o, Face::Volume(0, 1)).as_deref(), Some("wall"));
        set_role(&mut o.volumes[0], "zone", "");
        o.volumes[0].check().unwrap();
    }

    #[test]
    fn what_is_modelled_compiles() {
        let (_t, dir) = crate::doc::tests::assets();
        let path = dir.join("objects/block_low.object.json");
        let mut o = Object::read(&path).unwrap();
        o.meshes.clear();
        let p = add_mesh(&mut o, Shape::Box, A, B, "road");
        let q = add_mesh(&mut o, Shape::Cylinder, A, B, "grass");
        cut(&mut o, &[p, q], DVec3::new(0.6, 0.8, 0.0), 1.0, Keep::Front).unwrap();
        collision_boxes(&mut o, &[], true);
        complete(&mut o, |m| m == "road");
        tinyengine_formats::write::save(&path, &o).unwrap();
        tinyengine_compiler::compile::compile_project(&dir, "project.json").unwrap();
    }
}
