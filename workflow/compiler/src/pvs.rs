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
//! * **Occluders** are the SOLID cells of the map and the cells the hiding volumes cover
//!   ([`occluders`]): opaque columns from the ground up to their top. This assumes that what
//!   draws them fills the column and that the camera is never inside one below its top (the
//!   follow camera of `e_game_camera.c` stays out of walls). Nothing else occludes: not
//!   meshes, not raised floors, not the map border.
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
//!
//! The far view (`E_FAR_VIEW`) has masks of its own, `IrChunk::pvs_far`: the same test with a
//! window of `FAR_CHUNKS_SIDE`² chunks (25-bit masks) and a reach of `FAR_DISTANCE_M` ×
//! `FRUSTUM_CORNER_RATIO` (63.6 m).
//!
//! The targets are built in [`targets`]; [`occluders`] turns the hiding volumes into the
//! opaque cells the test knows.

mod occluders;
mod targets;

use crate::ir::{
    ACTIVE_CHUNKS_SIDE, CELL_SIZE_M, CELL_SOLID, CHUNK_CELLS, DRAW_DISTANCE_M, FAR_CHUNKS_SIDE,
    FAR_DISTANCE_M, FRUSTUM_CORNER_RATIO, HEIGHT_STEP_M, IrMap, PVS_EYE_HEIGHTS_M, PVS_MASKS,
    PVS_REGION_CELLS, PVS_REGIONS_SIDE,
};

use self::occluders::occlude_cells;
use self::targets::{Rect, Targets};

/// Sampling step of λ along the path between the region centres, in metres.
const MARCH_STEP_M: f64 = 0.5;
/// Longest north or south grid side piece the renderer draws with one fog level, in cells
/// (`R_SIDE_PIECE` of e_render_grid.h).
const SIDE_PIECE_CELLS: i32 = 2;
/// Spacing of the single-cell probe, in cells.
const PROBE_STEP: i32 = 3;

/// Bounding box of a prefab's full mesh, mesh space, metres: (min, max).
pub type PrefabBox = ([f64; 3], [f64; 3]);

/// The occluder grid of a map.
struct Grid {
    w: i32,
    h: i32,
    /// Top of each SOLID cell in metres, `NEG_INFINITY` elsewhere.
    occ: Vec<f64>,
    /// Farthest visible point, in metres.
    reach: f64,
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
        if dx.hypot(dz) > self.reach {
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

/// The PVS of a map: [`compute`] on a copy of `map` whose cells under a hiding volume are
/// opaque ([`occlude_cells`]), the masks stored in `map`'s chunks.
pub fn compute_visibility(map: &mut IrMap, boxes: &[PrefabBox]) -> PvsStats {
    let mut opaque = map.clone();
    occlude_cells(&mut opaque);
    let stats = compute(&mut opaque, boxes);
    for (c, o) in map.chunks.iter_mut().zip(opaque.chunks) {
        c.pvs = o.pvs;
        c.pvs_far = o.pvs_far;
    }
    stats
}

/// Computes the PVS masks of every chunk of `map` into `IrChunk::pvs` and `pvs_far` (`PVS_MASKS`
/// each, see the module documentation). `boxes[p]` is the bounding box of prefab p's full mesh.
fn compute(map: &mut IrMap, boxes: &[PrefabBox]) -> PvsStats {
    let (cw, ch) = (i32::from(map.cw), i32::from(map.ch));
    let n = CHUNK_CELLS as i32;
    let (w, h) = (cw * n, ch * n);
    let cell = |x: i32, z: i32| map.cell(x.into(), z.into()).expect("inside the map");
    let top = |x: i32, z: i32| f64::from(cell(x, z).height) * HEIGHT_STEP_M;
    let mut occ = vec![f64::NEG_INFINITY; (w * h) as usize];
    for z in 0..h {
        for x in 0..w {
            if cell(x, z).flags & CELL_SOLID != 0 {
                occ[(z * w + x) as usize] = top(x, z);
            }
        }
    }
    let mut grid = Grid { w, h, occ, reach: DRAW_DISTANCE_M * FRUSTUM_CORNER_RATIO };

    let targets: Vec<Targets> =
        (0..ch * cw).map(|ci| targets::of_chunk(map, ci, boxes, top)).collect();

    let mut stats = PvsStats::default();
    for (c, masks) in masks(&grid, cw, ch, &targets, ACTIVE_CHUNKS_SIDE, &mut stats) {
        map.chunks[c].pvs = masks.into_iter().map(|m| m as u16).collect();
    }
    // The report is about the normal view.
    grid.reach = FAR_DISTANCE_M * FRUSTUM_CORNER_RATIO;
    let far = &mut PvsStats::default();
    for (c, masks) in masks(&grid, cw, ch, &targets, FAR_CHUNKS_SIDE, far) {
        map.chunks[c].pvs_far = masks;
    }
    stats
}

/// The masks of every chunk (its index first) for a window of `side`² chunks.
fn masks(
    grid: &Grid,
    cw: i32,
    ch: i32,
    targets: &[Targets],
    side: usize,
    stats: &mut PvsStats,
) -> Vec<(usize, Vec<u32>)> {
    let n = CHUNK_CELLS as i32;
    let side = side as i32;
    let half = side / 2;
    let rc = PVS_REGION_CELLS as i32;
    let mut all = Vec::with_capacity(targets.len());
    for az in 0..ch {
        for ax in 0..cw {
            let mut masks = Vec::with_capacity(PVS_MASKS);
            for (level, &he) in PVS_EYE_HEIGHTS_M.iter().enumerate() {
                for rz in 0..PVS_REGIONS_SIDE as i32 {
                    for rx in 0..PVS_REGIONS_SIDE as i32 {
                        let (x0, z0) = (ax * n + rx * rc, az * n + rz * rc);
                        let re = Rect { x0, z0, x1: x0 + rc, z1: z0 + rc };
                        let mut mask = 0u32;
                        for bz in (az - half).max(0)..=(az + half).min(ch - 1) {
                            for bx in (ax - half).max(0)..=(ax + half).min(cw - 1) {
                                let bit = (bz - az + half) * side + (bx - ax + half);
                                let keep = (bx, bz) == (ax, az) || {
                                    let tg = &targets[(bz * cw + bx) as usize];
                                    let v = probe(grid, re, he, tg)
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
            all.push(((az * cw + ax) as usize, masks));
        }
    }
    all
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
                    if !grid.blocked(re, rt, tg.reach_at(tx, tz), he, ht) {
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
    fn the_far_view_sees_farther_and_walls_still_hide() {
        // From the middle of 5 open chunks in a row, the far masks hold the whole row.
        let mut m = map(5, 1, |_, _| None);
        compute(&mut m, &[]);
        let row: u32 = 0x1F << 10;
        assert_eq!(m.chunks[2].pvs_far.len(), PVS_MASKS);
        assert!(m.chunks[2].pvs_far.iter().all(|&v| v & !row == 0));
        assert!(m.chunks[2].pvs_far.contains(&row));
        // A 2-cell thick, 20 m wall in chunk 1 hides chunk 2 from chunk 0, far view or not.
        let mut m = map(3, 1, |x, _| (30..=31).contains(&x).then_some(80));
        compute(&mut m, &[]);
        assert!(m.chunks[0].pvs_far.iter().all(|&v| v & (1 << 14) == 0));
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
            entity: 0,
            reach: 0,
        });
        compute(&mut m, &[([-2.0, 0.0, -2.0], [2.0, 30.0, 2.0])]);
        assert!(masks(&m, 0, 1).iter().any(|&k| k & bit(1, 0) != 0));
    }
}
