//! A scene's terrain being laid out, and the grids written from it (`docs/formats.md` §4.1).
//!
//! A map starts as one flat surface and is drawn over with the named helpers of [`Terrain`]
//! (roads, sidewalks, buildings, ramps…); a later call covers an earlier one. Coordinates are
//! in cells of 2 m, `x` eastwards and `z` southwards from the north-west corner. Heights are
//! in steps of 0.25 m.

use std::ops::Range;

use tinyengine_formats::traffic::Traffic;

use crate::roads;

/// Height of the road surface.
pub const ROAD_HEIGHT: u8 = 0;
/// Height of everything beside the roads (sidewalks, lawns, building ground): one step up.
pub const KERB: u8 = 1;
/// Height of a raised platform: 2 m above the kerb.
pub const PLATFORM: u8 = KERB + 8;

/// Heights of a ramp at its five cell edges, from the foot (west, on the kerb) to the top
/// (east, level with the platform). Between its ends it runs one step above the straight slope
/// of the `ramp` object's mesh.
const RAMP_PROFILE: [u8; 5] = [KERB, 4, 6, 8, PLATFORM];
/// Cells a ramp covers along `x` (its slope) and along `z`.
const RAMP_LENGTH: usize = RAMP_PROFILE.len() - 1;
const RAMP_WIDTH: usize = 2;

/// A scene's terrain has sides that are multiples of this (one chunk).
const CHUNK: usize = 16;

/// The ground flag "do not draw the cell": an object covers it.
const FLAG_HIDDEN: u8 = 1;

/// The ground materials of the maps. Each map lists the ones it uses in the order of
/// `terrain.materials` in its scene file: that order gives the pixel values of the ground grid.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Ground {
    Road,
    Sidewalk,
    Grass,
    Concrete,
}

/// A rectangle of cells.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Rect {
    /// First column and row.
    pub x: usize,
    pub z: usize,
    /// Number of columns (`x`) and rows (`z`).
    pub width: usize,
    pub depth: usize,
}

impl Rect {
    /// The cells of the columns `x` and the rows `z` (ends excluded).
    pub fn new(x: Range<usize>, z: Range<usize>) -> Self {
        assert!(x.start <= x.end && z.start <= z.end, "a rectangle over {x:?} x {z:?} is reversed");
        Self { x: x.start, z: z.start, width: x.len(), depth: z.len() }
    }

    /// The columns of the rectangle.
    pub fn columns(self) -> Range<usize> {
        self.x..self.x + self.width
    }

    /// The rows of the rectangle.
    pub fn rows(self) -> Range<usize> {
        self.z..self.z + self.depth
    }

    /// The rectangle without a border of `n` cells on each side.
    pub fn shrink(self, n: usize) -> Self {
        assert!(self.width >= 2 * n && self.depth >= 2 * n, "{self:?} has no {n}-cell border");
        Self { x: self.x + n, z: self.z + n, width: self.width - 2 * n, depth: self.depth - 2 * n }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
struct Cell {
    ground: Ground,
    /// Corner heights: north-west, north-east, south-west, south-east.
    corners: [u8; 4],
    /// Not drawn.
    hidden: bool,
}

impl Cell {
    /// A drawn, level cell.
    fn flat(ground: Ground, height: u8) -> Self {
        Self { ground, corners: [height; 4], hidden: false }
    }
}

/// A grey image, one byte per pixel, rows from north to south.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Grid {
    pub width: usize,
    pub height: usize,
    pub pixels: Vec<u8>,
}

impl Grid {
    /// The binary PGM file: `P5`, the size, the maximum value 255, then the pixels.
    pub fn to_pgm(&self) -> Vec<u8> {
        let mut out = format!("P5\n{} {}\n255\n", self.width, self.height).into_bytes();
        out.extend_from_slice(&self.pixels);
        out
    }
}

/// The grids of a terrain, one per file.
pub struct Grids {
    /// One pixel per cell: the index of its ground in the map's materials.
    pub ground: Grid,
    /// A 2 x 2 block per cell: `nw ne` over `sw se`.
    pub heights: Grid,
    /// One pixel per cell; `None` when no cell has a flag (the file is optional).
    pub flags: Option<Grid>,
}

/// The terrain of one scene.
pub struct Terrain {
    materials: &'static [Ground],
    width: usize,
    depth: usize,
    /// Row-major from the north-west cell.
    cells: Vec<Cell>,
}

impl Terrain {
    /// A level terrain of `width` x `depth` cells (multiples of 16, as the size in the scene
    /// file), entirely of `ground` at `height`.
    pub fn new(
        width: usize,
        depth: usize,
        materials: &'static [Ground],
        ground: Ground,
        height: u8,
    ) -> Self {
        assert!(
            width.is_multiple_of(CHUNK) && depth.is_multiple_of(CHUNK),
            "a {width} x {depth} terrain is not made of {CHUNK}-cell chunks"
        );
        let cells = vec![Cell::flat(ground, height); width * depth];
        let mut terrain = Self { materials, width, depth, cells };
        // Filling the whole terrain again checks that its ground is one of the materials.
        terrain.flat(Rect::new(0..width, 0..depth), ground, height);
        terrain
    }

    /// Replaces every cell of `area`; `cell` receives the column counted from the area's west
    /// side.
    fn fill(&mut self, area: Rect, cell: impl Fn(usize) -> Cell) {
        assert!(
            area.columns().end <= self.width && area.rows().end <= self.depth,
            "{area:?} leaves the {} x {} terrain",
            self.width,
            self.depth
        );
        for z in area.rows() {
            for x in area.columns() {
                let c = cell(x - area.x);
                assert!(
                    self.materials.contains(&c.ground),
                    "{:?} is not in the materials of this map",
                    c.ground
                );
                self.cells[z * self.width + x] = c;
            }
        }
    }

    fn flat(&mut self, area: Rect, ground: Ground, height: u8) {
        self.fill(area, |_| Cell::flat(ground, height));
    }

    /// Road surface. The compiler builds the road graph from these cells.
    pub fn road(&mut self, area: Rect) {
        self.flat(area, Ground::Road, ROAD_HEIGHT);
    }

    /// Pavement, on the kerb.
    pub fn sidewalk(&mut self, area: Rect) {
        self.flat(area, Ground::Sidewalk, KERB);
    }

    /// Grass, on the kerb.
    pub fn lawn(&mut self, area: Rect) {
        self.flat(area, Ground::Grass, KERB);
    }

    /// The ground under buildings: concrete on the kerb, not drawn since the buildings cover
    /// it. The buildings themselves are instances of the scene file, which must match.
    pub fn under_buildings(&mut self, area: Rect) {
        self.fill(area, |_| Cell { hidden: true, ..Cell::flat(Ground::Concrete, KERB) });
    }

    /// A ramp rising eastwards to a raised concrete platform. The ramp starts at cell
    /// (`x`, `z`) and covers 4 x 2 cells, not drawn: a `ramp` instance of the scene file covers
    /// them. The platform follows it to the east, `platform_width` cells wide, and reaches one
    /// cell further than the ramp to the north and to the south.
    pub fn ramp_to_platform(&mut self, x: usize, z: usize, platform_width: usize) {
        let ramp = Rect::new(x..x + RAMP_LENGTH, z..z + RAMP_WIDTH);
        self.fill(ramp, |i| {
            let (west, east) = (RAMP_PROFILE[i], RAMP_PROFILE[i + 1]);
            Cell { ground: Ground::Concrete, corners: [west, east, west, east], hidden: true }
        });
        let top = ramp.columns().end;
        let north = z.checked_sub(1).expect("the platform needs a row north of its ramp");
        let platform = Rect::new(top..top + platform_width, north..z + RAMP_WIDTH + 1);
        self.flat(platform, Ground::Concrete, PLATFORM);
    }

    /// The traffic and the `walk` grid (`None` without any walkable cell) the materials give.
    pub fn ways(&self) -> anyhow::Result<(Traffic, Option<Grid>)> {
        let (w, h) = (self.width, self.depth);
        let is = |g: Ground| move |i: usize| self.cells[i].ground == g;
        let corners: Vec<_> = self.cells.iter().map(|c| c.corners).collect();
        let (road, pavement) = (is(Ground::Road), is(Ground::Sidewalk));
        let (traffic, walk) = roads::derive(w, h, &road, &pavement, &corners)?;
        let any = walk.iter().any(|&v| v != 0);
        Ok((traffic, any.then_some(Grid { width: w, height: h, pixels: walk })))
    }

    /// The images of the terrain.
    pub fn grids(&self) -> Grids {
        let (width, height) = (self.width, self.depth);
        let per_cell = |value: &dyn Fn(&Cell) -> u8| Grid {
            width,
            height,
            pixels: self.cells.iter().map(value).collect(),
        };
        let ground = per_cell(&|c| {
            let index = self.materials.iter().position(|&m| m == c.ground);
            index.expect("checked by fill") as u8
        });
        let mut heights =
            Grid { width: 2 * width, height: 2 * height, pixels: vec![0; 4 * width * height] };
        for (i, cell) in self.cells.iter().enumerate() {
            let (x, z) = (i % width, i / width);
            for (corner, &h) in cell.corners.iter().enumerate() {
                let (px, py) = (2 * x + corner % 2, 2 * z + corner / 2);
                heights.pixels[py * 2 * width + px] = h;
            }
        }
        let flags = self
            .cells
            .iter()
            .any(|c| c.hidden)
            .then(|| per_cell(&|c| if c.hidden { FLAG_HIDDEN } else { 0 }));
        Grids { ground, heights, flags }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const ALL: &[Ground] = &[Ground::Road, Ground::Sidewalk, Ground::Grass, Ground::Concrete];

    fn cell(t: &Terrain, x: usize, z: usize) -> Cell {
        t.cells[z * t.width + x]
    }

    #[test]
    fn rectangles() {
        let r = Rect::new(4..10, 2..8);
        assert_eq!((r.columns(), r.rows()), (4..10, 2..8));
        assert_eq!(r.shrink(2), Rect::new(6..8, 4..6));
    }

    #[test]
    fn later_calls_cover_earlier_ones() {
        let mut t = Terrain::new(16, 16, ALL, Ground::Grass, KERB);
        t.sidewalk(Rect::new(0..4, 0..16));
        t.road(Rect::new(1..3, 0..16));
        assert_eq!(cell(&t, 0, 5), Cell::flat(Ground::Sidewalk, KERB));
        assert_eq!(cell(&t, 1, 5), Cell::flat(Ground::Road, ROAD_HEIGHT));
        assert_eq!(cell(&t, 3, 5), Cell::flat(Ground::Sidewalk, KERB));
        assert_eq!(cell(&t, 4, 5), Cell::flat(Ground::Grass, KERB));
    }

    #[test]
    fn ramps_rise_east_to_their_platform() {
        let mut t = Terrain::new(16, 16, ALL, Ground::Grass, KERB);
        t.ramp_to_platform(2, 5, 3);
        for z in [5, 6] {
            assert_eq!(cell(&t, 2, z).corners[0], KERB);
            // Neighbouring cells share their edge, up to the platform.
            for x in 2..6 {
                let [nw, ne, sw, se] = cell(&t, x, z).corners;
                assert!(nw == sw && ne == se && nw < ne);
                assert_eq!(cell(&t, x + 1, z).corners[0], ne);
                assert!(cell(&t, x, z).hidden);
            }
        }
        let platform = Cell::flat(Ground::Concrete, PLATFORM);
        for (x, z) in [(6, 4), (8, 4), (6, 7), (8, 7)] {
            assert_eq!(cell(&t, x, z), platform);
        }
        for (x, z) in [(9, 5), (6, 3), (6, 8), (2, 4), (2, 7), (1, 5)] {
            assert_eq!(cell(&t, x, z), Cell::flat(Ground::Grass, KERB));
        }
    }

    #[test]
    fn grids_follow_the_materials_and_the_corner_layout() {
        let mut t = Terrain::new(16, 32, &[Ground::Grass, Ground::Concrete], Ground::Grass, KERB);
        t.under_buildings(Rect::new(1..2, 1..2));
        t.cells[16 + 1].corners = [10, 11, 12, 13];
        let g = t.grids();
        assert_eq!((g.ground.width, g.ground.height), (16, 32));
        assert_eq!((g.heights.width, g.heights.height), (32, 64));
        assert_eq!((g.ground.pixels[0], g.ground.pixels[16 + 1]), (0, 1));
        let h = |x: usize, y: usize| g.heights.pixels[y * 32 + x];
        assert_eq!([h(2, 2), h(3, 2), h(2, 3), h(3, 3)], [10, 11, 12, 13]);
        assert_eq!(h(4, 2), KERB);
        let flags = g.flags.expect("a hidden cell");
        assert_eq!(flags.pixels.iter().map(|&f| usize::from(f)).sum::<usize>(), 1);
        assert_eq!(flags.pixels[16 + 1], FLAG_HIDDEN);
    }

    #[test]
    fn flags_are_left_out_when_every_cell_is_drawn() {
        let t = Terrain::new(16, 16, ALL, Ground::Concrete, KERB);
        assert!(t.grids().flags.is_none());
    }

    #[test]
    fn pgm_header() {
        let g = Grid { width: 2, height: 1, pixels: vec![7, 8] };
        assert_eq!(g.to_pgm(), b"P5\n2 1\n255\n\x07\x08");
    }

    #[test]
    #[should_panic(expected = "is reversed")]
    fn reversed_rectangles_are_refused() {
        let (west, east) = (4, 8);
        Rect::new(east..west, 0..1);
    }

    #[test]
    #[should_panic(expected = "leaves the")]
    fn areas_stay_inside_the_terrain() {
        Terrain::new(16, 16, ALL, Ground::Grass, KERB).road(Rect::new(10..17, 0..1));
    }

    #[test]
    #[should_panic(expected = "not in the materials")]
    fn a_map_only_uses_its_materials() {
        Terrain::new(16, 16, &[Ground::Grass], Ground::Grass, KERB).road(Rect::new(0..1, 0..1));
    }
}
