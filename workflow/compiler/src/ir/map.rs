//! One scene's world: cells grouped in chunks, instances, volumes and instance properties.

use super::{CELL_SLOPED, CHUNK_CELLS};

/// A grid cell (`e_cell`).
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub struct IrCell {
    /// Height in steps of [`HEIGHT_STEP_M`](super::HEIGHT_STEP_M).
    pub height: u8,
    /// Material index of the cell top.
    pub ground: u8,
    /// `E_CELL_*` flags.
    pub flags: u8,
    /// Index into [`IrChunk::slopes`] when `flags` has [`CELL_SLOPED`], else 0.
    pub slope: u8,
}

/// The corners of a sloped cell (`e_slope`).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct IrSlope {
    /// Corner heights in steps of [`HEIGHT_STEP_M`](super::HEIGHT_STEP_M): north-west,
    /// north-east, south-west, south-east.
    pub h: [u8; 4],
    /// Face light (0–255) of the triangles NW-NE-SE and NW-SE-SW.
    pub light: [u8; 2],
}

/// An object placed in the world (`e_instance`).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct IrInstance {
    /// Index into [`IrGame::prefabs`](super::IrGame::prefabs).
    pub prefab: u16,
    /// Position relative to the chunk's minimum corner (Y = 0), 8.8 metres.
    pub x: i16,
    pub y: i16,
    pub z: i16,
    /// Counter-clockwise `e_angle`.
    pub yaw: u16,
    /// Tilt `e_angle`s: R = Ry(yaw) Rx(pitch) Rz(roll), right-handed (0 for upright objects).
    pub pitch: u16,
    pub roll: u16,
    /// 1 + its entity, 0 for scenery.
    pub entity: u16,
    /// How far from its place it may be drawn (a door), 8.8 metres: for the chunk boxes and
    /// the PVS only (not emitted).
    pub reach: u16,
}

/// A square of [`CHUNK_CELLS`]² cells and what stands on it (`e_chunk`).
#[derive(Debug, Clone, Default)]
pub struct IrChunk {
    /// `CHUNK_CELLS²` cells, row-major: `cells[z * CHUNK_CELLS + x]`.
    pub cells: Vec<IrCell>,
    pub instances: Vec<IrInstance>,
    /// Corner sets of the sloped cells, at most 256.
    pub slopes: Vec<IrSlope>,
    /// The volumes over the chunk's cells (`e_volref`).
    pub vols: Vec<IrVolRef>,
    /// Bounding box of the cells and the instances' bounding spheres, chunk space, 8.8 m.
    pub bmin: [i16; 3],
    pub bmax: [i16; 3],
    /// Potentially visible sets: [`PVS_MASKS`](super::PVS_MASKS) masks of the active window,
    /// see `pvs.rs`. Empty when no PVS was computed (emitted as `NULL`).
    pub pvs: Vec<u16>,
    /// The same for the far view (its window has 25 chunks).
    pub pvs_far: Vec<u32>,
}

/// A plane over a volume's base: `h = h0 + gx (x - p0.x) + gz (z - p0.z)` (`e_vplane`), 16.16.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct IrPlane {
    pub h0: i32,
    pub gx: i32,
    pub gz: i32,
}

/// A volume placed in the world (`e_volume`).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct IrVolume {
    /// Base points, world 16.16 metres, counter-clockwise seen from above.
    pub pts: Vec<[i32; 2]>,
    pub bottom: IrPlane,
    pub top: IrPlane,
    /// Index into the instances (chunk after chunk).
    pub instance: u16,
    /// `VOL_*`.
    pub flags: u8,
    /// Zone tag (`DATA_TAG_*`, from 1), else 0.
    pub tag: u8,
    /// 1 + its entity, 0 for scenery.
    pub entity: u16,
}

/// A volume over a chunk, with the local cells (inclusive) its bounding box covers
/// (`e_volref`).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct IrVolRef {
    pub volume: u16,
    pub x0: u8,
    pub z0: u8,
    pub x1: u8,
    pub z1: u8,
}

/// An integer property of an instance (`e_prop`).
#[derive(Debug, Clone, Copy, PartialEq, Eq, PartialOrd, Ord)]
pub struct IrProp {
    pub instance: u16,
    /// Index into [`IrMap::prop_keys`].
    pub key: u8,
    pub value: i32,
}

/// The world of one scene.
#[derive(Debug, Clone, Default)]
pub struct IrMap {
    /// Scene size in cells (a multiple of `CHUNK_CELLS`).
    pub src_width: u32,
    pub src_height: u32,
    /// Size in chunks.
    pub cw: u16,
    pub ch: u16,
    /// Chunks, row-major: `chunks[cz * cw + cx]`.
    pub chunks: Vec<IrChunk>,
    /// Blocking volumes and zones, in instance order.
    pub volumes: Vec<IrVolume>,
    /// Instance properties, sorted by instance then key.
    pub props: Vec<IrProp>,
    /// Property keys, alphabetical: `DATA_PROP_<KEY>` is the index.
    pub prop_keys: Vec<String>,
    /// Zone tags, alphabetical: `DATA_TAG_<TAG>` is the index + 1.
    pub tags: Vec<String>,
    /// The volumes that hide what is behind them (blocking and occluder roles), for the PVS
    /// only (not emitted).
    pub occluders: Vec<IrVolume>,
    /// Scene name, for `DATA_INSTANCE_<SCENE>_<ID>`.
    pub scene_name: String,
    /// Instance ids with their index.
    pub instance_ids: Vec<(String, u16)>,
}

impl IrMap {
    /// Chunk index and cell index in it of the cell at world cell coordinates, or `None`
    /// outside the (padded) map.
    fn locate(&self, x: i64, z: i64) -> Option<(usize, usize)> {
        let n = CHUNK_CELLS as i64;
        if x < 0 || z < 0 || x >= i64::from(self.cw) * n || z >= i64::from(self.ch) * n {
            return None;
        }
        Some((((z / n) * i64::from(self.cw) + x / n) as usize, ((z % n) * n + x % n) as usize))
    }

    /// Cell at world cell coordinates, or `None` outside the (padded) map.
    pub fn cell(&self, x: i64, z: i64) -> Option<IrCell> {
        let (chunk, cell) = self.locate(x, z)?;
        Some(self.chunks[chunk].cells[cell])
    }

    /// The cell at world cell coordinates, to change it.
    pub fn cell_mut(&mut self, x: i64, z: i64) -> Option<&mut IrCell> {
        let (chunk, cell) = self.locate(x, z)?;
        Some(&mut self.chunks[chunk].cells[cell])
    }

    /// Corners of the cell at world cell coordinates, when it is sloped.
    pub fn slope(&self, x: i64, z: i64) -> Option<IrSlope> {
        let (chunk, cell) = self.locate(x, z)?;
        let chunk = &self.chunks[chunk];
        let c = chunk.cells[cell];
        (c.flags & CELL_SLOPED != 0).then(|| chunk.slopes[usize::from(c.slope)])
    }
}
