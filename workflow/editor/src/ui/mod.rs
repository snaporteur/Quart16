//! The ImGui interface. [`Editor`] is the state of the program; [`Editor::frame`] builds one
//! frame and tells which views must be drawn.

mod shell;
mod style;
mod views;

use imgui::{TextureId, Ui};

use crate::doc::Documents;
use crate::view::{Request, SLOTS};
use views::Views;

pub use style::apply as apply_style;

/// The keys read by their place on the keyboard, so that AZERTY flies with ZQSD.
#[derive(Debug, Default, Clone, Copy)]
pub struct Keys {
    pub forward: bool,
    pub back: bool,
    pub left: bool,
    pub right: bool,
    pub up: bool,
    pub down: bool,
    /// Pressed since the last frame.
    pub finer: bool,
    pub coarser: bool,
    pub maximize: bool,
    /// Ctrl, Alt or Cmd is held: a shortcut, not a movement.
    pub modifier: bool,
}

/// What a frame asks for.
pub struct Output {
    pub views: Vec<Request>,
    /// Draw again without waiting for an event.
    pub animating: bool,
    pub quit: bool,
}

pub struct Editor {
    docs: Documents,
    /// Document of the selected tab.
    active: Option<usize>,
    /// The cameras of the open scenes and objects, by document.
    views: Vec<(usize, Views)>,
    /// Grid step, metres.
    grid: f32,
    quit: bool,
}

impl Editor {
    pub fn new(docs: Documents) -> Self {
        Self { docs, active: None, views: Vec::new(), grid: 1.0, quit: false }
    }

    pub fn frame(&mut self, ui: &Ui, textures: [TextureId; SLOTS], keys: Keys) -> Output {
        let mut out = Output { views: Vec::new(), animating: false, quit: false };
        self.shell(ui, textures, keys, &mut out);
        out.quit = self.quit;
        out
    }

    fn close(&mut self, id: usize) {
        self.docs.close(id);
        self.views.retain(|v| v.0 != id);
        if self.active == Some(id) {
            self.active = None;
        }
    }
}

#[cfg(test)]
mod tests {
    use std::path::Path;

    use glam::Vec2;
    use imgui::{Context, MouseButton};

    use super::*;
    use crate::geom::camera::Kind;

    /// The interface with a simulated mouse and keyboard, without a GPU.
    struct Driver {
        ctx: Context,
        editor: Editor,
        keys: Keys,
    }

    impl Driver {
        fn new(files: &[&str]) -> Self {
            let mut docs = Documents::default();
            for f in files {
                let assets = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../tests/assets");
                docs.open(&assets.join(f)).unwrap();
            }
            let mut ctx = Context::create();
            ctx.set_ini_filename(None);
            apply_style(&mut ctx);
            ctx.fonts().build_rgba32_texture();
            ctx.io_mut().display_size = [1440.0, 900.0];
            Self { ctx, editor: Editor::new(docs), keys: Keys::default() }
        }

        fn frame(&mut self) -> Output {
            self.ctx.io_mut().delta_time = 0.05;
            let ui = self.ctx.new_frame();
            let textures = std::array::from_fn(|i| TextureId::new(i + 1));
            let out = self.editor.frame(ui, textures, self.keys);
            self.ctx.render();
            out
        }

        /// Several frames, for ImGui to settle.
        fn settle(&mut self) -> Output {
            (0..4).for_each(|_| drop(self.frame()));
            self.frame()
        }

        fn mouse(&mut self, p: Vec2) {
            self.ctx.io_mut().add_mouse_pos_event(p.to_array());
            self.settle();
        }

        fn drag(&mut self, button: MouseButton, from: Vec2, by: Vec2) -> Output {
            self.mouse(from);
            self.ctx.io_mut().add_mouse_button_event(button, true);
            self.settle();
            self.mouse(from + by);
            self.ctx.io_mut().add_mouse_button_event(button, false);
            self.settle()
        }
    }

    /// One test: a process has a single ImGui context at a time.
    #[test]
    fn the_views_answer_to_the_mouse_and_the_keyboard() {
        let mut d = Driver::new(&["scenes/city.scene.json", "objects/car.object.json"]);
        let kinds = |o: &Output| o.views.iter().map(|v| v.kind).collect::<Vec<_>>();
        let all = [Kind::Camera, Kind::Top, Kind::Left, Kind::Right];
        let start = d.settle();
        assert_eq!(kinds(&start), all);
        assert!(!start.animating && !start.quit);
        let (camera, top) = (Vec2::new(360.0, 250.0), Vec2::new(1080.0, 250.0));

        // The camera turns with the right button and flies with the keys.
        let out = d.drag(MouseButton::Right, camera, Vec2::new(40.0, 0.0));
        assert!(out.views[0].free.yaw < start.views[0].free.yaw);
        d.keys.forward = true;
        let flown = d.frame();
        assert!(flown.animating);
        d.keys.modifier = true;
        assert!(!d.frame().animating, "a shortcut does not fly");
        d.keys = Keys::default();

        // A 2D view follows the drag of both buttons; the others stay.
        for button in [MouseButton::Right, MouseButton::Middle] {
            let before = d.settle();
            let out = d.drag(button, top, Vec2::new(64.0, 0.0));
            let moved = |i: usize| out.views[i].ortho.center - before.views[i].ortho.center;
            assert!((moved(1).x + 64.0 / before.views[1].ortho.zoom).abs() < 1e-3);
            assert_eq!(moved(2), glam::Vec3::ZERO);
        }

        // The wheel zooms the view under the mouse.
        let before = d.settle();
        d.ctx.io_mut().add_mouse_wheel_event([0.0, 1.0]);
        let out = d.settle();
        assert!(out.views[1].ortho.zoom > before.views[1].ortho.zoom);
        assert_eq!(out.views[2].ortho.zoom, before.views[2].ortho.zoom);

        // The grid keys, then the space bar on the top view and back.
        d.keys = Keys { finer: true, ..Keys::default() };
        assert_eq!(d.frame().views[0].grid, 0.5);
        d.keys = Keys { maximize: true, ..Keys::default() };
        d.frame();
        d.keys = Keys::default();
        let out = d.settle();
        assert_eq!(kinds(&out), [Kind::Top]);
        assert_eq!(out.views[0].slot, 1);
        d.keys.maximize = true;
        d.frame();
        d.keys = Keys::default();
        let out = d.settle();
        assert_eq!(kinds(&out), all);

        // The gap between the views resizes them.
        let gap = Vec2::new(out.views[0].size.x + 2.0, 300.0);
        let wide = d.drag(MouseButton::Left, gap, Vec2::new(200.0, 0.0));
        assert!((wide.views[0].size.x - out.views[0].size.x - 200.0).abs() < 8.0);

        // The name of a view opens the menu that changes it.
        let label = Vec2::new(wide.views[0].size.x + 14.0, 56.0);
        d.drag(MouseButton::Left, label, Vec2::ZERO);
        let front = label + Vec2::new(30.0, 8.0 + 4.0 * 17.0 + 6.0);
        let out = d.drag(MouseButton::Left, front, Vec2::ZERO);
        assert_eq!(kinds(&out), [Kind::Camera, Kind::Front, Kind::Left, Kind::Right]);

        // Another tab has views of its own; closing it comes back to the first.
        let out = d.drag(MouseButton::Left, Vec2::new(150.0, 35.0), Vec2::ZERO);
        assert_eq!(kinds(&out), all);
        let id = d.editor.active.unwrap();
        assert_eq!(id, 1);
        d.editor.close(id);
        assert_eq!(d.settle().views[1].kind, Kind::Front);
    }
}
