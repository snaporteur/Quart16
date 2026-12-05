//! The panels of the user interface and their images → [`IrUi`] (`docs/formats.md` §11).
//!
//! Names become indices, texts are cut into literals and codes of values, and the button the
//! focus goes to in each direction is found here, so nothing is searched while the game runs.

use std::collections::HashMap;
use std::path::{Path, PathBuf};

use anyhow::{Context, Result, bail};

use crate::color::Rgb;
use crate::font;
use crate::ir::{IrFont, IrImage, IrPanel, IrUi, IrWidget, UI_NONE};
use crate::palette::median_cut;
use crate::source::errors::Errors;
use crate::source::tree::{IMAGE_SUFFIX, scan_all};
use crate::source::ui::{
    BUTTONS, COMPARISONS, Panel, PanelType, Piece, SCREEN, Widget, WidgetType, pieces,
};
use crate::texture::ALPHA_THRESHOLD;

/// `E_MAX_OVERLAY_ITEMS`: what one panel can draw.
const MAX_ITEMS: usize = 64;

/// The codes of a value in a text: the next byte is `!` + its number.
const VALUE: char = '\u{1}';
const VALUE_TEXT: char = '\u{2}';
/// The code of the text the panel was shown with, alone.
const SHOWN: char = '\u{3}';

/// `e_ui_widget.flags`
const FILL: u8 = 1;
const DIM: u8 = 2;

const WHITE: &str = "#ffffff";

pub struct Inputs<'a> {
    pub assets: &'a Path,
    pub panels: &'a [(String, Panel)],
    pub values: &'a [String],
    pub texts: &'a [(String, String)],
    pub font: Option<&'a IrFont>,
    /// The entity of the first panel; each one is followed by its buttons, then the next panel.
    pub first_ent: usize,
}

struct Pass<'a> {
    inp: &'a Inputs<'a>,
    files: Vec<(String, PathBuf)>,
    images: Vec<IrImage>,
}

pub fn build(inp: &Inputs) -> Result<IrUi> {
    let mut p = Pass { inp, files: scan_all(inp.assets, IMAGE_SUFFIX)?, images: Vec::new() };
    let mut errors = Errors::default();
    let mut panels = Vec::new();
    let mut ent = inp.first_ent;
    for (name, src) in inp.panels {
        let r = p.panel(name, src, ent);
        ent += 1 + src.buttons().count();
        panels.extend(errors.take(r.with_context(|| format!("panel {name:?}"))));
    }
    errors.finish()?;
    let mut overlays: Vec<usize> =
        (0..panels.len()).filter(|&i| inp.panels[i].1.kind == PanelType::Overlay).collect();
    overlays.sort_by_key(|&i| inp.panels[i].1.order);
    Ok(IrUi {
        panels,
        images: p.images,
        overlays: overlays.into_iter().map(|i| i as u8).collect(),
        values: inp.values.to_vec(),
    })
}

/// A colour of a checked file.
fn color(c: &Option<String>, default: &str) -> Result<u16> {
    Ok(Rgb::parse_hex(c.as_deref().unwrap_or(default))?.to_rgb565())
}

impl Pass<'_> {
    fn panel(&mut self, name: &str, p: &Panel, ent: usize) -> Result<IrPanel> {
        let nav = navigation(&p.widgets);
        let mut errors = Errors::default();
        let mut widgets = Vec::new();
        let mut button = ent;
        for (i, w) in p.widgets.iter().enumerate() {
            if w.kind == WidgetType::Button {
                button += 1;
            }
            let r = self.widget(w, button, nav[i]);
            widgets.extend(errors.take(r.with_context(|| format!("widget {}", i + 1))));
        }
        errors.finish()?;
        let items: usize = widgets.iter().map(items).sum();
        if items > MAX_ITEMS - 2 {
            bail!("{items} rectangles, images and lines of text, more than {}", MAX_ITEMS - 2);
        }
        let open = p.open.as_deref().and_then(|b| BUTTONS.iter().position(|n| *n == b));
        Ok(IrPanel {
            name: name.to_string(),
            widgets,
            ent: ent as u16,
            menu: p.kind == PanelType::Menu,
            pause: p.kind == PanelType::Menu && p.pause,
            shown: p.shown,
            background: p.background as u8,
            color: color(&p.color, "#000000")?,
            open: open.map_or(0, |b| 1 << b),
        })
    }

    fn value(&self, name: &str) -> Result<u8> {
        let i = self.inp.values.iter().position(|v| v == name);
        Ok(i.with_context(|| format!("the value {name:?} is not in classes.json (\"ui_values\")"))?
            as u8)
    }

    /// The text as the engine reads it.
    fn text(&self, text: &str) -> Result<String> {
        let font = self.inp.font.context("a text needs the project's `font`")?;
        let mut out = String::new();
        let mut fixed = String::new();
        for p in pieces(text)? {
            let code = |c: char, name: &str| -> Result<String> {
                Ok(format!("{c}{}", char::from(b'!' + self.value(name)?)))
            };
            let s = match &p {
                Piece::Text(t) => t.clone(),
                Piece::Named(n) => {
                    let t = self.inp.texts.iter().find(|t| t.0 == *n);
                    t.with_context(|| format!("the project has no text {n:?}"))?.1.clone()
                }
                Piece::Value(n) => code(VALUE, n)?,
                Piece::ValueText(n) => code(VALUE_TEXT, n)?,
                Piece::Shown => SHOWN.to_string(),
            };
            if matches!(p, Piece::Text(_) | Piece::Named(_)) {
                fixed.push_str(&s);
            }
            out.push_str(&s);
        }
        font::check_text(font, &fixed)?;
        Ok(out)
    }

    fn widget(&mut self, w: &Widget, button: usize, nav: [u8; 4]) -> Result<IrWidget> {
        let size = w.size.unwrap_or([0, 0]);
        let mut flags = 0;
        if w.color.is_some() && w.kind != WidgetType::Bar
            || w.kind == WidgetType::Bar && w.text_color.is_some()
        {
            flags |= FILL;
        }
        if w.dim {
            flags |= DIM;
        }
        let mut out = IrWidget {
            text: w.text.as_deref().map(|t| self.text(t)).transpose()?,
            max: w.max.unwrap_or(1),
            cond_value: 0,
            x: w.pos[0] as i16,
            y: w.pos[1] as i16,
            w: size[0] as u16,
            h: size[1] as u16,
            color: color(&w.color, "#000000")?,
            text_color: color(&w.text_color, WHITE)?,
            focus_color: color(&w.focus_color, w.color.as_deref().unwrap_or("#000000"))?,
            focus_text_color: color(&w.focus_text_color, w.text_color.as_deref().unwrap_or(WHITE))?,
            ent: if w.kind == WidgetType::Button { button as u16 } else { 0 },
            image: 0,
            kind: w.kind as u8,
            align: w.align as u8,
            flags,
            value: w.value.as_deref().map(|v| self.value(v)).transpose()?.unwrap_or(0),
            cond: UI_NONE,
            cmp: 0,
            nav,
        };
        if w.focus_color.is_some() && w.color.is_none() {
            bail!("`focus_color` needs a `color`");
        }
        if let Some(i) = &w.image {
            out.image = self.image(i)?;
        }
        if let Some(v) = &w.visible {
            out.cond = self.value(&v.value)?;
            out.cmp = COMPARISONS.iter().position(|c| *c == v.op).context("comparison")? as u8;
            out.cond_value = v.to;
        }
        Ok(out)
    }

    /// The number of an image, read when it is first used.
    fn image(&mut self, name: &str) -> Result<u16> {
        if let Some(i) = self.images.iter().position(|i| i.name == name) {
            return Ok(i as u16);
        }
        let file = self.files.iter().find(|f| f.0 == name);
        let (_, path) =
            file.with_context(|| format!("there is no image {name:?} ({name}{IMAGE_SUFFIX})"))?;
        self.images.push(load_image(name, path)?);
        Ok((self.images.len() - 1) as u16)
    }
}

/// What a widget queues at most in the 2D layer.
fn items(w: &IrWidget) -> usize {
    let lines = w.text.as_ref().map_or(0, |t| t.split('\n').count());
    lines
        + usize::from(w.flags != 0 || w.text.is_none())
        + usize::from(w.kind == WidgetType::Bar as u8)
}

/// For each widget, the button the focus goes to with up, down, left and right: the nearest
/// one whose centre is on that side, the sideways distance counting double.
fn navigation(widgets: &[Widget]) -> Vec<[u8; 4]> {
    let center = |w: &Widget| {
        let s = w.size.unwrap_or([0, 0]);
        [2 * w.pos[0] + s[0], 2 * w.pos[1] + s[1]]
    };
    let mut out = vec![[UI_NONE; 4]; widgets.len()];
    for (i, w) in widgets.iter().enumerate().filter(|w| w.1.kind == WidgetType::Button) {
        let a = center(w);
        for (k, (axis, sign)) in [(1, -1), (1, 1), (0, -1), (0, 1)].into_iter().enumerate() {
            let best = widgets
                .iter()
                .enumerate()
                .filter(|(j, o)| *j != i && o.kind == WidgetType::Button)
                .filter_map(|(j, o)| {
                    let b = center(o);
                    let ahead = (b[axis] - a[axis]) * sign;
                    let aside = (b[1 - axis] - a[1 - axis]).abs();
                    // Beyond 45 degrees it is more on another side.
                    (ahead > 0 && (axis == 1 || ahead >= aside)).then_some((ahead + 2 * aside, j))
                })
                .min();
            if let Some((_, j)) = best {
                out[i][k] = j as u8;
            }
        }
    }
    out
}

/// Reads an image: at most the screen, in at most 255 colours of its own (reduced if it has
/// more); index 0 is what is transparent.
fn load_image(name: &str, path: &Path) -> Result<IrImage> {
    let img = image::open(path)
        .with_context(|| format!("cannot load image {}", path.display()))?
        .to_rgba8();
    let (w, h) = img.dimensions();
    if w == 0 || h == 0 || w > SCREEN[0] as u32 || h > SCREEN[1] as u32 {
        bail!("image {name:?}: {w}x{h} is not in 1x1..={}x{}", SCREEN[0], SCREEN[1]);
    }
    let of = |p: &image::Rgba<u8>| {
        let [r, g, b, a] = p.0;
        (a >= ALPHA_THRESHOLD).then(|| Rgb::from_rgb565(Rgb::new(r, g, b).to_rgb565()))
    };
    let mut hist: HashMap<Rgb, u32> = HashMap::new();
    for c in img.pixels().filter_map(of) {
        *hist.entry(c).or_default() += 1;
    }
    let mut hist: Vec<(Rgb, u32)> = hist.into_iter().collect();
    hist.sort();
    let colors = median_cut(&hist, 255);
    let nearest: HashMap<Rgb, u8> = hist
        .iter()
        .map(|&(c, _)| {
            let i = (0..colors.len()).min_by_key(|&i| c.dist2(colors[i])).unwrap_or(0);
            (c, (i + 1) as u8)
        })
        .collect();
    let texels: Vec<u8> = img.pixels().map(|p| of(p).map_or(0, |c| nearest[&c])).collect();
    Ok(IrImage {
        name: name.to_string(),
        w: w as u16,
        h: h as u16,
        transparent: texels.contains(&0),
        palette: std::iter::once(0).chain(colors.iter().map(|c| c.to_rgb565())).collect(),
        texels,
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    fn button(x: i32, y: i32) -> Widget {
        Widget::new(WidgetType::Button, [x, y], [40, 10])
    }

    #[test]
    fn the_focus_goes_to_the_nearest_button() {
        // Two columns of two, and a text that does not count.
        let text = Widget::new(WidgetType::Text, [0, 12], [0, 0]);
        let l = [button(0, 0), text, button(0, 20), button(100, 0), button(100, 20)];
        let n = navigation(&l);
        assert_eq!(n[0], [UI_NONE, 2, UI_NONE, 3]);
        assert_eq!(n[4], [3, UI_NONE, 2, UI_NONE]);
        assert_eq!(n[1], [UI_NONE; 4]);
    }

    #[test]
    fn images_have_their_own_colours() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("a.image.png");
        let mut img = image::RgbaImage::from_pixel(5, 3, image::Rgba([255, 0, 0, 255]));
        img.put_pixel(0, 0, image::Rgba([0, 0, 0, 0]));
        img.save(&path).unwrap();
        let i = load_image("a", &path).unwrap();
        assert_eq!((i.w, i.h, i.transparent), (5, 3, true));
        assert_eq!((i.texels[0], i.texels[1]), (0, 1));
        assert_eq!(i.palette, [0, 0xF800]);
        // More than 255 colours are reduced.
        let img = image::RgbaImage::from_fn(64, 64, |x, y| {
            image::Rgba([(x * 4) as u8, (y * 4) as u8, ((x + y) * 2) as u8, 255])
        });
        img.save(&path).unwrap();
        let i = load_image("a", &path).unwrap();
        assert!(i.palette.len() <= 256 && !i.transparent);
        image::RgbaImage::new(321, 1).save(&path).unwrap();
        assert!(load_image("a", &path).is_err());
    }
}
