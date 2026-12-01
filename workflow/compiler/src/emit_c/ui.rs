//! The user interface (`s_ui`).

use std::fmt::Write as _;

use super::layout::{E_UI_DATA, E_UI_IMAGE, E_UI_PANEL, E_UI_WIDGET};
use super::literals::{c_string, comment, hex_array, list, ptr_or_null, rows_array, struct_array};
use crate::ir::{IrGame, IrUi};

/// Flash bytes of the user interface on the device targets.
pub(super) fn size(u: &IrUi) -> usize {
    if u.panels.is_empty() {
        return 0;
    }
    let widgets = u.panels.iter().flat_map(|p| &p.widgets);
    E_UI_DATA.size()
        + u.overlays.len()
        + u.panels.len() * E_UI_PANEL.size()
        + widgets
            .map(|w| E_UI_WIDGET.size() + w.text.as_ref().map_or(0, |t| t.len() + 1))
            .sum::<usize>()
        + u.images
            .iter()
            .map(|i| E_UI_IMAGE.size() + i.texels.len() + 2 * i.palette.len())
            .sum::<usize>()
}

/// `s_ui` and its tables; nothing without a panel.
pub(super) fn ui(o: &mut String, g: &IrGame) {
    let u = &g.ui;
    if u.panels.is_empty() {
        return;
    }
    let _ = writeln!(o, "\n/* ===== User interface ===== */");
    for (i, m) in u.images.iter().enumerate() {
        let _ = writeln!(o, "\n/* image {i}: {} ({}x{}) */", comment(&m.name), m.w, m.h);
        hex_array(o, "uint8_t", &format!("s_ui_image{i}_texels"), &m.texels, 2, 16);
        hex_array(o, "e_color", &format!("s_ui_image{i}_palette"), &m.palette, 4, 16);
    }
    let images: Vec<String> = u
        .images
        .iter()
        .enumerate()
        .map(|(i, m)| {
            E_UI_IMAGE.init(&[
                ("texels", format!("s_ui_image{i}_texels")),
                ("palette", format!("s_ui_image{i}_palette")),
                ("w", m.w.to_string()),
                ("h", m.h.to_string()),
                ("transparent", u8::from(m.transparent).to_string()),
            ])
        })
        .collect();
    if !images.is_empty() {
        struct_array(o, &E_UI_IMAGE, "s_ui_images", &images, |i| comment(&u.images[i].name));
    }
    for (k, p) in u.panels.iter().enumerate() {
        let rows: Vec<String> = p
            .widgets
            .iter()
            .map(|w| {
                E_UI_WIDGET.init(&[
                    ("text", w.text.as_deref().map_or("NULL".into(), c_string)),
                    ("max", w.max.to_string()),
                    ("cond_value", w.cond_value.to_string()),
                    ("x", w.x.to_string()),
                    ("y", w.y.to_string()),
                    ("w", w.w.to_string()),
                    ("h", w.h.to_string()),
                    ("color", format!("0x{:04X}", w.color)),
                    ("text_color", format!("0x{:04X}", w.text_color)),
                    ("focus_color", format!("0x{:04X}", w.focus_color)),
                    ("focus_text_color", format!("0x{:04X}", w.focus_text_color)),
                    ("ent", w.ent.to_string()),
                    ("image", w.image.to_string()),
                    ("kind", w.kind.to_string()),
                    ("align", w.align.to_string()),
                    ("flags", w.flags.to_string()),
                    ("value", w.value.to_string()),
                    ("cond", w.cond.to_string()),
                    ("cmp", w.cmp.to_string()),
                    ("nav", list(&w.nav)),
                ])
            })
            .collect();
        if !rows.is_empty() {
            let name = format!("s_ui_widgets{k}");
            struct_array(o, &E_UI_WIDGET, &name, &rows, |_| comment(&p.name));
        }
    }
    let panels: Vec<String> = u
        .panels
        .iter()
        .enumerate()
        .map(|(k, p)| {
            E_UI_PANEL.init(&[
                ("widgets", ptr_or_null(!p.widgets.is_empty(), format!("s_ui_widgets{k}"))),
                ("ent", p.ent.to_string()),
                ("color", format!("0x{:04X}", p.color)),
                ("open", p.open.to_string()),
                ("nwidgets", p.widgets.len().to_string()),
                ("menu", u8::from(p.menu).to_string()),
                ("pause", u8::from(p.pause).to_string()),
                ("shown", u8::from(p.shown).to_string()),
                ("background", p.background.to_string()),
            ])
        })
        .collect();
    struct_array(o, &E_UI_PANEL, "s_ui_panels", &panels, |i| comment(&u.panels[i].name));
    if !u.overlays.is_empty() {
        let rows: Vec<String> = u.overlays.iter().map(u8::to_string).collect();
        rows_array(o, "uint8_t", "s_ui_overlays", &rows, 16);
    }
    let v = E_UI_DATA.init_pretty(&[
        ("panels", "s_ui_panels".into()),
        ("images", ptr_or_null(!u.images.is_empty(), "s_ui_images".into())),
        ("overlays", ptr_or_null(!u.overlays.is_empty(), "s_ui_overlays".into())),
        ("npanels", u.panels.len().to_string()),
        ("nimages", u.images.len().to_string()),
        ("noverlays", u.overlays.len().to_string()),
        ("nvalues", u.values.len().to_string()),
    ]);
    let _ = writeln!(o, "static const e_ui_data s_ui = {v};");
}
