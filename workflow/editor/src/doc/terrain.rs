//! Shaping and painting the terrain of a scene. A stroke of the brush works on a copy of the
//! grids, so that rounding to the height steps does not add up.

use std::sync::Arc;

use glam::Vec2;
use quart16_formats::terrain::{
    CELL_M, SCENE_FLAG_NO_DRAW, SCENE_FLAG_WATER, STEP_M, TerrainGrids,
};
use quart16_formats::{CHUNK_CELLS, scene::MAX_CHUNKS};

/// Sloped cells a chunk may have (`docs/formats.md` §4.1).
pub const MAX_SLOPES: usize = 256;
/// Entries of `terrain.materials`.
const MAX_MATERIALS: usize = 256;
/// Share of the way a dab of smoothing goes.
const SMOOTH: f32 = 0.5;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Mode {
    Raise,
    Lower,
    Smooth,
    Flatten,
    /// Puts what the brush covers at [`Brush::height`] at once, with no falloff: the cells
    /// (or the points, welded) inside its radius, and the cell under its centre.
    Height,
}

impl Mode {
    pub const ALL: [(Mode, &str); 5] = [
        (Mode::Raise, "Raise"),
        (Mode::Lower, "Lower"),
        (Mode::Smooth, "Smooth"),
        (Mode::Flatten, "Flatten"),
        (Mode::Height, "Set height"),
    ];
}

#[derive(Debug, Clone, Copy)]
pub struct Brush {
    pub mode: Mode,
    /// Metres.
    pub radius: f32,
    /// What a dab adds at its centre, metres.
    pub force: f32,
    /// The corners that meet at a point move together: slopes stay smooth. Otherwise whole
    /// cells move, which makes kerbs and cliffs.
    pub weld: bool,
    /// The height `Mode::Height` sets, metres above the grid's 0 (0 to 63.75, rounded to the
    /// 0.25 m steps).
    pub height: f32,
}

/// 1 at the centre of the brush, 0 at its edge.
fn falloff(d: f32, radius: f32) -> f32 {
    if d >= radius { 0.0 } else { (1.0 + (d / radius * std::f32::consts::PI).cos()) * 0.5 }
}

/// A stroke of the displacement brush, from the press of the button to its release.
#[derive(Clone)]
pub struct Stroke {
    size: [usize; 2],
    /// The height of every corner, in steps and not rounded.
    heights: Vec<[f32; 4]>,
    pub grids: Arc<TerrainGrids>,
    /// The height the stroke flattens to, in steps.
    level: f32,
    pub changed: bool,
}

impl Stroke {
    /// `level` is the height under the mouse, in metres.
    pub fn new(grids: &Arc<TerrainGrids>, size: [usize; 2], level: f32) -> Self {
        let heights = grids.corners.iter().map(|c| c.map(f32::from)).collect();
        let level = (level / STEP_M as f32).round();
        Self { size, heights, grids: grids.clone(), level, changed: false }
    }

    /// The corners that meet at a point of the grid.
    fn around(&self, x: usize, z: usize) -> impl Iterator<Item = (usize, usize)> + use<> {
        let [w, h] = self.size;
        [(0, 0, 0), (1, 0, 1), (0, 1, 2), (1, 1, 3)].into_iter().filter_map(move |(dx, dz, k)| {
            // The corner `k` of the cell this point is the corner of.
            let (cx, cz) = (x.checked_sub(dx)?, z.checked_sub(dz)?);
            (cx < w && cz < h).then_some((cz * w + cx, k))
        })
    }

    fn mean(&self, x: usize, z: usize) -> f32 {
        let (sum, n) =
            self.around(x, z).fold((0.0, 0.0), |(s, n), (i, k)| (s + self.heights[i][k], n + 1.0));
        sum / f32::max(n, 1.0)
    }

    fn cell_mean(&self, x: usize, z: usize) -> f32 {
        self.heights[z * self.size[0] + x].iter().sum::<f32>() / 4.0
    }

    /// The mean of the neighbours of a point (or of a cell) inside `w` x `h` of them.
    fn smooth(
        &self,
        x: usize,
        z: usize,
        w: usize,
        h: usize,
        f: impl Fn(usize, usize) -> f32,
    ) -> f32 {
        let (mut sum, mut n) = (0.0, 0.0);
        for nz in z.saturating_sub(1)..=(z + 1).min(h - 1) {
            for nx in x.saturating_sub(1)..=(x + 1).min(w - 1) {
                sum += f(nx, nz);
                n += 1.0;
            }
        }
        sum / n
    }

    /// One dab of the brush at a point of the map, metres.
    pub fn dab(&mut self, b: &Brush, at: Vec2) {
        let [w, h] = self.size;
        let cell = CELL_M as f32;
        let force = b.force / STEP_M as f32;
        // Points of the grid when welded, centres of the cells otherwise.
        let (nx, nz, off) = if b.weld { (w + 1, h + 1, 0.0) } else { (w, h, 0.5) };
        let first = ((at - b.radius) / cell - off).floor().max(Vec2::ZERO);
        let last = ((at + b.radius) / cell - off).ceil();
        let range = |a: f32, z: f32, n: usize| a as usize..((z.max(0.0) as usize) + 1).min(n);
        let before = self.clone();
        let height = b.mode == Mode::Height;
        let under = (at / cell).floor();
        for z in range(first.y, last.y, nz) {
            for x in range(first.x, last.x, nx) {
                let p = (Vec2::new(x as f32, z as f32) + off) * cell;
                let k = match height {
                    // A hard edge, and the cell under the mouse even with a small radius.
                    true => {
                        let here = !b.weld && Vec2::new(x as f32, z as f32) == under;
                        f32::from(u8::from(here || p.distance(at) < b.radius))
                    }
                    false => falloff(p.distance(at), b.radius),
                };
                if k == 0.0 {
                    continue;
                }
                let target = match b.mode {
                    Mode::Raise | Mode::Lower => 0.0,
                    Mode::Flatten => self.level,
                    Mode::Height => (b.height / STEP_M as f32).round(),
                    Mode::Smooth if b.weld => before.smooth(x, z, nx, nz, |x, z| before.mean(x, z)),
                    Mode::Smooth => before.smooth(x, z, nx, nz, |x, z| before.cell_mean(x, z)),
                };
                let new = |v: f32| match b.mode {
                    Mode::Raise => v + force * k,
                    Mode::Lower => v - force * k,
                    Mode::Smooth => v + (target - v) * SMOOTH * k,
                    // At most one dab's worth at a time, like the others.
                    Mode::Flatten => v + (target - v).clamp(-force * k, force * k),
                    Mode::Height => target,
                };
                let mut set = |i: usize, k: usize| {
                    let v = &mut self.heights[i][k];
                    *v = new(*v).clamp(0.0, 255.0);
                };
                match b.weld {
                    true => before.around(x, z).for_each(|(i, k)| set(i, k)),
                    false => (0..4).for_each(|k| set(z * w + x, k)),
                }
            }
        }
        let corners: Vec<[u8; 4]> =
            self.heights.iter().map(|c| c.map(|v| v.round() as u8)).collect();
        if corners != self.grids.corners {
            self.grids = Arc::new(TerrainGrids { corners, ..(*self.grids).clone() });
            self.changed = true;
        }
    }
}

/// What the texture tool paints cells with.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Paint {
    /// A material; `water` sets the cells' water flag, or clears it.
    Material { name: String, water: bool },
    /// Not drawn: an object covers the cell (the water flag stays).
    NoDraw,
}

/// The cells a brush covers: the one under its centre, and those whose centre is inside.
fn covered([w, h]: [usize; 2], at: Vec2, radius: f32) -> Vec<usize> {
    let cell = CELL_M as f32;
    let under = (at / cell).floor();
    (0..w * h)
        .filter(|i| {
            let c = Vec2::new((i % w) as f32, (i / w) as f32);
            c == under || ((c + 0.5) * cell).distance(at) < radius
        })
        .collect()
}

/// Paints cells. `materials` is the scene's list, completed when needed. Returns whether
/// something changed.
pub fn paint(
    grids: &mut Arc<TerrainGrids>,
    materials: &mut Vec<String>,
    size: [usize; 2],
    at: Vec2,
    radius: f32,
    what: &Paint,
) -> bool {
    let cells = covered(size, at, radius);
    let water = match what {
        Paint::Material { water: true, .. } => SCENE_FLAG_WATER,
        _ => 0,
    };
    let index = match what {
        Paint::NoDraw => None,
        Paint::Material { name: m, .. } => match materials.iter().position(|x| x == m) {
            Some(i) => Some(i as u8),
            None if cells.is_empty() || materials.len() >= MAX_MATERIALS => return false,
            None => {
                materials.push(m.clone());
                Some((materials.len() - 1) as u8)
            }
        },
    };
    let same = |g: &TerrainGrids, i: usize| match index {
        Some(m) => {
            g.ground[i] == m && g.flags[i] & (SCENE_FLAG_NO_DRAW | SCENE_FLAG_WATER) == water
        }
        None => g.flags[i] & SCENE_FLAG_NO_DRAW != 0,
    };
    if cells.iter().all(|&i| same(grids, i)) {
        return false;
    }
    let g = Arc::make_mut(grids);
    for i in cells {
        match index {
            Some(m) => {
                g.ground[i] = m;
                g.flags[i] = (g.flags[i] & !(SCENE_FLAG_NO_DRAW | SCENE_FLAG_WATER)) | water;
            }
            None => g.flags[i] |= SCENE_FLAG_NO_DRAW,
        }
    }
    true
}

/// Paints the walk grid. Returns whether something changed.
pub fn paint_walk(
    grids: &mut Arc<TerrainGrids>,
    size: [usize; 2],
    at: Vec2,
    radius: f32,
    value: u8,
) -> bool {
    let cells = covered(size, at, radius);
    if cells.iter().all(|&i| grids.walk[i] == value) {
        return false;
    }
    let g = Arc::make_mut(grids);
    cells.into_iter().for_each(|i| g.walk[i] = value);
    true
}

/// Gives a value of the walk grid to every cell of a material. Returns whether something changed.
pub fn fill_walk(grids: &mut Arc<TerrainGrids>, materials: &[String], m: &str, value: u8) -> bool {
    let Some(k) = materials.iter().position(|x| x == m) else { return false };
    let is = |g: &TerrainGrids, i: usize| usize::from(g.ground[i]) == k && g.walk[i] != value;
    if !(0..grids.ground.len()).any(|i| is(grids, i)) {
        return false;
    }
    let g = Arc::make_mut(grids);
    for i in 0..g.ground.len() {
        if is(g, i) {
            g.walk[i] = value;
        }
    }
    true
}

/// The cell at a point of the map.
pub fn cell_at([w, h]: [usize; 2], at: Vec2) -> Option<usize> {
    let c = (at / CELL_M as f32).floor();
    let inside = c.x >= 0.0 && c.y >= 0.0 && c.x < w as f32 && c.y < h as f32;
    inside.then(|| c.y as usize * w + c.x as usize)
}

/// A triangle of the cell rises more than 45 degrees: a wall, going up.
pub fn steep(c: [u8; 4]) -> bool {
    let k = (STEP_M / CELL_M) as f32;
    let d = |a: u8, b: u8| (f32::from(a) - f32::from(b)) * k;
    let [nw, ne, sw, se] = c;
    [[d(ne, nw), d(se, ne)], [d(se, sw), d(sw, nw)]].iter().any(|[x, z]| x * x + z * z > 1.0)
}

/// The most sloped cells a chunk has.
pub fn most_slopes(g: &TerrainGrids, [w, h]: [usize; 2]) -> usize {
    let n = CHUNK_CELLS;
    let mut count = vec![0; (w / n) * (h / n)];
    for (i, c) in g.corners.iter().enumerate() {
        if c.iter().any(|v| v != &c[0]) {
            count[(i / w / n) * (w / n) + (i % w) / n] += 1;
        }
    }
    debug_assert!(count.len() <= MAX_CHUNKS);
    count.into_iter().max().unwrap_or(0)
}

#[cfg(test)]
mod tests {
    use super::*;

    const SIZE: [usize; 2] = [16, 16];

    fn flat(h: u8) -> Arc<TerrainGrids> {
        let n = SIZE[0] * SIZE[1];
        Arc::new(TerrainGrids {
            ground: vec![0; n],
            corners: vec![[h; 4]; n],
            flags: vec![0; n],
            walk: vec![0; n],
        })
    }

    fn brush(mode: Mode) -> Brush {
        Brush { mode, radius: 6.0, force: 1.0, weld: true, height: 3.0 }
    }

    #[test]
    fn setting_a_height_puts_the_cells_at_it() {
        // Unwelded, a small radius: the cell under the mouse alone, all four corners at 3 m.
        let mut s = Stroke::new(&flat(8), SIZE, 2.0);
        let b = Brush { weld: false, radius: 1.0, ..brush(Mode::Height) };
        s.dab(&b, Vec2::new(16.5, 16.5));
        assert_eq!(s.grids.corners[8 * 16 + 8], [12; 4], "3 m");
        let changed = s.grids.corners.iter().filter(|c| **c != [8; 4]).count();
        assert_eq!(changed, 1);
        // Welded: the points inside the radius, at once, lower as well as higher.
        let b = Brush { height: 0.5, ..brush(Mode::Height) };
        s.dab(&b, Vec2::new(16.0, 16.0));
        assert_eq!(s.grids.corners[8 * 16 + 8][0], 2, "0.5 m");
        assert!(welded(&s.grids));
    }

    /// Every corner that meets at a point has the same height.
    fn welded(g: &TerrainGrids) -> bool {
        let w = SIZE[0];
        (0..w * SIZE[1]).all(|i| {
            let c = g.corners[i];
            (i % w + 1 == w || {
                let e = g.corners[i + 1];
                (c[1], c[3]) == (e[0], e[2])
            }) && (i / w + 1 == SIZE[1] || {
                let s = g.corners[i + w];
                (c[2], c[3]) == (s[0], s[1])
            })
        })
    }

    #[test]
    fn raising_makes_a_smooth_hill_and_lowering_undoes_it() {
        let mut s = Stroke::new(&flat(16), SIZE, 4.0);
        let at = Vec2::new(16.0, 16.0);
        s.dab(&brush(Mode::Raise), at);
        assert!(s.changed && welded(&s.grids));
        assert_eq!(s.grids.corners[8 * 16 + 8][0], 20, "1 m at the centre");
        assert_eq!(s.grids.corners[0], [16; 4], "nothing outside of the radius");
        s.dab(&brush(Mode::Lower), at);
        assert_eq!(*s.grids, *flat(16));
    }

    #[test]
    fn small_forces_add_up() {
        let mut s = Stroke::new(&flat(16), SIZE, 4.0);
        let b = Brush { force: 0.05, ..brush(Mode::Raise) };
        for _ in 0..20 {
            s.dab(&b, Vec2::new(16.0, 16.0));
        }
        assert_eq!(s.grids.corners[8 * 16 + 8][0], 20);
    }

    #[test]
    fn unwelded_cells_make_steps_and_heights_stay_in_range() {
        let mut s = Stroke::new(&flat(16), SIZE, 4.0);
        let b = Brush { weld: false, ..brush(Mode::Raise) };
        s.dab(&b, Vec2::new(17.0, 17.0));
        assert!(s.grids.corners.iter().all(|c| c.iter().all(|v| *v == c[0])), "flat cells");
        assert!(!welded(&s.grids));
        for _ in 0..100 {
            s.dab(&b, Vec2::new(17.0, 17.0));
        }
        assert_eq!(s.grids.corners[8 * 16 + 8], [255; 4]);
        let mut s = Stroke::new(&flat(2), SIZE, 0.0);
        for _ in 0..10 {
            s.dab(&brush(Mode::Lower), Vec2::new(0.0, 0.0));
        }
        assert_eq!(s.grids.corners[0][0], 0);
    }

    #[test]
    fn smoothing_lowers_a_peak_and_flattening_reaches_its_level() {
        let mut g = (*flat(16)).clone();
        for (x, z, k) in [(8, 8, 0), (7, 8, 1), (8, 7, 2), (7, 7, 3)] {
            g.corners[z * 16 + x][k] = 40;
        }
        let g = Arc::new(g);
        let mut s = Stroke::new(&g, SIZE, 4.0);
        s.dab(&brush(Mode::Smooth), Vec2::new(16.0, 16.0));
        let top = s.grids.corners[8 * 16 + 8][0];
        assert!((17..40).contains(&top) && welded(&s.grids), "{top}");
        let mut s = Stroke::new(&g, SIZE, 4.0);
        for _ in 0..40 {
            s.dab(&brush(Mode::Flatten), Vec2::new(16.0, 16.0));
        }
        assert_eq!(*s.grids, *flat(16));
    }

    #[test]
    fn painting_covers_cells_and_completes_the_list_of_materials() {
        let mut g = flat(16);
        let mut list = vec!["road".to_string()];
        let grass = Paint::Material { name: "grass".into(), water: false };
        let at = Vec2::new(5.0, 7.0);
        assert!(paint(&mut g, &mut list, SIZE, at, 0.0, &grass));
        assert_eq!(list, ["road", "grass"]);
        assert_eq!(g.ground.iter().filter(|&&m| m == 1).count(), 1);
        assert_eq!(g.ground[cell_at(SIZE, at).unwrap()], 1);
        assert!(!paint(&mut g, &mut list, SIZE, at, 0.0, &grass), "nothing new");
        assert!(paint(&mut g, &mut list, SIZE, at, 3.0, &grass));
        assert_eq!(g.ground.iter().filter(|&&m| m == 1).count(), 9);
        assert!(paint(&mut g, &mut list, SIZE, at, 0.0, &Paint::NoDraw));
        assert_eq!(g.flags[cell_at(SIZE, at).unwrap()], SCENE_FLAG_NO_DRAW);
        assert!(paint(&mut g, &mut list, SIZE, at, 0.0, &grass), "drawn again");
        assert_eq!(g.flags[cell_at(SIZE, at).unwrap()], 0);
        let river = Paint::Material { name: "grass".into(), water: true };
        assert!(paint(&mut g, &mut list, SIZE, at, 0.0, &river), "water");
        assert_eq!(g.flags[cell_at(SIZE, at).unwrap()], SCENE_FLAG_WATER);
        assert!(paint(&mut g, &mut list, SIZE, at, 0.0, &Paint::NoDraw));
        assert_eq!(g.flags[cell_at(SIZE, at).unwrap()], SCENE_FLAG_WATER | SCENE_FLAG_NO_DRAW);
        assert!(paint(&mut g, &mut list, SIZE, at, 0.0, &grass), "dry again");
        assert_eq!(g.flags[cell_at(SIZE, at).unwrap()], 0);
        let outside = Vec2::new(-50.0, 0.0);
        let x = Paint::Material { name: "x".into(), water: false };
        assert!(!paint(&mut g, &mut list, SIZE, outside, 1.0, &x));
        assert_eq!((list.len(), cell_at(SIZE, outside)), (2, None));
    }

    #[test]
    fn steep_cells_are_the_compilers() {
        // 2 m over 2 m is 45 degrees: still walkable; one step more is not.
        assert!(!steep([0, 8, 0, 8]) && steep([0, 9, 0, 9]) && !steep([7; 4]));
        let mut g = (*flat(0)).clone();
        g.corners[3] = [0, 1, 0, 0];
        assert_eq!(most_slopes(&g, SIZE), 1);
    }
}
