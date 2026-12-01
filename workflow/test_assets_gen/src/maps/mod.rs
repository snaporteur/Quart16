//! The terrain of every scene, one module per map.
//!
//! A map's size and materials repeat `size` and `terrain.materials` of its scene file, and the
//! buildings and ramps it makes room for are instances written by hand in that file (a cell is
//! 2 m, so cell (x, z) spans 2x..2x+2 and 2z..2z+2 metres): change both together.

mod bends;
mod city;
mod features;
mod test_map;
mod test_room;

use tinyengine_formats::traffic::Traffic;

use crate::terrain::Terrain;

/// Every terrain with its scene name, and its traffic when it is not that of its streets.
pub fn all() -> [(&'static str, Terrain, Option<Traffic>); 5] {
    [
        ("bends", bends::terrain(), Some(bends::traffic())),
        ("city", city::terrain(), None),
        ("features", features::terrain(), None),
        ("test", test_map::terrain(), None),
        ("test_room", test_room::terrain(), None),
    ]
}
