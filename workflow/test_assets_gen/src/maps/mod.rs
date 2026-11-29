//! The terrain of every scene, one module per map.
//!
//! A map's size and materials repeat `size` and `terrain.materials` of its scene file, and the
//! buildings and ramps it makes room for are instances written by hand in that file (a cell is
//! 2 m, so cell (x, z) spans 2x..2x+2 and 2z..2z+2 metres): change both together.

mod city;
mod test_map;
mod test_room;

use crate::terrain::Terrain;

/// Every terrain with its scene name.
pub fn all() -> [(&'static str, Terrain); 3] {
    [("city", city::terrain()), ("test", test_map::terrain()), ("test_room", test_room::terrain())]
}
