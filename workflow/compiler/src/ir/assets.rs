//! The assets shared by every scene: textures, materials, meshes, prefabs (with their
//! limbed characters and sprite impostors), terrain materials and the font.

use crate::color::Rgb;

/// A texture: the source pixels, then the palette indices.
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

/// What a material shows.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum MaterialKind {
    Flat(Rgb),
    /// Index into [`IrGame::textures`](super::IrGame::textures).
    Texture(usize),
}

/// A material (`e_material`).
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

/// A triangle of a mesh (`e_face`, and its three `e_uv`).
#[derive(Debug, Clone, Copy)]
pub struct IrFace {
    /// Vertex indices.
    pub v: [u16; 3],
    /// Per-corner texture coordinates (u, v) in 12.4 texels, shifted by whole repeats so the
    /// face's minimum lies in the first repeat. Zero for flat faces.
    pub uv: [[i16; 2]; 3],
    /// Index into [`IrGame::materials`](super::IrGame::materials).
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

/// A mesh (`e_mesh`). Positions are 8.8 metres in mesh space.
#[derive(Debug, Clone)]
pub struct IrMesh {
    /// Name for comments and messages.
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
    /// Index into [`IrGame::meshes`](super::IrGame::meshes): the part's mesh around its joint.
    pub mesh: u16,
    /// The joint, 8.8 m from the parent's joint (from the origin for a root).
    pub joint: [i16; 3],
    /// Parent part index, or [`PART_ROOT`](super::PART_ROOT).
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

/// The skeleton and animations of a character prefab (`e_character`).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct IrCharacter {
    pub parts: Vec<IrPart>,
    pub anims: Vec<IrAnim>,
}

/// The sprite impostors of a prefab (`e_impostor`).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct IrImpostor {
    /// Index into [`IrGame::materials`](super::IrGame::materials): the atlas, unlit.
    pub material: u8,
    /// Directions around the object.
    pub ndirs: u8,
    /// Half the directions are stored and mirrored.
    pub mirror: bool,
    /// `(anim, t ms)` per frame, sorted; [`REST_ANIM`](super::REST_ANIM) is the rest pose.
    pub frames: Vec<(u8, u16)>,
    /// Quad width, height and bottom, 16.16 metres.
    pub width: i32,
    pub height: i32,
    pub bottom: i32,
    /// Sprite size in texels.
    pub sprite_w: u8,
    pub sprite_h: u8,
    /// Sprites per atlas row.
    pub cols: u8,
}

/// An object as the engine draws it (`e_prefab`).
#[derive(Debug, Clone)]
pub struct IrPrefab {
    pub name: String,
    /// Index into [`IrGame::meshes`](super::IrGame::meshes) of the full mesh.
    pub mesh_full: u16,
    /// Index of the far LOD mesh (a generated box or an authored mesh), if any.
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

/// A terrain material.
#[derive(Debug, Clone)]
pub struct IrGround {
    pub name: String,
    /// Material of the cell tops (and sides).
    pub material: u8,
}

/// A font as the engine reads it (`e_font`): glyphs sorted by code point.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct IrFont {
    /// Glyph cell in pixels.
    pub w: u8,
    pub h: u8,
    /// Code point of each glyph, ascending.
    pub codes: Vec<u16>,
    /// `h` bytes per glyph, top row first; bit 7 is the leftmost pixel.
    pub rows: Vec<u8>,
}

impl IrFont {
    /// True when the font has a glyph for `c`.
    pub fn has(&self, c: char) -> bool {
        u16::try_from(u32::from(c)).is_ok_and(|c| self.codes.binary_search(&c).is_ok())
    }
}
