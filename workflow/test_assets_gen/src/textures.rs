//! The textures, drawn pixel by pixel. Sides are powers of two (the engine addresses them with
//! masks). `x` goes right and `y` down; on the ground one texture covers one 2 m cell.

use image::{Rgba, RgbaImage};

/// Side of the ground textures, in pixels.
const SIZE: u32 = 32;

/// Centre line of the road: its colour, its columns, and its dash over the first rows (the
/// other half of the texture is the gap).
const LINE_YELLOW: Rgba<u8> = Rgba([220, 190, 40, 255]);
const LINE_COLUMNS: std::ops::RangeInclusive<u32> = 15..=16;
const DASH_LENGTH: u32 = SIZE / 2;
/// Asphalt: its grey level and the strength of its grain.
const ASPHALT: i32 = 70;
const ASPHALT_GRAIN: i32 = 6;

/// Side of a pavement slab, in pixels.
const SLAB: u32 = 16;
/// Grey levels of the slabs and of the joints between them, and the grain of the slabs.
const SLAB_GREY: i32 = 165;
const SLAB_GRAIN: i32 = 5;
const JOINT_GREY: i32 = 120;

/// Every texture with its file name (without `.png`).
pub fn all() -> [(&'static str, RgbaImage); 2] {
    [("road", road()), ("sidewalk", sidewalk())]
}

/// Asphalt with a dashed yellow line down its middle, running north-south.
fn road() -> RgbaImage {
    RgbaImage::from_fn(SIZE, SIZE, |x, y| {
        if LINE_COLUMNS.contains(&x) && y < DASH_LENGTH {
            LINE_YELLOW
        } else {
            grey(ASPHALT + noise(x, y, ASPHALT_GRAIN))
        }
    })
}

/// Four square slabs separated by darker joints (along their north and west sides).
fn sidewalk() -> RgbaImage {
    RgbaImage::from_fn(SIZE, SIZE, |x, y| {
        if x.is_multiple_of(SLAB) || y.is_multiple_of(SLAB) {
            grey(JOINT_GREY)
        } else {
            grey(SLAB_GREY + noise(x, y, SLAB_GRAIN))
        }
    })
}

/// An opaque grey of level `v`, very slightly blue.
fn grey(v: i32) -> Rgba<u8> {
    let v = v.clamp(0, 255) as u8;
    Rgba([v, v, v.saturating_add(3), 255])
}

/// A grain that is the same on every run: a value in `-n..=n` hashed from the pixel position.
fn noise(x: u32, y: u32, n: i32) -> i32 {
    let mut h = x.wrapping_mul(0x9E37_79B1) ^ y.wrapping_mul(0x85EB_CA77);
    h ^= h >> 15;
    h = h.wrapping_mul(0xC2B2_AE3D);
    h ^= h >> 13;
    (h % (2 * n as u32 + 1)) as i32 - n
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn noise_stays_in_range_and_varies() {
        let values: Vec<i32> =
            (0..SIZE).flat_map(|y| (0..SIZE).map(move |x| noise(x, y, 5))).collect();
        assert!(values.iter().all(|v| (-5..=5).contains(v)));
        assert!(values.contains(&-5) && values.contains(&5));
        assert_eq!(noise(3, 4, 0), 0);
    }

    #[test]
    fn grey_is_clamped() {
        assert_eq!(grey(-10), Rgba([0, 0, 3, 255]));
        assert_eq!(grey(300), Rgba([255, 255, 255, 255]));
    }

    #[test]
    fn sides_are_powers_of_two() {
        for (name, image) in all() {
            assert!(image.width().is_power_of_two() && image.height().is_power_of_two(), "{name}");
        }
    }
}
