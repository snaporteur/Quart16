//! What each chunk draws, summarised by cell: the targets of the visibility test (see the
//! module documentation of [`super`]).

use super::{PrefabBox, SIDE_PIECE_CELLS};
use crate::ir::{CELL_SIZE_M, CHUNK_CELLS, IrMap, rotate_y};

/// A rectangle of cells `[x0, x1) × [z0, z1)` in map cell coordinates.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub(super) struct Rect {
    pub x0: i32,
    pub z0: i32,
    pub x1: i32,
    pub z1: i32,
}

impl Rect {
    pub const EMPTY: Rect = Rect { x0: i32::MAX, z0: i32::MAX, x1: i32::MIN, z1: i32::MIN };

    pub fn is_cell(&self) -> bool {
        self.x1 - self.x0 == 1 && self.z1 - self.z0 == 1
    }
    pub fn area(&self) -> i32 {
        (self.x1 - self.x0) * (self.z1 - self.z0)
    }
    /// Splits along the longer side.
    pub fn split(&self) -> (Rect, Rect) {
        if self.x1 - self.x0 >= self.z1 - self.z0 {
            let m = (self.x0 + self.x1) / 2;
            (Rect { x1: m, ..*self }, Rect { x0: m, ..*self })
        } else {
            let m = (self.z0 + self.z1) / 2;
            (Rect { z1: m, ..*self }, Rect { z0: m, ..*self })
        }
    }
    pub fn contains(&self, x: i32, z: i32) -> bool {
        x >= self.x0 && x < self.x1 && z >= self.z0 && z < self.z1
    }
    pub fn union(&self, o: &Rect) -> Rect {
        Rect {
            x0: self.x0.min(o.x0),
            z0: self.z0.min(o.z0),
            x1: self.x1.max(o.x1),
            z1: self.z1.max(o.z1),
        }
    }
}

/// The targets of one chunk: per cell of a rectangle, a height (`NEG_INFINITY` = nothing)
/// and a reach rectangle (see the module documentation).
pub(super) struct Targets {
    /// The cells the targets may be in: the chunk and what its instances overlap.
    pub rect: Rect,
    h: Vec<f64>,
    reach: Vec<Rect>,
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
    /// Height of the target of a cell of `rect`, `NEG_INFINITY` without one.
    pub fn at(&self, x: i32, z: i32) -> f64 {
        self.h[self.idx(x, z)]
    }
    /// Reach rectangle of the target of a cell of `rect`.
    pub fn reach_at(&self, x: i32, z: i32) -> Rect {
        self.reach[self.idx(x, z)]
    }
    /// Highest target in r (inside `rect`), the bounding rectangle of the targets in it and
    /// the union of their reach rectangles.
    pub fn max_in(&self, r: Rect) -> Option<(f64, Rect, Rect)> {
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

/// The targets of chunk `ci` of `map`. `top(x, z)` is the height of a map cell, metres.
pub(super) fn of_chunk(
    map: &IrMap,
    ci: i32,
    boxes: &[PrefabBox],
    top: impl Fn(i32, i32) -> f64,
) -> Targets {
    let cw = i32::from(map.cw);
    let n = CHUNK_CELLS as i32;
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
            let mut b = [f64::INFINITY, f64::INFINITY, f64::NEG_INFINITY, f64::NEG_INFINITY];
            for (cx, cz) in
                [(bmin[0], bmin[2]), (bmax[0], bmin[2]), (bmin[0], bmax[2]), (bmax[0], bmax[2])]
            {
                let (rx, rz) = rotate_y(cx, cz, i.yaw);
                b[0] = b[0].min(ox + rx);
                b[1] = b[1].min(oz + rz);
                b[2] = b[2].max(ox + rx);
                b[3] = b[3].max(oz + rz);
            }
            let r = f64::from(i.reach) / 256.0;
            [b[0] - r, b[1] - r, b[2] + r, b[3] + r, f64::from(i.y) / 256.0 + bmax[1] + r]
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
            let reach = Rect { x0: x - slack, z0: z - slack, x1: x + 1 + slack, z1: z + 1 + slack };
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
        let reach =
            Rect { x0: cellf(b[0]), z0: cellf(b[1]), x1: cellf(b[2]) + 1, z1: cellf(b[3]) + 1 };
        for z in reach.z0..reach.z1 {
            for x in reach.x0..reach.x1 {
                t.raise(x, z, b[4], reach);
            }
        }
    }
    t
}
