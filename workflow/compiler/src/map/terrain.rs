//! The terrain of a scene → cells grouped in chunks, and the height of its surface.
//!
//! A cell whose corners differ is sloped: its `height` is the highest corner, its corners go
//! to the chunk's slope table (`IrChunk::slopes`, at most 256 per chunk) with the light of
//! its two triangles, and a triangle rising more than 45 degrees makes it `E_CELL_STEEP`.

use anyhow::{Context, Result, bail};

use crate::ir::{
    CELL_NO_FLOOR, CELL_SIZE_M, CELL_SLOPED, CELL_STEEP, CHUNK_CELLS, HEIGHT_STEP_M, IrCell,
    IrChunk, IrMap, IrSlope,
};
use crate::light::Lighting;
use crate::source::scene::Scene;
use crate::source::terrain::SCENE_FLAG_NO_DRAW;

/// Most sloped cells of one chunk (`e_cell.slope` is a byte).
const MAX_SLOPES_PER_CHUNK: usize = 256;

/// The chunks of a scene with their cells and slopes, row-major (no instances yet).
/// `materials` is the library material of each `terrain.materials` entry; `light` is the sun,
/// for the light of sloped cells.
pub(super) fn chunks(scene: &Scene, materials: &[u8], light: &Lighting) -> Result<Vec<IrChunk>> {
    let [w, h] = scene.size;
    let (t, grids) = (&scene.terrain, &scene.grids);
    let mut cells = Vec::with_capacity(w * h);
    for i in 0..w * h {
        let (x, z) = (i % w, i / w);
        let cell = (|| -> Result<(IrCell, Option<IrSlope>)> {
            let g = grids.ground[i];
            let material = *materials.get(usize::from(g)).with_context(|| {
                format!("ground {g}: terrain.materials has {} entries", t.materials.len())
            })?;
            let flags = cell_flags(grids.flags[i])?;
            Ok(slope_cell(grids.corners[i], material, flags, light))
        })()
        .with_context(|| format!("terrain cell ({x}, {z})"))?;
        cells.push(cell);
    }

    let (cw, ch) = (w / CHUNK_CELLS, h / CHUNK_CELLS);
    let mut chunks = vec![IrChunk::default(); cw * ch];
    for (ci, chunk) in chunks.iter_mut().enumerate() {
        let (cx, cz) = (ci % cw, ci / cw);
        for k in 0..CHUNK_CELLS * CHUNK_CELLS {
            let (lx, lz) = (k % CHUNK_CELLS, k / CHUNK_CELLS);
            let (mut cell, slope) = cells[(cz * CHUNK_CELLS + lz) * w + cx * CHUNK_CELLS + lx];
            if let Some(sl) = slope {
                if chunk.slopes.len() >= MAX_SLOPES_PER_CHUNK {
                    bail!("chunk ({cx}, {cz}) has more than {MAX_SLOPES_PER_CHUNK} sloped cells");
                }
                cell.slope = chunk.slopes.len() as u8;
                chunk.slopes.push(sl);
            }
            chunk.cells.push(cell);
        }
    }
    Ok(chunks)
}

/// Slopes (dh/dx, dh/dz, metres per metre) of the triangles NW-NE-SE and NW-SE-SW.
fn triangle_slopes(h: [u8; 4]) -> [[f64; 2]; 2] {
    let k = HEIGHT_STEP_M / CELL_SIZE_M;
    let d = |a: u8, b: u8| (f64::from(a) - f64::from(b)) * k;
    let [nw, ne, sw, se] = h;
    [[d(ne, nw), d(se, ne)], [d(se, sw), d(sw, nw)]]
}

/// Surface height of corners `h` at (u, v) in [0, 1] across the cell, in metres
/// (e_assets.h: two triangles split along the NW-SE diagonal).
pub(super) fn surface_at(h: [u8; 4], u: f64, v: f64) -> f64 {
    let f = |i: usize| f64::from(h[i]) * HEIGHT_STEP_M;
    let (nw, ne, sw, se) = (f(0), f(1), f(2), f(3));
    if u >= v { nw + (ne - nw) * u + (se - ne) * v } else { nw + (se - sw) * u + (sw - nw) * v }
}

/// The cell of corners `h`, with its slope entry when the corners differ.
fn slope_cell(h: [u8; 4], ground: u8, flags: u8, light: &Lighting) -> (IrCell, Option<IrSlope>) {
    let top = *h.iter().max().unwrap();
    if h.iter().all(|&c| c == h[0]) {
        return (IrCell { height: top, ground, flags, slope: 0 }, None);
    }
    let g = triangle_slopes(h);
    let light = g.map(|[gx, gz]| {
        let n = (gx * gx + gz * gz + 1.0).sqrt();
        light.face_light([-gx / n, 1.0 / n, -gz / n])
    });
    let steep = g.iter().any(|[gx, gz]| gx * gx + gz * gz > 1.0);
    let flags = flags | CELL_SLOPED | if steep { CELL_STEEP } else { 0 };
    (IrCell { height: top, ground, flags, slope: 0 }, Some(IrSlope { h, light }))
}

/// Scene `flags` → `E_CELL_*` bits.
pub(super) fn cell_flags(f: u8) -> Result<u8> {
    if f & 4 != 0 {
        bail!(
            "flags {f}: 4 (stair) no longer exists; give the cell four corner heights \
             [nw, ne, sw, se] instead"
        );
    }
    if f & 2 != 0 {
        bail!(
            "flags {f}: 2 (solid) no longer exists; walls are the solid or collision volumes \
             of the objects"
        );
    }
    if f & !SCENE_FLAG_NO_DRAW != 0 {
        bail!("flags {f}: only 1 (do not draw) exists");
    }
    Ok(if f & SCENE_FLAG_NO_DRAW != 0 { CELL_NO_FLOOR } else { 0 })
}

/// Height of the terrain surface at (x, z) in metres, or `None` outside the map.
pub fn ground_height(map: &IrMap, x: f64, z: f64) -> Option<f64> {
    let (cx, cz) = ((x / CELL_SIZE_M).floor() as i64, (z / CELL_SIZE_M).floor() as i64);
    let cell = map.cell(cx, cz)?;
    Some(match map.slope(cx, cz) {
        Some(sl) => {
            let (u, v) = (x / CELL_SIZE_M - cx as f64, z / CELL_SIZE_M - cz as f64);
            surface_at(sl.h, u, v)
        }
        None => f64::from(cell.height) * HEIGHT_STEP_M,
    })
}
