//! The small test map (`test.scene`): 32 x 32 cells. Two roads cross in its middle; around
//! them are grass, five buildings, and a ramp up to a platform in the south-east quarter.
//!
//! The host tests rely on this layout.

use crate::terrain::{Ground, KERB, Rect, Terrain};

const SIZE: usize = 32;
const MATERIALS: &[Ground] = &[Ground::Road, Ground::Sidewalk, Ground::Grass, Ground::Concrete];

/// The cells each road covers across, and with its sidewalks.
const ROAD: std::ops::Range<usize> = 14..18;
const ROAD_AND_SIDEWALKS: std::ops::Range<usize> = 12..20;

pub fn terrain() -> Terrain {
    let mut map = Terrain::new(SIZE, SIZE, MATERIALS, Ground::Grass, KERB);

    // Both sidewalks first, so that neither covers the other road.
    map.sidewalk(Rect::new(ROAD_AND_SIDEWALKS, 0..SIZE));
    map.sidewalk(Rect::new(0..SIZE, ROAD_AND_SIDEWALKS));
    map.road(Rect::new(ROAD, 0..SIZE));
    map.road(Rect::new(0..SIZE, ROAD));

    // Under the buildings, clockwise from the north-west one.
    map.under_buildings(Rect::new(4..8, 4..8));
    map.under_buildings(Rect::new(22..25, 6..9));
    map.under_buildings(Rect::new(27..31, 27..31));
    map.under_buildings(Rect::new(8..11, 26..29));
    map.under_buildings(Rect::new(2..6, 22..26));

    map.ramp_to_platform(21, 24, 2);
    map
}
