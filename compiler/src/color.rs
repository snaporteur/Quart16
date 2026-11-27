//! Colour helpers: 8-bit RGB, hex parsing and RGB565 packing.

use anyhow::{Result, bail};

/// An 8-bit-per-channel colour.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, PartialOrd, Ord, Default)]
pub struct Rgb {
    pub r: u8,
    pub g: u8,
    pub b: u8,
}

impl Rgb {
    pub const fn new(r: u8, g: u8, b: u8) -> Self {
        Self { r, g, b }
    }

    /// Builds a colour from floating-point channels in `0.0..=1.0` (OBJ `Kd`).
    pub fn from_f32(c: [f32; 3]) -> Self {
        let q = |v: f32| (v.clamp(0.0, 1.0) * 255.0).round() as u8;
        Self::new(q(c[0]), q(c[1]), q(c[2]))
    }

    /// Parses `#rrggbb` (the leading `#` is optional).
    pub fn parse_hex(s: &str) -> Result<Self> {
        let h = s.trim().trim_start_matches('#');
        if h.len() != 6 || !h.chars().all(|c| c.is_ascii_hexdigit()) {
            bail!("invalid colour {s:?}: expected #rrggbb");
        }
        let v = u32::from_str_radix(h, 16)?;
        Ok(Self::new((v >> 16) as u8, (v >> 8) as u8, v as u8))
    }

    /// Packs to RGB565 with rounding (5 bits red, 6 green, 5 blue).
    pub fn to_rgb565(self) -> u16 {
        let r = (u32::from(self.r) * 31 + 127) / 255;
        let g = (u32::from(self.g) * 63 + 127) / 255;
        let b = (u32::from(self.b) * 31 + 127) / 255;
        ((r << 11) | (g << 5) | b) as u16
    }

    /// Expands an RGB565 value back to 8 bits per channel.
    pub fn from_rgb565(v: u16) -> Self {
        let r = u32::from(v >> 11) & 31;
        let g = u32::from(v >> 5) & 63;
        let b = u32::from(v) & 31;
        Self::new(
            ((r * 255 + 15) / 31) as u8,
            ((g * 255 + 31) / 63) as u8,
            ((b * 255 + 15) / 31) as u8,
        )
    }

    /// Weighted squared distance (a cheap perceptual approximation: green counts most).
    pub fn dist2(self, o: Rgb) -> u32 {
        let dr = i32::from(self.r) - i32::from(o.r);
        let dg = i32::from(self.g) - i32::from(o.g);
        let db = i32::from(self.b) - i32::from(o.b);
        (3 * dr * dr + 4 * dg * dg + 2 * db * db) as u32
    }

    /// Scales by `k` and blends toward `to` by `t` (both in `0.0..=1.0`).
    pub fn shade(self, k: f32, to: Rgb, t: f32) -> Rgb {
        let ch = |c: u8, f: u8| {
            let lit = f32::from(c) * k;
            (lit + (f32::from(f) - lit) * t).round().clamp(0.0, 255.0) as u8
        };
        Rgb::new(ch(self.r, to.r), ch(self.g, to.g), ch(self.b, to.b))
    }
}

impl std::fmt::Display for Rgb {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        write!(f, "#{:02x}{:02x}{:02x}", self.r, self.g, self.b)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn rgb565_extremes_and_round_trip() {
        assert_eq!(Rgb::new(255, 255, 255).to_rgb565(), 0xFFFF);
        assert_eq!(Rgb::new(0, 0, 0).to_rgb565(), 0x0000);
        assert_eq!(Rgb::new(255, 0, 0).to_rgb565(), 0xF800);
        assert_eq!(Rgb::new(0, 255, 0).to_rgb565(), 0x07E0);
        assert_eq!(Rgb::new(0, 0, 255).to_rgb565(), 0x001F);
        for v in [0u16, 0x1234, 0x7BEF, 0xFFFF, 0xF800] {
            assert_eq!(Rgb::from_rgb565(v).to_rgb565(), v);
        }
    }

    #[test]
    fn parse_hex_colours() {
        assert_eq!(Rgb::parse_hex("#87ceeb").unwrap(), Rgb::new(0x87, 0xce, 0xeb));
        assert_eq!(Rgb::parse_hex("102030").unwrap(), Rgb::new(0x10, 0x20, 0x30));
        assert!(Rgb::parse_hex("#12345").is_err());
        assert!(Rgb::parse_hex("#zzzzzz").is_err());
    }

    #[test]
    fn shade_scales_and_fogs() {
        let c = Rgb::new(200, 100, 50);
        let sky = Rgb::new(0, 0, 255);
        assert_eq!(c.shade(1.0, sky, 0.0), c);
        assert_eq!(c.shade(0.5, sky, 0.0), Rgb::new(100, 50, 25));
        assert_eq!(c.shade(0.3, sky, 1.0), sky);
    }
}
