//! The room behind the test map's door (`test_room.scene`): a bare concrete floor of 16 x 16
//! cells.

use crate::terrain::{Ground, KERB, Terrain};

const SIZE: usize = 16;
const MATERIALS: &[Ground] = &[Ground::Concrete];

pub fn terrain() -> Terrain {
    Terrain::new(SIZE, SIZE, MATERIALS, Ground::Concrete, KERB)
}
