//! A panel of the user interface: what its widgets show and cover, and the operations on them.

use std::collections::BTreeMap;

use tinyengine_formats::ui::{Align, Panel, Piece, SCREEN, Widget, WidgetType, pieces};

/// Pixels the engine leaves around a text that has something behind it (`UI_PAD`).
pub const PAD: i32 = 3;

/// Smallest side of what is drawn or resized.
pub const MIN: i32 = 2;

/// A rectangle in pixels: its corner and its size.
pub type Rect = [i32; 4];

/// What the preview needs to know of the project.
#[derive(Default)]
pub struct Preview {
    /// A glyph, in pixels.
    pub glyph: [i32; 2],
    /// The texts of the project, alphabetical as the compiler numbers them.
    pub texts: BTreeMap<String, String>,
    /// The sizes of the images.
    pub images: Vec<(String, [i32; 2])>,
    /// The values given for the preview; 0 without.
    pub values: BTreeMap<String, i32>,
}

impl Preview {
    pub fn value(&self, name: &str) -> i32 {
        self.values.get(name).copied().unwrap_or(0)
    }

    /// The text of a widget, its values written. One that is not valid is shown as it is.
    pub fn text(&self, w: &Widget) -> String {
        let raw = w.text.as_deref().unwrap_or_default();
        let Ok(list) = pieces(raw) else { return raw.into() };
        let of = |p: &Piece| match p {
            Piece::Text(t) => t.clone(),
            Piece::Value(n) => self.value(n).to_string(),
            Piece::Named(n) => self.texts.get(n).cloned().unwrap_or_else(|| format!("{{{n}?}}")),
            Piece::ValueText(n) => usize::try_from(self.value(n))
                .ok()
                .and_then(|i| self.texts.values().nth(i).cloned())
                .unwrap_or_default(),
            // What a gamestate gives with `Show`: a stand-in of the same kind.
            Piece::Shown => "Text given with Show".into(),
        };
        list.iter().map(of).collect()
    }

    /// Width and height of a text.
    pub fn measure(&self, text: &str) -> [i32; 2] {
        let w = text.split('\n').map(|l| l.chars().count()).max().unwrap_or(0) as i32;
        [w * self.glyph[0], text.split('\n').count() as i32 * (self.glyph[1] + 1) - 1]
    }

    pub fn visible(&self, w: &Widget) -> bool {
        let Some(c) = &w.visible else { return true };
        let v = self.value(&c.value);
        match c.op.as_str() {
            "==" => v == c.to,
            "!=" => v != c.to,
            "<" => v < c.to,
            "<=" => v <= c.to,
            ">" => v > c.to,
            _ => v >= c.to,
        }
    }

    /// What a widget covers.
    pub fn rect(&self, w: &Widget) -> Rect {
        let [x, y] = w.pos;
        match w.kind {
            WidgetType::Text => {
                let [tw, th] = self.measure(&self.text(w));
                let x = match w.align {
                    Align::Left => x,
                    Align::Center => x - tw / 2,
                    Align::Right => x - tw,
                };
                let pad = if w.color.is_some() { PAD } else { 0 };
                // A text that is empty can still be grabbed.
                [x - pad, y - pad, tw.max(self.glyph[0]) + 2 * pad, th + 2 * pad]
            }
            WidgetType::Image => {
                let found = self.images.iter().find(|i| Some(&i.0) == w.image.as_ref());
                let [iw, ih] = found.map_or([16, 16], |i| i.1);
                [x, y, iw, ih]
            }
            _ => {
                let [sw, sh] = w.size.unwrap_or([MIN, MIN]);
                [x, y, sw, sh]
            }
        }
    }

    /// The widget on top at a point, or one that covers nothing else there.
    pub fn at(&self, p: &Panel, [x, y]: [i32; 2]) -> Option<usize> {
        (0..p.widgets.len()).rev().find(|&i| {
            let [a, b, w, h] = self.rect(&p.widgets[i]);
            (a..a + w).contains(&x) && (b..b + h).contains(&y)
        })
    }

    /// The widgets that are all inside a rectangle.
    pub fn inside(&self, p: &Panel, [x, y, w, h]: Rect) -> Vec<usize> {
        (0..p.widgets.len())
            .filter(|&i| {
                let r = self.rect(&p.widgets[i]);
                r[0] >= x && r[1] >= y && r[0] + r[2] <= x + w && r[1] + r[3] <= y + h
            })
            .collect()
    }
}

/// The rectangle between two points.
pub fn between(a: [i32; 2], b: [i32; 2]) -> Rect {
    [a[0].min(b[0]), a[1].min(b[1]), (a[0] - b[0]).abs(), (a[1] - b[1]).abs()]
}

pub fn snap(v: i32, grid: i32) -> i32 {
    (v + grid.div_euclid(2)).div_euclid(grid) * grid
}

/// A name no button of the panel has.
fn new_id(p: &Panel) -> String {
    let taken = |n: &str| p.widgets.iter().any(|w| w.id.as_deref() == Some(n));
    (1..).map(|k| format!("button_{k:03}")).find(|n| !taken(n)).unwrap_or_default()
}

/// Adds a widget on top of the others; a button gets a name. Returns its place.
pub fn add(p: &mut Panel, mut w: Widget) -> usize {
    if w.kind == WidgetType::Button {
        w.id = Some(new_id(p));
    }
    p.widgets.push(w);
    p.widgets.len() - 1
}

/// Adds copies, moved by `by`. A button that keeps its name keeps it; else it gets another.
pub fn paste(p: &mut Panel, list: &[Widget], by: i32) -> Vec<usize> {
    list.iter()
        .map(|w| {
            let mut w = w.clone();
            let own = w.id.clone();
            w.pos = w.pos.map(|v| v + by);
            let free = p.widgets.iter().all(|o| o.id != own);
            let i = add(p, w);
            if free {
                p.widgets[i].id = own;
            }
            i
        })
        .collect()
}

pub fn remove(p: &mut Panel, list: &[usize]) {
    let mut i = 0;
    p.widgets.retain(|_| {
        i += 1;
        !list.contains(&(i - 1))
    });
}

pub fn shift(p: &mut Panel, list: &[usize], [x, y]: [i32; 2]) {
    for &i in list {
        if let Some(w) = p.widgets.get_mut(i) {
            w.pos = [w.pos[0] + x, w.pos[1] + y];
        }
    }
}

/// Moves one corner or side: `dir` says which, -1, 0 or 1 on each axis.
pub fn resize(w: &mut Widget, dir: [i32; 2], by: [i32; 2]) {
    let Some(size) = &mut w.size else { return };
    for k in 0..2 {
        let old = size[k];
        size[k] = (old + dir[k] * by[k]).clamp(MIN, SCREEN[k]);
        if dir[k] < 0 {
            w.pos[k] += old - size[k];
        }
    }
}

/// Moves widgets one step towards the front or the back. Returns where they are now.
pub fn reorder(p: &mut Panel, list: &[usize], front: bool) -> Vec<usize> {
    let n = p.widgets.len();
    let mut now: Vec<usize> = list.to_vec();
    now.sort_unstable();
    if front {
        now.reverse();
    }
    for k in 0..now.len() {
        let i = now[k];
        let to = if front { i + 1 } else { i.wrapping_sub(1) };
        // Those at the end stay, and so do those that are against them.
        if to < n && !now[..k].contains(&to) {
            p.widgets.swap(i, to);
            now[k] = to;
        }
    }
    now
}

#[cfg(test)]
mod tests {
    use super::*;
    use tinyengine_formats::ui::{PanelType, Visible};

    fn preview() -> Preview {
        let mut p = Preview { glyph: [6, 9], ..Default::default() };
        p.texts.insert("a_text".into(), "Vie".into());
        p.values.insert("hp".into(), 25);
        p.images.push(("logo".into(), [64, 32]));
        p
    }

    fn panel() -> Panel {
        let mut p = Panel::new(PanelType::Menu);
        for (k, x) in [(WidgetType::Rect, 0), (WidgetType::Button, 10), (WidgetType::Button, 50)] {
            add(&mut p, Widget::new(k, [x, 0], [30, 12]));
        }
        p
    }

    #[test]
    fn texts_are_shown_with_their_values() {
        let p = preview();
        let mut w = Widget::new(WidgetType::Text, [100, 50], [0, 0]);
        w.text = Some("{text:a_text} {hp}{@zero}".into());
        assert_eq!(p.text(&w), "Vie 25Vie");
        assert_eq!(p.rect(&w), [100, 50, 54, 9]);
        w.align = Align::Center;
        w.color = Some("#000000".into());
        assert_eq!(p.rect(&w), [100 - 27 - 3, 47, 60, 15]);
        w.text = Some("a\nbcd".into());
        w.align = Align::Right;
        assert_eq!(p.rect(&w), [100 - 18 - 3, 47, 24, 25]);
        w.text = Some("{".into());
        assert_eq!(p.text(&w), "{");
        w.visible = Some(Visible { value: "hp".into(), op: ">".into(), to: 25 });
        assert!(!p.visible(&w));
        let mut i = Widget::new(WidgetType::Image, [1, 2], [0, 0]);
        i.image = Some("logo".into());
        assert_eq!(p.rect(&i), [1, 2, 64, 32]);
    }

    #[test]
    fn widgets_are_found_copied_and_put_in_order() {
        let (v, mut p) = (preview(), panel());
        let ids: Vec<_> = p.buttons().filter_map(|w| w.id.clone()).collect();
        assert_eq!(ids, ["button_001", "button_002"]);
        assert_eq!(
            (v.at(&p, [12, 5]), v.at(&p, [2, 5]), v.at(&p, [2, 12])),
            (Some(1), Some(0), None)
        );
        assert_eq!(v.inside(&p, between([45, 20], [0, 0])), [0, 1]);
        let copy = vec![p.widgets[1].clone()];
        assert_eq!(paste(&mut p, &copy, 8), [3]);
        assert_eq!((p.widgets[3].pos, p.widgets[3].id.as_deref()), ([18, 8], Some("button_003")));
        remove(&mut p, &[1, 3]);
        assert_eq!(p.widgets.len(), 2);
        // Cut and pasted, it keeps its name.
        paste(&mut p, &copy, 0);
        assert_eq!(p.widgets[2].id.as_deref(), Some("button_001"));
        p.check().unwrap();
        assert_eq!(reorder(&mut p, &[1, 2], false), [0, 1]);
        assert_eq!(p.widgets[2].kind, WidgetType::Rect);
        assert_eq!(reorder(&mut p, &[0, 1], false), [0, 1]);
        assert_eq!(reorder(&mut p, &[0], true), [1]);
        shift(&mut p, &[1], [3, -2]);
        assert_eq!(p.widgets[1].pos, [53, -2]);
    }

    #[test]
    fn a_side_moves_alone() {
        let mut w = Widget::new(WidgetType::Rect, [10, 10], [30, 20]);
        resize(&mut w, [1, 0], [8, 8]);
        assert_eq!((w.pos, w.size), ([10, 10], Some([38, 20])));
        resize(&mut w, [-1, -1], [8, -4]);
        assert_eq!((w.pos, w.size), ([18, 6], Some([30, 24])));
        resize(&mut w, [-1, 0], [100, 0]);
        assert_eq!((w.pos[0], w.size), (46, Some([MIN, 24])));
        assert_eq!((snap(5, 4), snap(6, 4), snap(-3, 4)), (4, 8, -4));
    }
}
