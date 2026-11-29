//! The city (`city.scene`): 128 x 128 cells (256 m).
//!
//! Five rows of blocks are separated by 8 m east-west roads, inside a ring road around the map.
//! In each row, four north-south roads cut the row into five blocks; their positions change
//! from one row to the next, so north-south roads end in T junctions (a brick bond) and never
//! run straight for more than one row. Four east-west roads are built over for the span of one
//! block (a strip of buildings between two sidewalks), so they end in T junctions too.
//!
//! A block is a ring of sidewalk around an interior covered with buildings or, for the parks,
//! grass with a raised concrete platform reached by a ramp.

use crate::terrain::{Ground, ROAD_HEIGHT, Rect, Terrain};

const SIZE: usize = 128;
const MATERIALS: &[Ground] = &[Ground::Road, Ground::Sidewalk, Ground::Grass, Ground::Concrete];

/// Width of every road, the ring road included, in cells.
const ROAD_WIDTH: usize = 4;
/// Width of the sidewalk around a block.
const SIDEWALK_WIDTH: usize = 2;

/// A row of blocks.
struct Row {
    /// First cell row (north side) and number of cell rows, sidewalks included.
    z: usize,
    depth: usize,
    /// First column of each of the four north-south roads crossing the row, west to east.
    roads: [usize; 4],
}

/// The rows from north to south, a road apart.
const ROWS: [Row; 5] = [
    Row { z: 4, depth: 20, roads: [26, 50, 78, 100] },
    Row { z: 28, depth: 24, roads: [16, 38, 64, 88] },
    Row { z: 56, depth: 18, roads: [28, 52, 76, 102] },
    Row { z: 78, depth: 22, roads: [18, 40, 64, 90] },
    Row { z: 104, depth: 20, roads: [30, 52, 78, 104] },
];

/// A block: the index of its row in [`ROWS`] (0 = north) and its place in the row (0 = west,
/// up to 4).
type Block = (usize, usize);

/// East-west roads built over: the road south of the block's row, along the span of the block.
const BUILT_OVER: [Block; 4] = [(0, 2), (1, 1), (2, 3), (3, 2)];
/// The blocks that are parks instead of buildings.
const PARKS: [Block; 3] = [(2, 0), (1, 4), (4, 2)];

/// Where a park's ramp starts, in cells from the north-west corner of its interior, and the
/// width of the platform it leads to.
const PARK_RAMP_OFFSET: (usize, usize) = (2, 3);
const PARK_PLATFORM_WIDTH: usize = 4;

pub fn terrain() -> Terrain {
    // Everything that is not drawn over below stays road.
    let mut map = Terrain::new(SIZE, SIZE, MATERIALS, Ground::Road, ROAD_HEIGHT);
    for (r, row) in ROWS.iter().enumerate() {
        for (b, area) in blocks(row).into_iter().enumerate() {
            block(&mut map, area, PARKS.contains(&(r, b)));
        }
    }
    for (r, b) in BUILT_OVER {
        build_over_road(&mut map, blocks(&ROWS[r])[b]);
    }
    map
}

/// The five blocks of a row, west to east: what lies between the ring road and the row's four
/// north-south roads.
fn blocks(row: &Row) -> [Rect; 5] {
    let [a, b, c, d] = row.roads;
    let starts = [ROAD_WIDTH, a + ROAD_WIDTH, b + ROAD_WIDTH, c + ROAD_WIDTH, d + ROAD_WIDTH];
    let ends = [a, b, c, d, SIZE - ROAD_WIDTH];
    std::array::from_fn(|i| Rect::new(starts[i]..ends[i], row.z..row.z + row.depth))
}

/// A block over `area`: sidewalk all around, then a park or buildings.
fn block(map: &mut Terrain, area: Rect, park: bool) {
    map.sidewalk(area);
    let inside = area.shrink(SIDEWALK_WIDTH);
    if park {
        map.lawn(inside);
        let (dx, dz) = PARK_RAMP_OFFSET;
        map.ramp_to_platform(inside.x + dx, inside.z + dz, PARK_PLATFORM_WIDTH);
    } else {
        map.under_buildings(inside);
    }
}

/// Closes the road south of `block` along its span: sidewalk across the whole width of the
/// road, with a strip of buildings that leaves a sidewalk at both ends.
fn build_over_road(map: &mut Terrain, block: Rect) {
    let south = block.rows().end;
    let road = Rect::new(block.columns(), south..south + ROAD_WIDTH);
    map.sidewalk(road);
    let ends = SIDEWALK_WIDTH;
    let strip = Rect::new(road.x + ends..road.columns().end - ends, road.rows());
    map.under_buildings(strip);
}
