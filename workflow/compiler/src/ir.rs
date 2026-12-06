//! Intermediate representation of a compiled game, independent of the C layout.
//!
//! Every value here is already quantized to the units the engine uses, so the C emitter
//! (`emit_c`) only has to lay the data out. The compile passes build it; nothing here reads
//! or writes files.
//!
//! This file holds the constants shared with the engine. The types and conversions are in the
//! files of `ir/`, all re-exported here: `units` (fixed point, angles, rotations), `assets`
//! (textures, materials, meshes, prefabs, the font), `map` (cells, chunks, volumes, props),
//! `roads`, `cutscene` and `game` (scenes and the whole game).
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
//!   same direction, 0 = north ([`degrees_to_angle`]).
//! * **Winding.** Front faces are counter-clockwise seen from outside.

mod assets;
mod cutscene;
mod game;
mod logic;
mod map;
mod roads;
mod ui;
mod units;

pub use assets::*;
pub use cutscene::*;
pub use game::*;
pub use logic::*;
pub use map::*;
pub use roads::*;
pub use ui::*;
pub use units::*;

// ---------------------------------------------------------------------------------------------
// World, camera and screen.
// ---------------------------------------------------------------------------------------------

/// Size of one grid cell, in metres (`E_CELL_SIZE`).
pub const CELL_SIZE_M: f64 = crate::source::terrain::CELL_M;
/// One height step, in metres (`E_HEIGHT_STEP`).
pub const HEIGHT_STEP_M: f64 = crate::source::terrain::STEP_M;
pub use crate::source::CHUNK_CELLS;
/// Chunk side in metres.
pub const CHUNK_SIZE_M: f64 = CELL_SIZE_M * CHUNK_CELLS as f64;
pub use crate::source::DRAW_DISTANCE_M;
/// Largest distance / depth ratio of an on-screen point (`E_FRUSTUM_CORNER_NUM / _DEN`).
pub const FRUSTUM_CORNER_RATIO: f64 = 11.0 / 9.0;
/// Side of the active chunk window around the camera's chunk (`E_ACTIVE_CHUNKS_SIDE`).
pub const ACTIVE_CHUNKS_SIDE: usize = 3;
/// Draw distance of the far view (`E_FAR_DISTANCE`).
pub const FAR_DISTANCE_M: f64 = DRAW_DISTANCE_M * 2.0;
/// Side of the active chunk window in the far view (`E_FAR_CHUNKS_SIDE`).
pub const FAR_CHUNKS_SIDE: usize = 5;
/// Screen width in pixels (`E_SCREEN_W`): no line of a text may be wider.
pub const SCREEN_W: usize = 320;

// ---------------------------------------------------------------------------------------------
// Potentially visible sets (`pvs.rs`).
// ---------------------------------------------------------------------------------------------

/// Camera heights of the PVS eye levels (`E_PVS_EYE_LOW`, `E_PVS_EYE_MAX`): level L covers
/// cameras from the ground up to `PVS_EYE_HEIGHTS_M[L]` metres.
pub const PVS_EYE_HEIGHTS_M: [f64; 2] = [5.0, 10.0];
/// Side of a PVS eye region in cells (`E_PVS_REGION_CELLS`).
pub const PVS_REGION_CELLS: usize = 4;
/// Eye regions per chunk side.
pub const PVS_REGIONS_SIDE: usize = CHUNK_CELLS / PVS_REGION_CELLS;
/// Masks per chunk: one per eye level and eye region, `[level][region z][region x]`.
pub const PVS_MASKS: usize = PVS_EYE_HEIGHTS_M.len() * PVS_REGIONS_SIDE * PVS_REGIONS_SIDE;

// ---------------------------------------------------------------------------------------------
// Colours, textures and meshes.
// ---------------------------------------------------------------------------------------------

/// Entries of a palette (`E_PALETTE_SIZE`). Index 0 is reserved for transparency.
pub const PALETTE_SIZE: usize = 256;
/// Light levels of the shade LUT (`E_LIGHT_LEVELS`).
pub const LIGHT_LEVELS: usize = 8;
/// Fog levels of the shade LUT (`E_FOG_LEVELS`).
pub const FOG_LEVELS: usize = 16;
/// Palette index that marks a transparent texel.
pub const TRANSPARENT_INDEX: u8 = 0;
/// Fractional bits of texture coordinates (`E_UV_SHIFT`).
pub const UV_SHIFT: u32 = 4;
/// Most vertices of a mesh the engine accepts (`E_MESH_MAX_VERTS`).
pub const MESH_MAX_VERTS: usize = 1024;
/// Most faces of a mesh the engine accepts (`E_MESH_MAX_FACES`).
pub const MESH_MAX_FACES: usize = 1024;

// ---------------------------------------------------------------------------------------------
// Flags and reserved values.
// ---------------------------------------------------------------------------------------------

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
pub use crate::source::PART_ROOT;
/// The animation of an impostor frame that shows the rest pose.
pub const REST_ANIM: u8 = 255;
/// `E_CELL_SOLID`: an impassable column up to the cell top.
pub const CELL_SOLID: u8 = 0x01;
/// `E_CELL_NO_FLOOR`: the grid does not draw the cell top.
pub const CELL_NO_FLOOR: u8 = 0x04;
/// `E_CELL_WATER`: water; whoever stands on the cell top drowns.
pub const CELL_WATER: u8 = 0x08;
/// `E_CELL_SLOPED`: the corners differ; `IrCell::slope` indexes `IrChunk::slopes`.
pub const CELL_SLOPED: u8 = 0x10;
/// `E_CELL_STEEP`: a triangle of the slope rises more than 45 degrees (a wall).
pub const CELL_STEEP: u8 = 0x20;
/// `E_CELL_WALK`: pedestrians may walk there.
pub const CELL_WALK: u8 = 0x40;
/// `E_CELL_CROSSING`: a pedestrian crossing (with [`CELL_WALK`]).
pub const CELL_CROSSING: u8 = 0x80;
/// `E_VOL_BLOCKS`: the volume blocks movement and the ray.
pub const VOL_BLOCKS: u8 = 0x01;
/// `E_VOL_ZONE`: the volume is a zone.
pub const VOL_ZONE: u8 = 0x02;
/// `E_CUT_LINEAR`: a cutscene camera moves to this key at a constant speed.
pub const EASE_LINEAR: u8 = 0;
/// `E_CUT_SMOOTH`: the camera eases in and out.
pub const EASE_SMOOTH: u8 = 1;
/// `E_CUT_JUMP`: the camera jumps to this key.
pub const EASE_CUT: u8 = 2;
/// `E_CUT_ACTOR_PLAYER`: the cutscene actor is the player's character.
pub const ACTOR_PLAYER: u8 = 0x01;
