//! The arrays every scene shares: palettes and shade tables, textures, materials, meshes,
//! and the font with the texts.

use std::fmt::Write as _;

use super::layout::{E_FACE, E_FONT, E_MATERIAL, E_MESH, E_PALETTE, E_TEXTURE, E_UV};
use super::literals::{
    c_string, comment, fx, hex_array, list, ptr_or_null, rows_array, struct_array, vtx,
};
use crate::ir::{FOG_LEVELS, IrGame, LIGHT_LEVELS, MaterialKind, PALETTE_SIZE, TEX_TRANSPARENT};

/// Suffix of the symbols of shade LUT `k`: none for the first one.
pub(super) fn lut_suffix(k: usize) -> String {
    if k == 0 { String::new() } else { k.to_string() }
}

/// Palettes and shade tables: one per fog colour (scenes without fog share the first).
pub(super) fn palettes(o: &mut String, g: &IrGame) {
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
        hex_array(o, "e_color", &format!("s_shade{sfx}"), &lut.shade, 4, 16);
        let rows: Vec<String> = lut.rows.iter().map(|r| r.to_string()).collect();
        rows_array(o, "uint16_t", &format!("s_shade_rows{sfx}"), &rows, LIGHT_LEVELS);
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
}

/// The texels of every texture, then `s_textures`.
pub(super) fn textures(o: &mut String, g: &IrGame) {
    for (i, t) in g.textures.iter().enumerate() {
        let _ = writeln!(
            o,
            "\n/* texture {i}: {} ({}x{}), texels[(v << log2w) | u], rows top to bottom */",
            comment(&t.name),
            t.width,
            t.height
        );
        hex_array(o, "uint8_t", &format!("s_tex{i}_texels"), &t.texels, 2, 16);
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
        struct_array(o, &E_TEXTURE, "s_textures", &rows, |i| comment(&g.textures[i].name));
    }
}

/// `s_materials`.
pub(super) fn materials(o: &mut String, g: &IrGame) {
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
    struct_array(o, &E_MATERIAL, "s_materials", &rows, |i| {
        let m = &g.materials[i];
        match m.kind {
            MaterialKind::Flat(c) => format!("{} {c}", comment(&m.name)),
            MaterialKind::Texture(t) => {
                format!("{} texture {}", comment(&m.name), comment(&g.textures[t].name))
            }
        }
    });
}

/// The arrays of every mesh, then `s_meshes`.
pub(super) fn meshes(o: &mut String, g: &IrGame) {
    for (i, m) in g.meshes.iter().enumerate() {
        let _ = writeln!(
            o,
            "\n/* mesh {i}: {}, {} verts, {} faces. Positions 8.8 m, pivot at the origin. */",
            comment(&m.name),
            m.verts.len(),
            m.faces.len()
        );
        let verts: Vec<String> = m.verts.iter().map(|&v| vtx(v)).collect();
        rows_array(o, "e_vtx16", &format!("s_mesh{i}_verts"), &verts, 4);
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
        rows_array(o, "e_face", &format!("s_mesh{i}_faces"), &faces, 2);
        if m.has_uvs {
            let uvs: Vec<String> = m
                .faces
                .iter()
                .flat_map(|f| f.uv.iter())
                .map(|uv| E_UV.init(&[("u", uv[0].to_string()), ("v", uv[1].to_string())]))
                .collect();
            let _ = writeln!(o, "/* 3 per face, texels in 12.4 (0 for untextured faces) */");
            rows_array(o, "e_uv", &format!("s_mesh{i}_uvs"), &uvs, 6);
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
    struct_array(o, &E_MESH, "s_meshes", &rows, |i| comment(&g.meshes[i].name));
}

/// The font and the texts.
pub(super) fn text(o: &mut String, g: &IrGame) {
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
        let _ = writeln!(
            o,
            "\n/* The texts, UTF-8, alphabetical by name (DATA_TEXT_*), then the ones written in \
             parameters. */"
        );
        let _ = writeln!(o, "static const char *const s_texts[{}] = {{", g.texts.len());
        for (i, (name, text)) in g.texts.iter().enumerate() {
            let _ = writeln!(o, "    {}, /* {i}: {} */", c_string(text), comment(name));
        }
        o.push_str("};\n");
    }
}
