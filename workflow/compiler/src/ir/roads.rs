//! The road graph of a scene (`e_road_graph`); `roads.rs` builds it.

/// Fractional bits of road positions (`E_ROAD_POS_SHIFT`): 1 unit = 1/16 m.
pub const ROAD_POS_SHIFT: u32 = 4;
/// Road position units per metre.
pub const ROAD_POS_ONE: i64 = 1 << ROAD_POS_SHIFT;
/// Fractional bits of lane directions (`E_ROAD_DIR_SHIFT`): Q14, 1.0 = 16384.
pub const ROAD_DIR_SHIFT: u32 = 14;
/// `E_ROAD_NODE_DEAD_END`: one road leaves the node, the U-turn is the only exit.
pub const NODE_DEAD_END: u8 = 0x01;
/// `E_ROAD_NODE_JUNCTION`: the node is a junction rectangle of the map (not a dead end made
/// from the end of a segment).
pub const NODE_JUNCTION: u8 = 0x02;

/// A junction or a dead end (`e_road_node`).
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

/// One direction of a road segment (`e_road_lane`).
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

/// The road graph; empty when a scene has no road or disables it.
#[derive(Debug, Clone, Default)]
pub struct IrRoads {
    pub nodes: Vec<IrRoadNode>,
    pub lanes: Vec<IrRoadLane>,
    /// Connected components of the graph: the node indices of each, largest first.
    pub components: Vec<Vec<u16>>,
}

impl IrRoads {
    /// Number of nodes with [`NODE_DEAD_END`].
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
