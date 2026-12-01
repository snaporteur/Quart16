//! The model of the C layout of `src/engine/e_assets.h`: every struct the generated code
//! fills is described once, by its fields (C name and type, in declaration order). Keep these
//! tables in sync with the header.

use std::fmt::Write as _;

use crate::ir::PALETTE_SIZE;

use CType::*;

/// Bytes of a pointer on the device targets (Casio SH4, NumWorks Cortex-M7).
pub const TARGET_PTR_SIZE: usize = 4;

/// The C type of a struct field.
#[derive(Debug, Clone, Copy)]
pub(super) enum CType {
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

/// A C struct of the contract.
#[derive(Debug)]
pub(super) struct CStruct {
    pub name: &'static str,
    /// Fields in declaration order. A field named `pad*` may be left without a value.
    fields: &'static [(&'static str, CType)],
}

impl CStruct {
    /// `(sizeof, alignof)` with the usual C layout rules.
    pub const fn layout(&self, ptr: usize) -> (usize, usize) {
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
    pub const fn size(&self) -> usize {
        self.layout(TARGET_PTR_SIZE).0
    }

    /// Designated initializer `{.a=1,.b=2}`; checks the values against the table.
    pub fn init(&self, values: &[(&str, String)]) -> String {
        self.init_sep(values, "{", ",", "}")
    }

    /// Same as [`CStruct::init`], one field per line.
    pub fn init_pretty(&self, values: &[(&str, String)]) -> String {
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

pub(super) const E_VTX16: CStruct =
    CStruct { name: "e_vtx16", fields: &[("x", I16), ("y", I16), ("z", I16)] };
pub(super) const E_FACE: CStruct = CStruct {
    name: "e_face",
    fields: &[
        ("v", Array(&U16, 3)),
        ("material", U8),
        ("light", U8),
        ("n", Array(&I8, 3)),
        ("flags", U8),
    ],
};
pub(super) const E_UV: CStruct = CStruct { name: "e_uv", fields: &[("u", I16), ("v", I16)] };
pub(super) const E_MESH: CStruct = CStruct {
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
pub(super) const E_PALETTE: CStruct = CStruct {
    name: "e_palette",
    fields: &[
        ("colors", Array(&Color, PALETTE_SIZE)),
        ("shade", Ptr),
        ("rows", Ptr),
        ("ncolors", U16),
        ("pad", U16),
    ],
};
pub(super) const E_TEXTURE: CStruct = CStruct {
    name: "e_texture",
    fields: &[("texels", Ptr), ("log2w", U8), ("log2h", U8), ("palette", U8), ("flags", U8)],
};
pub(super) const E_MATERIAL: CStruct = CStruct {
    name: "e_material",
    fields: &[("palette", U8), ("color", U8), ("texture", U8), ("flags", U8)],
};
pub(super) const E_PREFAB: CStruct = CStruct {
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
pub(super) const E_PART: CStruct = CStruct {
    name: "e_part",
    fields: &[("mesh", Ptr), ("joint", Struct(&E_VTX16)), ("parent", U8), ("pad", U8)],
};
pub(super) const E_ANIMATION: CStruct = CStruct {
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
pub(super) const E_IMPOSTOR_FRAME: CStruct =
    CStruct { name: "e_impostor_frame", fields: &[("t", U16), ("anim", U8), ("pad", U8)] };
pub(super) const E_IMPOSTOR: CStruct = CStruct {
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
pub(super) const E_CHARACTER: CStruct = CStruct {
    name: "e_character",
    fields: &[("parts", Ptr), ("anims", Ptr), ("nparts", U8), ("nanims", U8), ("pad", U16)],
};
pub(super) const E_INSTANCE: CStruct = CStruct {
    name: "e_instance",
    fields: &[
        ("prefab", U16),
        ("x", I16),
        ("y", I16),
        ("z", I16),
        ("yaw", Angle),
        ("pitch", Angle),
        ("roll", Angle),
        ("entity", U16),
    ],
};
pub(super) const E_CELL: CStruct = CStruct {
    name: "e_cell",
    fields: &[("height", U8), ("ground", U8), ("flags", U8), ("slope", U8)],
};
pub(super) const E_SPAWN: CStruct =
    CStruct { name: "e_spawn", fields: &[("pos", Array(&Fx, 3)), ("yaw", Angle), ("pad", U16)] };
pub(super) const E_VXZ: CStruct = CStruct { name: "e_vxz", fields: &[("x", Fx), ("z", Fx)] };
pub(super) const E_VPLANE: CStruct =
    CStruct { name: "e_vplane", fields: &[("h0", Fx), ("gx", Fx), ("gz", Fx)] };
pub(super) const E_VOLUME: CStruct = CStruct {
    name: "e_volume",
    fields: &[
        ("pts", Ptr),
        ("bottom", Struct(&E_VPLANE)),
        ("top", Struct(&E_VPLANE)),
        ("instance", U16),
        ("npts", U8),
        ("flags", U8),
        ("tag", U8),
        ("pad", U8),
        ("entity", U16),
    ],
};
pub(super) const E_VOLREF: CStruct = CStruct {
    name: "e_volref",
    fields: &[("volume", U16), ("x0", U8), ("z0", U8), ("x1", U8), ("z1", U8)],
};
pub(super) const E_PROP: CStruct = CStruct {
    name: "e_prop",
    fields: &[("instance", U16), ("key", U8), ("pad", U8), ("value", U32)],
};
pub(super) const E_SLOPE: CStruct =
    CStruct { name: "e_slope", fields: &[("h", Array(&U8, 4)), ("light", Array(&U8, 2))] };
pub(super) const E_CHUNK: CStruct = CStruct {
    name: "e_chunk",
    fields: &[
        ("cells", Ptr),
        ("instances", Ptr),
        ("packed", Ptr),
        ("pvs", Ptr),
        ("pvs_far", Ptr),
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
pub(super) const E_ROAD_NODE: CStruct = CStruct {
    name: "e_road_node",
    fields: &[
        ("x", U16),
        ("y", U16),
        ("z", U16),
        ("radius", U16),
        ("first_lane", U16),
        ("nout", U8),
        ("flags", U8),
    ],
};
pub(super) const E_ROAD_LANE: CStruct = CStruct {
    name: "e_road_lane",
    fields: &[
        ("x0", U16),
        ("z0", U16),
        ("x1", U16),
        ("z1", U16),
        ("y0", U16),
        ("y1", U16),
        ("length", U16),
        ("heading", Angle),
        ("dx", I16),
        ("dz", I16),
        ("from", U16),
        ("to", U16),
        ("reverse", U16),
        ("first_exit", U16),
        ("nexit", U8),
        ("width", U8),
        ("speed", U8),
        ("pad", U8),
    ],
};
pub(super) const E_ROAD_GRAPH: CStruct = CStruct {
    name: "e_road_graph",
    fields: &[
        ("nodes", Ptr),
        ("lanes", Ptr),
        ("exits", Ptr),
        ("routes", Ptr),
        ("chunk_first", Ptr),
        ("chunk_lanes", Ptr),
        ("nnodes", U16),
        ("nlanes", U16),
    ],
};
pub(super) const E_GAME_DATA: CStruct = CStruct {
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
        ("relight", U8),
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
        ("logic", Ptr),
        ("ui", Ptr),
    ],
};

pub(super) const E_UI_IMAGE: CStruct = CStruct {
    name: "e_ui_image",
    fields: &[
        ("texels", Ptr),
        ("palette", Ptr),
        ("w", U16),
        ("h", U16),
        ("transparent", U8),
        ("pad", Array(&U8, 3)),
    ],
};
pub(super) const E_UI_WIDGET: CStruct = CStruct {
    name: "e_ui_widget",
    fields: &[
        ("text", Ptr),
        ("max", U32),
        ("cond_value", U32),
        ("x", I16),
        ("y", I16),
        ("w", U16),
        ("h", U16),
        ("color", Color),
        ("text_color", Color),
        ("focus_color", Color),
        ("focus_text_color", Color),
        ("ent", U16),
        ("image", U16),
        ("kind", U8),
        ("align", U8),
        ("flags", U8),
        ("value", U8),
        ("cond", U8),
        ("cmp", U8),
        ("nav", Array(&U8, 4)),
        ("pad", Array(&U8, 2)),
    ],
};
pub(super) const E_UI_PANEL: CStruct = CStruct {
    name: "e_ui_panel",
    fields: &[
        ("widgets", Ptr),
        ("ent", U16),
        ("color", Color),
        ("open", U16),
        ("nwidgets", U8),
        ("menu", U8),
        ("pause", U8),
        ("shown", U8),
        ("background", U8),
        ("pad", U8),
    ],
};
pub(super) const E_UI_DATA: CStruct = CStruct {
    name: "e_ui_data",
    fields: &[
        ("panels", Ptr),
        ("images", Ptr),
        ("overlays", Ptr),
        ("npanels", U8),
        ("nimages", U8),
        ("noverlays", U8),
        ("nvalues", U8),
    ],
};

pub(super) const E_ENT: CStruct = CStruct {
    name: "e_ent",
    fields: &[
        ("pos", Array(&Fx, 3)),
        ("yaw", Angle),
        ("instance", U16),
        ("first_key", U16),
        ("first_output", U16),
        ("slot", U16),
        ("group", U16),
        ("cls", U8),
        ("scene", U8),
        ("noutputs", U8),
        ("flags", U8),
    ],
};

pub(super) const E_ENT_OUTPUT: CStruct = CStruct {
    name: "e_ent_output",
    fields: &[
        ("param", Fx),
        ("delay", Fx),
        ("target", U16),
        ("once", U16),
        ("output", U8),
        ("input", U8),
        ("to", U8),
        ("flags", U8),
    ],
};

pub(super) const E_LOADGROUP: CStruct = CStruct {
    name: "e_loadgroup",
    fields: &[
        ("first_ent", U16),
        ("nents", U16),
        ("scene", U8),
        ("start_loaded", U8),
        ("pad", U16),
    ],
};

pub(super) const E_GS_RULE: CStruct = CStruct {
    name: "e_gs_rule",
    fields: &[
        ("time", Fx),
        ("arg", U16),
        ("first_cond", U16),
        ("first_action", U16),
        ("kind", U8),
        ("nconds", U8),
        ("nactions", U8),
        ("pad", Array(&U8, 3)),
    ],
};

pub(super) const E_GS_COND: CStruct = CStruct {
    name: "e_gs_cond",
    fields: &[("value", Fx), ("index", U16), ("op", U8), ("cmp", U8)],
};

pub(super) const E_GS_ACTION: CStruct = CStruct {
    name: "e_gs_action",
    fields: &[
        ("value", Fx),
        ("delay", Fx),
        ("target", U16),
        ("op", U8),
        ("input", U8),
        ("to", U8),
        ("pad", Array(&U8, 3)),
    ],
};

pub(super) const E_GS_DATUM: CStruct =
    CStruct { name: "e_gs_datum", fields: &[("value", Fx), ("key", U8), ("pad", Array(&U8, 3))] };

pub(super) const E_GS_STATE: CStruct = CStruct {
    name: "e_gs_state",
    fields: &[
        ("first_rule", U16),
        ("first_enter", U16),
        ("first_exit", U16),
        ("first_group", U16),
        ("first_datum", U16),
        ("run", U16),
        ("nrules", U8),
        ("nenter", U8),
        ("nexit", U8),
        ("ngroups", U8),
        ("ndata", U8),
        ("pad", Array(&U8, 3)),
    ],
};

pub(super) const E_GS_MACHINE: CStruct = CStruct {
    name: "e_gs_machine",
    fields: &[
        ("first_state", U16),
        ("first_rule", U16),
        ("first_group", U16),
        ("first_datum", U16),
        ("first_var", U16),
        ("start", U16),
        ("nstates", U8),
        ("nrules", U8),
        ("ngroups", U8),
        ("ndata", U8),
        ("nvars", U8),
        ("pad", Array(&U8, 3)),
    ],
};

pub(super) const E_LOGIC_DATA: CStruct = CStruct {
    name: "e_logic_data",
    fields: &[
        ("ents", Ptr),
        ("outputs", Ptr),
        ("keys", Ptr),
        ("groups", Ptr),
        ("machines", Ptr),
        ("states", Ptr),
        ("rules", Ptr),
        ("conds", Ptr),
        ("actions", Ptr),
        ("data", Ptr),
        ("lists", Ptr),
        ("vars", Ptr),
        ("slots", Ptr),
        ("roots", Ptr),
        ("nents", U16),
        ("ngroups", U16),
        ("nmachines", U16),
        ("nonce", U16),
        ("nslots", U16),
        ("nvars", U16),
        ("nflags", U16),
        ("nresults", U16),
        ("nroots", U16),
        ("pad", U16),
    ],
};

pub(super) const E_CUT_CAMERA: CStruct = CStruct {
    name: "e_cut_camera",
    fields: &[
        ("t", Fx),
        ("pos", Array(&Fx, 3)),
        ("target", Array(&Fx, 3)),
        ("ease", U8),
        ("pad", Array(&U8, 3)),
    ],
};

pub(super) const E_CUT_POSE: CStruct = CStruct {
    name: "e_cut_pose",
    fields: &[("t", Fx), ("pos", Array(&Fx, 3)), ("yaw", Angle), ("anim", I16)],
};

pub(super) const E_CUT_ACTOR: CStruct = CStruct {
    name: "e_cut_actor",
    fields: &[
        ("keys", Ptr),
        ("nkeys", U16),
        ("prefab", U16),
        ("flags", U8),
        ("pad", Array(&U8, 3)),
    ],
};

pub(super) const E_CUT_EVENT: CStruct =
    CStruct { name: "e_cut_event", fields: &[("t", Fx), ("id", U16), ("pad", U16)] };

pub(super) const E_CUT_SUBTITLE: CStruct = CStruct {
    name: "e_cut_subtitle",
    fields: &[("t", Fx), ("duration", Fx), ("speaker", Ptr), ("text", Ptr)],
};

pub(super) const E_CUTSCENE: CStruct = CStruct {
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

pub(super) const E_FONT: CStruct = CStruct {
    name: "e_font",
    fields: &[("codes", Ptr), ("rows", Ptr), ("nglyphs", U16), ("w", U8), ("h", U8)],
};

/// Every struct of the contract, for the layout checks.
const ALL_STRUCTS: [&CStruct; 48] = [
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
    &E_ENT,
    &E_ENT_OUTPUT,
    &E_LOADGROUP,
    &E_GS_RULE,
    &E_GS_COND,
    &E_GS_ACTION,
    &E_GS_DATUM,
    &E_GS_STATE,
    &E_GS_MACHINE,
    &E_LOGIC_DATA,
    &E_UI_IMAGE,
    &E_UI_WIDGET,
    &E_UI_PANEL,
    &E_UI_DATA,
    &E_GAME_DATA,
];

/// `E_STATIC_ASSERT`s checking the emitter's struct model against the C layout.
pub(super) fn layout_checks(o: &mut String) {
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
        assert_eq!(E_CHUNK.size(), 56);
        assert_eq!(E_VOLUME.size(), 36);
        assert_eq!(E_VOLREF.size(), 6);
        assert_eq!(E_PROP.size(), 8);
        assert_eq!(E_GAME_DATA.size(), 160);
        assert_eq!(E_UI_WIDGET.size(), 44);
        assert_eq!(E_UI_PANEL.size(), 16);
        assert_eq!(E_CUT_CAMERA.size(), 32);
        assert_eq!(E_CUT_POSE.size(), 20);
        assert_eq!(E_CUT_ACTOR.size(), 12);
        assert_eq!(E_CUT_EVENT.size(), 8);
        assert_eq!(E_CUT_SUBTITLE.size(), 16);
        assert_eq!(E_CUTSCENE.size(), 32);
        assert_eq!(E_FONT.size(), 12);
        assert_eq!(E_SPAWN.size(), 16);
        assert_eq!(E_ROAD_NODE.size(), 12);
        assert_eq!(E_ROAD_LANE.size(), 32);
        assert_eq!(E_ROAD_GRAPH.size(), 28);
        // 64-bit desktop.
        assert_eq!(E_MESH.layout(8).0, 56);
        assert_eq!(E_CHUNK.layout(8).0, 88);
        assert_eq!(E_GAME_DATA.layout(8).0, 248);
        assert_eq!(E_CUT_ACTOR.layout(8).0, 16);
        assert_eq!(E_CUT_SUBTITLE.layout(8).0, 24);
        assert_eq!(E_CUTSCENE.layout(8).0, 48);
        assert_eq!(E_FONT.layout(8).0, 24);
        assert_eq!(E_ROAD_GRAPH.layout(8).0, 56);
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
