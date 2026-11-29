//! Tests of the road graph, on maps drawn as text.

use super::{HEADING_NORTH, HEADING_SOUTH, build};
use crate::ir::{
    CHUNK_CELLS, IrCell, IrChunk, IrMap, NODE_DEAD_END, NODE_JUNCTION, ROAD_DIR_SHIFT,
};

const ROAD: u8 = 0;
const KERB: u8 = 1;

/// A one-chunk-per-16-cells map from a picture: `#` is road, anything else a sidewalk.
fn map(rows: &[&str]) -> IrMap {
    let (w, h) = (rows[0].len(), rows.len());
    let (cw, ch) = (w.div_ceil(CHUNK_CELLS), h.div_ceil(CHUNK_CELLS));
    let mut chunks = vec![
        IrChunk {
            cells: vec![IrCell { height: 1, ground: KERB, flags: 0, slope: 0 }; 256],
            ..Default::default()
        };
        cw * ch
    ];
    for (z, row) in rows.iter().enumerate() {
        for (x, c) in row.bytes().enumerate() {
            if c == b'#' {
                let k = &mut chunks[(z / 16) * cw + x / 16];
                k.cells[(z % 16) * 16 + x % 16] =
                    IrCell { height: 0, ground: ROAD, flags: 0, slope: 0 };
            }
        }
    }
    IrMap {
        src_width: w as u32,
        src_height: h as u32,
        cw: cw as u16,
        ch: ch as u16,
        chunks,
        ..Default::default()
    }
}

/// A 16 x 16 cross: an east-west road (rows 6-9) and a north-south road (columns 6-9),
/// both reaching the map edges.
fn cross() -> IrMap {
    let rows: Vec<String> = (0..16)
        .map(|z| {
            (0..16)
                .map(|x| if (6..=9).contains(&x) || (6..=9).contains(&z) { '#' } else { '.' })
                .collect()
        })
        .collect();
    map(&rows.iter().map(String::as_str).collect::<Vec<_>>())
}

#[test]
fn a_cross_has_one_junction_and_four_dead_ends() {
    let g = build(&cross(), Some(ROAD)).unwrap();
    assert_eq!(g.nodes.len(), 5);
    assert_eq!(g.lanes.len(), 8);
    assert_eq!(g.dead_ends(), 4);
    assert_eq!(g.components.len(), 1);
    // The junction is the middle node (sorted by z, then x): centre (16, 16) m, 8 x 8 m.
    let j = &g.nodes[2];
    assert_eq!((j.x, j.z, j.hx, j.hz, j.nout), (256, 256, 64, 64, 4));
    assert_eq!(j.flags, NODE_JUNCTION);
    // The northern dead end: the 4 x 4-cell square at the top of the road, U-turn only.
    let n = &g.nodes[0];
    assert_eq!((n.x, n.z, n.hx, n.hz, n.nout, n.flags), (256, 64, 64, 64, 1, NODE_DEAD_END));
    // The lane from the north dead end runs south, on the west half (right-hand traffic),
    // 2 m west of the centre line, from the dead end's centre to the junction's edge.
    let l = &g.lanes[usize::from(n.first_lane)];
    assert_eq!(l.heading, HEADING_SOUTH);
    assert_eq!((l.x0, l.z0, l.x1, l.z1), (256 - 32, 64, 256 - 32, 192));
    assert_eq!((l.dx, l.dz, l.length, l.width), (0, 16384, 128, 64));
    assert_eq!((l.from, l.to), (0, 2));
    let r = &g.lanes[usize::from(l.reverse)];
    assert_eq!(r.heading, HEADING_NORTH);
    assert_eq!((r.x0, r.z0, r.x1, r.z1), (256 + 32, 192, 256 + 32, 64));
    assert_eq!(usize::from(r.reverse), usize::from(n.first_lane));
}

#[test]
fn exits_skip_the_u_turn_except_at_dead_ends() {
    let g = build(&cross(), Some(ROAD)).unwrap();
    for (i, l) in g.lanes.iter().enumerate() {
        let exits = g.exits(i);
        let to = &g.nodes[usize::from(l.to)];
        if to.flags & NODE_DEAD_END != 0 {
            assert_eq!(exits, [usize::from(l.reverse)]);
        } else {
            assert_eq!(exits.len(), 3);
            assert!(!exits.contains(&usize::from(l.reverse)));
        }
    }
}

#[test]
fn right_hand_offsets() {
    let g = build(&cross(), Some(ROAD)).unwrap();
    for l in &g.lanes {
        let r = &g.lanes[usize::from(l.reverse)];
        // The right of direction (dx, dz) is (-dz, dx); the lane is half a lane apart from
        // the centre line, so a whole lane width (2 x 2 m) from its reverse, on its right.
        let (rx, rz) = (-i64::from(l.dz), i64::from(l.dx));
        let (ox, oz) = (i64::from(l.x0) - i64::from(r.x1), i64::from(l.z0) - i64::from(r.z1));
        assert_eq!((ox << ROAD_DIR_SHIFT, oz << ROAD_DIR_SHIFT), (rx * 64, rz * 64), "{l:?}");
    }
}

#[test]
fn corners_t_junctions_and_loops() {
    // A ring road (4 corners) with a T-junction road going down from its top side.
    let mut rows = vec![String::new(); 32];
    for (z, row) in rows.iter_mut().enumerate() {
        *row = (0..32)
            .map(|x| {
                let ring = !(4..28).contains(&x) || !(4..28).contains(&z);
                let stem = (14..18).contains(&x) && z < 20;
                if ring || stem { '#' } else { '.' }
            })
            .collect();
    }
    let g = build(&map(&rows.iter().map(String::as_str).collect::<Vec<_>>()), Some(ROAD)).unwrap();
    // 4 corners, 1 T junction, 1 dead end at the bottom of the stem.
    assert_eq!(g.nodes.len(), 6);
    assert_eq!(g.dead_ends(), 1);
    // 5 ring segments (the top one is split by the T) + the stem.
    assert_eq!(g.lanes.len(), 12);
    assert_eq!(g.components.len(), 1);
    let degrees: Vec<u8> = g.nodes.iter().map(|n| n.nout).collect();
    assert_eq!(degrees, [2, 3, 2, 1, 2, 2]);
}

#[test]
fn components_are_listed() {
    let rows = [
        "####............",
        "####............",
        "####............",
        "####............",
        "####............",
        "####............",
        "####............",
        "####............",
        "####............",
        "####............",
        "................",
        "........########",
        "........########",
        "........########",
        "........########",
        "................",
    ];
    let g = build(&map(&rows), Some(ROAD)).unwrap();
    assert_eq!(g.components.len(), 2);
    assert_eq!(g.dead_ends(), 4);
    assert_eq!(g.lanes.len(), 4);
}

#[test]
fn non_rectangular_roads_fail_clearly() {
    let mut rows: Vec<String> = (0..16)
        .map(|z| (0..16).map(|_| if (6..=9).contains(&z) { '#' } else { '.' }).collect())
        .collect();
    // A narrowing: one cell of the road is a sidewalk.
    rows[6].replace_range(8..9, ".");
    let err = build(&map(&rows.iter().map(String::as_str).collect::<Vec<_>>()), Some(ROAD))
        .unwrap_err()
        .to_string();
    assert!(err.contains("not a rectangle") || err.contains("junction"), "{err}");
}

#[test]
fn no_road_ground_gives_an_empty_graph() {
    let g = build(&cross(), None).unwrap();
    assert!(g.nodes.is_empty() && g.lanes.is_empty() && g.components.is_empty());
}
