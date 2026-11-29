//! The bitmap font of the project (`fonts/<image>.png`) and the game's text table
//! (`docs/formats.md` §3, §7).

use std::path::Path;

use anyhow::{Context, Result, bail};

use crate::project::{FontDef, check_name};

/// `E_SCREEN_W` (`src/engine/core/e_config.h`): no line of a text may be wider.
pub const SCREEN_W: usize = 320;
/// Most glyphs of one font (`e_overlay.glyphs` are bytes).
pub const MAX_GLYPHS: usize = 256;
/// Largest glyph cell: one byte per row, and a line must fit in the engine's bands.
pub const MAX_GLYPH_W: u32 = 8;
pub const MAX_GLYPH_H: u32 = 16;
/// Most characters of one text, line breaks aside (`E_MAX_OVERLAY_CHARS` leaves room for
/// several on screen at once).
pub const MAX_TEXT_CHARS: usize = 128;

/// A font as the engine reads it (`e_font`): glyphs sorted by code point.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct IrFont {
    pub w: u8,
    pub h: u8,
    /// Code point of each glyph, ascending.
    pub codes: Vec<u16>,
    /// `h` bytes per glyph, top row first; bit 7 is the leftmost pixel.
    pub rows: Vec<u8>,
}

impl IrFont {
    pub fn has(&self, c: char) -> bool {
        u16::try_from(u32::from(c)).is_ok_and(|c| self.codes.binary_search(&c).is_ok())
    }
}

/// Reads the glyph sheet `fonts_dir/<def.image>.png`: cells of `def.glyph` pixels in reading
/// order, one per character of `def.chars`. A pixel is set when it is opaque and bright.
pub fn load(fonts_dir: &Path, def: &FontDef) -> Result<IrFont> {
    check_name(&def.image).context("font.image")?;
    let [w, h] = def.glyph;
    if !(1..=MAX_GLYPH_W).contains(&w) || !(1..=MAX_GLYPH_H).contains(&h) {
        bail!("font.glyph must be at most [{MAX_GLYPH_W}, {MAX_GLYPH_H}], got [{w}, {h}]");
    }
    let chars: Vec<char> = def.chars.chars().collect();
    if chars.len() > MAX_GLYPHS {
        bail!("font.chars lists {} characters (max {MAX_GLYPHS})", chars.len());
    }
    for (i, &c) in chars.iter().enumerate() {
        if c.is_control() || u32::from(c) > 0xFFFF {
            bail!("font.chars: {c:?} cannot be a glyph");
        }
        if chars[..i].contains(&c) {
            bail!("font.chars lists {c:?} twice");
        }
    }
    for needed in [' ', '?'] {
        if !chars.contains(&needed) {
            bail!("font.chars must list {needed:?} (`?` stands for the characters the font lacks)");
        }
    }
    let path = fonts_dir.join(format!("{}.png", def.image));
    let img = image::open(&path)
        .with_context(|| format!("cannot read the font {}", path.display()))?
        .to_rgba8();
    if img.width() % w != 0 || img.height() % h != 0 {
        bail!(
            "font {}: {}x{} pixels is not a whole number of {w}x{h} cells",
            path.display(),
            img.width(),
            img.height()
        );
    }
    let cols = img.width() / w;
    let cells = (cols * (img.height() / h)) as usize;
    if cells < chars.len() {
        bail!(
            "font {}: {cells} cells for the {} characters of font.chars",
            path.display(),
            chars.len()
        );
    }
    let mut glyphs: Vec<(u16, Vec<u8>)> = chars
        .iter()
        .enumerate()
        .map(|(i, &c)| {
            let (cx, cy) = ((i as u32 % cols) * w, (i as u32 / cols) * h);
            let rows = (0..h)
                .map(|y| {
                    (0..w).fold(0u8, |bits, x| {
                        let [r, g, b, a] = img.get_pixel(cx + x, cy + y).0;
                        let bright =
                            u32::from(r) * 299 + u32::from(g) * 587 + u32::from(b) * 114 >= 128_000;
                        if a >= 128 && bright { bits | (0x80 >> x) } else { bits }
                    })
                })
                .collect();
            (c as u16, rows)
        })
        .collect();
    glyphs.sort();
    Ok(IrFont {
        w: w as u8,
        h: h as u8,
        codes: glyphs.iter().map(|g| g.0).collect(),
        rows: glyphs.into_iter().flat_map(|g| g.1).collect(),
    })
}

/// Checks one text of the project: every character is in the font (a line break aside), it is
/// not too long and each of its lines fits the screen.
pub fn check_text(font: &IrFont, text: &str) -> Result<()> {
    let mut total = 0;
    for line in text.split('\n') {
        let n = line.chars().count();
        if n * usize::from(font.w) > SCREEN_W {
            bail!(
                "the line {line:?} is wider than the screen ({n} characters, at most {})",
                SCREEN_W / usize::from(font.w)
            );
        }
        if let Some(c) = line.chars().find(|&c| !font.has(c)) {
            bail!("the font has no glyph for {c:?} (U+{:04X})", u32::from(c));
        }
        total += n;
    }
    if total > MAX_TEXT_CHARS {
        bail!("{total} characters (at most {MAX_TEXT_CHARS})");
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A sheet of two columns of 3x2 cells: `' '`, `'?'`, `'é'`, each with its own pixels.
    fn sheet(dir: &Path) -> FontDef {
        let mut img = image::RgbaImage::new(6, 4);
        let on = image::Rgba([255, 255, 255, 255]);
        img.put_pixel(3, 0, on); // '?': top left
        img.put_pixel(2, 3, on); // 'é' (second row, first cell): bottom right
        img.put_pixel(0, 3, image::Rgba([255, 255, 255, 40])); // transparent: off
        img.put_pixel(1, 3, image::Rgba([20, 20, 20, 255])); // dark: off
        img.save(dir.join("f.png")).unwrap();
        FontDef { image: "f".into(), glyph: [3, 2], chars: " é?".into() }
    }

    #[test]
    fn glyphs_are_read_and_sorted_by_code_point() {
        let dir = tempfile::tempdir().unwrap();
        let mut def = sheet(dir.path());
        def.chars = " ?é".into();
        let f = load(dir.path(), &def).unwrap();
        assert_eq!(f.codes, [32, 63, 233]);
        assert_eq!(f.rows, [0, 0, 0x80, 0, 0, 0x20]);
        // Another order of `chars` reads other cells, but the codes stay sorted.
        def.chars = "?é ".into();
        let f = load(dir.path(), &def).unwrap();
        assert_eq!(f.codes, [32, 63, 233]);
        assert_eq!(f.rows[4..6], [0x80, 0]);
    }

    #[test]
    fn bad_fonts_are_rejected() {
        let dir = tempfile::tempdir().unwrap();
        let good = sheet(dir.path());
        let err = |f: &dyn Fn(&mut FontDef)| {
            let mut d = good.clone();
            f(&mut d);
            format!("{:#}", load(dir.path(), &d).unwrap_err())
        };
        assert!(err(&|d| d.chars = " ??".into()).contains("twice"));
        assert!(err(&|d| d.chars = " ab".into()).contains("'?'"));
        assert!(err(&|d| d.chars = " ?abc".into()).contains("4 cells"));
        assert!(err(&|d| d.glyph = [4, 2]).contains("whole number"));
        assert!(err(&|d| d.glyph = [9, 2]).contains("at most"));
        assert!(err(&|d| d.image = "none".into()).contains("cannot read"));
    }

    #[test]
    fn texts_are_checked() {
        let f = IrFont { w: 6, h: 1, codes: vec![32, 63, 97, 233], rows: vec![0; 4] };
        assert!(check_text(&f, "a é\n?").is_ok());
        assert!(check_text(&f, "").is_ok());
        assert!(check_text(&f, "ab").unwrap_err().to_string().contains("U+0062"));
        assert!(check_text(&f, &"a".repeat(53)).is_ok());
        assert!(check_text(&f, &"a".repeat(54)).unwrap_err().to_string().contains("wider"));
        let long = vec!["a".repeat(50); 3].join("\n");
        assert!(check_text(&f, &long).unwrap_err().to_string().contains("at most 128"));
    }
}
