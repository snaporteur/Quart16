//! The terrain grids of a scene (`docs/formats.md` §4.1), binary PGM images next to the scene
//! file: `<name>.scene.ground.pgm` (one pixel per cell), `<name>.scene.heights.pgm` (a 2 x 2
//! block of corners `nw ne / sw se` per cell) and the optional `<name>.scene.flags.pgm` and
//! `<name>.scene.walk.pgm` (where pedestrians may go).

use std::path::{Path, PathBuf};

use anyhow::{Result, bail};

use super::pgm::Pgm;

/// Scene `flags` bit: do not draw the cell top (an object covers it).
pub const SCENE_FLAG_NO_DRAW: u8 = 1;
/// Scene `flags` bit: water; whoever stands on the cell top drowns (`E_CELL_WATER`).
pub const SCENE_FLAG_WATER: u8 = 8;

/// Values of the `walk` grid: pedestrians may not go there, may, or may cross a road there.
pub const WALK_NONE: u8 = 0;
pub const WALK_PAVEMENT: u8 = 1;
pub const WALK_CROSSING: u8 = 2;

/// The file of a grid: `<prefix>.<kind>.pgm`, where `prefix` ends with `<name>.scene`.
fn grid_path(prefix: &Path, kind: &str) -> PathBuf {
    let mut name = prefix.file_name().unwrap_or_default().to_os_string();
    name.push(format!(".{kind}.pgm"));
    prefix.with_file_name(name)
}

/// Side of a cell, metres (`E_CELL_SIZE`).
pub const CELL_M: f64 = 2.0;
/// One height step, metres (`E_HEIGHT_STEP`).
pub const STEP_M: f64 = 0.25;

/// Surface height of corners `h` at (u, v) in [0, 1] across the cell, in metres
/// (e_assets.h: two triangles split along the NW-SE diagonal).
pub fn surface_at(h: [u8; 4], u: f64, v: f64) -> f64 {
    let f = |i: usize| f64::from(h[i]) * STEP_M;
    let (nw, ne, sw, se) = (f(0), f(1), f(2), f(3));
    if u >= v { nw + (ne - nw) * u + (se - ne) * v } else { nw + (se - sw) * u + (sw - nw) * v }
}

/// The terrain of a scene, one entry per cell, row-major from the north-west corner.
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct TerrainGrids {
    /// Index into the scene's `terrain.materials`.
    pub ground: Vec<u8>,
    /// Corner heights `[nw, ne, sw, se]`, in 0.25 m steps.
    pub corners: Vec<[u8; 4]>,
    /// `SCENE_FLAG_*` bits.
    pub flags: Vec<u8>,
    /// `WALK_*` values.
    pub walk: Vec<u8>,
}

impl TerrainGrids {
    /// Reads the grids of `<prefix>.ground.pgm`, `<prefix>.heights.pgm` and the optional
    /// `<prefix>.flags.pgm` and `<prefix>.walk.pgm`, for a scene of `w` x `h` cells.
    pub fn load(prefix: &Path, w: usize, h: usize) -> Result<Self> {
        let file = |kind: &str| grid_path(prefix, kind);
        let sized = |p: Pgm, kind: &str, k: usize| -> Result<Vec<u8>> {
            if (p.width, p.height) != (k * w, k * h) {
                bail!(
                    "the {kind} image is {}x{} pixels, expected {}x{} for a {w}x{h} scene",
                    p.width,
                    p.height,
                    k * w,
                    k * h
                );
            }
            Ok(p.pixels)
        };
        let ground = sized(Pgm::load(&file("ground"))?, "ground", 1)?;
        let heights = sized(Pgm::load(&file("heights"))?, "heights", 2)?;
        let optional = |kind: &str| -> Result<Vec<u8>> {
            let path = file(kind);
            if path.exists() { sized(Pgm::load(&path)?, kind, 1) } else { Ok(vec![0; w * h]) }
        };
        let flags = optional("flags")?;
        let walk = optional("walk")?;
        if let Some(i) = walk.iter().position(|&v| v > WALK_CROSSING) {
            bail!(
                "the walk image holds {} at cell ({}, {}): 0 is forbidden, 1 is pavement, 2 is a \
                 crossing",
                walk[i],
                i % w,
                i / w
            );
        }
        let corners = (0..w * h)
            .map(|i| {
                let (x, z) = (i % w, i / w);
                let at = |dx: usize, dz: usize| heights[(2 * z + dz) * 2 * w + 2 * x + dx];
                [at(0, 0), at(1, 0), at(0, 1), at(1, 1)]
            })
            .collect();
        Ok(Self { ground, corners, flags, walk })
    }

    /// Writes the grids of a scene of `w` x `h` cells. The flags and walk files are
    /// left out when they only hold 0, unless there is one already.
    pub fn save(&self, prefix: &Path, w: usize, h: usize) -> Result<()> {
        if [self.ground.len(), self.corners.len(), self.flags.len(), self.walk.len()] != [w * h; 4]
        {
            bail!("the terrain grids do not have {w}x{h} cells");
        }
        let [ground, heights, flags, walk] = self.to_images(w, h);
        ground.save(&grid_path(prefix, "ground"))?;
        heights.save(&grid_path(prefix, "heights"))?;
        for (image, kind) in [(flags, "flags"), (walk, "walk")] {
            let path = grid_path(prefix, kind);
            if path.exists() || image.pixels.iter().any(|&f| f != 0) {
                image.save(&path)?;
            }
        }
        Ok(())
    }

    /// The images of these grids (`ground`, `heights`, `flags`, `walk`) for `w` x `h` cells.
    pub fn to_images(&self, w: usize, h: usize) -> [Pgm; 4] {
        let mut heights = vec![0u8; 4 * w * h];
        for (i, c) in self.corners.iter().enumerate() {
            let (x, z) = (i % w, i / w);
            for (k, &v) in c.iter().enumerate() {
                heights[(2 * z + k / 2) * 2 * w + 2 * x + k % 2] = v;
            }
        }
        [
            Pgm { width: w, height: h, pixels: self.ground.clone() },
            Pgm { width: 2 * w, height: 2 * h, pixels: heights },
            Pgm { width: w, height: h, pixels: self.flags.clone() },
            Pgm { width: w, height: h, pixels: self.walk.clone() },
        ]
    }
}
