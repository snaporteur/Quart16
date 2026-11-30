//! The road graph of a scene (`e_road_graph`); `roads.rs` builds it.

/// Fractional bits of road positions (`E_ROAD_POS_SHIFT`): 1 unit = 1/16 m.
pub const ROAD_POS_SHIFT: u32 = 4;
/// Road position units per metre.
pub const ROAD_POS_ONE: i64 = 1 << ROAD_POS_SHIFT;
/// Fractional bits of lane directions (`E_ROAD_DIR_SHIFT`): Q14, 1.0 = 16384.
pub const ROAD_DIR_SHIFT: u32 = 14;
/// `E_ROAD_NODE_DEAD_END`: a single road reaches the node, cars turn round there.
pub const NODE_DEAD_END: u8 = 0x01;
/// `E_ROAD_NODE_JUNCTION`: three roads or more meet there.
pub const NODE_JUNCTION: u8 = 0x02;
/// `E_ROAD_NODE_NO_TURNS`: the drivers do not take turns to cross it.
pub const NODE_NO_TURNS: u8 = 0x04;
/// `E_ROAD_NO_LANE`: a lane of a one-way road has no reverse.
pub const NO_LANE: u16 = 0xFFFF;
/// `E_ROAD_NO_ROUTE`: the lane does not lead to the node.
pub const NO_ROUTE: u8 = 0xFF;

/// A point where roads meet, bend or stop (`e_road_node`).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct IrRoadNode {
    /// Position, road position units (1/16 m).
    pub x: u16,
    pub y: u16,
    pub z: u16,
    /// Of the junction, 1/16 m.
    pub radius: u16,
    /// First outgoing lane; the node's lanes are `first_lane .. first_lane + nout`.
    pub first_lane: u16,
    pub nout: u8,
    /// `NODE_*` flags.
    pub flags: u8,
}

/// One lane of a road (`e_road_lane`).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct IrRoadLane {
    /// Start and end points, road position units.
    pub x0: u16,
    pub z0: u16,
    pub x1: u16,
    pub z1: u16,
    pub y0: u16,
    pub y1: u16,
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
    /// A lane of the same road in the other direction, or [`NO_LANE`].
    pub reverse: u16,
    /// Its exits are `exits[first_exit .. first_exit + nexit]`.
    pub first_exit: u16,
    pub nexit: u8,
    /// Road position units.
    pub width: u8,
    /// Limit, m/s; 0: none.
    pub speed: u8,
}

/// The road graph; empty when a scene has no traffic.
#[derive(Debug, Clone, Default)]
pub struct IrRoads {
    pub nodes: Vec<IrRoadNode>,
    pub lanes: Vec<IrRoadLane>,
    /// The exits of every lane, one after the other.
    pub exits: Vec<u16>,
    /// The exit to take, for each lane then each node ([`NO_ROUTE`]: none).
    pub routes: Vec<u8>,
    /// The lanes over each chunk.
    pub chunk_first: Vec<u16>,
    pub chunk_lanes: Vec<u16>,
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

    /// The lanes a driver may take at the end of `lane`.
    pub fn exits(&self, lane: usize) -> &[u16] {
        let l = &self.lanes[lane];
        &self.exits[usize::from(l.first_exit)..][..usize::from(l.nexit)]
    }
}
