//! Road graph for the traffic AI (`e_road_graph`, `e_road_node`, `e_road_lane`).
//!
//! The graph is derived from the cells whose ground is the one named `road` in the manifest.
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

use std::collections::BTreeMap;

use anyhow::{Result, bail};

use crate::ir::{CELL_SIZE_M, CHUNK_CELLS, IrMap};

/// Fractional bits of road positions (`E_ROAD_POS_SHIFT`): 1 unit = 1/16 m.
pub const ROAD_POS_SHIFT: u32 = 4;
/// Road position units per metre.
pub const ROAD_POS_ONE: i64 = 1 << ROAD_POS_SHIFT;
/// Fractional bits of lane directions (`E_ROAD_DIR_SHIFT`): Q14, 1.0 = 16384.
pub const ROAD_DIR_SHIFT: u32 = 14;
/// Widest road, in cells (`E_ROAD_MAX_WIDTH_CELLS`): a run across a road longer than this is a
/// junction.
pub const MAX_ROAD_WIDTH_CELLS: usize = 8;
/// Longest lane (`E_ROAD_MAX_LANE`), in metres: bounds the engine's integer arithmetic.
pub const MAX_LANE_M: i64 = 1024;
/// `E_ROAD_NODE_DEAD_END`: one road leaves the node, the U-turn is the only exit.
pub const NODE_DEAD_END: u8 = 0x01;
/// `E_ROAD_NODE_JUNCTION`: the node is a junction rectangle of the map (not a dead end made
/// from the end of a segment).
pub const NODE_JUNCTION: u8 = 0x02;

/// Road position units per cell.
const CELL: i64 = (CELL_SIZE_M as i64) * ROAD_POS_ONE;

/// Headings (`e_angle`) of the four axis directions.
pub const HEADING_NORTH: u16 = 0x0000; // -Z
pub const HEADING_WEST: u16 = 0x4000; // -X
pub const HEADING_SOUTH: u16 = 0x8000; // +Z
pub const HEADING_EAST: u16 = 0xC000; // +X

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct IrRoadNode {
    /// Centre, road position units (1/16 m).
    pub x: u16,
    pub z: u16,
    /// Half extents of the node area (junction rectangle or U-turn square), 1/16 m.
    pub hx: u16,
    pub hz: u16,
    /// First outgoing lane; the node's lanes are `first_lane .. first_lane + nout`.
    pub first_lane: u16,
    pub nout: u8,
    /// `NODE_*` flags.
    pub flags: u8,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct IrRoadLane {
    /// Start and end points, road position units.
    pub x0: u16,
    pub z0: u16,
    pub x1: u16,
    pub z1: u16,
    /// Length, road position units.
    pub length: u16,
    /// `e_angle` of a car driving the lane.
    pub heading: u16,
    /// Unit direction, Q14.
    pub dx: i16,
    pub dz: i16,
    /// Start and end nodes.
    pub from: u16,
    pub to: u16,
    /// The lane of the same segment in the other direction.
    pub reverse: u16,
    /// Lane width (half the road width), road position units.
    pub width: u8,
}

#[derive(Debug, Clone, Default)]
pub struct IrRoads {
    pub nodes: Vec<IrRoadNode>,
    pub lanes: Vec<IrRoadLane>,
    /// Connected components of the graph: the node indices of each, largest first.
    pub components: Vec<Vec<u16>>,
}

impl IrRoads {
    /// Number of nodes with `NODE_DEAD_END`.
    pub fn dead_ends(&self) -> usize {
        self.nodes.iter().filter(|n| n.flags & NODE_DEAD_END != 0).count()
    }

    /// The lanes leaving a node.
    pub fn out_lanes(&self, node: usize) -> std::ops::Range<usize> {
        let n = &self.nodes[node];
        usize::from(n.first_lane)..usize::from(n.first_lane) + usize::from(n.nout)
    }

    /// The exits a driver may take at the end of `lane`: the lanes leaving its end node, except
    /// its own reverse (a U-turn) unless that is the only one. Mirrors `e_road_next_lane`.
    pub fn exits(&self, lane: usize) -> Vec<usize> {
        let l = &self.lanes[lane];
        let all: Vec<usize> = self.out_lanes(usize::from(l.to)).collect();
        if all.len() <= 1 {
            return all;
        }
        all.into_iter().filter(|&e| e != usize::from(l.reverse)).collect()
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum Class {
    None,
    Junction,
    Horizontal,
    Vertical,
}

/// Inclusive cell rectangle.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
struct Rect {
    x0: usize,
    z0: usize,
    x1: usize,
    z1: usize,
}

impl Rect {
    fn cells(&self) -> impl Iterator<Item = (usize, usize)> + '_ {
        (self.z0..=self.z1).flat_map(move |z| (self.x0..=self.x1).map(move |x| (x, z)))
    }
}

/// End of a segment: a junction node (index into the junction list) or a dead end.
#[derive(Debug, Clone, Copy)]
enum End {
    Junction(usize),
    DeadEnd,
}

/// A node before sorting: centre and half extents in road units, flags.
#[derive(Debug, Clone, Copy)]
struct RawNode {
    x: i64,
    z: i64,
    hx: i64,
    hz: i64,
    flags: u8,
}

/// A lane before sorting.
#[derive(Debug, Clone, Copy)]
struct RawLane {
    a: (i64, i64),
    b: (i64, i64),
    heading: u16,
    from: usize,
    to: usize,
    width: i64,
    /// Index of the reverse lane in the raw list.
    reverse: usize,
}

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
    let is_road: Vec<bool> = (0..w * h)
        .map(|i| map.cell((i % w) as i64, (i / w) as i64).is_some_and(|c| c.ground == road))
        .collect();
    let at = |x: usize, z: usize| is_road[z * w + x];

    // Run lengths along X and Z.
    let mut hrun = vec![0usize; w * h];
    let mut vrun = vec![0usize; w * h];
    for z in 0..h {
        let mut x = 0;
        while x < w {
            if !at(x, z) {
                x += 1;
                continue;
            }
            let s = x;
            while x < w && at(x, z) {
                x += 1;
            }
            for k in s..x {
                hrun[z * w + k] = x - s;
            }
        }
    }
    for x in 0..w {
        let mut z = 0;
        while z < h {
            if !at(x, z) {
                z += 1;
                continue;
            }
            let s = z;
            while z < h && at(x, z) {
                z += 1;
            }
            for k in s..z {
                vrun[k * w + x] = z - s;
            }
        }
    }
    let class: Vec<Class> = (0..w * h)
        .map(|i| {
            let (hr, vr) = (hrun[i], vrun[i]);
            if !is_road[i] {
                Class::None
            } else if hr > MAX_ROAD_WIDTH_CELLS && vr > MAX_ROAD_WIDTH_CELLS {
                Class::Junction
            } else if vr <= MAX_ROAD_WIDTH_CELLS && hr > vr {
                Class::Horizontal
            } else if hr <= MAX_ROAD_WIDTH_CELLS && vr > hr {
                Class::Vertical
            } else {
                Class::Junction
            }
        })
        .collect();

    // Components of each class, as rectangles.
    let (comp, rects) = components(&class, w, h)?;
    let junctions: Vec<usize> =
        (0..rects.len()).filter(|&i| rects[i].0 == Class::Junction).collect();
    let jindex: BTreeMap<usize, usize> =
        junctions.iter().enumerate().map(|(j, &c)| (c, j)).collect();

    // The junction (index into `junctions`) or dead end beyond one end of a segment: the cells
    // `cells` just beyond it.
    let end_of = |seg: Rect, cells: Vec<Option<(usize, usize)>>| -> Result<End> {
        let mut found: Option<usize> = None;
        let mut road_cells = 0;
        for &(x, z) in cells.iter().flatten() {
            if !at(x, z) {
                continue;
            }
            road_cells += 1;
            let c = comp[z * w + x];
            if rects[c].0 != Class::Junction || found.is_some_and(|f| f != c) {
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
            Some(c) if road_cells == cells.len() => Ok(End::Junction(jindex[&c])),
            Some(_) => bail!(
                "roads: the road segment at cells ({}, {})-({}, {}) only partly meets a junction \
                 (an offset or narrowing road?); fix the map or set roads = false",
                seg.x0,
                seg.z0,
                seg.x1,
                seg.z1
            ),
        }
    };

    let mut nodes: Vec<RawNode> = junctions
        .iter()
        .map(|&c| {
            let r = rects[c].1;
            RawNode {
                x: (r.x0 + r.x1 + 1) as i64 * CELL / 2,
                z: (r.z0 + r.z1 + 1) as i64 * CELL / 2,
                hx: (r.x1 - r.x0 + 1) as i64 * CELL / 2,
                hz: (r.z1 - r.z0 + 1) as i64 * CELL / 2,
                flags: NODE_JUNCTION,
            }
        })
        .collect();
    let mut lanes: Vec<RawLane> = Vec::new();
    for &(cls, r) in &rects {
        if cls == Class::Junction {
            continue;
        }
        // Work in (along, across) coordinates: along X for horizontal roads, along Z for
        // vertical ones.
        let horiz = cls == Class::Horizontal;
        let (a0, a1, c0, c1) =
            if horiz { (r.x0, r.x1, r.z0, r.z1) } else { (r.z0, r.z1, r.x0, r.x1) };
        let width = (c1 - c0 + 1) as i64; // cells
        let len = (a1 - a0 + 1) as i64; // cells
        let beyond = |a: Option<usize>| -> Vec<Option<(usize, usize)>> {
            (c0..=c1)
                .map(|c| {
                    let a = a?;
                    let lim = if horiz { w } else { h };
                    (a < lim).then_some(if horiz { (a, c) } else { (c, a) })
                })
                .collect()
        };
        let start = end_of(r, beyond(a0.checked_sub(1)))?;
        let end = end_of(r, beyond(Some(a1 + 1)))?;
        let both_dead = matches!((start, end), (End::DeadEnd, End::DeadEnd));
        // Length of a dead-end node along the road (cells): a square of the road width, or
        // less on a short segment.
        let inset = if both_dead { width.min(len / 2) } else { width.min(len) };
        if both_dead && len <= width {
            // An isolated stub: too short to drive.
            continue;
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
    }

    // Drop the nodes no lane reaches, sort the rest by (z, x), the lanes by (from, heading).
    let mut used = vec![false; nodes.len()];
    for l in &lanes {
        used[l.from] = true;
        used[l.to] = true;
    }
    let mut order: Vec<usize> = (0..nodes.len()).filter(|&i| used[i]).collect();
    order.sort_by_key(|&i| (nodes[i].z, nodes[i].x));
    if order.len() > usize::from(u16::MAX) || lanes.len() > usize::from(u16::MAX) {
        bail!("roads: too many nodes or lanes for 16-bit indices");
    }
    let mut new_node = vec![usize::MAX; nodes.len()];
    for (k, &i) in order.iter().enumerate() {
        new_node[i] = k;
    }
    let mut lorder: Vec<usize> = (0..lanes.len()).collect();
    lorder.sort_by_key(|&i| (new_node[lanes[i].from], lanes[i].heading));
    let mut new_lane = vec![0usize; lanes.len()];
    for (k, &i) in lorder.iter().enumerate() {
        new_lane[i] = k;
    }

    let q16 = |v: i64| -> Result<u16> {
        u16::try_from(v).map_err(|_| anyhow::anyhow!("roads: position {v} out of range"))
    };
    let mut out = IrRoads::default();
    for &i in &order {
        let n = nodes[i];
        out.nodes.push(IrRoadNode {
            x: q16(n.x)?,
            z: q16(n.z)?,
            hx: q16(n.hx)?,
            hz: q16(n.hz)?,
            first_lane: 0,
            nout: 0,
            flags: n.flags,
        });
    }
    for &i in &lorder {
        let l = lanes[i];
        let (ddx, ddz) = (l.b.0 - l.a.0, l.b.1 - l.a.1);
        let length = ((ddx * ddx + ddz * ddz) as f64).sqrt();
        if length > (MAX_LANE_M * ROAD_POS_ONE) as f64 {
            bail!(
                "roads: a lane is {:.1} m long, more than the {MAX_LANE_M} m the engine allows",
                length / ROAD_POS_ONE as f64
            );
        }
        let one = f64::from(1u32 << ROAD_DIR_SHIFT);
        let width = u8::try_from(l.width).map_err(|_| {
            anyhow::anyhow!("roads: a lane is {} m wide, at most 15.9 m", l.width / ROAD_POS_ONE)
        })?;
        out.lanes.push(IrRoadLane {
            x0: q16(l.a.0)?,
            z0: q16(l.a.1)?,
            x1: q16(l.b.0)?,
            z1: q16(l.b.1)?,
            length: length.round() as u16,
            heading: l.heading,
            dx: (ddx as f64 / length * one).round() as i16,
            dz: (ddz as f64 / length * one).round() as i16,
            from: new_node[l.from] as u16,
            to: new_node[l.to] as u16,
            reverse: new_lane[l.reverse] as u16,
            width,
        });
    }
    for (k, l) in out.lanes.iter().enumerate() {
        let n = &mut out.nodes[usize::from(l.from)];
        if n.nout == 0 {
            n.first_lane = k as u16;
        }
        if n.nout == u8::MAX {
            bail!("roads: a node has more than 255 outgoing lanes");
        }
        n.nout += 1;
    }
    for n in &mut out.nodes {
        if n.nout == 1 {
            n.flags |= NODE_DEAD_END;
        }
    }
    out.components = graph_components(&out);
    Ok(out)
}

/// 4-connected components of the cells of each class except `None`. Returns the component of
/// every cell (`usize::MAX` for `None`) and, per component, its class and bounding rectangle.
/// Fails when a component does not fill its rectangle.
#[allow(clippy::type_complexity)]
fn components(class: &[Class], w: usize, h: usize) -> Result<(Vec<usize>, Vec<(Class, Rect)>)> {
    let mut comp = vec![usize::MAX; w * h];
    let mut rects = Vec::new();
    for start in 0..w * h {
        if class[start] == Class::None || comp[start] != usize::MAX {
            continue;
        }
        let id = rects.len();
        let cls = class[start];
        let mut r = Rect { x0: start % w, z0: start / w, x1: start % w, z1: start / w };
        let mut count = 0usize;
        let mut stack = vec![start];
        comp[start] = id;
        while let Some(i) = stack.pop() {
            count += 1;
            let (x, z) = (i % w, i / w);
            r.x0 = r.x0.min(x);
            r.x1 = r.x1.max(x);
            r.z0 = r.z0.min(z);
            r.z1 = r.z1.max(z);
            let mut push = |j: usize| {
                if class[j] == cls && comp[j] == usize::MAX {
                    comp[j] = id;
                    stack.push(j);
                }
            };
            if x > 0 {
                push(i - 1);
            }
            if x + 1 < w {
                push(i + 1);
            }
            if z > 0 {
                push(i - w);
            }
            if z + 1 < h {
                push(i + w);
            }
        }
        if count != (r.x1 - r.x0 + 1) * (r.z1 - r.z0 + 1) {
            let what = match cls {
                Class::Junction => "junction",
                _ => "road segment",
            };
            let hole = r.cells().find(|&(x, z)| comp[z * w + x] != id).unwrap();
            bail!(
                "roads: the {what} at cells ({}, {})-({}, {}) is not a rectangle (cell ({}, {}) \
                 is not part of it): roads must be straight strips of constant width meeting in \
                 rectangular junctions; fix the map or set roads = false",
                r.x0,
                r.z0,
                r.x1,
                r.z1,
                hole.0,
                hole.1
            );
        }
        rects.push((cls, r));
    }
    Ok((comp, rects))
}

/// Connected components of the node graph (lanes as undirected edges), largest first.
fn graph_components(g: &IrRoads) -> Vec<Vec<u16>> {
    let n = g.nodes.len();
    let mut parent: Vec<usize> = (0..n).collect();
    fn find(p: &mut [usize], mut i: usize) -> usize {
        while p[i] != i {
            p[i] = p[p[i]];
            i = p[i];
        }
        i
    }
    for l in &g.lanes {
        let (a, b) = (find(&mut parent, usize::from(l.from)), find(&mut parent, usize::from(l.to)));
        parent[a] = b;
    }
    let mut groups: BTreeMap<usize, Vec<u16>> = BTreeMap::new();
    for i in 0..n {
        let r = find(&mut parent, i);
        groups.entry(r).or_default().push(i as u16);
    }
    let mut v: Vec<Vec<u16>> = groups.into_values().collect();
    v.sort_by_key(|c| std::cmp::Reverse(c.len()));
    v
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::ir::{IrCell, IrChunk};

    const ROAD: u8 = 0;
    const KERB: u8 = 1;

    /// A one-chunk-per-16-cells map from a picture: `#` is road, anything else a sidewalk.
    fn map(rows: &[&str]) -> IrMap {
        let (w, h) = (rows[0].len(), rows.len());
        let (cw, ch) = (w.div_ceil(CHUNK_CELLS), h.div_ceil(CHUNK_CELLS));
        let mut chunks = vec![
            IrChunk {
                cells: vec![IrCell { height: 1, ground: KERB, flags: 0, slope: 0 }; 256],
                ..Default::default()
            };
            cw * ch
        ];
        for (z, row) in rows.iter().enumerate() {
            for (x, c) in row.bytes().enumerate() {
                if c == b'#' {
                    let k = &mut chunks[(z / 16) * cw + x / 16];
                    k.cells[(z % 16) * 16 + x % 16] =
                        IrCell { height: 0, ground: ROAD, flags: 0, slope: 0 };
                }
            }
        }
        IrMap {
            src_width: w as u32,
            src_height: h as u32,
            cw: cw as u16,
            ch: ch as u16,
            chunks,
            ..Default::default()
        }
    }

    /// A 16 x 16 cross: an east-west road (rows 6-9) and a north-south road (columns 6-9),
    /// both reaching the map edges.
    fn cross() -> IrMap {
        let rows: Vec<String> = (0..16)
            .map(|z| {
                (0..16)
                    .map(|x| if (6..=9).contains(&x) || (6..=9).contains(&z) { '#' } else { '.' })
                    .collect()
            })
            .collect();
        map(&rows.iter().map(String::as_str).collect::<Vec<_>>())
    }

    #[test]
    fn a_cross_has_one_junction_and_four_dead_ends() {
        let g = build(&cross(), Some(ROAD)).unwrap();
        assert_eq!(g.nodes.len(), 5);
        assert_eq!(g.lanes.len(), 8);
        assert_eq!(g.dead_ends(), 4);
        assert_eq!(g.components.len(), 1);
        // The junction is the middle node (sorted by z, then x): centre (16, 16) m, 8 x 8 m.
        let j = &g.nodes[2];
        assert_eq!((j.x, j.z, j.hx, j.hz, j.nout), (256, 256, 64, 64, 4));
        assert_eq!(j.flags, NODE_JUNCTION);
        // The northern dead end: the 4 x 4-cell square at the top of the road, U-turn only.
        let n = &g.nodes[0];
        assert_eq!((n.x, n.z, n.hx, n.hz, n.nout, n.flags), (256, 64, 64, 64, 1, NODE_DEAD_END));
        // The lane from the north dead end runs south, on the west half (right-hand traffic),
        // 2 m west of the centre line, from the dead end's centre to the junction's edge.
        let l = &g.lanes[usize::from(n.first_lane)];
        assert_eq!(l.heading, HEADING_SOUTH);
        assert_eq!((l.x0, l.z0, l.x1, l.z1), (256 - 32, 64, 256 - 32, 192));
        assert_eq!((l.dx, l.dz, l.length, l.width), (0, 16384, 128, 64));
        assert_eq!((l.from, l.to), (0, 2));
        let r = &g.lanes[usize::from(l.reverse)];
        assert_eq!(r.heading, HEADING_NORTH);
        assert_eq!((r.x0, r.z0, r.x1, r.z1), (256 + 32, 192, 256 + 32, 64));
        assert_eq!(usize::from(r.reverse), usize::from(n.first_lane));
    }

    #[test]
    fn exits_skip_the_u_turn_except_at_dead_ends() {
        let g = build(&cross(), Some(ROAD)).unwrap();
        for (i, l) in g.lanes.iter().enumerate() {
            let exits = g.exits(i);
            let to = &g.nodes[usize::from(l.to)];
            if to.flags & NODE_DEAD_END != 0 {
                assert_eq!(exits, [usize::from(l.reverse)]);
            } else {
                assert_eq!(exits.len(), 3);
                assert!(!exits.contains(&usize::from(l.reverse)));
            }
        }
    }

    #[test]
    fn right_hand_offsets() {
        let g = build(&cross(), Some(ROAD)).unwrap();
        for l in &g.lanes {
            let r = &g.lanes[usize::from(l.reverse)];
            // The right of direction (dx, dz) is (-dz, dx); the lane is half a lane apart from
            // the centre line, so a whole lane width (2 x 2 m) from its reverse, on its right.
            let (rx, rz) = (-i64::from(l.dz), i64::from(l.dx));
            let (ox, oz) = (i64::from(l.x0) - i64::from(r.x1), i64::from(l.z0) - i64::from(r.z1));
            assert_eq!((ox << ROAD_DIR_SHIFT, oz << ROAD_DIR_SHIFT), (rx * 64, rz * 64), "{l:?}");
        }
    }

    #[test]
    fn corners_t_junctions_and_loops() {
        // A ring road (4 corners) with a T-junction road going down from its top side.
        let mut rows = vec![String::new(); 32];
        for (z, row) in rows.iter_mut().enumerate() {
            *row = (0..32)
                .map(|x| {
                    let ring = !(4..28).contains(&x) || !(4..28).contains(&z);
                    let stem = (14..18).contains(&x) && z < 20;
                    if ring || stem { '#' } else { '.' }
                })
                .collect();
        }
        let g =
            build(&map(&rows.iter().map(String::as_str).collect::<Vec<_>>()), Some(ROAD)).unwrap();
        // 4 corners, 1 T junction, 1 dead end at the bottom of the stem.
        assert_eq!(g.nodes.len(), 6);
        assert_eq!(g.dead_ends(), 1);
        // 5 ring segments (the top one is split by the T) + the stem.
        assert_eq!(g.lanes.len(), 12);
        assert_eq!(g.components.len(), 1);
        let degrees: Vec<u8> = g.nodes.iter().map(|n| n.nout).collect();
        assert_eq!(degrees, [2, 3, 2, 1, 2, 2]);
    }

    #[test]
    fn components_are_listed() {
        let rows = [
            "####............",
            "####............",
            "####............",
            "####............",
            "####............",
            "####............",
            "####............",
            "####............",
            "####............",
            "####............",
            "................",
            "........########",
            "........########",
            "........########",
            "........########",
            "................",
        ];
        let g = build(&map(&rows), Some(ROAD)).unwrap();
        assert_eq!(g.components.len(), 2);
        assert_eq!(g.dead_ends(), 4);
        assert_eq!(g.lanes.len(), 4);
    }

    #[test]
    fn non_rectangular_roads_fail_clearly() {
        let mut rows: Vec<String> = (0..16)
            .map(|z| (0..16).map(|_| if (6..=9).contains(&z) { '#' } else { '.' }).collect())
            .collect();
        // A narrowing: one cell of the road is a sidewalk.
        rows[6].replace_range(8..9, ".");
        let err = build(&map(&rows.iter().map(String::as_str).collect::<Vec<_>>()), Some(ROAD))
            .unwrap_err()
            .to_string();
        assert!(err.contains("not a rectangle") || err.contains("junction"), "{err}");
    }

    #[test]
    fn no_road_ground_gives_an_empty_graph() {
        let g = build(&cross(), None).unwrap();
        assert!(g.nodes.is_empty() && g.lanes.is_empty() && g.components.is_empty());
    }
}
