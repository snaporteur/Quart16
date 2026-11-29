//! The look of the interface: flat, dark grey, one blue accent.

use imgui::{StyleColor, StyleColor as C};

pub fn apply(ctx: &mut imgui::Context) {
    let s = ctx.style_mut();
    s.use_dark_colors();
    s.window_rounding = 0.0;
    s.window_border_size = 1.0;
    s.tab_rounding = 0.0;
    s.frame_rounding = 0.0;
    s.popup_rounding = 0.0;
    s.window_padding = [8.0, 8.0];
    s.frame_padding = [8.0, 5.0];
    s.item_spacing = [6.0, 4.0];
    let colors: [(StyleColor, [f32; 3]); 20] = [
        (C::WindowBg, [0.118; 3]),
        (C::PopupBg, [0.176; 3]),
        (C::MenuBarBg, [0.176; 3]),
        (C::Text, [0.88; 3]),
        (C::Tab, [0.141; 3]),
        (C::TabHovered, [0.24, 0.435, 0.706]),
        (C::TabActive, [0.2, 0.322, 0.49]),
        (C::Header, [0.2, 0.322, 0.49]),
        (C::HeaderHovered, [0.24, 0.435, 0.706]),
        (C::HeaderActive, [0.24, 0.435, 0.706]),
        (C::Button, [0.27; 3]),
        (C::ButtonHovered, [0.24, 0.435, 0.706]),
        (C::ButtonActive, [0.24, 0.435, 0.706]),
        (C::Border, [0.067; 3]),
        (C::TitleBg, [0.141; 3]),
        (C::TitleBgActive, [0.176; 3]),
        (C::TabUnfocused, [0.141; 3]),
        (C::TabUnfocusedActive, [0.2; 3]),
        (C::DockingPreview, [0.24, 0.435, 0.706]),
        (C::DockingEmptyBg, [0.09; 3]),
    ];
    for (id, [r, g, b]) in colors {
        s[id] = [r, g, b, 1.0];
    }
}
