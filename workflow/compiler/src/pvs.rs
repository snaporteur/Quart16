//! Per-chunk potentially visible sets (`e_chunk.pvs`).
//!
//! A chunk A is cut into `PVS_REGIONS_SIDE`² eye regions of `PVS_REGION_CELLS`² cells (8 m
//! squares). For each region and each eye level L (a camera from the ground up to
//! `PVS_EYE_HEIGHTS_M[L]`), the PVS has a 9-bit mask of the chunks B of the active window
//! around A (the `ACTIVE_CHUNKS_SIDE`² square the engine holds while the camera is in A) that
//! may show at least one pixel to a camera in that region, looking anywhere: bit
//! `(dz + 1) * 3 + (dx + 1)` for B = A + (dx, dz). A itself is always set. The engine draws
//! only the active chunks of the mask of the camera's region, at the lowest level that covers
//! the camera height.
//!
//! # Model
//!
//! * **Occluders** are the SOLID cells of the map: opaque columns from the ground up to their
//!   top. This assumes the meshes that draw them fill their footprint (true for the sample
//!   buildings) and that the camera is never inside one below its top (game.c keeps it out).
//!   Nothing else occludes: not instances, not raised floors, not the map border.
//! * **Targets** of B are everything B draws, each summarised by a cell and a height: B's
//!   cells at their top; B's west column and north row also at the top of the neighbour cell
//!   across the chunk edge (the renderer draws the side faces on those edges with the chunk);
//!   and the cells overlapped by the world bounding box of each of B's instances, at the top of
//!   that box.
//! * **Eyes** are the cells of the eye region at the level's height, except the SOLID cells
//!   whose top is at or above it (a camera cannot be anywhere in them).
//!
//! # Conservative region test
//!
//! For an eye region Re (a rectangle of cells, eye height He) and a target region Rt (target
//! height Ht, the highest target inside it), every segment from a point of Re (at most He
//! high) to a target point of Rt (at most Ht high) passes, at parameter λ, through the
//! horizontal square S(λ) = (1 − λ)·Re + λ·Rt (a Minkowski combination of the two
//! rectangles) at a height of at most h(λ) = (1 − λ)·He + λ·Ht. If for some λ every cell
//! touching S(λ) is an occluder whose top is above h(λ), and none of them is in Rt, then
//! every such segment enters an opaque column: nothing of Rt can be seen from Re. λ is
//! sampled every [`MARCH_STEP_M`] of the path; missing a blocking λ only makes the PVS larger,
//! so the sampling never culls something visible. Lower eyes and lower targets only lower the
//! segments, so testing the maximum heights covers them.
//!
//! A target region is also invisible when it is too far: the far plane is a depth, an
//! on-screen point is at most 11/9 of its depth away, so nothing farther than
//! `DRAW_DISTANCE_M` × `FRUSTUM_CORNER_RATIO` (31.8 m) from the eye is drawn in another colour
//! than the sky... except that the renderer does not clip triangles at the far plane: a
//! primitive with one point in reach is drawn whole, with one fog level. So each target cell
//! has a reach rectangle, the extent of the primitives that cover it: its instances' boxes,
//! or for the grid the cell grown by `SIDE_PIECE_CELLS` (grid tops are fogged per row, exactly,
//! but a side piece is up to 2 cells long). A region is too far when the union of its reach
//! rectangles is farther than 31.8 m from the eye region.
//!
//! B is visible from a region unless every (eye cell, target cell) pair is blocked. The search is
//! hierarchical: a pair of regions that is blocked as a whole is done; otherwise the larger
//! region is split in two, down to single cells, where an unblocked pair makes B visible. A
//! coarse probe of single-cell pairs runs first, since most visible pairs are found at once.

use crate::ir::{
    ACTIVE_CHUNKS_SIDE, CELL_SIZE_M, CELL_SOLID, CHUNK_CELLS, DRAW_DISTANCE_M,
    FRUSTUM_CORNER_RATIO, HEIGHT_STEP_M, IrMap, PVS_EYE_HEIGHTS_M, PVS_MASKS, PVS_REGION_CELLS,
    PVS_REGIONS_SIDE, rotate_y,
};

/// Sampling step of λ along the path between the region centres, in metres.
pub const MARCH_STEP_M: f64 = 0.5;
/// Longest north or south grid side piece the renderer draws with one fog level, in cells
/// (`R_SIDE_PIECE` of e_rendering.c).
const SIDE_PIECE_CELLS: i32 = 2;
/// Spacing of the single-cell probe, in cells.
const PROBE_STEP: i32 = 3;

/// Bounding box of a prefab's full mesh, mesh space, metres: (min, max).
pub type PrefabBox = ([f64; 3], [f64; 3]);

/// A rectangle of cells `[x0, x1) × [z0, z1)` in map cell coordinates.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
struct Rect {
    x0: i32,
    z0: i32,
    x1: i32,
    z1: i32,
}

impl Rect {
    fn is_cell(&self) -> bool {
        self.x1 - self.x0 == 1 && self.z1 - self.z0 == 1
    }
    fn area(&self) -> i32 {
        (self.x1 - self.x0) * (self.z1 - self.z0)
    }
    /// Splits along the longer side.
    fn split(&self) -> (Rect, Rect) {
        if self.x1 - self.x0 >= self.z1 - self.z0 {
            let m = (self.x0 + self.x1) / 2;
            (Rect { x1: m, ..*self }, Rect { x0: m, ..*self })
        } else {
            let m = (self.z0 + self.z1) / 2;
            (Rect { z1: m, ..*self }, Rect { z0: m, ..*self })
        }
    }
    fn contains(&self, x: i32, z: i32) -> bool {
        x >= self.x0 && x < self.x1 && z >= self.z0 && z < self.z1
    }
}

/// The targets of one chunk: per cell of a rectangle, a height (`NEG_INFINITY` = nothing)
/// and a reach rectangle (see the module documentation).
struct Targets {
    rect: Rect,
    h: Vec<f64>,
    reach: Vec<Rect>,
}

impl Rect {
    const EMPTY: Rect = Rect { x0: i32::MAX, z0: i32::MAX, x1: i32::MIN, z1: i32::MIN };
    fn union(&self, o: &Rect) -> Rect {
        Rect {
            x0: self.x0.min(o.x0),
            z0: self.z0.min(o.z0),
            x1: self.x1.max(o.x1),
            z1: self.z1.max(o.z1),
        }
    }
}

impl Targets {
    fn new(rect: Rect) -> Self {
        let n = rect.area() as usize;
        Targets { rect, h: vec![f64::NEG_INFINITY; n], reach: vec![Rect::EMPTY; n] }
    }
    fn idx(&self, x: i32, z: i32) -> usize {
        ((z - self.rect.z0) * (self.rect.x1 - self.rect.x0) + (x - self.rect.x0)) as usize
    }
    fn raise(&mut self, x: i32, z: i32, h: f64, reach: Rect) {
        if self.rect.contains(x, z) {
            let i = self.idx(x, z);
            self.h[i] = self.h[i].max(h);
            self.reach[i] = self.reach[i].union(&reach);
        }
    }
    fn at(&self, x: i32, z: i32) -> f64 {
        self.h[self.idx(x, z)]
    }
    /// Highest target in r (inside `rect`), the bounding rectangle of the targets in it and
    /// the union of their reach rectangles.
    fn max_in(&self, r: Rect) -> Option<(f64, Rect, Rect)> {
        let mut best = f64::NEG_INFINITY;
        let mut b = Rect::EMPTY;
        let mut reach = Rect::EMPTY;
        for z in r.z0..r.z1 {
            for x in r.x0..r.x1 {
                let h = self.at(x, z);
                if h > f64::NEG_INFINITY {
                    best = best.max(h);
                    b = b.union(&Rect { x0: x, z0: z, x1: x + 1, z1: z + 1 });
                    reach = reach.union(&self.reach[self.idx(x, z)]);
                }
            }
        }
        (best > f64::NEG_INFINITY).then_some((best, b, reach))
    }
}

/// The occluder grid of a map.
struct Grid {
    w: i32,
    h: i32,
    /// Top of each SOLID cell in metres, `NEG_INFINITY` elsewhere.
    occ: Vec<f64>,
}

impl Grid {
    fn occ(&self, x: i32, z: i32) -> f64 {
        if x < 0 || z < 0 || x >= self.w || z >= self.h {
            f64::NEG_INFINITY
        } else {
            self.occ[(z * self.w + x) as usize]
        }
    }

    /// True when no segment from Re (eye height `he`) to the targets of Rt (at most `ht`
    /// high, drawn only when something of `reach` is in reach) can be seen: see the module
    /// documentation.
    fn blocked(&self, re: Rect, rt: Rect, reach: Rect, he: f64, ht: f64) -> bool {
        let m = |v: i32| f64::from(v) * CELL_SIZE_M;
        let (ex0, ez0, ex1, ez1) = (m(re.x0), m(re.z0), m(re.x1), m(re.z1));
        let (tx0, tz0, tx1, tz1) = (m(rt.x0), m(rt.z0), m(rt.x1), m(rt.z1));
        // Too far to be drawn whatever the direction.
        let dx = (m(reach.x0) - ex1).max(ex0 - m(reach.x1)).max(0.0);
        let dz = (m(reach.z0) - ez1).max(ez0 - m(reach.z1)).max(0.0);
        if dx.hypot(dz) > DRAW_DISTANCE_M * FRUSTUM_CORNER_RATIO {
            return true;
        }
        let len = ((tx0 + tx1 - ex0 - ex1) / 2.0).hypot((tz0 + tz1 - ez0 - ez1) / 2.0);
        let n = ((len / MARCH_STEP_M).ceil() as usize).max(2);
        'steps: for i in 1..n {
            let l = i as f64 / n as f64;
            let lerp = |a: f64, b: f64| a + (b - a) * l;
            let (sx0, sx1) = (lerp(ex0, tx0), lerp(ex1, tx1));
            let (sz0, sz1) = (lerp(ez0, tz0), lerp(ez1, tz1));
            let hgt = lerp(he, ht);
            // Every cell whose interior meets S(λ) (S has a positive area, so each of its
            // points is in the closed square of one of them; grazing a wall counts as
            // entering it).
            let cx0 = (sx0 / CELL_SIZE_M).floor() as i32;
            let cx1 = (sx1 / CELL_SIZE_M).ceil() as i32 - 1;
            let cz0 = (sz0 / CELL_SIZE_M).floor() as i32;
            let cz1 = (sz1 / CELL_SIZE_M).ceil() as i32 - 1;
            for z in cz0..=cz1 {
                for x in cx0..=cx1 {
                    if self.occ(x, z) <= hgt || rt.contains(x, z) {
                        continue 'steps;
                    }
                }
            }
            return true;
        }
        false
    }

    /// Is any target of `tg` inside `rt` potentially visible from `re` at eye height `he`?
    fn visible(&self, re: Rect, rt: Rect, he: f64, tg: &Targets) -> bool {
        let Some((ht, rt, reach)) = tg.max_in(rt) else { return false };
        if self.blocked(re, rt, reach, he, ht) {
            return false;
        }
        if re.is_cell() && rt.is_cell() {
            // No camera inside a column that rises above every eye.
            return self.occ(re.x0, re.z0) < he;
        }
        if rt.is_cell() || (!re.is_cell() && re.area() >= rt.area()) {
            let (a, b) = re.split();
            self.visible(a, rt, he, tg) || self.visible(b, rt, he, tg)
        } else {
            let (a, b) = rt.split();
            self.visible(re, a, he, tg) || self.visible(re, b, he, tg)
        }
    }
}

/// Statistics of a PVS computation, for the report.
#[derive(Debug, Clone, Copy, Default)]
pub struct PvsStats {
    /// Per eye level: (eye region, neighbour chunk) pairs of the windows.
    pub candidates: [usize; PVS_EYE_HEIGHTS_M.len()],
    /// Of those, the pairs kept in the masks.
    pub visible: [usize; PVS_EYE_HEIGHTS_M.len()],
}

/// Marks as opaque the cells a hiding volume covers (`IrMap::occluders`: the solid,
/// collision and occluder volumes), so that the PVS, which only knows opaque cells
/// (`E_CELL_SOLID` columns), sees them: a cell whose four corners are inside the volume's
/// base, and whose ground is not below the volume's bottom there (the volume stands on it,
/// nothing is seen under it), becomes opaque up to the lowest top over its corners.
pub fn occlude_cells(map: &mut IrMap) {
    let n = CHUNK_CELLS as i64;
    let (w, h) = (i64::from(map.cw) * n, i64::from(map.ch) * n);
    let occluders = std::mem::take(&mut map.occluders);
    for v in &occluders {
        let inside = |x: i64, z: i64| {
            let k = v.pts.len();
            (0..k).all(|i| {
                let (a, b) = (v.pts[i], v.pts[(i + 1) % k]);
                let (ax, az, bx, bz) =
                    (i64::from(a[0]), i64::from(a[1]), i64::from(b[0]), i64::from(b[1]));
                (bx - ax) * (z - az) - (bz - az) * (x - ax) <= 0
            })
        };
        let eval = |p: &crate::ir::IrPlane, x: i64, z: i64| {
            let f = |q: i32| f64::from(q) / 65536.0;
            f(p.h0)
                + f(p.gx) * (x - i64::from(v.pts[0][0])) as f64 / 65536.0
                + f(p.gz) * (z - i64::from(v.pts[0][1])) as f64 / 65536.0
        };
        let mn = |k: usize| i64::from(v.pts.iter().map(|p| p[k]).min().unwrap()) >> 17;
        let mx = |k: usize| i64::from(v.pts.iter().map(|p| p[k]).max().unwrap()) >> 17;
        for cz in mn(1).max(0)..=mx(1).min(h - 1) {
            for cx in mn(0).max(0)..=mx(0).min(w - 1) {
                let corners = [(cx, cz), (cx + 1, cz), (cx, cz + 1), (cx + 1, cz + 1)]
                    .map(|(x, z)| (x << 17, z << 17));
                if !corners.iter().all(|&(x, z)| inside(x, z)) {
                    continue;
                }
                let ci = ((cz / n) * i64::from(map.cw) + cx / n) as usize;
                let cell = &mut map.chunks[ci].cells[((cz % n) * n + cx % n) as usize];
                let ground = f64::from(cell.height) * HEIGHT_STEP_M;
                let bottom =
                    corners.iter().map(|&(x, z)| eval(&v.bottom, x, z)).fold(f64::MIN, f64::max);
                if bottom > ground + 1e-3 {
                    continue;
                }
                let top = corners.iter().map(|&(x, z)| eval(&v.top, x, z)).fold(f64::MAX, f64::min);
                let steps = (top / HEIGHT_STEP_M + 1e-6).floor().clamp(0.0, 255.0) as u8;
                cell.flags |= CELL_SOLID;
                cell.height = cell.height.max(steps);
            }
        }
    }
    map.occluders = occluders;
}

/// The PVS of a map: [`compute`] on a copy of `map` whose cells under a hiding volume are
/// opaque ([`occlude_cells`]), the masks stored in `map`'s chunks.
pub fn compute_visibility(map: &mut IrMap, boxes: &[PrefabBox]) -> PvsStats {
    let mut opaque = map.clone();
    occlude_cells(&mut opaque);
    let stats = compute(&mut opaque, boxes);
    for (c, o) in map.chunks.iter_mut().zip(opaque.chunks) {
        c.pvs = o.pvs;
    }
    stats
}

/// Computes the PVS masks of every chunk of `map` into `IrChunk::pvs` (`PVS_MASKS` each,
/// see the module documentation). `boxes[p]` is the bounding box of prefab p's full mesh.
pub fn compute(map: &mut IrMap, boxes: &[PrefabBox]) -> PvsStats {
    let (cw, ch) = (i32::from(map.cw), i32::from(map.ch));
    let n = CHUNK_CELLS as i32;
    let (w, h) = (cw * n, ch * n);
    let cell = |x: i32, z: i32| {
        let c = &map.chunks[((z / n) * cw + x / n) as usize];
        c.cells[((z % n) * n + x % n) as usize]
    };
    let top = |x: i32, z: i32| f64::from(cell(x, z).height) * HEIGHT_STEP_M;
    let mut occ = vec![f64::NEG_INFINITY; (w * h) as usize];
    for z in 0..h {
        for x in 0..w {
            if cell(x, z).flags & CELL_SOLID != 0 {
                occ[(z * w + x) as usize] = top(x, z);
            }
        }
    }
    let grid = Grid { w, h, occ };

    // Targets of every chunk.
    let targets: Vec<Targets> = (0..ch * cw)
        .map(|ci| {
            let (bx, bz) = (ci % cw, ci / cw);
            let chunk = &map.chunks[ci as usize];
            // Instance boxes in world metres: (x0, z0, x1, z1, top).
            let inst: Vec<[f64; 5]> = chunk
                .instances
                .iter()
                .map(|i| {
                    let (bmin, bmax) = boxes[usize::from(i.prefab)];
                    let ox = f64::from(bx * n) * CELL_SIZE_M + f64::from(i.x) / 256.0;
                    let oz = f64::from(bz * n) * CELL_SIZE_M + f64::from(i.z) / 256.0;
                    let mut b =
                        [f64::INFINITY, f64::INFINITY, f64::NEG_INFINITY, f64::NEG_INFINITY];
                    for (cx, cz) in [
                        (bmin[0], bmin[2]),
                        (bmax[0], bmin[2]),
                        (bmin[0], bmax[2]),
                        (bmax[0], bmax[2]),
                    ] {
                        let (rx, rz) = rotate_y(cx, cz, i.yaw);
                        b[0] = b[0].min(ox + rx);
                        b[1] = b[1].min(oz + rz);
                        b[2] = b[2].max(ox + rx);
                        b[3] = b[3].max(oz + rz);
                    }
                    [b[0], b[1], b[2], b[3], f64::from(i.y) / 256.0 + bmax[1]]
                })
                .collect();
            let cellf = |v: f64| (v / CELL_SIZE_M).floor() as i32;
            let mut r = Rect { x0: bx * n, z0: bz * n, x1: (bx + 1) * n, z1: (bz + 1) * n };
            for b in &inst {
                r.x0 = r.x0.min(cellf(b[0]));
                r.z0 = r.z0.min(cellf(b[1]));
                r.x1 = r.x1.max(cellf(b[2]) + 1);
                r.z1 = r.z1.max(cellf(b[3]) + 1);
            }
            let mut t = Targets::new(r);
            let slack = SIDE_PIECE_CELLS;
            for z in bz * n..(bz + 1) * n {
                for x in bx * n..(bx + 1) * n {
                    let reach =
                        Rect { x0: x - slack, z0: z - slack, x1: x + 1 + slack, z1: z + 1 + slack };
                    let mut hh = top(x, z);
                    // Side faces on the west and north chunk edges belong to this chunk.
                    if x == bx * n && x > 0 {
                        hh = hh.max(top(x - 1, z));
                    }
                    if z == bz * n && z > 0 {
                        hh = hh.max(top(x, z - 1));
                    }
                    t.raise(x, z, hh, reach);
                }
            }
            for b in &inst {
                let reach = Rect {
                    x0: cellf(b[0]),
                    z0: cellf(b[1]),
                    x1: cellf(b[2]) + 1,
                    z1: cellf(b[3]) + 1,
                };
                for z in reach.z0..reach.z1 {
                    for x in reach.x0..reach.x1 {
                        t.raise(x, z, b[4], reach);
                    }
                }
            }
            t
        })
        .collect();

    let half = (ACTIVE_CHUNKS_SIDE / 2) as i32;
    let rc = PVS_REGION_CELLS as i32;
    let mut stats = PvsStats::default();
    for az in 0..ch {
        for ax in 0..cw {
            let mut masks = Vec::with_capacity(PVS_MASKS);
            for (level, &he) in PVS_EYE_HEIGHTS_M.iter().enumerate() {
                for rz in 0..PVS_REGIONS_SIDE as i32 {
                    for rx in 0..PVS_REGIONS_SIDE as i32 {
                        let (x0, z0) = (ax * n + rx * rc, az * n + rz * rc);
                        let re = Rect { x0, z0, x1: x0 + rc, z1: z0 + rc };
                        let mut mask = 0u16;
                        for bz in (az - half).max(0)..=(az + half).min(ch - 1) {
                            for bx in (ax - half).max(0)..=(ax + half).min(cw - 1) {
                                let bit =
                                    (bz - az + half) * ACTIVE_CHUNKS_SIDE as i32 + (bx - ax + half);
                                let keep = (bx, bz) == (ax, az) || {
                                    let tg = &targets[(bz * cw + bx) as usize];
                                    let v = probe(&grid, re, he, tg)
                                        || grid.visible(re, tg.rect, he, tg);
                                    stats.candidates[level] += 1;
                                    stats.visible[level] += usize::from(v);
                                    v
                                };
                                if keep {
                                    mask |= 1 << bit;
                                }
                            }
                        }
                        masks.push(mask);
                    }
                }
            }
            map.chunks[(az * cw + ax) as usize].pvs = masks;
        }
    }
    stats
}

/// A quick search for one unblocked (eye cell, target cell) pair on a coarse lattice.
fn probe(grid: &Grid, ra: Rect, he: f64, tg: &Targets) -> bool {
    let r = tg.rect;
    for ez in (ra.z0..ra.z1).step_by(PROBE_STEP as usize) {
        for ex in (ra.x0..ra.x1).step_by(PROBE_STEP as usize) {
            if grid.occ(ex, ez) >= he {
                continue; // no camera there
            }
            let re = Rect { x0: ex, z0: ez, x1: ex + 1, z1: ez + 1 };
            for tz in (r.z0..r.z1).step_by(PROBE_STEP as usize) {
                for tx in (r.x0..r.x1).step_by(PROBE_STEP as usize) {
                    let ht = tg.at(tx, tz);
                    if ht == f64::NEG_INFINITY {
                        continue;
                    }
                    let rt = Rect { x0: tx, z0: tz, x1: tx + 1, z1: tz + 1 };
                    if !grid.blocked(re, rt, tg.reach[tg.idx(tx, tz)], he, ht) {
                        return true;
                    }
                }
            }
        }
    }
    false
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::ir::{IrCell, IrChunk, IrInstance};

    /// A map of cw x ch flat chunks; `f(x, z)` may return a SOLID height (in steps).
    fn map(cw: u16, ch: u16, f: impl Fn(i32, i32) -> Option<u8>) -> IrMap {
        let n = CHUNK_CELLS as i32;
        let chunks = (0..i32::from(cw) * i32::from(ch))
            .map(|ci| {
                let (bx, bz) = (ci % i32::from(cw), ci / i32::from(cw));
                let cells = (0..n * n)
                    .map(|k| {
                        let (x, z) = (bx * n + k % n, bz * n + k / n);
                        match f(x, z) {
                            Some(hh) => {
                                IrCell { height: hh, ground: 0, flags: CELL_SOLID, slope: 0 }
                            }
                            None => IrCell::default(),
                        }
                    })
                    .collect();
                IrChunk { cells, ..Default::default() }
            })
            .collect();
        IrMap { src_width: 0, src_height: 0, cw, ch, chunks, ..Default::default() }
    }

    const REGIONS: usize = PVS_REGIONS_SIDE * PVS_REGIONS_SIDE;
    /// Bit of the neighbour (dx, dz).
    fn bit(dx: i32, dz: i32) -> u16 {
        1 << ((dz + 1) * 3 + dx + 1)
    }
    /// The masks of chunk `c` at eye level `level`.
    fn masks(m: &IrMap, c: usize, level: usize) -> &[u16] {
        &m.chunks[c].pvs[level * REGIONS..(level + 1) * REGIONS]
    }

    #[test]
    fn open_ground_sees_every_neighbour_in_reach() {
        let mut m = map(3, 3, |_, _| None);
        compute(&mut m, &[]);
        // The north-west region (x and z 32-40 m) is 33.9 m from the south-east chunk (64 m),
        // beyond the farthest visible point (26 * 11/9 = 31.8 m), but a grid side piece of
        // that chunk may start 4 m before it, so it is kept.
        assert_eq!(m.chunks[4].pvs, [0x1FF; PVS_MASKS]);
        let corner = bit(0, 0) | bit(1, 0) | bit(0, 1) | bit(1, 1);
        assert!(m.chunks[0].pvs.iter().all(|&v| v & !corner == 0));
    }

    #[test]
    fn a_tall_wall_hides_the_chunk_behind_it() {
        // Cells x 14-15 of chunk 0: a 2-cell thick, 20 m high wall across the whole map.
        let mut m = map(2, 1, |x, _| (14..=15).contains(&x).then_some(80));
        compute(&mut m, &[]);
        assert_eq!(m.chunks[0].pvs, [bit(0, 0); PVS_MASKS]);
        // The wall itself is chunk 0's: always seen from chunk 1.
        assert_eq!(m.chunks[1].pvs, [bit(0, 0) | bit(-1, 0); PVS_MASKS]);
    }

    #[test]
    fn a_low_wall_hides_from_low_eyes_only() {
        // 8 m high: the 10 m eyes see over it, the 5 m ones do not.
        let mut m = map(2, 1, |x, _| (14..=15).contains(&x).then_some(32));
        compute(&mut m, &[]);
        assert!(masks(&m, 0, 0).iter().all(|&k| k == bit(0, 0)));
        assert!(masks(&m, 0, 1).iter().any(|&k| k & bit(1, 0) != 0));
    }

    #[test]
    fn a_gap_or_a_thin_wall_does_not_hide() {
        // A one-cell gap in a tall wall: seen through, from the regions facing it at least.
        let mut m = map(2, 1, |x, z| ((14..=15).contains(&x) && z != 9).then_some(80));
        compute(&mut m, &[]);
        assert!(masks(&m, 0, 0).iter().any(|&k| k & bit(1, 0) != 0));
        // One cell thick: a 2 m eye cell square never fits inside it, so it is kept (safe).
        let mut m = map(2, 1, |x, _| (x == 15).then_some(80));
        compute(&mut m, &[]);
        assert!(masks(&m, 0, 0).iter().all(|&k| k & bit(1, 0) != 0));
    }

    #[test]
    fn regions_see_different_neighbours() {
        // A room in the north-west corner of chunk 0: 2-cell thick, 20 m walls at x 4-5 and
        // z 4-5 around eye region (0, 0) (cells 0-3). It sees nothing but its own chunk; the
        // region in the south-east corner of chunk 0 sees all three neighbours.
        let wall =
            |x: i32, z: i32| ((4..=5).contains(&x) && z <= 5) || ((4..=5).contains(&z) && x <= 5);
        let mut m = map(2, 2, |x, z| wall(x, z).then_some(80));
        compute(&mut m, &[]);
        for level in 0..2 {
            let k = masks(&m, 0, level);
            assert_eq!(k[0], bit(0, 0));
            assert_eq!(k[15], bit(0, 0) | bit(1, 0) | bit(0, 1) | bit(1, 1));
        }
    }

    #[test]
    fn tall_instances_count_as_targets() {
        // Chunk 1 is hidden by the wall, but a 30 m tower in it shows above (the wall is 20 m).
        let mut m = map(2, 1, |x, _| (14..=15).contains(&x).then_some(80));
        m.chunks[1].instances.push(IrInstance {
            prefab: 0,
            x: 8 << 8,
            y: 0,
            z: 8 << 8,
            yaw: 0,
            pitch: 0,
            roll: 0,
        });
        compute(&mut m, &[([-2.0, 0.0, -2.0], [2.0, 30.0, 2.0])]);
        assert!(masks(&m, 0, 1).iter().any(|&k| k & bit(1, 0) != 0));
    }
}
