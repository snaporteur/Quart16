//! The classified cells → the nodes and lanes of the road graph, not yet sorted.

use std::collections::BTreeMap;

use anyhow::{Result, bail};

use super::cells::{Cells, Class, Rect};
use super::{CELL, HEADING_EAST, HEADING_NORTH, HEADING_SOUTH, HEADING_WEST};
use crate::ir::NODE_JUNCTION;

/// End of a segment: a junction node (index into the junction list) or a dead end.
#[derive(Debug, Clone, Copy)]
enum End {
    Junction(usize),
    DeadEnd,
}

/// A node before sorting: centre and half extents in road units, flags.
#[derive(Debug, Clone, Copy)]
pub(super) struct RawNode {
    pub x: i64,
    pub z: i64,
    pub hx: i64,
    pub hz: i64,
    pub flags: u8,
}

/// A lane before sorting.
#[derive(Debug, Clone, Copy)]
pub(super) struct RawLane {
    /// Start and end points `(x, z)`, road units.
    pub a: (i64, i64),
    pub b: (i64, i64),
    pub heading: u16,
    /// Start and end nodes, in the raw list.
    pub from: usize,
    pub to: usize,
    /// Road units.
    pub width: i64,
    /// Index of the reverse lane in the raw list.
    pub reverse: usize,
}

/// The raw graph.
#[derive(Default)]
pub(super) struct Raw {
    pub nodes: Vec<RawNode>,
    pub lanes: Vec<RawLane>,
}

/// The junction nodes, then for each road segment its dead-end nodes and its two lanes.
pub(super) fn build(cells: &Cells) -> Result<Raw> {
    let junctions: Vec<usize> =
        (0..cells.rects.len()).filter(|&i| cells.rects[i].0 == Class::Junction).collect();
    let jindex: BTreeMap<usize, usize> =
        junctions.iter().enumerate().map(|(j, &c)| (c, j)).collect();
    let nodes = junctions.iter().map(|&c| junction_node(cells.rects[c].1)).collect();
    let mut raw = Raw { nodes, lanes: Vec::new() };
    for &(cls, r) in &cells.rects {
        if cls != Class::Junction {
            segment(cells, &jindex, cls == Class::Horizontal, r, &mut raw)?;
        }
    }
    Ok(raw)
}

fn junction_node(r: Rect) -> RawNode {
    RawNode {
        x: (r.x0 + r.x1 + 1) as i64 * CELL / 2,
        z: (r.z0 + r.z1 + 1) as i64 * CELL / 2,
        hx: (r.x1 - r.x0 + 1) as i64 * CELL / 2,
        hz: (r.z1 - r.z0 + 1) as i64 * CELL / 2,
        flags: NODE_JUNCTION,
    }
}

/// What is beyond one end of the segment `seg`: the cells `beyond` just past it (`None`
/// outside the map). `junctions` maps a component to its junction node.
fn end_of(
    cells: &Cells,
    junctions: &BTreeMap<usize, usize>,
    seg: Rect,
    beyond: Vec<Option<(usize, usize)>>,
) -> Result<End> {
    let mut found: Option<usize> = None;
    let mut road_cells = 0;
    for &(x, z) in beyond.iter().flatten() {
        if !cells.is_road(x, z) {
            continue;
        }
        road_cells += 1;
        let c = cells.component(x, z);
        if cells.rects[c].0 != Class::Junction || found.is_some_and(|f| f != c) {
            bail!(
                "roads: the road segment at cells ({}, {})-({}, {}) ends against cell \
                 ({x}, {z}), which is not part of one junction rectangle covering the whole \
                 road width (an offset or narrowing road?); fix the map or set roads = false",
                seg.x0,
                seg.z0,
                seg.x1,
                seg.z1
            );
        }
        found = Some(c);
    }
    match found {
        None => Ok(End::DeadEnd),
        Some(c) if road_cells == beyond.len() => Ok(End::Junction(junctions[&c])),
        Some(_) => bail!(
            "roads: the road segment at cells ({}, {})-({}, {}) only partly meets a junction \
             (an offset or narrowing road?); fix the map or set roads = false",
            seg.x0,
            seg.z0,
            seg.x1,
            seg.z1
        ),
    }
}

/// Adds the dead-end nodes and the two lanes of the segment `r`, an east-west road when
/// `horiz`.
fn segment(
    cells: &Cells,
    junctions: &BTreeMap<usize, usize>,
    horiz: bool,
    r: Rect,
    raw: &mut Raw,
) -> Result<()> {
    let Raw { nodes, lanes } = raw;
    // Work in (along, across) coordinates: along X for horizontal roads, along Z for
    // vertical ones.
    let (a0, a1, c0, c1) = if horiz { (r.x0, r.x1, r.z0, r.z1) } else { (r.z0, r.z1, r.x0, r.x1) };
    let width = (c1 - c0 + 1) as i64; // cells
    let len = (a1 - a0 + 1) as i64; // cells
    let beyond = |a: Option<usize>| -> Vec<Option<(usize, usize)>> {
        (c0..=c1)
            .map(|c| {
                let a = a?;
                let lim = if horiz { cells.w } else { cells.h };
                (a < lim).then_some(if horiz { (a, c) } else { (c, a) })
            })
            .collect()
    };
    let start = end_of(cells, junctions, r, beyond(a0.checked_sub(1)))?;
    let end = end_of(cells, junctions, r, beyond(Some(a1 + 1)))?;
    let both_dead = matches!((start, end), (End::DeadEnd, End::DeadEnd));
    // Length of a dead-end node along the road (cells): a square of the road width, or
    // less on a short segment.
    let inset = if both_dead { width.min(len / 2) } else { width.min(len) };
    if both_dead && len <= width {
        // An isolated stub: too short to drive.
        return Ok(());
    }
    let centre = (c0 + c1 + 1) as i64 * CELL / 2; // across, road units
    let half_w = width * CELL / 2;
    let mut node_at = |e: End, at_start: bool| -> (usize, i64) {
        match e {
            End::Junction(j) => {
                let edge = if at_start { a0 as i64 * CELL } else { (a1 + 1) as i64 * CELL };
                (j, edge)
            }
            End::DeadEnd => {
                let along = if at_start {
                    a0 as i64 * CELL + inset * CELL / 2
                } else {
                    (a1 + 1) as i64 * CELL - inset * CELL / 2
                };
                let (x, z, hx, hz) = if horiz {
                    (along, centre, inset * CELL / 2, half_w)
                } else {
                    (centre, along, half_w, inset * CELL / 2)
                };
                nodes.push(RawNode { x, z, hx, hz, flags: 0 });
                (nodes.len() - 1, along)
            }
        }
    };
    let (na, pa) = node_at(start, true);
    let (nb, pb) = node_at(end, false);
    if pb <= pa {
        bail!(
            "roads: the road segment at cells ({}, {})-({}, {}) is too short for a lane",
            r.x0,
            r.z0,
            r.x1,
            r.z1
        );
    }
    let off = width * CELL / 4; // a quarter of the road width
    // Forward (towards +along) and backward lanes; right-hand side of travel.
    // Horizontal: +X (east) keeps right at +Z; -X (west) at -Z.
    // Vertical: +Z (south) keeps right at -X; -Z (north) at +X.
    let (fwd_c, back_c, fwd_h, back_h) = if horiz {
        (centre + off, centre - off, HEADING_EAST, HEADING_WEST)
    } else {
        (centre - off, centre + off, HEADING_SOUTH, HEADING_NORTH)
    };
    let pt = |along: i64, across: i64| if horiz { (along, across) } else { (across, along) };
    let i = lanes.len();
    lanes.push(RawLane {
        a: pt(pa, fwd_c),
        b: pt(pb, fwd_c),
        heading: fwd_h,
        from: na,
        to: nb,
        width: half_w,
        reverse: i + 1,
    });
    lanes.push(RawLane {
        a: pt(pb, back_c),
        b: pt(pa, back_c),
        heading: back_h,
        from: nb,
        to: na,
        width: half_w,
        reverse: i,
    });
    Ok(())
}
