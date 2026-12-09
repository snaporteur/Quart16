//! The triangles and edges of objects and of the terrain, as the compiler makes them.

use std::collections::BTreeSet;

use glam::{Vec2, Vec3};
use quart16_formats::CHUNK_CELLS;
use quart16_formats::object::Object;
use quart16_formats::terrain::{CELL_M, SCENE_FLAG_NO_DRAW, STEP_M, TerrainGrids};
use quart16_formats::volume::Role;

use crate::doc::terrain::steep;

/// A triangle, counter-clockwise seen from outside.
#[derive(Debug, Clone, Copy)]
pub struct Tri {
    pub p: [Vec3; 3],
    /// In texture repeats.
    pub uv: [Vec2; 3],
    /// Index into the list of materials next to it.
    pub material: usize,
}

impl Tri {
    pub fn normal(&self) -> Vec3 {
        (self.p[1] - self.p[0]).cross(self.p[2] - self.p[0]).normalize_or_zero()
    }
}

/// An object ready to be drawn and picked, around its origin.
#[derive(Debug, Clone, Default)]
pub struct Model {
    pub tris: Vec<Tri>,
    pub materials: Vec<String>,
    pub edges: Vec<[Vec3; 2]>,
    /// The edges of the volumes that are not drawn: collisions, zones, occluders.
    pub hidden: Vec<([Vec3; 2], Role)>,
    pub min: Vec3,
    pub max: Vec3,
    /// It has blocking volumes or zones: it cannot be tilted.
    pub upright: bool,
}

fn v3(p: [f64; 3]) -> Vec3 {
    Vec3::from(p.map(|v| v as f32))
}

fn v2(p: [f64; 2]) -> Vec2 {
    Vec2::from(p.map(|v| v as f32))
}

fn index(list: &mut Vec<String>, name: &str) -> usize {
    list.iter().position(|m| m == name).unwrap_or_else(|| {
        list.push(name.to_string());
        list.len() - 1
    })
}

/// The edges of an upright prism, `base` on X/Z.
pub fn prism_edges(base: &[Vec2], bottom: &[f32], top: &[f32]) -> Vec<[Vec3; 2]> {
    let n = base.len();
    let at = |i: usize, h: &[f32]| Vec3::new(base[i].x, h[i], base[i].y);
    (0..n)
        .flat_map(|i| {
            let j = (i + 1) % n;
            [[at(i, bottom), at(j, bottom)], [at(i, top), at(j, top)], [at(i, bottom), at(i, top)]]
        })
        .collect()
}

impl Model {
    pub fn new(o: &Object) -> Self {
        let mut m = Self::default();
        for mesh in &o.meshes {
            let mut seen = BTreeSet::new();
            for f in mesh.faces.iter().filter(|f| f.v.iter().all(|&i| i < mesh.vertices.len())) {
                let p = |k: usize| v3(mesh.vertices[f.v[k]]);
                let uv =
                    |k: usize| f.uv.as_ref().and_then(|u| u.get(k)).map_or(Vec2::ZERO, |&u| v2(u));
                let material = index(&mut m.materials, &f.material);
                for i in 1..f.v.len().saturating_sub(1) {
                    let t = [0, i, i + 1];
                    m.tris.push(Tri { p: t.map(p), uv: t.map(uv), material });
                    if f.double_sided {
                        let t = [0, i + 1, i];
                        m.tris.push(Tri { p: t.map(p), uv: t.map(uv), material });
                    }
                }
                for k in 0..f.v.len() {
                    let (a, b) = (f.v[k], f.v[(k + 1) % f.v.len()]);
                    if seen.insert((a.min(b), a.max(b))) {
                        m.edges.push([v3(mesh.vertices[a]), v3(mesh.vertices[b])]);
                    }
                }
            }
        }
        for v in o.volumes.iter().filter_map(|v| v.check().ok()) {
            for t in v.triangles() {
                let material = index(&mut m.materials, t.material);
                m.tris.push(Tri { p: t.p.map(v3), uv: t.uv.map(v2), material });
            }
            let base: Vec<Vec2> = v.base.iter().map(|&b| v2(b)).collect();
            let h = |h: &[f64]| h.iter().map(|&y| y as f32).collect::<Vec<_>>();
            let edges = prism_edges(&base, &h(&v.bottom), &h(&v.top));
            match v.role.drawn() {
                true => m.edges.extend(edges),
                false => m.hidden.extend(edges.into_iter().map(|e| (e, v.role))),
            }
            m.upright |= v.role.blocks() || v.role == Role::Zone;
        }
        let all = || m.edges.iter().chain(m.hidden.iter().map(|h| &h.0)).flatten().copied();
        m.min = all().reduce(Vec3::min).unwrap_or_default();
        m.max = all().reduce(Vec3::max).unwrap_or_default();
        m
    }
}

/// The terrain, ready to be drawn and picked. The material of a triangle is an index of the
/// scene's `terrain.materials`.
#[derive(Debug, Clone, Default)]
pub struct Ground {
    pub tris: Vec<Tri>,
    /// The border of the map, and where the material or the height changes.
    pub edges: Vec<[Vec3; 2]>,
    /// The outlines of the cells that are too steep to walk up.
    pub steep: Vec<[Vec3; 2]>,
    /// The box around its triangles and lines: what the views cull and the mouse tests first.
    pub min: Vec3,
    pub max: Vec3,
}

/// The number of chunks of a map, along X and Z.
pub fn chunks([w, h]: [usize; 2]) -> [usize; 2] {
    [w / CHUNK_CELLS, h / CHUNK_CELLS]
}

/// The terrain of a chunk is the same in two versions of the grids of a map.
pub fn same_chunk(a: &TerrainGrids, b: &TerrainGrids, size: [usize; 2], chunk: usize) -> bool {
    let [w, h] = size;
    let [cw, _] = chunks(size);
    let (x, z) = (chunk % cw * CHUNK_CELLS, chunk / cw * CHUNK_CELLS);
    // One more column and row: the walls depend on the next chunks.
    let x1 = (x + CHUNK_CELLS + 1).min(w);
    (z..(z + CHUNK_CELLS + 1).min(h)).all(|z| {
        let r = z * w + x..z * w + x1;
        a.ground[r.clone()] == b.ground[r.clone()]
            && a.corners[r.clone()] == b.corners[r.clone()]
            && a.flags[r.clone()] == b.flags[r]
    })
}

impl Ground {
    /// The corners of a cell, `nw ne sw se`, in the world whose `(0, 0)` is at `origin`
    /// metres from the grids' corner (`map::origin`).
    pub fn cell(corners: [u8; 4], x: usize, z: usize, origin: Vec2) -> [Vec3; 4] {
        std::array::from_fn(|k| {
            let (u, v) = ((x + k % 2) as f32, (z + k / 2) as f32);
            let side = CELL_M as f32;
            let y = f32::from(corners[k]) * STEP_M as f32;
            Vec3::new(u * side - origin.x, y, v * side - origin.y)
        })
    }

    /// The terrain of a chunk, in the world whose `(0, 0)` is at `origin` (see [`Self::cell`]).
    pub fn new(g: &TerrainGrids, size: [usize; 2], chunk: usize, origin: Vec2) -> Self {
        let [cw, _] = chunks(size);
        let (x, z) = (chunk % cw * CHUNK_CELLS, chunk / cw * CHUNK_CELLS);
        let mut out = Self::region(g, size, [x, z], [x + CHUNK_CELLS, z + CHUNK_CELLS]);
        if origin != Vec2::ZERO {
            let d = Vec3::new(origin.x, 0.0, origin.y);
            out.tris.iter_mut().for_each(|t| t.p = t.p.map(|p| p - d));
            for e in out.edges.iter_mut().chain(out.steep.iter_mut()) {
                *e = e.map(|p| p - d);
            }
        }
        let points = out.tris.iter().flat_map(|t| t.p).chain(out.edges.iter().flatten().copied());
        (out.min, out.max) = points.fold((Vec3::MAX, Vec3::MIN), |(a, b), p| (a.min(p), b.max(p)));
        out
    }

    fn region(g: &TerrainGrids, [w, h]: [usize; 2], from: [usize; 2], to: [usize; 2]) -> Self {
        let mut out = Self::default();
        let (side, step) = (CELL_M as f32, STEP_M as f32);
        let cells = (from[1]..to[1]).flat_map(|z| (from[0]..to[0]).map(move |x| z * w + x));
        for i in cells {
            let (cx, cz) = (i % w, i / w);
            let (x, z) = (cx as f32 * side, cz as f32 * side);
            let c = g.corners[i].map(|c| f32::from(c) * step);
            let [nw, ne, sw, se] = [
                Vec3::new(x, c[0], z),
                Vec3::new(x + side, c[1], z),
                Vec3::new(x, c[2], z + side),
                Vec3::new(x + side, c[3], z + side),
            ];
            if steep(g.corners[i]) {
                out.steep.extend([[nw, ne], [ne, se], [se, sw], [sw, nw], [nw, se]]);
            }
            let material = usize::from(g.ground[i]);
            if g.flags[i] & SCENE_FLAG_NO_DRAW == 0 {
                for p in [[nw, se, ne], [nw, sw, se]] {
                    let uv = p.map(|p| Vec2::new(p.x, p.z) / side);
                    out.tris.push(Tri { p, uv, material });
                }
            }
            // The wall towards the east and the south neighbours.
            let mut wall = |a: [Vec3; 2], other: Option<(usize, [usize; 2])>| {
                let Some((j, k)) = other else {
                    out.edges.push(a);
                    return;
                };
                let at = |p: Vec3, k: usize| Vec3::new(p.x, f32::from(g.corners[j][k]) * step, p.z);
                let b = [at(a[0], k[0]), at(a[1], k[1])];
                if a != b {
                    // The higher cell gives the wall its material.
                    let high = a[0].y + a[1].y > b[0].y + b[1].y;
                    let material = usize::from(g.ground[if high { i } else { j }]);
                    let uv = |p: Vec3| Vec2::new(p.x + p.z, -p.y) / side;
                    for p in [[a[0], a[1], b[1]], [a[0], b[1], b[0]]] {
                        for p in [p, [p[0], p[2], p[1]]] {
                            out.tris.push(Tri { p, uv: p.map(uv), material });
                        }
                    }
                    out.edges.extend([a, b]);
                } else if g.ground[i] != g.ground[j] {
                    out.edges.push(a);
                }
            };
            let east = (cx + 1 < w).then(|| (i + 1, [0, 2]));
            let south = (cz + 1 < h).then(|| (i + w, [0, 1]));
            wall([ne, se], east);
            wall([sw, se], south);
            if cx == 0 {
                out.edges.push([nw, sw]);
            }
            if cz == 0 {
                out.edges.push([nw, ne]);
            }
        }
        out
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::doc::Kind;
    use crate::doc::content::Content;
    use crate::doc::tests::assets;

    fn object(name: &str) -> Object {
        let (_t, dir) = assets();
        let path = dir.join(format!("objects/{name}.object.json"));
        match Content::load(Kind::Object, &path).unwrap() {
            Content::Object(o) => o,
            _ => panic!(),
        }
    }

    /// The same triangles as the compiler's, for every object.
    #[test]
    fn objects_have_the_triangles_the_compiler_makes() {
        let (_t, dir) = assets();
        let c = quart16_compiler::compile::compile_with(&dir, &crate::doc::tests::small()).unwrap();
        for p in &c.game.prefabs {
            let m = Model::new(&object(&p.name));
            let mesh = &c.game.meshes[usize::from(p.mesh_full)];
            assert_eq!(m.tris.len(), mesh.faces.len(), "{}", p.name);
            for (t, f) in m.tris.iter().zip(&mesh.faces) {
                let n = Vec3::from(f.n.map(|n| f32::from(n) / 127.0));
                assert!(t.normal().dot(n) > 0.98, "{}: {} {n}", p.name, t.normal());
            }
        }
    }

    #[test]
    fn a_model_knows_its_bounds_and_whether_it_stays_upright() {
        let low = Model::new(&object("block_low"));
        assert_eq!((low.min, low.max), (Vec3::new(-6.0, 0.0, -6.0), Vec3::new(6.0, 8.0, 6.0)));
        assert!(low.upright && !Model::new(&object("car")).upright);
        assert!(!Model::new(&object("door")).hidden.is_empty(), "its zone");
    }

    #[test]
    fn the_ground_of_a_centred_scene_is_drawn_around_its_origin() {
        let size = [16, 16];
        let g = TerrainGrids {
            ground: vec![0; 256],
            corners: vec![[4; 4]; 256],
            flags: vec![0; 256],
            walk: vec![0; 256],
        };
        let at = |origin| {
            let m = Ground::new(&g, size, 0, origin);
            m.tris.iter().flat_map(|t| t.p).fold(Vec3::MAX, Vec3::min)
        };
        assert_eq!(at(Vec2::ZERO), Vec3::new(0.0, 1.0, 0.0));
        assert_eq!(at(Vec2::new(16.0, 16.0)), Vec3::new(-16.0, 1.0, -16.0));
        let corner = Ground::cell([0; 4], 0, 0, Vec2::new(16.0, 16.0))[0];
        assert_eq!(corner, Vec3::new(-16.0, 0.0, -16.0));
    }

    #[test]
    fn the_ground_faces_up_and_has_walls_where_heights_differ() {
        let g = TerrainGrids {
            ground: vec![0, 1],
            corners: vec![[4; 4], [8; 4]],
            flags: vec![0, 0],
            walk: vec![0; 2],
        };
        let m = Ground::region(&g, [2, 1], [0, 0], [2, 1]);
        let up = m.tris.iter().filter(|t| t.normal().y > 0.99).count();
        assert_eq!((up, m.tris.len()), (4, 8), "two cells, a wall seen from both sides");
        assert!(m.tris.iter().filter(|t| t.normal().y < 0.5).all(|t| t.material == 1));
        let flat = TerrainGrids { corners: vec![[4; 4]; 2], flags: vec![1, 0], ..g };
        assert_eq!(Ground::region(&flat, [2, 1], [0, 0], [2, 1]).tris.len(), 2);
    }
}
