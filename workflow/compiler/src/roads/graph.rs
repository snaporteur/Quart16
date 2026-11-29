//! The raw nodes and lanes → the sorted, quantized [`IrRoads`] and its connected
//! components.

use std::collections::BTreeMap;

use anyhow::{Result, bail};

use super::MAX_LANE_M;
use super::segments::Raw;
use crate::ir::{IrRoadLane, IrRoadNode, IrRoads, NODE_DEAD_END, ROAD_DIR_SHIFT, ROAD_POS_ONE};

/// Sorts and numbers the graph, and fills the nodes' lane ranges.
pub(super) fn finish(raw: &Raw) -> Result<IrRoads> {
    let Raw { nodes, lanes } = raw;
    // Drop the nodes no lane reaches, sort the rest by (z, x), the lanes by (from, heading).
    let mut used = vec![false; nodes.len()];
    for l in lanes {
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
