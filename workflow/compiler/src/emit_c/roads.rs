//! The road graph of a scene.

use std::fmt::Write as _;

use super::layout::{E_ROAD_GRAPH, E_ROAD_LANE, E_ROAD_NODE};
use super::literals::{rows_array, struct_array};
use crate::ir::{IrRoads, NODE_DEAD_END};

/// The nodes, the lanes and the `e_road_graph` of `r`, with the prefix `p`; nothing when it
/// is empty.
pub(super) fn graph(o: &mut String, p: &str, r: &IrRoads) {
    if r.nodes.is_empty() {
        return;
    }
    let _ = writeln!(
        o,
        "\n/* Road graph (workflow/compiler/src/roads.rs): {} nodes, {} lanes, {} component(s). \
         Positions in 1/16 m,\n * directions Q14, right-hand traffic. A node's outgoing \
         lanes are lanes[first_lane .. first_lane + nout). */",
        r.nodes.len(),
        r.lanes.len(),
        r.components.len()
    );
    let rows: Vec<String> = r
        .nodes
        .iter()
        .map(|n| {
            E_ROAD_NODE.init(&[
                ("x", n.x.to_string()),
                ("y", n.y.to_string()),
                ("z", n.z.to_string()),
                ("radius", n.radius.to_string()),
                ("first_lane", n.first_lane.to_string()),
                ("nout", n.nout.to_string()),
                ("flags", n.flags.to_string()),
            ])
        })
        .collect();
    struct_array(o, &E_ROAD_NODE, &format!("s_{p}road_nodes"), &rows, |i| {
        let n = &r.nodes[i];
        let kind = if n.flags & NODE_DEAD_END != 0 { "dead end" } else { "node" };
        format!("({:.1}, {:.1}) m, {kind}", f64::from(n.x) / 16.0, f64::from(n.z) / 16.0)
    });
    let rows: Vec<String> = r
        .lanes
        .iter()
        .map(|l| {
            E_ROAD_LANE.init(&[
                ("x0", l.x0.to_string()),
                ("z0", l.z0.to_string()),
                ("x1", l.x1.to_string()),
                ("z1", l.z1.to_string()),
                ("y0", l.y0.to_string()),
                ("y1", l.y1.to_string()),
                ("length", l.length.to_string()),
                ("heading", format!("0x{:04X}", l.heading)),
                ("dx", l.dx.to_string()),
                ("dz", l.dz.to_string()),
                ("from", l.from.to_string()),
                ("to", l.to.to_string()),
                ("reverse", l.reverse.to_string()),
                ("first_exit", l.first_exit.to_string()),
                ("nexit", l.nexit.to_string()),
                ("width", l.width.to_string()),
                ("speed", l.speed.to_string()),
                ("pad", "0".into()),
            ])
        })
        .collect();
    struct_array(o, &E_ROAD_LANE, &format!("s_{p}road_lanes"), &rows, |i| {
        let l = &r.lanes[i];
        format!("node {} -> {}, {:.1} m", l.from, l.to, f64::from(l.length) / 16.0)
    });
    let mut array = |ty: &str, name: &str, v: Vec<String>| {
        rows_array(o, ty, &format!("s_{p}road_{name}"), &v, 32);
    };
    array("uint16_t", "exits", r.exits.iter().map(u16::to_string).collect());
    array("uint8_t", "routes", r.routes.iter().map(u8::to_string).collect());
    array("uint16_t", "chunk_first", r.chunk_first.iter().map(u16::to_string).collect());
    array("uint16_t", "chunk_lanes", r.chunk_lanes.iter().map(u16::to_string).collect());
    let graph = E_ROAD_GRAPH.init(&[
        ("nodes", format!("s_{p}road_nodes")),
        ("lanes", format!("s_{p}road_lanes")),
        ("exits", format!("s_{p}road_exits")),
        ("routes", format!("s_{p}road_routes")),
        ("chunk_first", format!("s_{p}road_chunk_first")),
        ("chunk_lanes", format!("s_{p}road_chunk_lanes")),
        ("nnodes", r.nodes.len().to_string()),
        ("nlanes", r.lanes.len().to_string()),
    ]);
    let _ = writeln!(o, "static const e_road_graph s_{p}roads = {graph};");
}
