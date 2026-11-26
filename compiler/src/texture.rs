//! PNG → [`IrTexture`] (RGBA, size checked). Palettisation happens later in `palette.rs`.

use std::path::Path;

use anyhow::{Context, Result, bail};

use crate::color::Rgb;
use crate::ir::IrTexture;

pub const MIN_TEXTURE_SIZE: u32 = 8;
pub const MAX_TEXTURE_SIZE: u32 = 128;

/// Alpha below this is transparent (palette index 0).
pub const ALPHA_THRESHOLD: u8 = 128;

pub fn load_png(path: &Path, name: &str) -> Result<IrTexture> {
    let img = image::open(path)
        .with_context(|| format!("cannot load texture {}", path.display()))?
        .to_rgba8();
    let (w, h) = img.dimensions();
    let rgba: Vec<[u8; 4]> = img.pixels().map(|p| p.0).collect();
    from_rgba(name, w, h, rgba).with_context(|| format!("texture {}", path.display()))
}

pub fn from_rgba(name: &str, width: u32, height: u32, rgba: Vec<[u8; 4]>) -> Result<IrTexture> {
    check_size(width, height)?;
    assert_eq!(rgba.len(), (width * height) as usize);
    let (mut sum, mut n) = ([0u64; 3], 0u64);
    let mut has_alpha = false;
    for p in &rgba {
        if p[3] < ALPHA_THRESHOLD {
            has_alpha = true;
        } else {
            for c in 0..3 {
                sum[c] += u64::from(p[c]);
            }
            n += 1;
        }
    }
    let average = if n == 0 {
        Rgb::default()
    } else {
        let a = |c: usize| ((sum[c] + n / 2) / n) as u8;
        Rgb::new(a(0), a(1), a(2))
    };
    Ok(IrTexture {
        name: name.to_string(),
        width,
        height,
        rgba,
        texels: Vec::new(),
        has_alpha,
        average,
    })
}

pub fn check_size(w: u32, h: u32) -> Result<()> {
    for (what, v) in [("width", w), ("height", h)] {
        if !v.is_power_of_two() || !(MIN_TEXTURE_SIZE..=MAX_TEXTURE_SIZE).contains(&v) {
            bail!(
                "{what} {v} must be a power of two in {MIN_TEXTURE_SIZE}..={MAX_TEXTURE_SIZE} \
                 (size is {w}x{h})"
            );
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn power_of_two_sizes() {
        assert!(check_size(8, 8).is_ok());
        assert!(check_size(128, 16).is_ok());
        assert!(check_size(64, 32).is_ok());
        assert!(check_size(4, 8).is_err());
        assert!(check_size(256, 8).is_err());
        assert!(check_size(48, 32).is_err());
    }

    #[test]
    fn average_ignores_transparent_texels() {
        let mut px = vec![[10, 20, 30, 255]; 64];
        px[0] = [255, 255, 255, 0];
        let t = from_rgba("t", 8, 8, px).unwrap();
        assert!(t.has_alpha);
        assert_eq!(t.average, Rgb::new(10, 20, 30));
        assert_eq!((t.log2w(), t.log2h()), (3, 3));
    }
}
