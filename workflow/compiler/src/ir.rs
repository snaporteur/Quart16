//! Intermediate representation of a compiled game, independent of the C layout.
//!
//! Every value here is already quantized to the units the engine uses, so the C emitter
//! (`emit_c.rs`) only has to lay the data out.
//!
//! # Conventions (the same as `src/engine/e_assets.h`)
//!
//! * **Axes.** Right-handed, **+Y is up**, X east, Z south. The ground plane is X/Z. Scene
//!   arrays are row-major from the north-west corner: column → world **+X**, row → world
//!   **+Z**. Objects face **-Z** (north).
//! * **Units.** Mesh vertices and chunk-local positions are metres in 8.8 fixed point (`i16`,
//!   1 unit = 1/256 m, ±128 m). Radii, distances, world positions and directions are 16.16
//!   (`e_fx`). Texture coordinates are texels in 12.4 fixed point.
//! * **Grid.** A cell is [`CELL_SIZE_M`] wide; cell heights are in steps of
//!   [`HEIGHT_STEP_M`]; a chunk is [`CHUNK_CELLS`]×[`CHUNK_CELLS`] cells.
//! * **Angles.** Emitted angles are `e_angle` (65536 per turn), counter-clockwise seen from
//!   above (+X towards -Z). Authored angles (`yaw` of instances and spawns) are degrees in the
//!   same direction, 0 = north (`project::degrees_to_angle`).
//! * **Winding.** Front faces are counter-clockwise seen from outside.

use crate::color::Rgb;

/// Size of one grid cell, in metres (`E_CELL_SIZE`).
pub const CELL_SIZE_M: f64 = 2.0;
/// One height step, in metres (`E_HEIGHT_STEP`).
pub const HEIGHT_STEP_M: f64 = 0.25;
/// Cells per chunk side (`E_CHUNK_CELLS`).
pub const CHUNK_CELLS: usize = 16;
/// Chunk side in metres.
pub const CHUNK_SIZE_M: f64 = CELL_SIZE_M * CHUNK_CELLS as f64;
/// Far plane and full-fog depth (`E_DRAW_DISTANCE`): the last LOD distance may not exceed it.
pub const DRAW_DISTANCE_M: f64 = 26.0;
/// Largest distance / depth ratio of an on-screen point (`E_FRUSTUM_CORNER_NUM / _DEN`).
pub const FRUSTUM_CORNER_RATIO: f64 = 11.0 / 9.0;
/// Camera heights of the PVS eye levels (`E_PVS_EYE_LOW`, `E_PVS_EYE_MAX`): level L covers
/// cameras from the ground up to `PVS_EYE_HEIGHTS_M[L]` metres.
pub const PVS_EYE_HEIGHTS_M: [f64; 2] = [5.0, 10.0];
/// Side of a PVS eye region in cells (`E_PVS_REGION_CELLS`).
pub const PVS_REGION_CELLS: usize = 4;
/// Side of the active chunk window around the camera's chunk (`E_ACTIVE_CHUNKS_SIDE`).
pub const ACTIVE_CHUNKS_SIDE: usize = 3;
/// Entries of a palette (`E_PALETTE_SIZE`). Index 0 is reserved for transparency.
pub const PALETTE_SIZE: usize = 256;
/// Light and fog levels of the shade LUT (`E_LIGHT_LEVELS`, `E_FOG_LEVELS`).
pub const LIGHT_LEVELS: usize = 8;
pub const FOG_LEVELS: usize = 16;
/// Fractional bits of texture coordinates (`E_UV_SHIFT`).
pub const UV_SHIFT: u32 = 4;
/// Largest mesh the engine accepts (`E_MESH_MAX_VERTS`, `E_MESH_MAX_FACES`).
pub const MESH_MAX_VERTS: usize = 1024;
pub const MESH_MAX_FACES: usize = 1024;
/// Largest texture side, log2 (`E_TEXTURE_MAX_LOG2`).
pub const TEXTURE_MAX_LOG2: u32 = 7;
/// Palette index that marks a transparent texel.
pub const TRANSPARENT_INDEX: u8 = 0;

/// `E_FACE_HORIZONTAL`: the face is horizontal (normal within ~2.6° of ±Y), drawn as spans.
pub const FACE_HORIZONTAL: u8 = 0x01;
/// `E_TEX_TRANSPARENT`: texel index 0 is transparent.
pub const TEX_TRANSPARENT: u8 = 0x01;
/// `E_MAT_UNLIT`: always full light (material `"unlit": true`).
pub const MAT_UNLIT: u8 = 0x01;
/// `E_MAT_NO_FOG`: never fogged (material `"no_fog": true`).
pub const MAT_NO_FOG: u8 = 0x02;
/// `E_NO_TEXTURE`.
pub const NO_TEXTURE: u8 = 0xFF;
/// `E_CELL_SOLID`: an impassable column up to the cell top.
pub const CELL_SOLID: u8 = 0x01;
/// `E_CELL_NO_FLOOR`: the grid does not draw the cell top.
pub const CELL_NO_FLOOR: u8 = 0x04;
/// `E_CELL_SLOPED`: the corners differ; `IrCell::slope` indexes `IrChunk::slopes`.
pub const CELL_SLOPED: u8 = 0x10;
/// `E_CELL_STEEP`: a triangle of the slope rises more than 45 degrees (a wall).
pub const CELL_STEEP: u8 = 0x20;

/// Converts metres to 8.8 fixed point, or `None` when out of the `i16` range.
pub fn m_to_8_8(m: f64) -> Option<i16> {
    let q = (m * 256.0).round();
    if q < f64::from(i16::MIN) || q > f64::from(i16::MAX) { None } else { Some(q as i16) }
}

/// Converts a real number to 16.16 fixed point (saturating).
pub fn to_fx(v: f64) -> i32 {
    (v * 65536.0).round().clamp(f64::from(i32::MIN), f64::from(i32::MAX)) as i32
}

/// Rotates `v` by R = Ry(yaw) Rx(pitch) Rz(roll) (`e_angle`s, right-handed about each axis,
/// as the engine's `e_mat3_yaw_pitch_roll`).
pub fn rotate_ypr(v: [f64; 3], yaw: u16, pitch: u16, roll: u16) -> [f64; 3] {
    let a = |e: u16| f64::from(e) / 65536.0 * std::f64::consts::TAU;
    let (sr, cr) = a(roll).sin_cos();
    let (sp, cp) = a(pitch).sin_cos();
    let [x, y, z] = v;
    let (x, y) = (x * cr - y * sr, x * sr + y * cr); // Rz
    let (y, z) = (y * cp - z * sp, y * sp + z * cp); // Rx
    let (x, z) = rotate_y(x, z, yaw);
    [x, y, z]
}

/// Rotates (x, z) by an `e_angle` counter-clockwise seen from above (+X towards -Z).
pub fn rotate_y(x: f64, z: f64, angle: u16) -> (f64, f64) {
    let a = f64::from(angle) / 65536.0 * std::f64::consts::TAU;
    (x * a.cos() + z * a.sin(), -x * a.sin() + z * a.cos())
}

#[derive(Debug, Clone)]
pub struct IrTexture {
    pub name: String,
    pub width: u32,
    pub height: u32,
    /// Source pixels, RGBA8, row-major.
    pub rgba: Vec<[u8; 4]>,
    /// Palette indices, row-major (`v * width + u`), filled by the palette pass.
    pub texels: Vec<u8>,
    /// True when at least one texel is transparent (alpha < 128).
    pub has_alpha: bool,
    /// Mean colour of the opaque texels (for LOD boxes and distant shading).
    pub average: Rgb,
}

impl IrTexture {
    pub fn log2w(&self) -> u8 {
        self.width.trailing_zeros() as u8
    }
    pub fn log2h(&self) -> u8 {
        self.height.trailing_zeros() as u8
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum MaterialKind {
    Flat(Rgb),
    /// Index into [`IrGame::textures`].
    Texture(usize),
}

#[derive(Debug, Clone)]
pub struct IrMaterial {
    /// Name for comments only (first source that created it).
    pub name: String,
    pub kind: MaterialKind,
    /// `MAT_*` flags.
    pub flags: u8,
    /// Palette index: the flat colour, or the texture's average colour. Set by the palette pass.
    pub color: u8,
}

impl IrMaterial {
    /// Colour before palettisation (flat colour or texture average).
    pub fn source_color(&self, textures: &[IrTexture]) -> Rgb {
        match self.kind {
            MaterialKind::Flat(c) => c,
            MaterialKind::Texture(t) => textures[t].average,
        }
    }
}

#[derive(Debug, Clone, Copy)]
pub struct IrFace {
    pub v: [u16; 3],
    /// Per-corner texture coordinates (u, v) in 12.4 texels, shifted by whole repeats so the
    /// face's minimum lies in the first repeat. Zero for flat faces.
    pub uv: [[i16; 2]; 3],
    /// Index into [`IrGame::materials`].
    pub material: u8,
    /// Precomputed light, 0 (dark) to 255 (fully lit).
    pub light: u8,
    /// Unit normal × 127.
    pub n: [i8; 3],
    /// `FACE_*` flags.
    pub flags: u8,
    /// Triangle area in m² (not emitted).
    pub area: f32,
}

#[derive(Debug, Clone)]
pub struct IrMesh {
    pub name: String,
    pub verts: Vec<[i16; 3]>,
    pub faces: Vec<IrFace>,
    /// True when at least one face is textured (the UV array is emitted).
    pub has_uvs: bool,
    /// Bounding-sphere radius around `center`, 16.16 metres (rounded up).
    pub radius: i32,
    pub center: [i16; 3],
    pub bmin: [i16; 3],
    pub bmax: [i16; 3],
}

/// A part of a limbed character (`e_part`).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct IrPart {
    pub name: String,
    /// Index into [`IrGame::meshes`]: the part's mesh around its joint.
    pub mesh: u16,
    /// The joint, 8.8 m from the parent's joint (from the origin for a root).
    pub joint: [i16; 3],
    /// Parent part index, or 255 (`E_PART_ROOT`).
    pub parent: u8,
}

/// An animation (`e_animation`).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct IrAnim {
    pub name: String,
    /// Key times in milliseconds.
    pub times: Vec<u16>,
    /// `[pitch, yaw, roll]` `e_angle`s per key and part: `(k * nparts + part) * 3 + axis`.
    pub angles: Vec<u16>,
    /// 16.16 seconds.
    pub duration: i32,
    pub looping: bool,
}

/// The sprite impostors of a prefab (`e_impostor`).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct IrImpostor {
    /// Index into [`IrGame::materials`]: the atlas, unlit.
    pub material: u8,
    pub ndirs: u8,
    pub mirror: bool,
    /// `(anim, t ms)` per frame, sorted; anim 255 is the rest pose.
    pub frames: Vec<(u8, u16)>,
    /// Quad width, height and bottom, 16.16 metres.
    pub width: i32,
    pub height: i32,
    pub bottom: i32,
    pub sprite_w: u8,
    pub sprite_h: u8,
    pub cols: u8,
}

/// The skeleton and animations of a character prefab (`e_character`).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct IrCharacter {
    pub parts: Vec<IrPart>,
    pub anims: Vec<IrAnim>,
}

#[derive(Debug, Clone)]
pub struct IrPrefab {
    pub name: String,
    /// Index into [`IrGame::meshes`] of the full mesh.
    pub mesh_full: u16,
    /// Index of the box LOD mesh, if any.
    pub mesh_box: Option<u16>,
    /// Max distance of the full, box and impostor levels (16.16 m).
    pub lod_dist: [i32; 3],
    /// Flat material with the area-weighted mean colour (box LOD and impostor).
    pub impostor_material: u8,
    /// Limbed character: its parts and animations.
    pub character: Option<IrCharacter>,
    /// Sprites for the impostor level (else a box in `impostor_material`).
    pub impostor: Option<IrImpostor>,
}

#[derive(Debug, Clone)]
pub struct IrGround {
    pub name: String,
    /// Material of the cell tops (and sides).
    pub material: u8,
}

#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub struct IrCell {
    /// Height in steps of [`HEIGHT_STEP_M`].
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
    /// Corner heights in steps of [`HEIGHT_STEP_M`]: north-west, north-east, south-west,
    /// south-east.
    pub h: [u8; 4],
    /// Face light (0–255) of the triangles NW-NE-SE and NW-SE-SW.
    pub light: [u8; 2],
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct IrInstance {
    /// Index into [`IrGame::prefabs`].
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
}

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
    /// Potentially visible sets: `pvs::PVS_MASKS` masks of the active window, see
    /// `pvs.rs`. Empty when no PVS was computed (emitted as `NULL`).
    pub pvs: Vec<u16>,
}

/// `E_VOL_BLOCKS`: blocks movement and the ray.
pub const VOL_BLOCKS: u8 = 0x01;
/// `E_VOL_ZONE`: a zone.
pub const VOL_ZONE: u8 = 0x02;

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
}

/// A volume over a chunk, with the local cells (inclusive) its bounding box covers.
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
    /// Scene name and instance ids with their index: `DATA_INSTANCE_<SCENE>_<ID>`.
    pub scene_name: String,
    pub instance_ids: Vec<(String, u16)>,
}

impl IrMap {
    /// Cell at world cell coordinates, or `None` outside the (padded) map.
    pub fn cell(&self, x: i64, z: i64) -> Option<IrCell> {
        let n = CHUNK_CELLS as i64;
        if x < 0 || z < 0 || x >= i64::from(self.cw) * n || z >= i64::from(self.ch) * n {
            return None;
        }
        let chunk = &self.chunks[((z / n) * i64::from(self.cw) + x / n) as usize];
        Some(chunk.cells[((z % n) * n + x % n) as usize])
    }

    /// Corners of the cell at world cell coordinates, when it is sloped.
    pub fn slope(&self, x: i64, z: i64) -> Option<IrSlope> {
        let c = self.cell(x, z)?;
        if c.flags & CELL_SLOPED == 0 {
            return None;
        }
        let n = CHUNK_CELLS as i64;
        let chunk = &self.chunks[((z / n) * i64::from(self.cw) + x / n) as usize];
        Some(chunk.slopes[usize::from(c.slope)])
    }
}

#[derive(Debug, Clone, Copy)]
pub struct IrSpawn {
    /// World position, 16.16 metres.
    pub pos: [i32; 3],
    /// Counter-clockwise `e_angle`, 0 = facing -Z.
    pub yaw: u16,
}

/// One scene: its world, its environment and its spawns.
#[derive(Debug, Clone)]
pub struct IrScene {
    pub name: String,
    pub sky: Rgb,
    /// Colour of full fog (the shade LUT blends towards it).
    pub fog_color: Rgb,
    /// View depths where the fog starts and where it is full, 16.16 metres.
    pub fog_start: i32,
    pub fog_end: i32,
    /// Index into [`IrGame::luts`].
    pub lut: usize,
    pub map: IrMap,
    /// Road graph (`roads.rs`); empty when the scene has no road or disables it.
    pub roads: crate::roads::IrRoads,
    /// The default spawn (`start`, else the first one): `e_game_data.spawn_pos`.
    pub spawn: IrSpawn,
    /// Every spawn, alphabetical: `DATA_SPAWN_<SCENE>_<NAME>` is the index.
    pub spawns: Vec<(String, IrSpawn)>,
    /// Follow camera distance, 16.16 metres; 0 = the game's default.
    pub camera_dist: i32,
}

/// A shade LUT and the fog colour it blends to.
#[derive(Debug, Clone)]
pub struct IrLut {
    pub fog: Rgb,
    pub lut: crate::palette::ShadeLut,
}

#[derive(Debug, Clone)]
pub struct IrGame {
    /// RGB565 palette, always [`PALETTE_SIZE`] entries; entry 0 is transparent (holds the sky).
    pub palette: Vec<u16>,
    /// Number of palette entries actually used (the rest are padding).
    pub palette_used: usize,
    /// One shade LUT per distinct fog colour (scenes without fog share the first).
    pub luts: Vec<IrLut>,
    /// Unit vector pointing towards the sun, 16.16.
    pub sun_dir: [i32; 3],
    /// Ambient light, 0–255.
    pub ambient: u8,
    pub textures: Vec<IrTexture>,
    pub materials: Vec<IrMaterial>,
    pub meshes: Vec<IrMesh>,
    pub prefabs: Vec<IrPrefab>,
    /// Terrain materials of every scene (for `data.h` names; cells store the material).
    pub grounds: Vec<IrGround>,
    pub player_prefab: u16,
    /// The project's font, if it names one.
    pub font: Option<crate::font::IrFont>,
    /// `(name, text)` in alphabetical order (`DATA_TEXT_<NAME>`).
    pub texts: Vec<(String, String)>,
    /// Cutscenes of the compiled scenes, alphabetical (`DATA_CUTSCENE_<NAME>`).
    pub cutscenes: Vec<crate::cutscene::IrCutscene>,
    /// Event names of the cutscenes, alphabetical (`DATA_EVENT_<NAME>`).
    pub events: Vec<String>,
    /// The cutscene played when the game starts (`start.cutscene`).
    pub intro: Option<usize>,
    /// Scenes in alphabetical order (`DATA_SCENE_<NAME>`).
    pub scenes: Vec<IrScene>,
    /// Index of the start scene (`g_game_data`).
    pub start: usize,
}

impl IrGame {
    /// The start scene.
    pub fn start(&self) -> &IrScene {
        &self.scenes[self.start]
    }
}
