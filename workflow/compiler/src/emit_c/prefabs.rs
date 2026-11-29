//! The prefabs, with their limbed characters and sprite impostors.

use std::fmt::Write as _;

use super::layout::{E_ANIMATION, E_CHARACTER, E_IMPOSTOR, E_IMPOSTOR_FRAME, E_PART, E_PREFAB};
use super::literals::{comment, fx, ptr_or_null, rows_array, struct_array, vtx};
use crate::ir::{IrGame, PART_ROOT};

/// The `s_charN` of the prefabs with a character (N: the prefab index), with its parts and
/// animations.
pub(super) fn characters(o: &mut String, g: &IrGame) {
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
        struct_array(o, &E_PART, &format!("s_char{pi}_parts"), &rows, |i| {
            comment(&ch.parts[i].name)
        });
        let mut anims = Vec::new();
        for (ai, a) in ch.anims.iter().enumerate() {
            let times: Vec<String> = a.times.iter().map(|t| t.to_string()).collect();
            rows_array(o, "uint16_t", &format!("s_char{pi}_anim{ai}_times"), &times, 16);
            let angles: Vec<String> = a.angles.iter().map(|v| format!("0x{v:04X}")).collect();
            rows_array(
                o,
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
            struct_array(o, &E_ANIMATION, &format!("s_char{pi}_anims"), &anims, |i| {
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
}

/// The `s_impN` of the prefabs with sprites, with their frames.
pub(super) fn impostors(o: &mut String, g: &IrGame) {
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
        struct_array(o, &E_IMPOSTOR_FRAME, &format!("s_imp{pi}_frames"), &rows, |i| {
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
}

/// `s_prefabs`, which points to the characters and the impostors.
pub(super) fn prefabs(o: &mut String, g: &IrGame) {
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
    struct_array(o, &E_PREFAB, "s_prefabs", &rows, |i| comment(&g.prefabs[i].name));
}
