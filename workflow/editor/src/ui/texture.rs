//! The texture viewer.

use imgui::{StyleVar, Ui};

use super::{Editor, Input, Output, Pick, texture};
use crate::doc::content::{Content, Image};

const SIDEBAR: f32 = 260.0;
const ZOOM: (f32, f32) = (1.0, 64.0);

impl Editor {
    pub(super) fn texture_viewer(
        &mut self,
        ui: &Ui,
        id: usize,
        [w, h]: [f32; 2],
        input: Input,
        out: &mut Output,
    ) {
        let Some(d) = self.docs.get(id) else { return };
        let Content::Texture(image) = &*d.history.now else { return };
        let (image, title) = (image.clone(), d.title.clone());
        let [x, y] = ui.cursor_screen_pos();
        let view = [(w - SIDEBAR).max(1.0), h];
        ui.invisible_button("##texture", view);
        if ui.is_item_hovered() && ui.io().mouse_wheel != 0.0 {
            self.zoom = (self.zoom * 1.25f32.powf(ui.io().mouse_wheel)).clamp(ZOOM.0, ZOOM.1);
        }
        self.image(ui, [x, y], view, &image, input, out);

        ui.set_cursor_screen_pos([x + view[0], y]);
        let _padding = ui.push_style_var(StyleVar::WindowPadding([12.0, 12.0]));
        let _spacing = ui.push_style_var(StyleVar::ItemSpacing([6.0, 6.0]));
        ui.child_window("texture_info").size([SIDEBAR, h]).always_use_window_padding(true).build(
            || {
                ui.text(&title);
                ui.text(format!("{} x {}", image.size[0], image.size[1]));
                if ui.button("Replace...") {
                    self.pick = Some(Pick::ReplaceTexture(id));
                }
                ui.checkbox("Tiled", &mut self.tiled);
                ui.text(format!("Zoom: {:.0} %", self.zoom * 100.0));
                ui.separator();
                let name = title.trim_end_matches(".png");
                let materials = self.materials();
                let mut users =
                    materials.iter().filter(|m| m.1.texture.as_deref() == Some(name)).peekable();
                ui.text(if users.peek().is_some() { "Materials:" } else { "Used by no material" });
                users.for_each(|m| ui.bullet_text(&m.0));
            },
        );
    }

    /// The image, centred in its rectangle and cut by it.
    fn image(
        &self,
        ui: &Ui,
        [x, y]: [f32; 2],
        [w, h]: [f32; 2],
        image: &Image,
        input: Input,
        out: &mut Output,
    ) {
        let draw = ui.get_window_draw_list();
        draw.add_rect([x, y], [x + w, y + h], [0.0, 0.0, 0.0, 1.0]).filled(true).build();
        let Some(t) = texture(input.images, image, out) else { return };
        let size = image.size.map(|s| s as f32 * self.zoom);
        let a = [x + ((w - size[0]) * 0.5).floor(), y + ((h - size[1]) * 0.5).floor()];
        let n = if self.tiled { 1 } else { 0 };
        draw.with_clip_rect_intersect([x, y], [x + w, y + h], || {
            for j in -n..=n {
                for i in -n..=n {
                    let p = [a[0] + i as f32 * size[0], a[1] + j as f32 * size[1]];
                    draw.add_image(t, p, [p[0] + size[0], p[1] + size[1]]).build();
                }
            }
        });
    }
}
