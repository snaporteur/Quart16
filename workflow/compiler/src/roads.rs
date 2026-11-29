//! Road graph for the traffic AI (`e_road_graph`, `e_road_node`, `e_road_lane`).
//!
//! The graph is derived from the cells whose terrain material is the one named `road`.
//! It assumes the orthogonal street grid of the city: straight roads along X or Z, of constant
//! width (at most [`MAX_ROAD_WIDTH_CELLS`] cells), meeting in rectangular junctions.
//!
//! # Cell classes
//!
//! For every road cell the pass measures `hrun` and `vrun`, the lengths of the maximal runs of
//! road cells through it along X and along Z. Then:
//! * **junction** when both runs are longer than [`MAX_ROAD_WIDTH_CELLS`]: the cell belongs to
//!   two crossing roads (a crossing, a T, a corner), or to a large open road area;
//! * **horizontal** (an east-west road) when `vrun` is at most the maximum width and
//!   `hrun > vrun`; **vertical** likewise;
//! * otherwise (a small square patch) a junction too.
//!
//! # Nodes and segments
//!
//! * The 4-connected components of junction cells are the **junction nodes**. Each one must
//!   fill its bounding rectangle, which is then the junction area: a convex area of road.
//! * The 4-connected components of horizontal (vertical) cells are the **road segments**. Each
//!   one must be a rectangle. Its width is its extent across the road. At each end, the column
//!   (row) of cells just beyond it is either entirely made of the cells of one junction (the
//!   segment ends there) or holds no road cell at all (a **dead end**: the map edge or a
//!   non-road cell, e.g. a sidewalk). A dead end becomes a node of its own: the last `width`
//!   cells of the segment (or fewer on a short segment), where cars make a U-turn.
//! * Junction components that no segment reaches are dropped (no lanes).
//!
//! # Lanes (right-hand traffic)
//!
//! Each segment gets two lanes, one per direction. A lane runs parallel to the road centre
//! line, offset by a quarter of the road width to the **right** of its direction of travel
//! (driving towards +X the right is +Z; towards -Z it is +X). It starts where the segment
//! leaves its start node and ends where it enters its end node: on the edge of a junction
//! rectangle, or at the centre of a dead-end node. So between the end of a lane and the start
//! of any lane leaving its end node, the straight segment stays inside the node area (a
//! rectangle of road): that is the path a driver takes through a junction or for a U-turn.
//!
//! # Units and layout (`e_assets.h`)
//!
//! Positions are `uint16_t` in units of 1/16 m (`E_ROAD_POS_SHIFT` 4, up to 4096 m); lane
//! directions are unit vectors in Q14; headings are `e_angle`s (0 faces -Z, counter-clockwise
//! seen from above). Nodes are sorted by (z, x); lanes are sorted by start node then heading,
//! so the lanes leaving a node are contiguous: `lanes[first_lane .. first_lane + nout]`.
//!
//! One file per step: [`cells`] (classes and rectangles), [`segments`] (nodes and lanes) and
//! [`graph`] (order, units, components).

mod cells;
mod graph;
mod segments;
#[cfg(test)]
mod tests;

use anyhow::{Result, bail};

use crate::ir::{CELL_SIZE_M, CHUNK_CELLS, IrMap, IrRoads, ROAD_POS_ONE};

use self::cells::Cells;

/// Widest road, in cells (`E_ROAD_MAX_WIDTH_CELLS`): a run across a road longer than this is a
/// junction.
const MAX_ROAD_WIDTH_CELLS: usize = 8;
/// Longest lane (`E_ROAD_MAX_LANE`), in metres: bounds the engine's integer arithmetic.
const MAX_LANE_M: i64 = 1024;
/// Road position units per cell.
const CELL: i64 = (CELL_SIZE_M as i64) * ROAD_POS_ONE;

/// Headings (`e_angle`) of the four axis directions.
const HEADING_NORTH: u16 = 0x0000; // -Z
const HEADING_WEST: u16 = 0x4000; // -X
const HEADING_SOUTH: u16 = 0x8000; // +Z
const HEADING_EAST: u16 = 0xC000; // +X

/// Builds the road graph of `map`, whose road cells are those with ground material `road`
/// (`None`: no ground is named `road`, the graph is empty).
pub fn build(map: &IrMap, road: Option<u8>) -> Result<IrRoads> {
    let Some(road) = road else { return Ok(IrRoads::default()) };
    let w = usize::from(map.cw) * CHUNK_CELLS;
    let h = usize::from(map.ch) * CHUNK_CELLS;
    if (w.max(h) as i64) * CELL > i64::from(u16::MAX) {
        bail!(
            "roads: the map is {w}x{h} cells, too large for 16-bit road positions (at most {} \
             cells a side)",
            i64::from(u16::MAX) / CELL
        );
    }
    let is_road = (0..w * h)
        .map(|i| map.cell((i % w) as i64, (i / w) as i64).is_some_and(|c| c.ground == road))
        .collect();
    let cells = Cells::new(w, h, is_road)?;
    graph::finish(&segments::build(&cells)?)
}
