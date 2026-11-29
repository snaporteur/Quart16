//! The cells the hiding volumes make opaque.

use crate::ir::{CELL_SOLID, CHUNK_CELLS, HEIGHT_STEP_M, IrMap, IrPlane, IrVolume};

/// Marks as opaque the cells a hiding volume covers (`IrMap::occluders`: the solid,
/// collision and occluder volumes), so that the PVS, which only knows opaque cells
/// (`E_CELL_SOLID` columns), sees them: a cell whose four corners are inside the volume's
/// base, and whose ground is not below the volume's bottom there (the volume stands on it,
/// nothing is seen under it), becomes opaque up to the lowest top over its corners.
pub(super) fn occlude_cells(map: &mut IrMap) {
    let n = CHUNK_CELLS as i64;
    let (w, h) = (i64::from(map.cw) * n, i64::from(map.ch) * n);
    let occluders = std::mem::take(&mut map.occluders);
    for v in &occluders {
        // The cells of the base's bounding box (a 16.16 position in metres shifted by 17 is
        // a cell of 2 m).
        let mn = |k: usize| i64::from(v.pts.iter().map(|p| p[k]).min().unwrap()) >> 17;
        let mx = |k: usize| i64::from(v.pts.iter().map(|p| p[k]).max().unwrap()) >> 17;
        for cz in mn(1).max(0)..=mx(1).min(h - 1) {
            for cx in mn(0).max(0)..=mx(0).min(w - 1) {
                let corners = [(cx, cz), (cx + 1, cz), (cx, cz + 1), (cx + 1, cz + 1)]
                    .map(|(x, z)| (x << 17, z << 17));
                if !corners.iter().all(|&(x, z)| inside(v, x, z)) {
                    continue;
                }
                let cell = map.cell_mut(cx, cz).expect("clipped to the map");
                let ground = f64::from(cell.height) * HEIGHT_STEP_M;
                let bottom = corners
                    .iter()
                    .map(|&(x, z)| height(v, &v.bottom, x, z))
                    .fold(f64::MIN, f64::max);
                if bottom > ground + 1e-3 {
                    continue;
                }
                let top =
                    corners.iter().map(|&(x, z)| height(v, &v.top, x, z)).fold(f64::MAX, f64::min);
                let steps = (top / HEIGHT_STEP_M + 1e-6).floor().clamp(0.0, 255.0) as u8;
                cell.flags |= CELL_SOLID;
                cell.height = cell.height.max(steps);
            }
        }
    }
    map.occluders = occluders;
}

/// Whether the 16.16 point `(x, z)` is inside the base of `v` (its edges included).
fn inside(v: &IrVolume, x: i64, z: i64) -> bool {
    let k = v.pts.len();
    (0..k).all(|i| {
        let (a, b) = (v.pts[i], v.pts[(i + 1) % k]);
        let (ax, az, bx, bz) = (i64::from(a[0]), i64::from(a[1]), i64::from(b[0]), i64::from(b[1]));
        (bx - ax) * (z - az) - (bz - az) * (x - ax) <= 0
    })
}

/// Height in metres of a plane of `v` (its bottom or top) over the 16.16 point `(x, z)`.
fn height(v: &IrVolume, p: &IrPlane, x: i64, z: i64) -> f64 {
    let f = |q: i32| f64::from(q) / 65536.0;
    f(p.h0)
        + f(p.gx) * (x - i64::from(v.pts[0][0])) as f64 / 65536.0
        + f(p.gz) * (z - i64::from(v.pts[0][1])) as f64 / 65536.0
}
