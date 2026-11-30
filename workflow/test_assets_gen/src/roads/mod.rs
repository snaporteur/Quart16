//! The traffic and the walkable cells of a map made of orthogonal streets, derived from the
//! materials named `road` and `sidewalk`: what the compiler did up to the assets version 14.
//! Only used to make the files a scene did not have ([`convert`]) and those of the generated
//! maps; an author changes them afterwards as they like.
//!
//! A cell is a **junction** when the runs of road through it are longer than the widest road
//! both ways, else it belongs to an east-west or a north-south road. Junctions become nodes in
//! the middle of their rectangle; roads become links of one lane each way, with a node in the
//! middle of their last square where they stop. A pedestrian crossing is laid on the cells just
//! before each junction of three roads or more, where there is pavement on both sides.

mod cells;

use std::collections::BTreeMap;
use std::path::Path;

use anyhow::{Context, Result, bail};
use serde_json::Value;
use tinyengine_formats::terrain::{
    CELL_M, STEP_M, TerrainGrids, WALK_CROSSING, WALK_NONE, WALK_PAVEMENT,
};
use tinyengine_formats::traffic::{Link, Node, Traffic, units};

use cells::{Cells, Class, Rect};

/// Nodes of a map being made: the rectangle they cover.
struct Builder<'a> {
    cells: &'a Cells,
    traffic: Traffic,
    /// Node of each junction component.
    junctions: BTreeMap<usize, u16>,
    /// Across each end of each link at a junction: the cells of the strip.
    strips: Vec<(u16, Vec<(usize, usize)>)>,
}

/// Derives the traffic and the `walk` grid of a map of `w` x `h` cells.
pub fn derive(
    w: usize,
    h: usize,
    is_road: &dyn Fn(usize) -> bool,
    is_pavement: &dyn Fn(usize) -> bool,
    corners: &[[u8; 4]],
) -> Result<(Traffic, Vec<u8>)> {
    let cells = Cells::new(w, h, (0..w * h).map(is_road).collect())?;
    let mut b = Builder {
        cells: &cells,
        traffic: Traffic::default(),
        junctions: BTreeMap::new(),
        strips: Vec::new(),
    };
    for (i, &(class, r)) in cells.rects.iter().enumerate() {
        if class == Class::Junction {
            let id = b.node(
                (r.x0 + r.x1 + 1) as f64 * CELL_M / 2.0,
                (r.z0 + r.z1 + 1) as f64 * CELL_M / 2.0,
                corners,
            );
            b.junctions.insert(i, id);
        }
    }
    for &(class, r) in &cells.rects {
        if class == Class::Horizontal || class == Class::Vertical {
            b.road(r, class == Class::Horizontal, corners);
        }
    }
    let (mut traffic, strips) = (b.traffic, b.strips);
    let alone: Vec<u16> = (traffic.nodes.iter().map(|n| n.id))
        .filter(|&id| traffic.links_of(id).count() == 0)
        .collect();
    traffic.nodes.retain(|n| !alone.contains(&n.id));

    let mut walk: Vec<u8> =
        (0..w * h).map(|i| if is_pavement(i) { WALK_PAVEMENT } else { WALK_NONE }).collect();
    for (node, strip) in strips {
        let &[(ax, az), .., (bx, bz)] = &strip[..] else { continue };
        let (dx, dz) = (usize::from(ax != bx), usize::from(az != bz));
        let before = ax.checked_sub(dx).zip(az.checked_sub(dz));
        let after = (bx + dx, bz + dz);
        let paved = |c: (usize, usize)| c.0 < w && c.1 < h && is_pavement(c.1 * w + c.0);
        if traffic.links_of(node).count() >= 3 && before.is_some_and(paved) && paved(after) {
            strip.iter().for_each(|&(x, z)| walk[z * w + x] = WALK_CROSSING);
        }
    }
    traffic.check([w, h])?;
    Ok((traffic, walk))
}

impl Builder<'_> {
    fn node(&mut self, x: f64, z: f64, corners: &[[u8; 4]]) -> u16 {
        let id = self.traffic.new_id();
        let cell = (z / CELL_M) as usize * self.cells.w + (x / CELL_M) as usize;
        let y = f64::from(corners[cell].iter().copied().max().unwrap_or(0)) * STEP_M;
        let (x, y, z) = (units(x), units(y), units(z));
        self.traffic.nodes.push(Node { id, flags: 0, x, y, z, radius: 0 });
        id
    }

    /// Adds the link of a straight road, east-west when `horiz`.
    fn road(&mut self, r: Rect, horiz: bool, corners: &[[u8; 4]]) {
        let (a0, a1, c0, c1) =
            if horiz { (r.x0, r.x1, r.z0, r.z1) } else { (r.z0, r.z1, r.x0, r.x1) };
        let (width, len) = (c1 - c0 + 1, a1 - a0 + 1);
        let lim = if horiz { self.cells.w } else { self.cells.h };
        let cell = |a: usize, c: usize| if horiz { (a, c) } else { (c, a) };
        let junction = |a: usize| {
            let (x, z) = cell(a, c0);
            let inside = a < lim && self.cells.is_road(x, z);
            inside.then(|| self.junctions.get(&self.cells.component(x, z)).copied()).flatten()
        };
        let (start, end) = (a0.checked_sub(1).and_then(junction), junction(a1 + 1));
        if start.is_none() && end.is_none() && len <= width {
            return; // too short to drive
        }
        let inset = if start.or(end).is_some() { width.min(len) } else { width.min(len / 2) };
        let across = (c0 + c1 + 1) as f64 * CELL_M / 2.0;
        let mut finish = |found: Option<u16>, along: f64, edge: usize| {
            let Some(j) = found else {
                let (x, z) = if horiz { (along, across) } else { (across, along) };
                return self.node(x, z, corners);
            };
            self.strips.push((j, (c0..=c1).map(|c| cell(edge, c)).collect()));
            j
        };
        let half = inset as f64 * CELL_M / 2.0;
        let a = finish(start, a0 as f64 * CELL_M + half, a0);
        let b = finish(end, (a1 + 1) as f64 * CELL_M - half, a1);
        let lane = units(width as f64 * CELL_M / 2.0) as u8;
        self.traffic.links.push(Link { a, b, ab: 1, ba: 1, width: lane, speed: 0 });
    }
}

/// Makes the traffic and walk files of a scene of version 2, and brings its JSON to version 3:
/// only the two lines concerned change.
pub fn convert(path: &Path) -> Result<()> {
    let text =
        std::fs::read_to_string(path).with_context(|| format!("cannot read {}", path.display()))?;
    let v: Value = serde_json::from_str(&text)?;
    if v["version"] != 2 {
        bail!("{} is of version {}, not 2", path.display(), v["version"]);
    }
    let side = |i: usize| v["size"][i].as_u64().unwrap_or(0) as usize;
    let (w, h) = (side(0), side(1));
    let prefix = path.with_extension("");
    let mut grids = TerrainGrids::load(&prefix, w, h)?;
    let is = |name: &str, i: usize| v["terrain"]["materials"][usize::from(grids.ground[i])] == name;
    let (traffic, walk) = derive(w, h, &|i| is("road", i), &|i| is("sidewalk", i), &grids.corners)?;
    if v["roads"] != false {
        traffic.save(&prefix)?;
    }
    grids.walk = walk;
    grids.save(&prefix, w, h)?;
    let out = text
        .replacen("\"version\": 2", "\"version\": 3", 1)
        .replacen("  \"roads\": true,\n", "", 1)
        .replacen("  \"roads\": false,\n", "", 1);
    std::fs::write(path, out)?;
    println!("{}: {} nodes, {} roads", path.display(), traffic.nodes.len(), traffic.links.len());
    Ok(())
}
