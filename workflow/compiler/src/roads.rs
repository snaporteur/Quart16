//! The traffic of a scene (`docs/formats.md` §4.3) → the road graph the drivers follow
//! (`e_road_graph`, `e_road_node`, `e_road_lane`).
//!
//! # Lanes (right-hand traffic)
//!
//! Each link gives one lane per direction and per lane of that direction, parallel to the line
//! between its nodes. On a two-way link that line is the middle of the road, and the first lane
//! of a direction is next to it, on the right; the lanes of a one-way link are centred on it.
//! A lane stops at the radius of the node it reaches and starts at the radius of the one it
//! leaves: between the two is the junction, which the driver crosses on its own.
//!
//! # Radius of a node
//!
//! Where two neighbouring links meet at an angle t, the edges of roads of half width w cross at
//! w / tan(t / 2) from the node: w at a right angle, 0 in a straight line. The radius of a node
//! is the largest of those, at most [`MAX_MITER`] half widths, or what the file says. At the
//! end of a road the lanes go up to the node and cars turn round there.
//!
//! # Exits and routes
//!
//! From a lane a driver goes to the lanes of the other links, staying on the first or second
//! lane where it can, and turns back only when there is no other way. Turns sharper than
//! [`SHARPEST`] are left out too where there is another exit: a car would cut the corner. For every lane and node,
//! the routes give the exit that leads there soonest: a driver that goes somewhere reads one
//! byte per junction.
//!
//! # Units and layout (`e_assets.h`)
//!
//! Positions are `uint16_t` in units of 1/16 m; lane directions are unit vectors in Q14;
//! headings are `e_angle`s (0 faces -Z, counter-clockwise seen from above). Nodes are sorted by
//! (z, x), lanes by (start node, heading), so the lanes leaving a node are contiguous.

use std::cmp::Reverse;
use std::collections::{BTreeMap, BinaryHeap};

use anyhow::{Context, Result, bail};

use crate::ir::{
    CHUNK_SIZE_M, IrMap, IrRoadLane, IrRoadNode, IrRoads, NO_LANE, NO_ROUTE, NODE_DEAD_END,
    NODE_JUNCTION, NODE_NO_TURNS, ROAD_DIR_SHIFT, ROAD_POS_ONE,
};
use crate::source::traffic::{self, Link, Node, Traffic};

/// Longest lane (`E_ROAD_MAX_LANE_M`), in metres: bounds the engine's integer arithmetic.
const MAX_LANE_M: f64 = 1024.0;
/// Shortest lane, in metres.
const MIN_LANE_M: f64 = 1.0;
/// Largest computed radius of a node, in half widths of its widest road.
const MAX_MITER: f64 = 3.0;
/// Sharpest turn where there is another way, degrees.
const SHARPEST: f64 = 110.0;
/// Speed of the roads without a limit, m/s: only for choosing the soonest way.
const ROUTE_SPEED: f64 = 10.0;
/// What a junction costs to a route, in seconds.
const ROUTE_NODE_S: f64 = 1.0;
/// Largest route table (one byte per lane and node), bytes: it grows as the square of the
/// roads, so a big network fails here with advice instead of filling the flash.
pub const MAX_ROUTE_BYTES: usize = 2 << 20;

/// A lane before sorting. Positions are in units of 1/16 m, not rounded.
struct Lane {
    a: [f64; 2],
    b: [f64; 2],
    y: [f64; 2],
    from: usize,
    to: usize,
    link: usize,
    /// Its rank in its direction, 0 being the nearest to the middle of the road.
    rank: u8,
}

/// Builds the road graph of a scene.
pub fn build(t: &Traffic, map: &IrMap) -> Result<IrRoads> {
    let mut nodes: Vec<&Node> =
        t.nodes.iter().filter(|n| t.links_of(n.id).next().is_some()).collect();
    nodes.sort_by_key(|n| (n.z, n.x, n.id));
    let index: BTreeMap<u16, usize> = nodes.iter().enumerate().map(|(i, n)| (n.id, i)).collect();
    let radius: Vec<f64> = nodes.iter().map(|n| radius_of(t, n)).collect();

    let mut lanes = Vec::new();
    for (k, l) in t.links.iter().enumerate() {
        let (a, b) = (index[&l.a], index[&l.b]);
        let name = || format!("the road between nodes {} and {}", l.a, l.b);
        let ends = [(a, nodes[a], radius[a]), (b, nodes[b], radius[b])];
        let back = [ends[1], ends[0]];
        for rank in 0..l.ab {
            lanes.push(lane(l, k, rank, ends, l.ba == 0, l.ab).with_context(name)?);
        }
        for rank in 0..l.ba {
            lanes.push(lane(l, k, rank, back, l.ab == 0, l.ba).with_context(name)?);
        }
    }
    let heading = |l: &Lane| heading_of(l.b[0] - l.a[0], l.b[1] - l.a[1]);
    lanes.sort_by_key(|l| (l.from, heading(l), l.link, l.rank));

    let mut out = IrRoads::default();
    for (i, n) in nodes.iter().enumerate() {
        let links = t.links_of(n.id).count();
        let mut flags = match links {
            1 => NODE_DEAD_END,
            2 => 0,
            _ => NODE_JUNCTION,
        };
        if n.flags & traffic::NODE_NO_TURNS != 0 {
            flags |= NODE_NO_TURNS;
        }
        let area = if links == 1 { half_width(t.links_of(n.id)) } else { radius[i] };
        let first = lanes.partition_point(|l| l.from < i);
        let nout = lanes.partition_point(|l| l.from <= i) - first;
        out.nodes.push(IrRoadNode {
            x: n.x,
            y: n.y,
            z: n.z,
            radius: area.round().min(f64::from(u16::MAX)) as u16,
            first_lane: first as u16,
            nout: nout as u8,
            flags,
        });
    }
    let size = [map.cw, map.ch].map(|c| f64::from(c) * CHUNK_SIZE_M * traffic::UNITS);
    for l in &lanes {
        let src = &t.links[l.link];
        let name = || format!("the road between nodes {} and {}", src.a, src.b);
        for p in [l.a, l.b] {
            if (0..2).any(|k| p[k] < 0.0 || p[k] >= size[k]) {
                bail!("{}: a lane goes out of the map", name());
            }
        }
        out.lanes.push(quantized(l, &lanes, src).with_context(name)?);
    }
    for i in 0..lanes.len() {
        let exits = exits_of(i, &lanes);
        if exits.is_empty() {
            let n = nodes[lanes[i].to];
            bail!("the cars that arrive at node {} cannot leave it", n.id);
        }
        out.lanes[i].first_exit = out.exits.len() as u16;
        out.lanes[i].nexit = exits.len() as u8;
        out.exits.extend(exits);
    }
    let route_bytes = out.lanes.len() * out.nodes.len();
    if route_bytes > MAX_ROUTE_BYTES {
        bail!(
            "{} lanes x {} nodes make a route table of {} KiB, at most {} KiB: use fewer nodes \
             (a straight road needs none in its middle) or fewer lanes",
            out.lanes.len(),
            out.nodes.len(),
            route_bytes / 1024,
            MAX_ROUTE_BYTES / 1024
        );
    }
    out.routes = routes(&out);
    (out.chunk_first, out.chunk_lanes) = chunk_lists(&lanes, map)?;
    out.components = components(&out);
    Ok(out)
}

/// Half the width of the widest road of a node, 1/16 m.
fn half_width<'a>(links: impl Iterator<Item = &'a Link>) -> f64 {
    links.map(half).fold(0.0, f64::max)
}

fn half(l: &Link) -> f64 {
    let n = if l.ab == 0 || l.ba == 0 {
        f64::from(l.ab + l.ba) / 2.0
    } else {
        f64::from(l.ab.max(l.ba))
    };
    n * f64::from(l.width)
}

/// The radius of a node, 1/16 m (see the module documentation).
fn radius_of(t: &Traffic, n: &Node) -> f64 {
    if n.radius != 0 {
        return f64::from(n.radius);
    }
    let mut around: Vec<(f64, f64)> = (t.links_of(n.id))
        .filter_map(|l| {
            let o = t.node(if l.a == n.id { l.b } else { l.a })?;
            let d = [f64::from(o.x) - f64::from(n.x), f64::from(o.z) - f64::from(n.z)];
            Some((d[1].atan2(d[0]), half(l)))
        })
        .collect();
    if around.len() < 2 {
        return 0.0;
    }
    around.sort_by(|a, b| a.0.total_cmp(&b.0));
    let widest = around.iter().map(|a| a.1).fold(0.0, f64::max);
    (0..around.len())
        .map(|i| {
            let (a, b) = (around[i], around[(i + 1) % around.len()]);
            let angle = (b.0 - a.0).rem_euclid(std::f64::consts::TAU);
            if angle >= std::f64::consts::PI - 1e-6 {
                return 0.0;
            }
            a.1.max(b.1) / (angle / 2.0).tan()
        })
        .fold(0.0, f64::max)
        .min(MAX_MITER * widest)
}

/// Lane `rank` of `n` in the direction of a link from `ends[0]` to `ends[1]`.
fn lane(
    l: &Link,
    link: usize,
    rank: u8,
    ends: [(usize, &Node, f64); 2],
    one_way: bool,
    n: u8,
) -> Result<Lane> {
    let [(from, p, ra), (to, q, rb)] = ends;
    let (dx, dz) = (f64::from(q.x) - f64::from(p.x), f64::from(q.z) - f64::from(p.z));
    let len = dx.hypot(dz);
    let lane_m = (len - ra - rb) / traffic::UNITS;
    if lane_m < MIN_LANE_M {
        bail!(
            "{:.1} m long, of which {:.1} m are inside its junctions: move the nodes apart, or \
             give them a smaller radius",
            len / traffic::UNITS,
            (ra + rb) / traffic::UNITS
        );
    }
    if lane_m > MAX_LANE_M {
        bail!("{lane_m:.0} m long, at most {MAX_LANE_M} m: add a node in the middle");
    }
    let (dx, dz) = (dx / len, dz / len);
    let middle = if one_way { f64::from(n) / 2.0 } else { 0.0 };
    let off = (f64::from(rank) + 0.5 - middle) * f64::from(l.width);
    // The right of (dx, dz), X east and Z south, is (-dz, dx).
    let at = |s: f64| [f64::from(p.x) + dx * s - dz * off, f64::from(p.z) + dz * s + dx * off];
    let y = |s: f64| f64::from(p.y) + (f64::from(q.y) - f64::from(p.y)) * s / len;
    let (s0, s1) = (ra, len - rb);
    Ok(Lane { a: at(s0), b: at(s1), y: [y(s0), y(s1)], from, to, link, rank })
}

/// The `e_angle` of a direction: forward is (-sin, -cos).
fn heading_of(dx: f64, dz: f64) -> u16 {
    let turns = (-dx).atan2(-dz) / std::f64::consts::TAU;
    (turns.rem_euclid(1.0) * 65536.0).round() as u32 as u16
}

/// The lane of the contract, its exits left out.
fn quantized(l: &Lane, lanes: &[Lane], src: &Link) -> Result<IrRoadLane> {
    let q = |v: f64| -> Result<u16> {
        let v = v.round();
        if !(0.0..=65535.0).contains(&v) {
            bail!("position {v} out of range");
        }
        Ok(v as u16)
    };
    let (x0, z0, x1, z1) = (q(l.a[0])?, q(l.a[1])?, q(l.b[0])?, q(l.b[1])?);
    // From the rounded ends: the point at `length` is exactly the end.
    let (dx, dz) = (f64::from(x1) - f64::from(x0), f64::from(z1) - f64::from(z0));
    let length = dx.hypot(dz);
    let one = f64::from(1u32 << ROAD_DIR_SHIFT);
    let reverse = (0..lanes.len())
        .filter(|&i| lanes[i].link == l.link && lanes[i].from == l.to)
        .min_by_key(|&i| lanes[i].rank.abs_diff(l.rank));
    Ok(IrRoadLane {
        x0,
        z0,
        x1,
        z1,
        y0: q(l.y[0])?,
        y1: q(l.y[1])?,
        length: length.round() as u16,
        heading: heading_of(dx, dz),
        dx: (dx / length * one).round() as i16,
        dz: (dz / length * one).round() as i16,
        from: l.from as u16,
        to: l.to as u16,
        reverse: reverse.map_or(NO_LANE, |i| i as u16),
        first_exit: 0,
        nexit: 0,
        width: src.width,
        speed: src.speed,
    })
}

/// The lanes a driver may take at the end of lane `i`.
fn exits_of(i: usize, lanes: &[Lane]) -> Vec<u16> {
    let l = &lanes[i];
    let out: Vec<usize> = (0..lanes.len()).filter(|&o| lanes[o].from == l.to).collect();
    let pick = |other: bool| -> Vec<u16> {
        let of = |o: &usize| (lanes[*o].link != l.link) == other;
        (out.iter().filter(|o| of(o)))
            .filter(|&&o| {
                let last = (out.iter().filter(|&&x| lanes[x].link == lanes[o].link))
                    .map(|&x| lanes[x].rank)
                    .max();
                lanes[o].rank == l.rank.min(last.unwrap_or(0))
            })
            .map(|&o| o as u16)
            .collect()
    };
    let mut others = pick(true);
    let dir = |l: &Lane| (l.b[1] - l.a[1]).atan2(l.b[0] - l.a[0]);
    let sharp = |o: &u16| {
        let d = (dir(&lanes[usize::from(*o)]) - dir(l)).rem_euclid(std::f64::consts::TAU);
        d.min(std::f64::consts::TAU - d) > SHARPEST.to_radians()
    };
    if others.iter().any(|o| !sharp(o)) {
        others.retain(|o| !sharp(o));
    }
    if others.is_empty() { pick(false) } else { others }
}

/// `routes[lane * nodes + node]`: the exit of the lane that leads to the node the soonest
/// ([`NO_ROUTE`]: none does). Any exit when the lane ends at the node.
fn routes(g: &IrRoads) -> Vec<u8> {
    let (nl, nn) = (g.lanes.len(), g.nodes.len());
    let cost: Vec<f64> = (g.lanes.iter())
        .map(|l| {
            let speed = if l.speed == 0 { ROUTE_SPEED } else { f64::from(l.speed) };
            f64::from(l.length) / ROAD_POS_ONE as f64 / speed + ROUTE_NODE_S
        })
        .collect();
    let mut before = vec![Vec::new(); nl];
    for i in 0..nl {
        g.exits(i).iter().for_each(|&e| before[usize::from(e)].push(i));
    }
    let mut out = vec![NO_ROUTE; nl * nn];
    for node in 0..nn {
        // Dijkstra from the lanes that end there, backwards. Costs in microseconds, to order.
        let mut best = vec![u64::MAX; nl];
        let mut heap = BinaryHeap::new();
        for (i, l) in g.lanes.iter().enumerate() {
            if usize::from(l.to) == node {
                best[i] = 0;
                out[i * nn + node] = 0;
                heap.push(Reverse((0, i)));
            }
        }
        while let Some(Reverse((c, i))) = heap.pop() {
            if c > best[i] {
                continue;
            }
            for &b in &before[i] {
                let c = c + (cost[i] * 1e6) as u64;
                if c < best[b] {
                    best[b] = c;
                    let e = g.exits(b).iter().position(|&e| usize::from(e) == i);
                    out[b * nn + node] = e.expect("an exit of the lane") as u8;
                    heap.push(Reverse((c, b)));
                }
            }
        }
    }
    out
}

/// The lanes that pass over each chunk: the lanes of chunk `c` are
/// `lanes[first[c] .. first[c + 1]]`.
fn chunk_lists(lanes: &[Lane], map: &IrMap) -> Result<(Vec<u16>, Vec<u16>)> {
    let (cw, ch) = (usize::from(map.cw), usize::from(map.ch));
    let side = CHUNK_SIZE_M * traffic::UNITS;
    let (mut first, mut list) = (vec![0], Vec::new());
    for c in 0..cw * ch {
        let lo = [(c % cw) as f64 * side, (c / cw) as f64 * side];
        for (i, l) in lanes.iter().enumerate() {
            // The part of the lane inside the chunk.
            let (mut t0, mut t1) = (0.0f64, 1.0f64);
            for (k, lo) in lo.into_iter().enumerate() {
                let (p, d) = (l.a[k] - lo, l.b[k] - l.a[k]);
                if d.abs() < 1e-9 {
                    if !(0.0..side).contains(&p) {
                        t1 = -1.0;
                    }
                    continue;
                }
                let (u, v) = (-p / d, (side - p) / d);
                t0 = t0.max(u.min(v));
                t1 = t1.min(u.max(v));
            }
            if t0 <= t1 {
                list.push(i as u16);
            }
        }
        if list.len() > usize::from(u16::MAX) {
            bail!("the lists of the lanes over each chunk exceed 65 535 entries: use fewer lanes");
        }
        first.push(list.len() as u16);
    }
    Ok((first, list))
}

/// Connected components of the node graph (lanes as undirected edges), largest first.
fn components(g: &IrRoads) -> Vec<Vec<u16>> {
    let n = g.nodes.len();
    let mut parent: Vec<usize> = (0..n).collect();
    fn find(p: &mut [usize], mut i: usize) -> usize {
        while p[i] != i {
            p[i] = p[p[i]];
            i = p[i];
        }
        i
    }
    for l in &g.lanes {
        let (a, b) = (find(&mut parent, usize::from(l.from)), find(&mut parent, usize::from(l.to)));
        parent[a] = b;
    }
    let mut groups: BTreeMap<usize, Vec<u16>> = BTreeMap::new();
    for i in 0..n {
        let r = find(&mut parent, i);
        groups.entry(r).or_default().push(i as u16);
    }
    let mut v: Vec<Vec<u16>> = groups.into_values().collect();
    v.sort_by_key(|c| Reverse(c.len()));
    v
}

#[cfg(test)]
mod tests {
    use super::*;

    fn map() -> IrMap {
        IrMap { cw: 4, ch: 4, ..Default::default() }
    }

    /// Nodes at (x, z) metres, identified from 1, and links between them.
    fn traffic(nodes: &[(f64, f64)], links: &[(u16, u16, u8, u8)]) -> Traffic {
        let u = traffic::units;
        let node = |(i, &(x, z)): (usize, &(f64, f64))| Node {
            id: i as u16 + 1,
            flags: 0,
            x: u(x),
            y: 0,
            z: u(z),
            radius: 0,
        };
        let link = |&(a, b, ab, ba): &_| Link { a, b, ab, ba, width: 64, speed: 0 };
        Traffic {
            nodes: nodes.iter().enumerate().map(node).collect(),
            links: links.iter().map(link).collect(),
        }
    }

    fn error(t: &Traffic) -> String {
        format!("{:#}", build(t, &map()).unwrap_err())
    }

    /// A cross: 1 in the middle, 2 north, 3 east, 4 south, 5 west.
    fn cross() -> Traffic {
        traffic(
            &[(64.0, 64.0), (64.0, 8.0), (120.0, 64.0), (64.0, 120.0), (8.0, 64.0)],
            &[(1, 2, 1, 1), (1, 3, 1, 1), (1, 4, 1, 1), (1, 5, 1, 1)],
        )
    }

    #[test]
    fn a_cross_keeps_right_and_stops_at_its_junction() {
        let g = build(&cross(), &map()).unwrap();
        assert_eq!((g.nodes.len(), g.lanes.len(), g.components.len()), (5, 8, 1));
        let m = g.nodes.iter().position(|n| n.flags == NODE_JUNCTION).unwrap();
        assert_eq!((g.nodes[m].radius, g.nodes[m].nout), (64, 4));
        // Leaving the middle to the east: 2 m south of the middle line, 4 m from the node.
        let east = g.out_lanes(m).map(|i| &g.lanes[i]).find(|l| l.heading == 0xC000).unwrap();
        assert_eq!((east.x0, east.z0), (68 * 16, 66 * 16));
        assert_eq!((east.x1, east.z1), (120 * 16, 66 * 16), "up to the end of the road");
        assert_eq!((east.dx, east.dz, east.length), (1 << 14, 0, 52 * 16));
        assert!(g.out_lanes(m).map(|i| g.lanes[i].heading).is_sorted());
        for (i, l) in g.lanes.iter().enumerate() {
            let exits = g.exits(i);
            assert_eq!(exits.len(), if usize::from(l.to) == m { 3 } else { 1 });
            assert!(exits.iter().all(|&e| g.lanes[usize::from(e)].from == l.to));
            assert_eq!(exits.contains(&l.reverse), usize::from(l.to) != m);
        }
    }

    #[test]
    fn roads_have_any_angle_and_bends_are_tighter_than_crossings() {
        let g = build(
            &traffic(&[(10.0, 10.0), (60.0, 40.0), (115.0, 50.0)], &[(1, 2, 1, 1), (2, 3, 1, 1)]),
            &map(),
        )
        .unwrap();
        for l in &g.lanes {
            let h = f64::from(l.heading) / 65536.0 * std::f64::consts::TAU;
            assert!((-h.sin() - f64::from(l.dx) / 16384.0).abs() < 1e-3);
            assert!((-h.cos() - f64::from(l.dz) / 16384.0).abs() < 1e-3);
            let end = f64::from(l.x0) + f64::from(l.length) * f64::from(l.dx) / 16384.0;
            assert!((end - f64::from(l.x1)).abs() < 2.0);
        }
        assert!((1..24).contains(&g.nodes[1].radius), "{}", g.nodes[1].radius);
        let straight =
            traffic(&[(10.0, 10.0), (60.0, 10.0), (110.0, 10.0)], &[(1, 2, 1, 1), (2, 3, 1, 1)]);
        assert_eq!(build(&straight, &map()).unwrap().nodes[1].radius, 0);
    }

    #[test]
    fn one_way_roads_and_several_lanes() {
        // A square driven one way round, on two lanes.
        let t = traffic(
            &[(20.0, 20.0), (100.0, 20.0), (100.0, 100.0), (20.0, 100.0)],
            &[(1, 2, 2, 0), (2, 3, 2, 0), (3, 4, 2, 0), (4, 1, 2, 0)],
        );
        let g = build(&t, &map()).unwrap();
        assert_eq!(g.lanes.len(), 8);
        assert!(g.lanes.iter().all(|l| l.reverse == NO_LANE && l.nexit == 1));
        let top: Vec<_> = g.lanes.iter().filter(|l| l.heading == 0xC000).map(|l| l.z0).collect();
        assert_eq!(top, [18 * 16, 22 * 16], "centred on the line");
        for i in 0..8 {
            // A lane stays a lane.
            let (l, e) = (&g.lanes[i], &g.lanes[usize::from(g.exits(i)[0])]);
            let first = |l: &IrRoadLane| g.nodes[usize::from(l.from)].first_lane;
            let rank = |k: usize, l: &IrRoadLane| k - usize::from(first(l));
            assert_eq!(rank(i, l), rank(usize::from(g.exits(i)[0]), e));
        }
        // Two lanes that become one.
        let t =
            traffic(&[(10.0, 10.0), (60.0, 10.0), (110.0, 10.0)], &[(1, 2, 2, 2), (2, 3, 1, 1)]);
        assert!(build(&t, &map()).unwrap().lanes.iter().all(|l| l.nexit == 1));
    }

    #[test]
    fn routes_lead_everywhere_by_the_soonest_way() {
        let g = build(&cross(), &map()).unwrap();
        let nn = g.nodes.len();
        for start in 0..g.lanes.len() {
            for node in 0..nn {
                let (mut lane, mut steps) = (start, 0);
                while usize::from(g.lanes[lane].to) != node {
                    let e = g.routes[lane * nn + node];
                    lane = usize::from(g.exits(lane)[usize::from(e)]);
                    steps += 1;
                    assert!(steps <= 3, "lane {start} to node {node}");
                }
            }
        }
        // Two ways from 1 to 3: the straight one is slower than the detour when it is limited.
        let mut t = traffic(
            &[(10.0, 10.0), (60.0, 60.0), (110.0, 10.0), (4.0, 10.0)],
            &[(1, 2, 1, 1), (2, 3, 1, 1), (1, 3, 1, 1), (4, 1, 1, 1)],
        );
        t.nodes.iter_mut().for_each(|n| n.radius = 8);
        let next = |t: &Traffic| {
            let g = build(t, &map()).unwrap();
            let at = |x: u16| g.nodes.iter().position(|n| n.x == x * 16).unwrap();
            let lane = g.out_lanes(at(4)).next().unwrap();
            let e = g.routes[lane * g.nodes.len() + at(110)];
            let to = g.lanes[usize::from(g.exits(lane)[usize::from(e)])].to;
            g.nodes[usize::from(to)].x / 16
        };
        assert_eq!(next(&t), 110);
        t.links[2].speed = 3;
        assert_eq!(next(&t), 60);
    }

    #[test]
    fn chunks_list_the_lanes_over_them() {
        let g = build(&cross(), &map()).unwrap();
        assert_eq!(g.chunk_first.len(), 17);
        for c in 0..16usize {
            let list =
                &g.chunk_lanes[usize::from(g.chunk_first[c])..usize::from(g.chunk_first[c + 1])];
            let (x0, z0) = ((c % 4) as u16 * 512, (c / 4) as u16 * 512);
            for (i, l) in g.lanes.iter().enumerate() {
                let inside = (0..=64u32).any(|k| {
                    let at = |a: u16, b: u16| (u32::from(a) * (64 - k) + u32::from(b) * k) / 64;
                    let (x, z) = (at(l.x0, l.x1), at(l.z0, l.z1));
                    (u32::from(x0)..u32::from(x0) + 512).contains(&x)
                        && (u32::from(z0)..u32::from(z0) + 512).contains(&z)
                });
                assert!(!inside || list.contains(&(i as u16)), "lane {i}, chunk {c}");
            }
        }
    }

    #[test]
    fn impossible_roads_are_refused() {
        let t = traffic(&[(10.0, 10.0), (60.0, 10.0)], &[(1, 2, 1, 0)]);
        assert!(error(&t).contains("cannot leave"), "{}", error(&t));
        let mut t = cross();
        t.nodes[1].z = traffic::units(60.0);
        assert!(error(&t).contains("nodes 1 and 2") && error(&t).contains("junctions"));
        let t = traffic(&[(10.0, 1.0), (60.0, 1.0)], &[(1, 2, 1, 1)]);
        assert!(error(&t).contains("out of the map"), "{}", error(&t));
        assert!(build(&Traffic::default(), &map()).unwrap().nodes.is_empty());
    }

    #[test]
    fn more_than_512_nodes_pass_and_the_route_table_is_bounded() {
        let big = IrMap { cw: 32, ch: 32, ..Default::default() };
        // A winding road of 600 nodes, 10 m apart, in rows 40 m apart: 1 198 lanes.
        let nodes: Vec<(f64, f64)> = (0..600)
            .map(|i| {
                let (row, k) = (i / 50, i % 50);
                let col = if row % 2 == 0 { k } else { 49 - k };
                (20.0 + 10.0 * col as f64, 20.0 + 40.0 * row as f64)
            })
            .collect();
        let links: Vec<_> = (1..600u16).map(|i| (i, i + 1, 1, 1)).collect();
        let g = build(&traffic(&nodes, &links), &big).unwrap();
        assert_eq!((g.nodes.len(), g.lanes.len(), g.routes.len()), (600, 1198, 600 * 1198));

        // Grids of n x n two-way streets: 4 n (n - 1) lanes. 27 x 27 (729 nodes, 2 808 lanes,
        // 1 999 KiB of routes) passes; 28 x 28 (784 nodes, 2 315 KiB) is refused.
        let grid = |n: u16| {
            let nodes: Vec<_> = (0..n * n)
                .map(|i| (20.0 + 30.0 * f64::from(i % n), 20.0 + 30.0 * f64::from(i / n)))
                .collect();
            let mut links = Vec::new();
            for i in 0..n * n {
                if i % n + 1 < n {
                    links.push((i + 1, i + 2, 1, 1));
                }
                if i / n + 1 < n {
                    links.push((i + 1, i + 1 + n, 1, 1));
                }
            }
            build(&traffic(&nodes, &links), &big)
        };
        let g = grid(27).unwrap();
        assert_eq!((g.nodes.len(), g.lanes.len()), (729, 2808));
        let e = format!("{:#}", grid(28).unwrap_err());
        assert!(e.contains("route table"), "{e}");
    }
}
