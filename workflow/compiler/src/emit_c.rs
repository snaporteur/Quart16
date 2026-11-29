//! C emitter: [`IrGame`] → `data.c` / `data.h`.
//!
//! This is the **only** module that knows the C layout of `src/engine/e_assets.h`
//! (`E_ASSETS_VERSION` [`ASSETS_VERSION`]). Every struct the generated code fills is described
//! once in the field tables below (C field name and type, in declaration order). The tables
//! drive:
//! * the emitted designated initializers (`.field = value`), so a renamed or missing field
//!   fails to compile instead of silently shifting data;
//! * the `sizeof` model used by the budget report (32-bit targets: 4-byte pointers);
//! * `E_STATIC_ASSERT`s written into `data.c` that check this model against the real C
//!   layout, for 4- and 8-byte pointers. If `e_assets.h` changes and the tables do not, the
//!   generated file stops compiling.
//!
//! # IR → C mapping
//!
//! | IR                         | C (`data.c`)                                              |
//! |----------------------------|-----------------------------------------------------------|
//! | `IrGame::palette` + LUT    | `s_palettes[1]` (`e_palette`), `s_shade[]`, `s_shade_rows` |
//! | `IrTexture`                | `s_texN_texels[w*h]` + `s_textures[]` (`e_texture`)       |
//! | `IrMaterial`               | `s_materials[]` (`e_material`, palette 0)                 |
//! | `IrMesh`                   | `s_meshN_verts/faces/uvs` + `s_meshes[]` (`e_mesh`)       |
//! | `IrPrefab`                 | `s_prefabs[]` (`e_prefab`, `mesh[]` point into `s_meshes`)|
//! | `IrChunk::cells`           | `s_cells[256 * nchunks]`, chunk-major                     |
//! | `IrChunk::instances`       | `s_instances[]`, grouped by chunk                         |
//! | `IrChunk::pvs`             | `s_pvs[]`, grouped by chunk                               |
//! | `IrChunk::slopes`          | `s_slopes[]` (`e_slope`), grouped by chunk                |
//! | `IrChunk::vols`            | `s_volrefs[]` (`e_volref`), grouped by chunk              |
//! | `IrMap::volumes`           | `s_vol_pts[]` (`e_vxz`) + `s_volumes[]` (`e_volume`)      |
//! | `IrMap::props`             | `s_props[]` (`e_prop`)                                    |
//! | instances of every chunk   | `s_instances[]`, also `e_game_data.instances`             |
//! | `IrChunk`                  | `s_chunks[]` (`e_chunk`, row-major `cz * cw + cx`)        |
//! | `IrRoads`                  | `s_road_nodes[]`, `s_road_lanes[]`, `s_roads` (`e_road_graph`) |
//! | `IrGame`                   | `g_game_data` (`e_game_data`)                             |
//! | object/ground/player names | `DATA_*` macros in `data.h`                               |

use std::collections::HashSet;
use std::fmt::Write as _;

use anyhow::{Result, bail};

use crate::ir::{
    CELL_SIZE_M, CHUNK_CELLS, FOG_LEVELS, HEIGHT_STEP_M, IrGame, IrMesh, IrPlane, IrRoads,
    LIGHT_LEVELS, MaterialKind, NODE_DEAD_END, PALETTE_SIZE, PART_ROOT, PVS_MASKS, TEX_TRANSPARENT,
};

/// Value of `E_ASSETS_VERSION` this emitter writes for.
pub const ASSETS_VERSION: u32 = 13;
/// How `data.h` includes the contract header (`src/` is on the include path).
pub const ASSETS_INCLUDE: &str = "e_assets.h";
/// Bytes of a pointer on the device targets (Casio SH4, NumWorks Cortex-M7).
pub const TARGET_PTR_SIZE: usize = 4;

#[derive(Debug, Clone, Copy)]
enum CType {
    U8,
    I8,
    U16,
    I16,
    U32,
    /// `e_fx`, 16.16 in an `int32_t`.
    Fx,
    /// `e_color`, RGB565 in a `uint16_t`.
    Color,
    /// `e_angle`, a `uint16_t`.
    Angle,
    Ptr,
    Struct(&'static CStruct),
    Array(&'static CType, usize),
}

impl CType {
    /// `(sizeof, alignof)` for a given pointer size (pointers are naturally aligned).
    const fn size_align(&self, ptr: usize) -> (usize, usize) {
        match self {
            CType::U8 | CType::I8 => (1, 1),
            CType::U16 | CType::I16 | CType::Color | CType::Angle => (2, 2),
            CType::U32 | CType::Fx => (4, 4),
            CType::Ptr => (ptr, ptr),
            CType::Struct(s) => s.layout(ptr),
            CType::Array(e, n) => {
                let (s, a) = e.size_align(ptr);
                (s * *n, a)
            }
        }
    }
}

#[derive(Debug)]
struct CStruct {
    name: &'static str,
    /// Fields in declaration order. Fields named `pad*` are never initialized.
    fields: &'static [(&'static str, CType)],
}

impl CStruct {
    /// `(sizeof, alignof)` with the usual C layout rules.
    const fn layout(&self, ptr: usize) -> (usize, usize) {
        let (mut off, mut align) = (0usize, 1usize);
        let mut i = 0;
        while i < self.fields.len() {
            let (s, a) = self.fields[i].1.size_align(ptr);
            off = off.div_ceil(a) * a + s;
            if a > align {
                align = a;
            }
            i += 1;
        }
        (off.div_ceil(align) * align, align)
    }

    /// `sizeof` on the device targets.
    const fn size(&self) -> usize {
        self.layout(TARGET_PTR_SIZE).0
    }

    /// Designated initializer `{.a=1,.b=2}`; checks the values against the table.
    fn init(&self, values: &[(&str, String)]) -> String {
        self.init_sep(values, "{", ",", "}")
    }

    /// Same as [`CStruct::init`], one field per line.
    fn init_pretty(&self, values: &[(&str, String)]) -> String {
        self.init_sep(values, "{\n    ", ",\n    ", "\n}")
    }

    fn init_sep(&self, values: &[(&str, String)], open: &str, sep: &str, close: &str) -> String {
        for (name, _) in values {
            assert!(
                self.fields.iter().any(|(f, _)| f == name),
                "emit_c: {}.{} is not in the field table",
                self.name,
                name
            );
        }
        let mut s = String::from(open);
        let mut first = true;
        for (field, _) in self.fields {
            match values.iter().find(|(n, _)| n == field) {
                Some((_, v)) => {
                    if !first {
                        s.push_str(sep);
                    }
                    first = false;
                    let _ = write!(s, ".{field}={v}");
                }
                None => assert!(
                    field.starts_with("pad"),
                    "emit_c: {}.{} has no value",
                    self.name,
                    field
                ),
            }
        }
        s.push_str(close);
        s
    }
}

// ---------------------------------------------------------------------------------------------
// Field tables: the C layout of src/engine/e_assets.h (version 3). Keep them in sync with it.
// ---------------------------------------------------------------------------------------------

use CType::*;

const E_VTX16: CStruct = CStruct { name: "e_vtx16", fields: &[("x", I16), ("y", I16), ("z", I16)] };
const E_FACE: CStruct = CStruct {
    name: "e_face",
    fields: &[
        ("v", Array(&U16, 3)),
        ("material", U8),
        ("light", U8),
        ("n", Array(&I8, 3)),
        ("flags", U8),
    ],
};
const E_UV: CStruct = CStruct { name: "e_uv", fields: &[("u", I16), ("v", I16)] };
const E_MESH: CStruct = CStruct {
    name: "e_mesh",
    fields: &[
        ("verts", Ptr),
        ("faces", Ptr),
        ("uvs", Ptr),
        ("nverts", U16),
        ("nfaces", U16),
        ("radius", Fx),
        ("center", Struct(&E_VTX16)),
        ("bbox_min", Struct(&E_VTX16)),
        ("bbox_max", Struct(&E_VTX16)),
    ],
};
const E_PALETTE: CStruct = CStruct {
    name: "e_palette",
    fields: &[
        ("colors", Array(&Color, PALETTE_SIZE)),
        ("shade", Ptr),
        ("rows", Ptr),
        ("ncolors", U16),
        ("pad", U16),
    ],
};
const E_TEXTURE: CStruct = CStruct {
    name: "e_texture",
    fields: &[("texels", Ptr), ("log2w", U8), ("log2h", U8), ("palette", U8), ("flags", U8)],
};
const E_MATERIAL: CStruct = CStruct {
    name: "e_material",
    fields: &[("palette", U8), ("color", U8), ("texture", U8), ("flags", U8)],
};
const E_PREFAB: CStruct = CStruct {
    name: "e_prefab",
    fields: &[
        ("mesh", Array(&Ptr, 2)),
        ("lod_dist", Array(&Fx, 3)),
        ("impostor_material", U8),
        ("impostor_texture", U8),
        ("flags", U8),
        ("pad", U8),
        ("character", Ptr),
        ("impostor", Ptr),
    ],
};
const E_PART: CStruct = CStruct {
    name: "e_part",
    fields: &[("mesh", Ptr), ("joint", Struct(&E_VTX16)), ("parent", U8), ("pad", U8)],
};
const E_ANIMATION: CStruct = CStruct {
    name: "e_animation",
    fields: &[
        ("name", Ptr),
        ("times", Ptr),
        ("angles", Ptr),
        ("duration", Fx),
        ("nkeys", U16),
        ("loop", U8),
        ("pad", U8),
    ],
};
const E_IMPOSTOR_FRAME: CStruct =
    CStruct { name: "e_impostor_frame", fields: &[("t", U16), ("anim", U8), ("pad", U8)] };
const E_IMPOSTOR: CStruct = CStruct {
    name: "e_impostor",
    fields: &[
        ("frames", Ptr),
        ("width", Fx),
        ("height", Fx),
        ("bottom", Fx),
        ("material", U8),
        ("ndirs", U8),
        ("nframes", U8),
        ("flags", U8),
        ("sprite_w", U8),
        ("sprite_h", U8),
        ("cols", U8),
        ("pad", U8),
    ],
};
const E_CHARACTER: CStruct = CStruct {
    name: "e_character",
    fields: &[("parts", Ptr), ("anims", Ptr), ("nparts", U8), ("nanims", U8), ("pad", U16)],
};
const E_INSTANCE: CStruct = CStruct {
    name: "e_instance",
    fields: &[
        ("prefab", U16),
        ("x", I16),
        ("y", I16),
        ("z", I16),
        ("yaw", Angle),
        ("pitch", Angle),
        ("roll", Angle),
        ("flags", U8),
        ("pad", U8),
    ],
};
const E_CELL: CStruct = CStruct {
    name: "e_cell",
    fields: &[("height", U8), ("ground", U8), ("flags", U8), ("slope", U8)],
};
const E_SPAWN: CStruct =
    CStruct { name: "e_spawn", fields: &[("pos", Array(&Fx, 3)), ("yaw", Angle), ("pad", U16)] };
const E_VXZ: CStruct = CStruct { name: "e_vxz", fields: &[("x", Fx), ("z", Fx)] };
const E_VPLANE: CStruct =
    CStruct { name: "e_vplane", fields: &[("h0", Fx), ("gx", Fx), ("gz", Fx)] };
const E_VOLUME: CStruct = CStruct {
    name: "e_volume",
    fields: &[
        ("pts", Ptr),
        ("bottom", Struct(&E_VPLANE)),
        ("top", Struct(&E_VPLANE)),
        ("instance", U16),
        ("npts", U8),
        ("flags", U8),
        ("tag", U8),
        ("pad", Array(&U8, 3)),
    ],
};
const E_VOLREF: CStruct = CStruct {
    name: "e_volref",
    fields: &[("volume", U16), ("x0", U8), ("z0", U8), ("x1", U8), ("z1", U8)],
};
const E_PROP: CStruct = CStruct {
    name: "e_prop",
    fields: &[("instance", U16), ("key", U8), ("pad", U8), ("value", U32)],
};
const E_SLOPE: CStruct =
    CStruct { name: "e_slope", fields: &[("h", Array(&U8, 4)), ("light", Array(&U8, 2))] };
const E_CHUNK: CStruct = CStruct {
    name: "e_chunk",
    fields: &[
        ("cells", Ptr),
        ("instances", Ptr),
        ("packed", Ptr),
        ("pvs", Ptr),
        ("slopes", Ptr),
        ("vols", Ptr),
        ("packed_size", U32),
        ("ninstances", U16),
        ("npvs", U16),
        ("bbox_min", Struct(&E_VTX16)),
        ("bbox_max", Struct(&E_VTX16)),
        ("flags", U8),
        ("pad", U8),
        ("nslopes", U16),
        ("nvols", U16),
        ("pad2", U16),
    ],
};
const E_ROAD_NODE: CStruct = CStruct {
    name: "e_road_node",
    fields: &[
        ("x", U16),
        ("z", U16),
        ("hx", U16),
        ("hz", U16),
        ("first_lane", U16),
        ("nout", U8),
        ("flags", U8),
    ],
};
const E_ROAD_LANE: CStruct = CStruct {
    name: "e_road_lane",
    fields: &[
        ("x0", U16),
        ("z0", U16),
        ("x1", U16),
        ("z1", U16),
        ("length", U16),
        ("heading", Angle),
        ("dx", I16),
        ("dz", I16),
        ("from", U16),
        ("to", U16),
        ("reverse", U16),
        ("width", U8),
        ("flags", U8),
    ],
};
const E_ROAD_GRAPH: CStruct = CStruct {
    name: "e_road_graph",
    fields: &[("nodes", Ptr), ("lanes", Ptr), ("nnodes", U16), ("nlanes", U16)],
};
const E_GAME_DATA: CStruct = CStruct {
    name: "e_game_data",
    fields: &[
        ("version", U32),
        ("palettes", Ptr),
        ("textures", Ptr),
        ("materials", Ptr),
        ("meshes", Ptr),
        ("prefabs", Ptr),
        ("chunks", Ptr),
        ("npalettes", U16),
        ("ntextures", U16),
        ("nmaterials", U16),
        ("nmeshes", U16),
        ("nprefabs", U16),
        ("chunks_w", U16),
        ("chunks_h", U16),
        ("sky_color", Color),
        ("ambient", U8),
        ("pad", U8),
        ("sun_dir", Array(&Fx, 3)),
        ("spawn_pos", Array(&Fx, 3)),
        ("spawn_yaw", Angle),
        ("pad2", U16),
        ("roads", Ptr),
        ("fog_start", Fx),
        ("fog_end", Fx),
        ("fog_color", Color),
        ("pad3", U16),
        ("volumes", Ptr),
        ("instances", Ptr),
        ("props", Ptr),
        ("nvolumes", U16),
        ("ninstances", U16),
        ("nprops", U16),
        ("pad4", U16),
        ("spawns", Ptr),
        ("scenes", Ptr),
        ("camera_dist", Fx),
        ("nspawns", U16),
        ("nscenes", U16),
        ("scene", U16),
        ("pad5", U16),
        ("font", Ptr),
        ("texts", Ptr),
        ("ntexts", U16),
        ("pad6", U16),
        ("cutscenes", Ptr),
        ("ncutscenes", U16),
        ("pad7", U16),
    ],
};

const E_CUT_CAMERA: CStruct = CStruct {
    name: "e_cut_camera",
    fields: &[
        ("t", Fx),
        ("pos", Array(&Fx, 3)),
        ("target", Array(&Fx, 3)),
        ("ease", U8),
        ("pad", Array(&U8, 3)),
    ],
};

const E_CUT_POSE: CStruct = CStruct {
    name: "e_cut_pose",
    fields: &[("t", Fx), ("pos", Array(&Fx, 3)), ("yaw", Angle), ("anim", I16)],
};

const E_CUT_ACTOR: CStruct = CStruct {
    name: "e_cut_actor",
    fields: &[
        ("keys", Ptr),
        ("nkeys", U16),
        ("prefab", U16),
        ("flags", U8),
        ("pad", Array(&U8, 3)),
    ],
};

const E_CUT_EVENT: CStruct =
    CStruct { name: "e_cut_event", fields: &[("t", Fx), ("id", U16), ("pad", U16)] };

const E_CUT_SUBTITLE: CStruct = CStruct {
    name: "e_cut_subtitle",
    fields: &[("t", Fx), ("duration", Fx), ("speaker", Ptr), ("text", Ptr)],
};

const E_CUTSCENE: CStruct = CStruct {
    name: "e_cutscene",
    fields: &[
        ("camera", Ptr),
        ("actors", Ptr),
        ("events", Ptr),
        ("subtitles", Ptr),
        ("duration", Fx),
        ("ncamera", U16),
        ("nactors", U16),
        ("nevents", U16),
        ("nsubtitles", U16),
        ("scene", U16),
        ("pad", U16),
    ],
};

const E_FONT: CStruct = CStruct {
    name: "e_font",
    fields: &[("codes", Ptr), ("rows", Ptr), ("nglyphs", U16), ("w", U8), ("h", U8)],
};

/// Every struct of the contract, for the layout checks.
const ALL_STRUCTS: [&CStruct; 34] = [
    &E_VTX16,
    &E_FACE,
    &E_UV,
    &E_MESH,
    &E_PALETTE,
    &E_TEXTURE,
    &E_MATERIAL,
    &E_PREFAB,
    &E_PART,
    &E_ANIMATION,
    &E_CHARACTER,
    &E_IMPOSTOR_FRAME,
    &E_IMPOSTOR,
    &E_INSTANCE,
    &E_CELL,
    &E_SLOPE,
    &E_SPAWN,
    &E_VXZ,
    &E_VPLANE,
    &E_VOLUME,
    &E_VOLREF,
    &E_PROP,
    &E_CHUNK,
    &E_ROAD_NODE,
    &E_ROAD_LANE,
    &E_ROAD_GRAPH,
    &E_FONT,
    &E_CUT_CAMERA,
    &E_CUT_POSE,
    &E_CUT_ACTOR,
    &E_CUT_EVENT,
    &E_CUT_SUBTITLE,
    &E_CUTSCENE,
    &E_GAME_DATA,
];

// ---------------------------------------------------------------------------------------------
// Sizes for the budget report.
// ---------------------------------------------------------------------------------------------

#[derive(Debug, Clone, Copy, Default)]
pub struct Sizes {
    /// Vertices, faces, UVs and `e_mesh` headers.
    pub meshes: usize,
    /// Texels and `e_texture` headers.
    pub textures: usize,
    /// `e_palette` (base colours) and the shade LUT.
    pub palettes: usize,
    /// Cells, instances and `e_chunk` headers.
    pub chunks: usize,
    /// PVS index lists.
    pub pvs: usize,
    /// Materials, prefabs and `e_game_data`.
    pub tables: usize,
    /// Road graph: nodes, lanes and the `e_road_graph` header.
    pub roads: usize,
    /// Volumes, their points, the chunks' volume lists and the props.
    pub volumes: usize,
    /// The font, its glyphs, and the texts with their table.
    pub text: usize,
    /// The cutscenes' tracks and subtitles.
    pub cutscenes: usize,
}

impl Sizes {
    pub fn total(&self) -> usize {
        self.meshes
            + self.textures
            + self.palettes
            + self.chunks
            + self.pvs
            + self.tables
            + self.roads
            + self.volumes
            + self.text
            + self.cutscenes
    }
}

/// Flash bytes of the road graph on the device targets (0 when it is empty).
pub fn roads_bytes(r: &IrRoads) -> usize {
    if r.nodes.is_empty() {
        0
    } else {
        r.nodes.len() * E_ROAD_NODE.size()
            + r.lanes.len() * E_ROAD_LANE.size()
            + E_ROAD_GRAPH.size()
    }
}

/// Flash bytes of one mesh (vertices, faces, UVs and its header) on the device targets.
pub fn mesh_bytes(m: &IrMesh) -> usize {
    m.verts.len() * E_VTX16.size()
        + m.faces.len() * E_FACE.size()
        + if m.has_uvs { 3 * m.faces.len() * E_UV.size() } else { 0 }
        + E_MESH.size()
}

pub fn sizes(g: &IrGame) -> Sizes {
    let mut z = Sizes {
        meshes: g.meshes.iter().map(mesh_bytes).sum(),
        textures: g.textures.iter().map(|t| t.texels.len() + E_TEXTURE.size()).sum(),
        palettes: g
            .luts
            .iter()
            .map(|l| E_PALETTE.size() + (l.lut.shade.len() + l.lut.rows.len()) * 2)
            .sum(),
        tables: g.materials.len() * E_MATERIAL.size()
            + g.prefabs.len() * E_PREFAB.size()
            + g.scenes.len() * TARGET_PTR_SIZE
            + g.prefabs
                .iter()
                .filter_map(|p| p.impostor.as_ref())
                .map(|im| E_IMPOSTOR.size() + im.frames.len() * E_IMPOSTOR_FRAME.size())
                .sum::<usize>()
            + g.prefabs
                .iter()
                .filter_map(|p| p.character.as_ref())
                .map(|c| {
                    E_CHARACTER.size()
                        + c.parts.len() * E_PART.size()
                        + c.anims
                            .iter()
                            .map(|a| {
                                E_ANIMATION.size()
                                    + (a.times.len() + a.angles.len()) * 2
                                    + a.name.len()
                                    + 1
                            })
                            .sum::<usize>()
                })
                .sum::<usize>(),
        ..Default::default()
    };
    z.text = g.font.as_ref().map_or(0, |f| E_FONT.size() + f.codes.len() * 2 + f.rows.len())
        + g.texts.iter().map(|(_, t)| TARGET_PTR_SIZE + t.len() + 1).sum::<usize>();
    z.cutscenes = g
        .cutscenes
        .iter()
        .map(|c| {
            E_CUTSCENE.size()
                + c.camera.len() * E_CUT_CAMERA.size()
                + c.actors
                    .iter()
                    .map(|a| E_CUT_ACTOR.size() + a.keys.len() * E_CUT_POSE.size())
                    .sum::<usize>()
                + c.events.len() * E_CUT_EVENT.size()
                + c.subtitles
                    .iter()
                    .map(|s| {
                        E_CUT_SUBTITLE.size()
                            + s.text.len()
                            + 1
                            + s.speaker.as_ref().map_or(0, |sp| sp.len() + 1)
                    })
                    .sum::<usize>()
        })
        .sum();
    for sc in &g.scenes {
        let m = &sc.map;
        let ninst: usize = m.chunks.iter().map(|c| c.instances.len()).sum();
        z.chunks += m.chunks.len() * (CHUNK_CELLS * CHUNK_CELLS * E_CELL.size() + E_CHUNK.size())
            + ninst * E_INSTANCE.size()
            + m.chunks.iter().map(|c| c.slopes.len()).sum::<usize>() * E_SLOPE.size();
        z.pvs += m.chunks.iter().map(|c| c.pvs.len() * 2).sum::<usize>();
        z.tables += E_GAME_DATA.size() + sc.spawns.len() * E_SPAWN.size();
        z.roads += roads_bytes(&sc.roads);
        z.volumes +=
            m.volumes.iter().map(|v| E_VOLUME.size() + v.pts.len() * E_VXZ.size()).sum::<usize>()
                + m.chunks.iter().map(|c| c.vols.len()).sum::<usize>() * E_VOLREF.size()
                + m.props.len() * E_PROP.size();
    }
    z
}

// ---------------------------------------------------------------------------------------------
// IR → field values.
// ---------------------------------------------------------------------------------------------

fn vtx(v: [i16; 3]) -> String {
    E_VTX16.init(&[("x", v[0].to_string()), ("y", v[1].to_string()), ("z", v[2].to_string())])
}

/// An `e_fx` literal with its value in metres as a comment.
fn fx(v: i32) -> String {
    format!("{v}/*{:.4}*/", f64::from(v) / 65536.0)
}

fn list<T: ToString>(v: &[T]) -> String {
    let items: Vec<String> = v.iter().map(|x| x.to_string()).collect();
    format!("{{{}}}", items.join(","))
}

fn ptr_or_null(cond: bool, expr: String) -> String {
    if cond { expr } else { "NULL".into() }
}

fn comment(s: &str) -> String {
    s.replace("*/", "* /")
}

/// Upper-case C identifier fragment for a macro name.
fn macro_name(s: &str) -> String {
    s.chars()
        .map(|c| if c.is_ascii_alphanumeric() { c.to_ascii_uppercase() } else { '_' })
        .collect()
}

const HEADER: &str = "/*\n * GENERATED by tinyengine-compiler (workflow/compiler). Do not edit.\n \
                      * Rebuilt from the asset files by the build (cmake --build).\n */\n";

/// `E_STATIC_ASSERT`s checking the emitter's struct model against the C layout.
fn layout_checks(o: &mut String) {
    let _ = writeln!(
        o,
        "/* The compiler's model of the e_assets.h layout (4- and 8-byte pointers). */"
    );
    for s in ALL_STRUCTS {
        let (s4, s8) = (s.layout(4).0, s.layout(8).0);
        let expected = if s4 == s8 {
            s4.to_string()
        } else {
            format!(
                "(sizeof(void *) == 4 ? {s4}u : sizeof(void *) == 8 ? {s8}u : sizeof({}))",
                s.name
            )
        };
        let _ = writeln!(
            o,
            "E_STATIC_ASSERT(sizeof({}) == {expected}, data_layout_{});",
            s.name, s.name
        );
    }
    o.push('\n');
}

/// Emits `data.c`.
pub fn emit_data_c(g: &IrGame) -> String {
    let mut o = String::new();
    o.push_str(HEADER);
    o.push_str("#include \"data.h\"\n\n");
    let _ = writeln!(
        o,
        "#if E_ASSETS_VERSION != {ASSETS_VERSION}\n#error \"data.c was generated for \
         E_ASSETS_VERSION {ASSETS_VERSION}: rebuild it (cmake --build)\"\n#endif\n"
    );
    layout_checks(&mut o);

    // Palettes and shade LUTs: one per fog colour (scenes without fog share the first).
    let colors: Vec<String> = g.palette.iter().map(|c| format!("0x{c:04X}")).collect();
    let colors: Vec<String> = colors.chunks(16).map(|l| l.join(",")).collect();
    for (k, l) in g.luts.iter().enumerate() {
        let lut = &l.lut;
        let sfx = lut_suffix(k);
        let _ = writeln!(
            o,
            "/* Shade LUT {k} (fog {}): {} rows of {} colours (the palette entries in use), \
             deduplicated.\n * Row (fog << {lb}) + light starts at s_shade[s_shade_rows[row]]; \
             {FOG_LEVELS} fog x {LIGHT_LEVELS} light levels.\n * Light level l scales by \
             (l + 1) / {LIGHT_LEVELS}; fog level f blends towards the fog colour by f / {}. */",
            l.fog,
            lut.shade.len() / lut.ncolors,
            lut.ncolors,
            FOG_LEVELS - 1,
            lb = LIGHT_LEVELS.trailing_zeros(),
        );
        hex_array(&mut o, "e_color", &format!("s_shade{sfx}"), &lut.shade, 4, 16);
        let rows: Vec<String> = lut.rows.iter().map(|r| r.to_string()).collect();
        rows_array(&mut o, "uint16_t", &format!("s_shade_rows{sfx}"), &rows, LIGHT_LEVELS);
        let _ = writeln!(
            o,
            "\n/* The shared palette, RGB565. Index 0 is transparent (it holds the sky colour). \
             {} of {PALETTE_SIZE} entries used. */",
            g.palette_used
        );
        let pal = E_PALETTE.init_pretty(&[
            ("colors", format!("{{\n        {}\n    }}", colors.join(",\n        "))),
            ("shade", format!("s_shade{sfx}")),
            ("rows", format!("s_shade_rows{sfx}")),
            ("ncolors", lut.ncolors.to_string()),
        ]);
        let _ = writeln!(o, "static const e_palette s_palettes{sfx}[1] = {{\n{pal}\n}};\n");
    }

    // Textures.
    for (i, t) in g.textures.iter().enumerate() {
        let _ = writeln!(
            o,
            "\n/* texture {i}: {} ({}x{}), texels[(v << log2w) | u], rows top to bottom */",
            comment(&t.name),
            t.width,
            t.height
        );
        hex_array(&mut o, "uint8_t", &format!("s_tex{i}_texels"), &t.texels, 2, 16);
    }
    if !g.textures.is_empty() {
        let rows: Vec<String> = g
            .textures
            .iter()
            .enumerate()
            .map(|(i, t)| {
                E_TEXTURE.init(&[
                    ("texels", format!("s_tex{i}_texels")),
                    ("log2w", t.log2w().to_string()),
                    ("log2h", t.log2h().to_string()),
                    ("palette", "0".into()),
                    ("flags", if t.has_alpha { TEX_TRANSPARENT } else { 0 }.to_string()),
                ])
            })
            .collect();
        o.push('\n');
        struct_array(&mut o, &E_TEXTURE, "s_textures", &rows, |i| comment(&g.textures[i].name));
    }

    // Materials.
    let rows: Vec<String> = g
        .materials
        .iter()
        .map(|m| {
            let tex = match m.kind {
                MaterialKind::Flat(_) => "E_NO_TEXTURE".to_string(),
                MaterialKind::Texture(t) => t.to_string(),
            };
            E_MATERIAL.init(&[
                ("palette", "0".into()),
                ("color", m.color.to_string()),
                ("texture", tex),
                ("flags", m.flags.to_string()),
            ])
        })
        .collect();
    let _ = writeln!(
        o,
        "\n/* Materials: flat (texture E_NO_TEXTURE) or textured (color = average). */"
    );
    struct_array(&mut o, &E_MATERIAL, "s_materials", &rows, |i| {
        let m = &g.materials[i];
        match m.kind {
            MaterialKind::Flat(c) => format!("{} {c}", comment(&m.name)),
            MaterialKind::Texture(t) => {
                format!("{} texture {}", comment(&m.name), comment(&g.textures[t].name))
            }
        }
    });

    // Meshes.
    for (i, m) in g.meshes.iter().enumerate() {
        let _ = writeln!(
            o,
            "\n/* mesh {i}: {}, {} verts, {} faces. Positions 8.8 m, pivot at the origin. */",
            comment(&m.name),
            m.verts.len(),
            m.faces.len()
        );
        let verts: Vec<String> = m.verts.iter().map(|&v| vtx(v)).collect();
        rows_array(&mut o, "e_vtx16", &format!("s_mesh{i}_verts"), &verts, 4);
        let faces: Vec<String> = m
            .faces
            .iter()
            .map(|f| {
                E_FACE.init(&[
                    ("v", list(&f.v)),
                    ("material", f.material.to_string()),
                    ("light", f.light.to_string()),
                    ("n", list(&f.n)),
                    ("flags", f.flags.to_string()),
                ])
            })
            .collect();
        rows_array(&mut o, "e_face", &format!("s_mesh{i}_faces"), &faces, 2);
        if m.has_uvs {
            let uvs: Vec<String> = m
                .faces
                .iter()
                .flat_map(|f| f.uv.iter())
                .map(|uv| E_UV.init(&[("u", uv[0].to_string()), ("v", uv[1].to_string())]))
                .collect();
            let _ = writeln!(o, "/* 3 per face, texels in 12.4 (0 for untextured faces) */");
            rows_array(&mut o, "e_uv", &format!("s_mesh{i}_uvs"), &uvs, 6);
        }
    }
    let rows: Vec<String> = g
        .meshes
        .iter()
        .enumerate()
        .map(|(i, m)| {
            E_MESH.init(&[
                ("verts", format!("s_mesh{i}_verts")),
                ("faces", format!("s_mesh{i}_faces")),
                ("uvs", ptr_or_null(m.has_uvs, format!("s_mesh{i}_uvs"))),
                ("nverts", m.verts.len().to_string()),
                ("nfaces", m.faces.len().to_string()),
                ("radius", fx(m.radius)),
                ("center", vtx(m.center)),
                ("bbox_min", vtx(m.bmin)),
                ("bbox_max", vtx(m.bmax)),
            ])
        })
        .collect();
    o.push('\n');
    struct_array(&mut o, &E_MESH, "s_meshes", &rows, |i| comment(&g.meshes[i].name));

    // Limbed characters.
    for (pi, p) in g.prefabs.iter().enumerate() {
        let Some(ch) = &p.character else { continue };
        let _ = writeln!(
            o,
            "\n/* character {}: {} parts, {} animations */",
            comment(&p.name),
            ch.parts.len(),
            ch.anims.len()
        );
        let rows: Vec<String> = ch
            .parts
            .iter()
            .map(|q| {
                E_PART.init(&[
                    ("mesh", format!("&s_meshes[{}]", q.mesh)),
                    ("joint", vtx(q.joint)),
                    (
                        "parent",
                        if q.parent == PART_ROOT {
                            "E_PART_ROOT".into()
                        } else {
                            q.parent.to_string()
                        },
                    ),
                ])
            })
            .collect();
        struct_array(&mut o, &E_PART, &format!("s_char{pi}_parts"), &rows, |i| {
            comment(&ch.parts[i].name)
        });
        let mut anims = Vec::new();
        for (ai, a) in ch.anims.iter().enumerate() {
            let times: Vec<String> = a.times.iter().map(|t| t.to_string()).collect();
            rows_array(&mut o, "uint16_t", &format!("s_char{pi}_anim{ai}_times"), &times, 16);
            let angles: Vec<String> = a.angles.iter().map(|v| format!("0x{v:04X}")).collect();
            rows_array(
                &mut o,
                "e_angle",
                &format!("s_char{pi}_anim{ai}_angles"),
                &angles,
                3 * ch.parts.len().min(5),
            );
            anims.push(E_ANIMATION.init(&[
                ("name", format!("\"{}\"", a.name)),
                ("times", format!("s_char{pi}_anim{ai}_times")),
                ("angles", format!("s_char{pi}_anim{ai}_angles")),
                ("duration", fx(a.duration)),
                ("nkeys", a.times.len().to_string()),
                ("loop", u8::from(a.looping).to_string()),
            ]));
        }
        if !anims.is_empty() {
            struct_array(&mut o, &E_ANIMATION, &format!("s_char{pi}_anims"), &anims, |i| {
                comment(&ch.anims[i].name)
            });
        }
        let c = E_CHARACTER.init(&[
            ("parts", format!("s_char{pi}_parts")),
            ("anims", ptr_or_null(!anims.is_empty(), format!("s_char{pi}_anims"))),
            ("nparts", ch.parts.len().to_string()),
            ("nanims", ch.anims.len().to_string()),
        ]);
        let _ = writeln!(o, "static const e_character s_char{pi} = {c};");
    }

    // Sprite impostors.
    for (pi, p) in g.prefabs.iter().enumerate() {
        let Some(im) = &p.impostor else { continue };
        let anims = p.character.as_ref().map_or(&[][..], |c| &c.anims[..]);
        let _ =
            writeln!(o, "\n/* sprites of {}: {} frame(s) */", comment(&p.name), im.frames.len());
        let rows: Vec<String> = im
            .frames
            .iter()
            .map(|&(a, t)| E_IMPOSTOR_FRAME.init(&[("t", t.to_string()), ("anim", a.to_string())]))
            .collect();
        struct_array(&mut o, &E_IMPOSTOR_FRAME, &format!("s_imp{pi}_frames"), &rows, |i| {
            let (a, t) = im.frames[i];
            let name = anims.get(usize::from(a)).map_or("rest", |x| x.name.as_str());
            format!("{} at {t} ms", comment(name))
        });
        let v = E_IMPOSTOR.init(&[
            ("frames", format!("s_imp{pi}_frames")),
            ("width", fx(im.width)),
            ("height", fx(im.height)),
            ("bottom", fx(im.bottom)),
            ("material", im.material.to_string()),
            ("ndirs", im.ndirs.to_string()),
            ("nframes", im.frames.len().to_string()),
            ("flags", if im.mirror { "E_IMPOSTOR_MIRROR".into() } else { "0".to_string() }),
            ("sprite_w", im.sprite_w.to_string()),
            ("sprite_h", im.sprite_h.to_string()),
            ("cols", im.cols.to_string()),
        ]);
        let _ = writeln!(o, "static const e_impostor s_imp{pi} = {v};");
    }

    // Prefabs.
    let rows: Vec<String> = g
        .prefabs
        .iter()
        .enumerate()
        .map(|(pi, p)| {
            let full = format!("&s_meshes[{}]", p.mesh_full);
            let boxm = p.mesh_box.map_or("NULL".to_string(), |b| format!("&s_meshes[{b}]"));
            E_PREFAB.init(&[
                ("mesh", format!("{{{full},{boxm}}}")),
                ("lod_dist", format!("{{{}}}", p.lod_dist.map(fx).join(","))),
                ("impostor_material", p.impostor_material.to_string()),
                ("impostor_texture", "E_NO_TEXTURE".into()),
                ("flags", "0".into()),
                ("character", ptr_or_null(p.character.is_some(), format!("&s_char{pi}"))),
                ("impostor", ptr_or_null(p.impostor.is_some(), format!("&s_imp{pi}"))),
            ])
        })
        .collect();
    let _ =
        writeln!(o, "\n/* Prefabs: mesh[full, box], lod_dist[full, box, impostor] in metres. */");
    struct_array(&mut o, &E_PREFAB, "s_prefabs", &rows, |i| comment(&g.prefabs[i].name));

    emit_text(&mut o, g);
    emit_cutscenes(&mut o, g);

    for k in 0..g.scenes.len() {
        emit_scene(&mut o, g, k);
    }
    let names: Vec<String> =
        (0..g.scenes.len()).map(|k| format!("&{}", scene_symbol(g, k))).collect();
    let _ = writeln!(
        o,
        "\n/* Every scene, alphabetical (DATA_SCENE_*). */\nconst e_game_data *const g_scenes[{}] = \
         {{{}}};",
        g.scenes.len(),
        names.join(", ")
    );
    o
}

/// Emits the font and the texts, shared by every scene.
fn emit_text(o: &mut String, g: &IrGame) {
    if let Some(f) = &g.font {
        let _ = writeln!(
            o,
            "\n/* The font: {} glyphs of {}x{} pixels sorted by code point, one byte per row (bit 7: \
             left). */",
            f.codes.len(),
            f.w,
            f.h
        );
        hex_array(o, "uint16_t", "s_font_codes", &f.codes, 4, 16);
        hex_array(o, "uint8_t", "s_font_rows", &f.rows, 2, usize::from(f.h));
        let font = E_FONT.init(&[
            ("codes", "s_font_codes".into()),
            ("rows", "s_font_rows".into()),
            ("nglyphs", f.codes.len().to_string()),
            ("w", f.w.to_string()),
            ("h", f.h.to_string()),
        ]);
        let _ = writeln!(o, "static const e_font s_font = {font};");
    }
    if !g.texts.is_empty() {
        let _ = writeln!(o, "\n/* The texts, UTF-8, alphabetical by name (DATA_TEXT_*). */");
        let _ = writeln!(o, "static const char *const s_texts[{}] = {{", g.texts.len());
        for (i, (name, text)) in g.texts.iter().enumerate() {
            let _ = writeln!(o, "    {}, /* {i}: {} */", c_string(text), comment(name));
        }
        o.push_str("};\n");
    }
}

/// Emits the cutscenes, shared by every scene: `s_cutscenes` and their tracks.
fn emit_cutscenes(o: &mut String, g: &IrGame) {
    if g.cutscenes.is_empty() {
        return;
    }
    let mut rows = Vec::new();
    for (i, c) in g.cutscenes.iter().enumerate() {
        let _ = writeln!(o, "\n/* Cutscene {i}: {}. Times in 16.16 s. */", comment(&c.name));
        if !c.camera.is_empty() {
            let keys: Vec<String> = c
                .camera
                .iter()
                .map(|k| {
                    E_CUT_CAMERA.init(&[
                        ("t", fx(k.t)),
                        ("pos", format!("{{{}}}", k.pos.map(fx).join(", "))),
                        ("target", format!("{{{}}}", k.target.map(fx).join(", "))),
                        ("ease", k.ease.to_string()),
                    ])
                })
                .collect();
            struct_array(o, &E_CUT_CAMERA, &format!("s_cut{i}_camera"), &keys, |_| "camera".into());
        }
        let mut actors = Vec::new();
        for (j, a) in c.actors.iter().enumerate() {
            let keys: Vec<String> = a
                .keys
                .iter()
                .map(|k| {
                    E_CUT_POSE.init(&[
                        ("t", fx(k.t)),
                        ("pos", format!("{{{}}}", k.pos.map(fx).join(", "))),
                        ("yaw", k.yaw.to_string()),
                        ("anim", k.anim.to_string()),
                    ])
                })
                .collect();
            let name = format!("s_cut{i}_keys{j}");
            struct_array(o, &E_CUT_POSE, &name, &keys, |_| comment(&a.name));
            actors.push(E_CUT_ACTOR.init(&[
                ("keys", name),
                ("nkeys", a.keys.len().to_string()),
                ("prefab", a.prefab.to_string()),
                ("flags", a.flags.to_string()),
            ]));
        }
        if !actors.is_empty() {
            struct_array(o, &E_CUT_ACTOR, &format!("s_cut{i}_actors"), &actors, |j| {
                comment(&c.actors[j].name)
            });
        }
        if !c.events.is_empty() {
            let events: Vec<String> = c
                .events
                .iter()
                .map(|&(t, id)| E_CUT_EVENT.init(&[("t", fx(t)), ("id", id.to_string())]))
                .collect();
            struct_array(o, &E_CUT_EVENT, &format!("s_cut{i}_events"), &events, |j| {
                comment(&g.events[usize::from(c.events[j].1)])
            });
        }
        if !c.subtitles.is_empty() {
            let subs: Vec<String> = c
                .subtitles
                .iter()
                .map(|s| {
                    E_CUT_SUBTITLE.init(&[
                        ("t", fx(s.t)),
                        ("duration", fx(s.duration)),
                        (
                            "speaker",
                            s.speaker.as_ref().map_or("NULL".to_string(), |sp| c_string(sp)),
                        ),
                        ("text", c_string(&s.text)),
                    ])
                })
                .collect();
            struct_array(o, &E_CUT_SUBTITLE, &format!("s_cut{i}_subtitles"), &subs, |j| {
                j.to_string()
            });
        }
        let list = |n: usize, what: &str| ptr_or_null(n > 0, format!("s_cut{i}_{what}"));
        rows.push(E_CUTSCENE.init(&[
            ("camera", list(c.camera.len(), "camera")),
            ("actors", list(c.actors.len(), "actors")),
            ("events", list(c.events.len(), "events")),
            ("subtitles", list(c.subtitles.len(), "subtitles")),
            ("duration", fx(c.duration)),
            ("ncamera", c.camera.len().to_string()),
            ("nactors", c.actors.len().to_string()),
            ("nevents", c.events.len().to_string()),
            ("nsubtitles", c.subtitles.len().to_string()),
            ("scene", c.scene.to_string()),
        ]));
    }
    let _ = writeln!(o, "\n/* Every cutscene, alphabetical (DATA_CUTSCENE_*). */");
    struct_array(o, &E_CUTSCENE, "s_cutscenes", &rows, |i| comment(&g.cutscenes[i].name));
}

/// A C string literal of the UTF-8 bytes of `s`, in plain ASCII (three-digit octal escapes,
/// which no following digit can extend; `?` escaped against trigraphs).
fn c_string(s: &str) -> String {
    let mut o = String::from("\"");
    for b in s.bytes() {
        match b {
            b'"' | b'\\' | b'?' => {
                o.push('\\');
                o.push(char::from(b));
            }
            b'\n' => o.push_str("\\n"),
            0x20..=0x7e => o.push(char::from(b)),
            _ => {
                let _ = write!(o, "\\{b:03o}");
            }
        }
    }
    o.push('"');
    o
}

/// Suffix of the symbols of shade LUT `k`: none for the first one.
fn lut_suffix(k: usize) -> String {
    if k == 0 { String::new() } else { k.to_string() }
}

/// The C object of scene `k`: `g_game_data` for the start scene, else `g_scene_<name>`.
fn scene_symbol(g: &IrGame, k: usize) -> String {
    if k == g.start { "g_game_data".into() } else { format!("g_scene_{}", g.scenes[k].name) }
}

/// Emits the arrays and the `e_game_data` of scene `k`. The start scene's arrays keep the
/// plain names (`s_cells`…), the others' carry the scene name (`s_<scene>_cells`…).
fn emit_scene(o: &mut String, g: &IrGame, k: usize) {
    let sc = &g.scenes[k];
    let p = if k == g.start { String::new() } else { format!("{}_", sc.name) };
    let _ = writeln!(o, "\n/* ===== Scene {k}: {} ===== */", comment(&sc.name));
    // Cells.
    let n = CHUNK_CELLS * CHUNK_CELLS;
    let _ = writeln!(
        o,
        "\n/* Cells, {n} per chunk, chunk after chunk; in a chunk cells[z * {CHUNK_CELLS} + x].\n * \
         height in 0.25 m steps, ground = material, flags E_CELL_*, slope = index into the \
         chunk's slopes. */"
    );
    let _ = writeln!(o, "static const e_cell s_{p}cells[{}] = {{", sc.map.chunks.len() * n);
    let cw = usize::from(sc.map.cw);
    for (ci, c) in sc.map.chunks.iter().enumerate() {
        let _ = writeln!(o, "    /* chunk {ci} ({}, {}) */", ci % cw, ci / cw);
        for row in c.cells.chunks(CHUNK_CELLS) {
            let cells: Vec<String> = row
                .iter()
                .map(|cell| {
                    format!("{{{},{},{},{}}}", cell.height, cell.ground, cell.flags, cell.slope)
                })
                .collect();
            let _ = writeln!(o, "    {},", cells.join(","));
        }
    }
    o.push_str("};\n");

    // Instances.
    let ninst: usize = sc.map.chunks.iter().map(|c| c.instances.len()).sum();
    if ninst > 0 {
        let _ = writeln!(
            o,
            "\n/* Instances: x, y, z relative to the chunk's min corner (8.8 m); yaw: 65536 = one \
             turn, counter-clockwise from above. */"
        );
        let _ = writeln!(o, "static const e_instance s_{p}instances[{ninst}] = {{");
        for (ci, c) in sc.map.chunks.iter().enumerate() {
            for i in &c.instances {
                let v = E_INSTANCE.init(&[
                    ("prefab", i.prefab.to_string()),
                    ("x", i.x.to_string()),
                    ("y", i.y.to_string()),
                    ("z", i.z.to_string()),
                    ("yaw", i.yaw.to_string()),
                    ("pitch", i.pitch.to_string()),
                    ("roll", i.roll.to_string()),
                    ("flags", "0".into()),
                ]);
                let name = comment(&g.prefabs[usize::from(i.prefab)].name);
                let _ = writeln!(o, "    {v}, /* chunk {ci}: {name} */");
            }
        }
        o.push_str("};\n");
    }

    // PVS.
    let npvs: usize = sc.map.chunks.iter().map(|c| c.pvs.len()).sum();
    if npvs > 0 {
        let _ = writeln!(
            o,
            "\n/* Potentially visible sets (workflow/compiler/src/pvs.rs): per chunk, {} masks \
             [eye level][region z][region x];\n * bit (dz + 1) * 3 + dx + 1 is the chunk (cx + \
             dx, cz + dz). */",
            PVS_MASKS
        );
        let _ = writeln!(o, "static const uint16_t s_{p}pvs[{npvs}] = {{");
        for (ci, c) in sc.map.chunks.iter().enumerate() {
            if !c.pvs.is_empty() {
                let items: Vec<String> = c.pvs.iter().map(|v| format!("0x{v:03X}")).collect();
                let _ = writeln!(o, "    /* {ci} */ {},", items.join(","));
            }
        }
        o.push_str("};\n");
    }

    // Slopes.
    let nslopes: usize = sc.map.chunks.iter().map(|c| c.slopes.len()).sum();
    if nslopes > 0 {
        let _ = writeln!(
            o,
            "\n/* Sloped cells: corner heights {{nw, ne, sw, se}} (0.25 m steps) and the light of \
             the triangles\n * NW-NE-SE and NW-SE-SW; grouped by chunk. */"
        );
        let _ = writeln!(o, "static const e_slope s_{p}slopes[{nslopes}] = {{");
        for (ci, c) in sc.map.chunks.iter().enumerate() {
            for sl in &c.slopes {
                let v = E_SLOPE.init(&[("h", list(&sl.h)), ("light", list(&sl.light))]);
                let _ = writeln!(o, "    {v}, /* chunk {ci} */");
            }
        }
        o.push_str("};\n");
    }

    // Volumes, the chunks' volume lists and the props.
    let m = &sc.map;
    if !m.volumes.is_empty() {
        let _ = writeln!(
            o,
            "\n/* Volumes (docs/formats.md 5.1): base points in world metres, counter-clockwise \
             from above. */"
        );
        let npts: usize = m.volumes.iter().map(|v| v.pts.len()).sum();
        let _ = writeln!(o, "static const e_vxz s_{p}vol_pts[{npts}] = {{");
        for (i, v) in m.volumes.iter().enumerate() {
            let pts: Vec<String> =
                v.pts.iter().map(|p| E_VXZ.init(&[("x", fx(p[0])), ("z", fx(p[1]))])).collect();
            let _ = writeln!(o, "    /* {i} */ {},", pts.join(","));
        }
        o.push_str("};\n");
        let plane =
            |p: &IrPlane| E_VPLANE.init(&[("h0", fx(p.h0)), ("gx", fx(p.gx)), ("gz", fx(p.gz))]);
        let mut off = 0usize;
        let rows: Vec<String> = m
            .volumes
            .iter()
            .map(|v| {
                let r = E_VOLUME.init(&[
                    ("pts", format!("&s_{p}vol_pts[{off}]")),
                    ("bottom", plane(&v.bottom)),
                    ("top", plane(&v.top)),
                    ("instance", v.instance.to_string()),
                    ("npts", v.pts.len().to_string()),
                    ("flags", v.flags.to_string()),
                    ("tag", v.tag.to_string()),
                ]);
                off += v.pts.len();
                r
            })
            .collect();
        struct_array(o, &E_VOLUME, &format!("s_{p}volumes"), &rows, |i| {
            let v = &m.volumes[i];
            let id = m.instance_ids.iter().find(|(_, g)| *g == v.instance).map_or("", |x| &x.0);
            format!("instance {} {}", v.instance, comment(id))
        });
    }
    let nrefs: usize = m.chunks.iter().map(|c| c.vols.len()).sum();
    if nrefs > 0 {
        let _ = writeln!(
            o,
            "\n/* Volumes over each chunk, with the local cells (inclusive) of their bounding \
             box; grouped by chunk. */"
        );
        let _ = writeln!(o, "static const e_volref s_{p}volrefs[{nrefs}] = {{");
        for (ci, c) in m.chunks.iter().enumerate() {
            if c.vols.is_empty() {
                continue;
            }
            let items: Vec<String> = c
                .vols
                .iter()
                .map(|r| {
                    E_VOLREF.init(&[
                        ("volume", r.volume.to_string()),
                        ("x0", r.x0.to_string()),
                        ("z0", r.z0.to_string()),
                        ("x1", r.x1.to_string()),
                        ("z1", r.z1.to_string()),
                    ])
                })
                .collect();
            let _ = writeln!(o, "    /* chunk {ci} */ {},", items.join(","));
        }
        o.push_str("};\n");
    }
    if !m.props.is_empty() {
        let rows: Vec<String> = m
            .props
            .iter()
            .map(|p| {
                E_PROP.init(&[
                    ("instance", p.instance.to_string()),
                    ("key", p.key.to_string()),
                    ("value", format!("{}", p.value)),
                ])
            })
            .collect();
        let _ = writeln!(o, "\n/* Instance props, sorted by instance then key. */");
        struct_array(o, &E_PROP, &format!("s_{p}props"), &rows, |i| {
            comment(&m.prop_keys[usize::from(m.props[i].key)])
        });
    }

    // Chunks.
    let mut off = 0usize;
    let mut vol_off = 0usize;
    let mut pvs_off = 0usize;
    let mut slope_off = 0usize;
    let rows: Vec<String> = sc
        .map
        .chunks
        .iter()
        .enumerate()
        .map(|(ci, c)| {
            let s = E_CHUNK.init(&[
                ("cells", format!("&s_{p}cells[{}]", ci * n)),
                (
                    "instances",
                    ptr_or_null(!c.instances.is_empty(), format!("&s_{p}instances[{off}]")),
                ),
                ("packed", "NULL".into()),
                ("pvs", ptr_or_null(!c.pvs.is_empty(), format!("&s_{p}pvs[{pvs_off}]"))),
                ("slopes", ptr_or_null(!c.slopes.is_empty(), format!("&s_{p}slopes[{slope_off}]"))),
                ("vols", ptr_or_null(!c.vols.is_empty(), format!("&s_{p}volrefs[{vol_off}]"))),
                ("packed_size", "0".into()),
                ("ninstances", c.instances.len().to_string()),
                ("npvs", c.pvs.len().to_string()),
                ("bbox_min", vtx(c.bmin)),
                ("bbox_max", vtx(c.bmax)),
                ("flags", "0".into()),
                ("nslopes", c.slopes.len().to_string()),
                ("nvols", c.vols.len().to_string()),
            ]);
            vol_off += c.vols.len();
            off += c.instances.len();
            pvs_off += c.pvs.len();
            slope_off += c.slopes.len();
            s
        })
        .collect();
    let _ = writeln!(
        o,
        "\n/* Chunks, row-major: chunks[cz * chunks_w + cx]. Boxes in chunk space, 8.8 m. */"
    );
    struct_array(o, &E_CHUNK, &format!("s_{p}chunks"), &rows, |i| {
        format!("({}, {})", i % cw, i / cw)
    });

    // Road graph.
    let r = &sc.roads;
    let has_roads = !r.nodes.is_empty();
    if has_roads {
        let _ = writeln!(
            o,
            "\n/* Road graph (workflow/compiler/src/roads.rs): {} nodes, {} lanes, {} component(s). \
             Positions in 1/16 m,\n * directions Q14, right-hand traffic. A node's outgoing \
             lanes are lanes[first_lane .. first_lane + nout). */",
            r.nodes.len(),
            r.lanes.len(),
            r.components.len()
        );
        let rows: Vec<String> = r
            .nodes
            .iter()
            .map(|n| {
                E_ROAD_NODE.init(&[
                    ("x", n.x.to_string()),
                    ("z", n.z.to_string()),
                    ("hx", n.hx.to_string()),
                    ("hz", n.hz.to_string()),
                    ("first_lane", n.first_lane.to_string()),
                    ("nout", n.nout.to_string()),
                    ("flags", n.flags.to_string()),
                ])
            })
            .collect();
        struct_array(o, &E_ROAD_NODE, &format!("s_{p}road_nodes"), &rows, |i| {
            let n = &r.nodes[i];
            let kind = if n.flags & NODE_DEAD_END != 0 { "dead end" } else { "junction" };
            format!("({:.1}, {:.1}) m, {kind}", f64::from(n.x) / 16.0, f64::from(n.z) / 16.0)
        });
        let rows: Vec<String> = r
            .lanes
            .iter()
            .map(|l| {
                E_ROAD_LANE.init(&[
                    ("x0", l.x0.to_string()),
                    ("z0", l.z0.to_string()),
                    ("x1", l.x1.to_string()),
                    ("z1", l.z1.to_string()),
                    ("length", l.length.to_string()),
                    ("heading", format!("0x{:04X}", l.heading)),
                    ("dx", l.dx.to_string()),
                    ("dz", l.dz.to_string()),
                    ("from", l.from.to_string()),
                    ("to", l.to.to_string()),
                    ("reverse", l.reverse.to_string()),
                    ("width", l.width.to_string()),
                    ("flags", "0".into()),
                ])
            })
            .collect();
        struct_array(o, &E_ROAD_LANE, &format!("s_{p}road_lanes"), &rows, |i| {
            let l = &r.lanes[i];
            format!("node {} -> {}, {:.1} m", l.from, l.to, f64::from(l.length) / 16.0)
        });
        let graph = E_ROAD_GRAPH.init(&[
            ("nodes", format!("s_{p}road_nodes")),
            ("lanes", format!("s_{p}road_lanes")),
            ("nnodes", r.nodes.len().to_string()),
            ("nlanes", r.lanes.len().to_string()),
        ]);
        let _ = writeln!(o, "static const e_road_graph s_roads = {graph};");
    }

    // Spawns and the root.
    let rows: Vec<String> = sc
        .spawns
        .iter()
        .map(|(_, s)| {
            E_SPAWN.init(&[
                ("pos", format!("{{{}}}", s.pos.map(fx).join(", "))),
                ("yaw", s.yaw.to_string()),
            ])
        })
        .collect();
    let _ = writeln!(o, "\n/* Spawns of the scene, alphabetical. */");
    struct_array(o, &E_SPAWN, &format!("s_{p}spawns"), &rows, |i| comment(&sc.spawns[i].0));
    let s = &sc.spawn;
    let gd = E_GAME_DATA.init_pretty(&[
        ("version", "E_ASSETS_VERSION".into()),
        ("palettes", format!("s_palettes{}", lut_suffix(sc.lut))),
        ("textures", ptr_or_null(!g.textures.is_empty(), "s_textures".into())),
        ("materials", "s_materials".into()),
        ("meshes", "s_meshes".into()),
        ("prefabs", ptr_or_null(!g.prefabs.is_empty(), "s_prefabs".into())),
        ("chunks", format!("s_{p}chunks")),
        ("npalettes", "1".into()),
        ("ntextures", g.textures.len().to_string()),
        ("nmaterials", g.materials.len().to_string()),
        ("nmeshes", g.meshes.len().to_string()),
        ("nprefabs", g.prefabs.len().to_string()),
        ("chunks_w", sc.map.cw.to_string()),
        ("chunks_h", sc.map.ch.to_string()),
        ("sky_color", format!("0x{:04X} /* {} */", sc.sky.to_rgb565(), sc.sky)),
        ("ambient", g.ambient.to_string()),
        ("sun_dir", format!("{{{}}}", g.sun_dir.map(fx).join(", "))),
        ("spawn_pos", format!("{{{}}}", s.pos.map(fx).join(", "))),
        ("spawn_yaw", s.yaw.to_string()),
        ("roads", ptr_or_null(has_roads, format!("&s_{p}roads"))),
        ("fog_start", fx(sc.fog_start)),
        ("fog_end", fx(sc.fog_end)),
        ("fog_color", format!("0x{:04X} /* {} */", sc.fog_color.to_rgb565(), sc.fog_color)),
        ("pad3", "0".into()),
        ("volumes", ptr_or_null(!sc.map.volumes.is_empty(), format!("s_{p}volumes"))),
        ("instances", ptr_or_null(ninst > 0, format!("s_{p}instances"))),
        ("props", ptr_or_null(!sc.map.props.is_empty(), format!("s_{p}props"))),
        ("nvolumes", sc.map.volumes.len().to_string()),
        ("ninstances", ninst.to_string()),
        ("nprops", sc.map.props.len().to_string()),
        ("spawns", format!("s_{p}spawns")),
        ("scenes", "g_scenes".into()),
        ("camera_dist", fx(sc.camera_dist)),
        ("nspawns", sc.spawns.len().to_string()),
        ("nscenes", g.scenes.len().to_string()),
        ("scene", k.to_string()),
        ("font", ptr_or_null(g.font.is_some(), "&s_font".into())),
        ("texts", ptr_or_null(!g.texts.is_empty(), "s_texts".into())),
        ("ntexts", g.texts.len().to_string()),
        ("cutscenes", ptr_or_null(!g.cutscenes.is_empty(), "s_cutscenes".into())),
        ("ncutscenes", g.cutscenes.len().to_string()),
    ]);
    let _ = writeln!(o, "\nconst e_game_data {} = {gd};", scene_symbol(g, k));
}

/// Emits `data.h`. Fails when two names map to the same macro.
pub fn emit_data_h(g: &IrGame) -> Result<String> {
    let mut o = String::new();
    let st = g.start();
    o.push_str(HEADER);
    let _ = writeln!(o, "#ifndef DATA_H\n#define DATA_H\n\n#include \"{ASSETS_INCLUDE}\"\n");
    let _ = writeln!(
        o,
        "/* Root of all game content, in flash: the start scene. Pass it to e_init. */"
    );
    let _ = writeln!(o, "extern const e_game_data g_game_data;");
    let _ =
        writeln!(o, "/* The other scenes (e_set_scene), and every scene in DATA_SCENE_* order. */");
    for k in (0..g.scenes.len()).filter(|&k| k != g.start) {
        let _ = writeln!(o, "extern const e_game_data {};", scene_symbol(g, k));
    }
    let _ = writeln!(o, "extern const e_game_data *const g_scenes[{}];\n", g.scenes.len());
    let _ = writeln!(
        o,
        "/* Start scene size in cells ({} m and {} m per cell and height step; scene {}x{}). */",
        CELL_SIZE_M, HEIGHT_STEP_M, st.map.src_width, st.map.src_height
    );
    let _ = writeln!(o, "#define DATA_MAP_CELLS_W {}", usize::from(st.map.cw) * CHUNK_CELLS);
    let _ = writeln!(o, "#define DATA_MAP_CELLS_H {}\n", usize::from(st.map.ch) * CHUNK_CELLS);

    let mut seen = HashSet::new();
    let mut define = |o: &mut String, m: String, v: String| -> Result<()> {
        if !seen.insert(m.clone()) {
            bail!("two asset names map to the same C macro {m}");
        }
        let _ = writeln!(o, "#define {m} {v}");
        Ok(())
    };
    let _ = writeln!(
        o,
        "/* Prefab indices (e_game_data.prefabs): one per object file, in alphabetical order. */"
    );
    for (i, p) in g.prefabs.iter().enumerate() {
        define(&mut o, format!("DATA_PREFAB_{}", macro_name(&p.name)), i.to_string())?;
    }
    define(&mut o, "DATA_PREFAB_COUNT".into(), g.prefabs.len().to_string())?;
    define(&mut o, "DATA_PLAYER_PREFAB".into(), g.player_prefab.to_string())?;
    let _ = writeln!(o, "\n/* Animations of the limbed characters (e_draw_prefab_anim). */");
    for p in &g.prefabs {
        for (i, a) in p.character.iter().flat_map(|c| c.anims.iter()).enumerate() {
            define(
                &mut o,
                format!("DATA_ANIM_{}_{}", macro_name(&p.name), macro_name(&a.name)),
                i.to_string(),
            )?;
        }
    }
    let _ = writeln!(
        o,
        "\n/* Ground types: the e_cell.ground value (a material index) of the cells of each \
         terrain\n * material of the scenes, e.g. cell->ground == DATA_GROUND_SIDEWALK. */"
    );
    for gr in &g.grounds {
        define(&mut o, format!("DATA_GROUND_{}", macro_name(&gr.name)), gr.material.to_string())?;
    }
    let _ = writeln!(
        o,
        "\n/* Road graph size of the start scene (g_game_data.roads, NULL when both are 0). */"
    );
    define(&mut o, "DATA_ROAD_NODE_COUNT".into(), st.roads.nodes.len().to_string())?;
    define(&mut o, "DATA_ROAD_LANE_COUNT".into(), st.roads.lanes.len().to_string())?;
    let _ = writeln!(o, "\n/* Zone tags (e_volume.tag, e_world_zone.tag), from 1. */");
    for (i, t) in st.map.tags.iter().enumerate() {
        define(&mut o, format!("DATA_TAG_{}", macro_name(t)), (i + 1).to_string())?;
    }
    let _ = writeln!(o, "\n/* Prop keys (e_prop.key, e_world_prop). */");
    for (i, k) in st.map.prop_keys.iter().enumerate() {
        define(&mut o, format!("DATA_PROP_{}", macro_name(k)), i.to_string())?;
    }
    let _ = writeln!(o, "\n/* Texts of the project (e_text, instance props). */");
    define(&mut o, "DATA_TEXT_COUNT".into(), g.texts.len().to_string())?;
    for (i, (name, _)) in g.texts.iter().enumerate() {
        define(&mut o, format!("DATA_TEXT_{}", macro_name(name)), i.to_string())?;
    }
    let _ = writeln!(
        o,
        "\n/* Cutscenes (e_cutscene_play) and their events (e_cutscene_event). \
         DATA_INTRO_CUTSCENE,\n * when defined, is the one the game starts with. */"
    );
    define(&mut o, "DATA_CUTSCENE_COUNT".into(), g.cutscenes.len().to_string())?;
    for (i, c) in g.cutscenes.iter().enumerate() {
        define(&mut o, format!("DATA_CUTSCENE_{}", macro_name(&c.name)), i.to_string())?;
    }
    define(&mut o, "DATA_EVENT_COUNT".into(), g.events.len().to_string())?;
    for (i, name) in g.events.iter().enumerate() {
        define(&mut o, format!("DATA_EVENT_{}", macro_name(name)), i.to_string())?;
    }
    if let Some(i) = g.intro {
        define(&mut o, "DATA_INTRO_CUTSCENE".into(), i.to_string())?;
    }
    let _ =
        writeln!(o, "\n/* Scenes (index into g_scenes, e_game_data.scene) and their spawns. */");
    define(&mut o, "DATA_SCENE_COUNT".into(), g.scenes.len().to_string())?;
    for (k, sc) in g.scenes.iter().enumerate() {
        define(&mut o, format!("DATA_SCENE_{}", macro_name(&sc.name)), k.to_string())?;
    }
    for sc in &g.scenes {
        for (i, (name, _)) in sc.spawns.iter().enumerate() {
            define(
                &mut o,
                format!("DATA_SPAWN_{}_{}", macro_name(&sc.name), macro_name(name)),
                i.to_string(),
            )?;
        }
    }
    let _ = writeln!(
        o,
        "\n/* Instances by id (index into the scene's instances, e_world_instance). */"
    );
    let ninst: usize = st.map.chunks.iter().map(|c| c.instances.len()).sum();
    define(&mut o, "DATA_INSTANCE_COUNT".into(), ninst.to_string())?;
    for sc in &g.scenes {
        let mut ids = sc.map.instance_ids.clone();
        ids.sort();
        for (id, i) in ids {
            define(
                &mut o,
                format!("DATA_INSTANCE_{}_{}", macro_name(&sc.name), macro_name(&id)),
                i.to_string(),
            )?;
        }
    }
    let _ = writeln!(o, "\n#endif /* DATA_H */");
    Ok(o)
}

fn hex_array<T: Into<u32> + Copy>(
    o: &mut String,
    ty: &str,
    name: &str,
    v: &[T],
    digits: usize,
    per_line: usize,
) {
    let _ = writeln!(o, "static const {ty} {name}[{}] = {{", v.len());
    for line in v.chunks(per_line) {
        let items: Vec<String> =
            line.iter().map(|&x| format!("0x{:0digits$X}", x.into())).collect();
        let _ = writeln!(o, "    {},", items.join(","));
    }
    o.push_str("};\n");
}

fn rows_array(o: &mut String, ty: &str, name: &str, rows: &[String], per_line: usize) {
    let _ = writeln!(o, "static const {ty} {name}[{}] = {{", rows.len());
    for line in rows.chunks(per_line) {
        let _ = writeln!(o, "    {},", line.join(","));
    }
    o.push_str("};\n");
}

fn struct_array(
    o: &mut String,
    s: &CStruct,
    name: &str,
    rows: &[String],
    label: impl Fn(usize) -> String,
) {
    let _ = writeln!(o, "static const {} {name}[{}] = {{", s.name, rows.len());
    for (i, r) in rows.iter().enumerate() {
        let _ = writeln!(o, "    {r}, /* {i}: {} */", label(i));
    }
    o.push_str("};\n");
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn struct_sizes_match_the_e_assets_h_static_asserts() {
        // Pinned by E_STATIC_ASSERT in e_assets.h.
        assert_eq!(E_VTX16.size(), 6);
        assert_eq!(E_FACE.size(), 12);
        assert_eq!(E_UV.size(), 4);
        assert_eq!(E_MATERIAL.size(), 4);
        assert_eq!(E_INSTANCE.size(), 16);
        assert_eq!(E_CELL.size(), 4);
        // Pointer-dependent ones, 32-bit targets.
        assert_eq!(E_MESH.size(), 40);
        assert_eq!(E_PALETTE.size(), 524);
        assert_eq!(E_TEXTURE.size(), 8);
        assert_eq!(E_PREFAB.size(), 32);
        assert_eq!(E_PART.size(), 12);
        assert_eq!(E_ANIMATION.size(), 20);
        assert_eq!(E_CHARACTER.size(), 12);
        assert_eq!(E_IMPOSTOR.size(), 24);
        assert_eq!(E_IMPOSTOR_FRAME.size(), 4);
        assert_eq!(E_SLOPE.size(), 6);
        assert_eq!(E_CHUNK.size(), 52);
        assert_eq!(E_VOLUME.size(), 36);
        assert_eq!(E_VOLREF.size(), 6);
        assert_eq!(E_PROP.size(), 8);
        assert_eq!(E_GAME_DATA.size(), 152);
        assert_eq!(E_CUT_CAMERA.size(), 32);
        assert_eq!(E_CUT_POSE.size(), 20);
        assert_eq!(E_CUT_ACTOR.size(), 12);
        assert_eq!(E_CUT_EVENT.size(), 8);
        assert_eq!(E_CUT_SUBTITLE.size(), 16);
        assert_eq!(E_CUTSCENE.size(), 32);
        assert_eq!(E_FONT.size(), 12);
        assert_eq!(E_SPAWN.size(), 16);
        assert_eq!(E_ROAD_NODE.size(), 12);
        assert_eq!(E_ROAD_LANE.size(), 24);
        assert_eq!(E_ROAD_GRAPH.size(), 12);
        // 64-bit desktop.
        assert_eq!(E_MESH.layout(8).0, 56);
        assert_eq!(E_CHUNK.layout(8).0, 80);
        assert_eq!(E_GAME_DATA.layout(8).0, 232);
        assert_eq!(E_CUT_ACTOR.layout(8).0, 16);
        assert_eq!(E_CUT_SUBTITLE.layout(8).0, 24);
        assert_eq!(E_CUTSCENE.layout(8).0, 48);
        assert_eq!(E_FONT.layout(8).0, 24);
        assert_eq!(E_ROAD_GRAPH.layout(8).0, 24);
    }

    #[test]
    fn c_strings_are_plain_ascii() {
        assert_eq!(c_string("a \"b\"\n?"), r#""a \"b\"\n\?""#);
        assert_eq!(c_string("é1\\"), r#""\303\2511\\""#);
    }

    #[test]
    fn init_orders_fields_and_skips_padding() {
        let s = E_PALETTE.init(&[
            ("ncolors", "3".into()),
            ("colors", "c".into()),
            ("shade", "s".into()),
            ("rows", "r".into()),
        ]);
        assert_eq!(s, "{.colors=c,.shade=s,.rows=r,.ncolors=3}");
    }

    #[test]
    #[should_panic(expected = "e_cell.color is not in the field table")]
    fn init_rejects_unknown_fields() {
        E_CELL.init(&[("color", "1".into())]);
    }

    #[test]
    #[should_panic(expected = "e_cell.height has no value")]
    fn init_rejects_missing_fields() {
        E_CELL.init(&[("ground", "1".into()), ("flags", "0".into())]);
    }
}
