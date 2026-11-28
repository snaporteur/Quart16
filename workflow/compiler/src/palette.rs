//! Shared global palette (median cut) and the light/fog shade LUT.
//!
//! * One palette of [`PALETTE_SIZE`] RGB565 colours is shared by every texture and material.
//! * Index [`TRANSPARENT_INDEX`] (0) is reserved: transparent texels use it. Its colour is the
//!   sky colour, so drawing it by mistake looks like the background.
//! * Flat material colours are fixed entries (exact, after RGB565 rounding). The remaining
//!   entries come from a weighted median cut over the opaque texels of the used textures.
//! * The shade LUT (`e_palette.shade` / `rows`) has `FOG_LEVELS × LIGHT_LEVELS` (16 × 8) rows,
//!   row `(fog << 3) + light`. Light level `l` scales the colour by `(l + 1) / 8` (the last
//!   level is the palette colour itself); fog level `f` then blends toward the fog colour
//!   (`[fog] color`, by default the sky) by `f / 15` (level 0 has no fog, level 15 is pure
//!   fog colour). A face's 0–255 light maps to level
//!   `light >> 5`.
//! * The LUT is packed: a row only holds the palette entries in use (`palette_used`, every
//!   texel and material index is below it), and identical rows are stored once (the 8 light
//!   levels of the last fog level are all the sky). `rows[r]` is the offset of row `r`.

use std::collections::HashMap;

use anyhow::{Result, bail};

use crate::color::Rgb;
use crate::ir::{
    FOG_LEVELS, IrMaterial, IrTexture, LIGHT_LEVELS, MaterialKind, PALETTE_SIZE, TRANSPARENT_INDEX,
};
use crate::texture::ALPHA_THRESHOLD;

/// Weighted median cut of `hist` into at most `k` colours.
pub fn median_cut(hist: &[(Rgb, u32)], k: usize) -> Vec<Rgb> {
    if k == 0 || hist.is_empty() {
        return Vec::new();
    }
    if hist.len() <= k {
        return hist.iter().map(|&(c, _)| c).collect();
    }
    let mut boxes: Vec<Vec<(Rgb, u32)>> = vec![hist.to_vec()];
    while boxes.len() < k {
        // Split the box with the widest weighted channel range.
        let mut best: Option<(usize, usize, f64)> = None;
        for (i, b) in boxes.iter().enumerate() {
            if b.len() < 2 {
                continue;
            }
            let (axis, range) = longest_axis(b);
            let weight: u64 = b.iter().map(|&(_, w)| u64::from(w)).sum();
            let score = f64::from(range) * (weight as f64).sqrt();
            if best.is_none_or(|(_, _, s)| score > s) {
                best = Some((i, axis, score));
            }
        }
        let Some((i, axis, _)) = best else { break };
        let mut b = boxes.swap_remove(i);
        b.sort_by_key(|&(c, _)| channel(c, axis));
        let total: u64 = b.iter().map(|&(_, w)| u64::from(w)).sum();
        let mut acc = 0u64;
        let mut cut = b.len() / 2;
        for (j, &(_, w)) in b.iter().enumerate() {
            acc += u64::from(w);
            if acc * 2 >= total {
                cut = j + 1;
                break;
            }
        }
        let cut = cut.clamp(1, b.len() - 1);
        let hi = b.split_off(cut);
        boxes.push(b);
        boxes.push(hi);
    }
    boxes.iter().map(|b| weighted_mean(b)).collect()
}

fn channel(c: Rgb, axis: usize) -> u8 {
    match axis {
        0 => c.r,
        1 => c.g,
        _ => c.b,
    }
}

fn longest_axis(b: &[(Rgb, u32)]) -> (usize, u8) {
    let mut best = (0, 0u8);
    for axis in 0..3 {
        let lo = b.iter().map(|&(c, _)| channel(c, axis)).min().unwrap();
        let hi = b.iter().map(|&(c, _)| channel(c, axis)).max().unwrap();
        if hi - lo > best.1 {
            best = (axis, hi - lo);
        }
    }
    best
}

fn weighted_mean(b: &[(Rgb, u32)]) -> Rgb {
    let mut s = [0u64; 3];
    let mut n = 0u64;
    for &(c, w) in b {
        let w = u64::from(w.max(1));
        s[0] += u64::from(c.r) * w;
        s[1] += u64::from(c.g) * w;
        s[2] += u64::from(c.b) * w;
        n += w;
    }
    let m = |v: u64| ((v + n / 2) / n) as u8;
    Rgb::new(m(s[0]), m(s[1]), m(s[2]))
}

/// Builds the palette: entry 0 = `reserved`, then the fixed colours, then median-cut colours.
/// Fixed colours are deduplicated in RGB565 space.
pub fn build_palette(hist: &HashMap<Rgb, u32>, fixed: &[Rgb], reserved: Rgb) -> Result<Vec<Rgb>> {
    let mut pal = vec![reserved];
    let mut seen565 = std::collections::HashSet::new();
    for &c in fixed {
        if seen565.insert(c.to_rgb565()) {
            pal.push(c);
        }
    }
    if pal.len() > PALETTE_SIZE {
        bail!(
            "{} distinct flat colours do not fit in the {}-entry palette (index 0 is reserved)",
            pal.len() - 1,
            PALETTE_SIZE
        );
    }
    // Texture colours already represented exactly by a fixed entry need no slot.
    let mut colours: Vec<(Rgb, u32)> = hist
        .iter()
        .filter(|(c, _)| !seen565.contains(&c.to_rgb565()))
        .map(|(&c, &w)| (c, w))
        .collect();
    colours.sort(); // deterministic output
    pal.extend(median_cut(&colours, PALETTE_SIZE - pal.len()));
    Ok(pal)
}

/// Nearest palette index for an opaque colour (index 0 is never returned).
pub fn nearest(palette: &[Rgb], c: Rgb) -> u8 {
    let mut best = (1usize, u32::MAX);
    for (i, &p) in palette.iter().enumerate().skip(1) {
        let d = p.dist2(c);
        if d < best.1 {
            best = (i, d);
        }
    }
    best.0 as u8
}

/// Palettises the textures and materials in place and returns the RGB565 palette
/// (always [`PALETTE_SIZE`] entries) and the number of used entries.
pub fn palettize(
    textures: &mut [IrTexture],
    materials: &mut [IrMaterial],
    sky: Rgb,
) -> Result<(Vec<u16>, usize)> {
    let used: std::collections::HashSet<usize> = materials
        .iter()
        .filter_map(|m| match m.kind {
            MaterialKind::Texture(t) => Some(t),
            MaterialKind::Flat(_) => None,
        })
        .collect();
    let mut hist: HashMap<Rgb, u32> = HashMap::new();
    for (i, t) in textures.iter().enumerate() {
        if !used.contains(&i) {
            continue;
        }
        for p in &t.rgba {
            if p[3] >= ALPHA_THRESHOLD {
                *hist.entry(Rgb::new(p[0], p[1], p[2])).or_default() += 1;
            }
        }
    }
    let fixed: Vec<Rgb> = materials
        .iter()
        .filter_map(|m| match m.kind {
            MaterialKind::Flat(c) => Some(c),
            MaterialKind::Texture(_) => None,
        })
        .collect();
    let pal = build_palette(&hist, &fixed, sky)?;

    let mut cache: HashMap<Rgb, u8> = HashMap::new();
    for t in textures.iter_mut() {
        t.texels = t
            .rgba
            .iter()
            .map(|p| {
                if p[3] < ALPHA_THRESHOLD {
                    TRANSPARENT_INDEX
                } else {
                    let c = Rgb::new(p[0], p[1], p[2]);
                    *cache.entry(c).or_insert_with(|| nearest(&pal, c))
                }
            })
            .collect();
    }
    for m in materials.iter_mut() {
        m.color = match m.kind {
            MaterialKind::Flat(c) => nearest(&pal, c),
            MaterialKind::Texture(t) => nearest(&pal, textures[t].average),
        };
    }
    let used_entries = pal.len();
    let mut out: Vec<u16> = pal.iter().map(|c| c.to_rgb565()).collect();
    out.resize(PALETTE_SIZE, 0);
    Ok((out, used_entries))
}

/// The packed shade LUT: the rows (deduplicated, `ncolors` entries each) and, for each of
/// the `FOG_LEVELS × LIGHT_LEVELS` rows, its offset in `shade`.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ShadeLut {
    pub shade: Vec<u16>,
    pub rows: Vec<u16>,
    pub ncolors: usize,
}

impl ShadeLut {
    /// Row `(fog, light)` as a slice of `ncolors` colours.
    pub fn row(&self, fog: usize, light: usize) -> &[u16] {
        let o = usize::from(self.rows[fog * LIGHT_LEVELS + light]);
        &self.shade[o..o + self.ncolors]
    }
}

/// Builds the shade LUT for the first `ncolors` entries of `palette` (see the module
/// documentation for the layout).
pub fn build_shade_lut(palette: &[u16], ncolors: usize, sky: Rgb) -> ShadeLut {
    let (nl, nf) = (LIGHT_LEVELS, FOG_LEVELS);
    let ncolors = ncolors.clamp(1, palette.len());
    let mut shade: Vec<u16> = Vec::new();
    let mut rows = Vec::with_capacity(nl * nf);
    let mut seen: HashMap<Vec<u16>, u16> = HashMap::new();
    for f in 0..nf {
        let t = if nf > 1 { f as f32 / (nf - 1) as f32 } else { 0.0 };
        for l in 0..nl {
            let k = (l + 1) as f32 / nl as f32;
            let row: Vec<u16> = palette[..ncolors]
                .iter()
                .map(|&p| Rgb::from_rgb565(p).shade(k, sky, t).to_rgb565())
                .collect();
            let off = *seen.entry(row.clone()).or_insert_with(|| {
                let o = shade.len() as u16;
                shade.extend_from_slice(&row);
                o
            });
            rows.push(off);
        }
    }
    ShadeLut { shade, rows, ncolors }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn hist(cs: &[(Rgb, u32)]) -> HashMap<Rgb, u32> {
        cs.iter().copied().collect()
    }

    #[test]
    fn few_colours_are_kept_exactly() {
        let h = hist(&[(Rgb::new(10, 10, 10), 5), (Rgb::new(200, 0, 0), 1)]);
        let pal = build_palette(&h, &[Rgb::new(0, 255, 0)], Rgb::new(1, 2, 3)).unwrap();
        assert_eq!(pal[0], Rgb::new(1, 2, 3)); // reserved
        assert_eq!(pal[1], Rgb::new(0, 255, 0)); // fixed first
        assert_eq!(pal.len(), 4);
        assert!(pal.contains(&Rgb::new(10, 10, 10)));
        assert!(pal.contains(&Rgb::new(200, 0, 0)));
    }

    #[test]
    fn median_cut_reduces_a_gradient() {
        let mut cs = Vec::new();
        for r in 0..=255u8 {
            for g in (0..=255u8).step_by(8) {
                cs.push((Rgb::new(r, g, 128), 1));
            }
        }
        let pal = build_palette(&hist(&cs), &[], Rgb::default()).unwrap();
        assert_eq!(pal.len(), PALETTE_SIZE);
        // 8192 colours in 255 entries: ~32 colours per box, e.g. 8 (red) x 4 (green steps of 8).
        // The ideal worst error is then about ±4 red and ±16 green: 3*4² + 4*16² = 1072.
        let worst = cs.iter().map(|&(c, _)| pal[usize::from(nearest(&pal, c))].dist2(c)).max();
        assert!(worst.unwrap() <= 1072, "worst error {worst:?}");
    }

    #[test]
    fn median_cut_favours_heavy_colours() {
        let cs = [
            (Rgb::new(0, 0, 0), 1000),
            (Rgb::new(10, 0, 0), 1000),
            (Rgb::new(250, 250, 250), 1),
            (Rgb::new(255, 255, 255), 1),
        ];
        let out = median_cut(&cs, 2);
        assert_eq!(out.len(), 2);
        assert!(out.iter().any(|c| c.r <= 10 && c.g == 0));
        assert!(out.iter().any(|c| c.r >= 250));
    }

    #[test]
    fn too_many_flat_colours_fail() {
        let fixed: Vec<Rgb> = (0..256u32).map(|i| Rgb::new(i as u8, (i * 7) as u8, 0)).collect();
        assert!(build_palette(&HashMap::new(), &fixed, Rgb::default()).is_err());
    }

    #[test]
    fn palettize_maps_transparent_to_zero_and_materials_to_colours() {
        let mut px = vec![[200, 30, 30, 255]; 64];
        px[3] = [0, 0, 0, 0];
        let mut tex = vec![crate::texture::from_rgba("t", 8, 8, px).unwrap()];
        let mut mats = vec![
            IrMaterial {
                name: "red".into(),
                kind: MaterialKind::Flat(Rgb::new(255, 0, 0)),
                flags: 0,
                color: 0,
            },
            IrMaterial { name: "tex".into(), kind: MaterialKind::Texture(0), flags: 0, color: 0 },
        ];
        let sky = Rgb::new(100, 150, 250);
        let (pal, used) = palettize(&mut tex, &mut mats, sky).unwrap();
        assert_eq!(pal.len(), PALETTE_SIZE);
        assert_eq!(used, 3);
        assert_eq!(pal[0], sky.to_rgb565());
        assert_eq!(tex[0].texels[3], TRANSPARENT_INDEX);
        assert_ne!(tex[0].texels[0], TRANSPARENT_INDEX);
        assert_eq!(pal[usize::from(mats[0].color)], Rgb::new(255, 0, 0).to_rgb565());
        assert_eq!(mats[1].color, tex[0].texels[0]);
    }

    #[test]
    fn shade_lut_layout() {
        let pal: Vec<u16> =
            (0..PALETTE_SIZE).map(|i| Rgb::new(i as u8, 255 - i as u8, 64).to_rgb565()).collect();
        let sky = Rgb::new(0, 0, 255);
        let lut = build_shade_lut(&pal, 210, sky);
        assert_eq!(lut.rows.len(), FOG_LEVELS * LIGHT_LEVELS);
        assert_eq!(lut.ncolors, 210);
        let last = FOG_LEVELS - 1;
        // Brightest level without fog is the palette itself.
        for (i, &p) in pal[..210].iter().enumerate() {
            assert_eq!(lut.row(0, 7)[i], p);
        }
        // Darkest level is 1/8 of the colour.
        let c = Rgb::from_rgb565(pal[200]);
        assert_eq!(lut.row(0, 0)[200], c.shade(1.0 / 8.0, sky, 0.0).to_rgb565());
        // The last fog level is pure sky whatever the light, stored once; level 6 is between.
        assert_eq!(lut.row(last, 0)[42], sky.to_rgb565());
        assert_eq!(lut.row(last, 7)[7], sky.to_rgb565());
        for l in 1..LIGHT_LEVELS {
            assert_eq!(lut.rows[last * LIGHT_LEVELS + l], lut.rows[last * LIGHT_LEVELS]);
        }
        let t = 6.0 / last as f32;
        assert_eq!(lut.row(6, 7)[200], c.shade(1.0, sky, t).to_rgb565());
        // Every other row is distinct here: (FOG_LEVELS - 1) * 8 + 1 rows of 210 colours.
        assert_eq!(lut.shade.len(), ((FOG_LEVELS - 1) * LIGHT_LEVELS + 1) * 210);
        // Brightness grows with the light level.
        let lum = |v: u16| {
            let c = Rgb::from_rgb565(v);
            u32::from(c.r) + u32::from(c.g) + u32::from(c.b)
        };
        for l in 1..8 {
            assert!(lum(lut.row(0, l)[100]) >= lum(lut.row(0, l - 1)[100]));
        }
    }
}
