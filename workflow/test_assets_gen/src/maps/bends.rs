//! A flat map for the traffic tests (`bends.scene`): 64 x 64 cells of concrete, and roads of any
//! angle: a ring of bends, roads across it that meet in the middle, one of them one-way with two
//! lanes, and a dead end at a sharp angle.

use tinyengine_formats::terrain::STEP_M;
use tinyengine_formats::traffic::{LANE_WIDTH, Link, Node, Traffic, units};

use crate::terrain::{Ground, KERB, Terrain};

const SIZE: usize = 64;

/// Places of the nodes, metres: node 1 first.
const NODES: [(f64, f64); 8] = [
    (20.0, 20.0),
    (70.0, 16.0),
    (108.0, 40.0),
    (104.0, 90.0),
    (60.0, 110.0),
    (18.0, 84.0),
    (62.0, 62.0),
    (98.0, 70.0),
];

pub fn terrain() -> Terrain {
    Terrain::new(SIZE, SIZE, &[Ground::Concrete], Ground::Concrete, KERB)
}

pub fn traffic() -> Traffic {
    let y = units(f64::from(KERB) * STEP_M);
    let node = |(i, &(x, z)): (usize, &(f64, f64))| {
        let (x, z) = (units(x), units(z));
        Node { id: i as u16 + 1, flags: 0, x, y, z, radius: 0 }
    };
    let two_ways = [(1, 2), (2, 3), (3, 4), (4, 5), (5, 6), (6, 1), (7, 1), (7, 3), (7, 8)];
    let mut links: Vec<Link> = two_ways
        .iter()
        .map(|&(a, b)| Link { a, b, ab: 1, ba: 1, width: LANE_WIDTH, speed: 0 })
        .collect();
    links.push(Link { a: 5, b: 7, ab: 2, ba: 0, width: 56, speed: 6 });
    Traffic { nodes: NODES.iter().enumerate().map(node).collect(), links }
}
