//! The ImGui interface. [`Editor`] is the state of the program; [`Editor::frame`] builds one
//! frame and tells what must be drawn or asked to the system.

mod actions;
mod dialogs;
mod dock;
mod shell;
mod style;
mod texture;
mod views;

use std::collections::HashMap;
use std::sync::Arc;

use imgui::{TextureId, Ui};

use crate::check::{Checker, Problem, Wake};
use crate::doc::Documents;
use crate::doc::content::Image;
use crate::doc::project::Project;
use crate::settings::Settings;
use crate::view::{Request, SLOTS};
use dialogs::Dialog;
use dock::Dock;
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
    /// The key pressed with Ctrl (Cmd on macOS), by its character, and whether Shift is held.
    pub shortcut: Option<(char, bool)>,
}

/// A file to choose with the system's dialog.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Pick {
    Project,
    ImportTexture,
    /// Of a texture document.
    ReplaceTexture(usize),
}

/// The textures ImGui can show, by [`Image::key`].
pub type Images = HashMap<u64, TextureId>;

/// What a frame asks for.
#[derive(Default)]
pub struct Output {
    pub views: Vec<Request>,
    /// Images that are not in [`Images`] yet.
    pub uploads: Vec<Image>,
    pub pick: Option<Pick>,
    /// Draw again without waiting for an event.
    pub animating: bool,
    pub quit: bool,
}

/// What the interface gets from outside, for one frame.
#[derive(Clone, Copy)]
pub struct Input<'a> {
    pub views: [TextureId; SLOTS],
    pub images: &'a Images,
    pub keys: Keys,
}

pub struct Editor {
    docs: Documents,
    project: Option<Project>,
    settings: Settings,
    /// Document of the selected tab, and the tab to select at the next frame.
    active: Option<usize>,
    select: Option<usize>,
    /// The cameras of the open scenes and objects, by document.
    views: Vec<(usize, Views)>,
    /// Zoom of the texture viewer, and whether it repeats the image.
    zoom: f32,
    tiled: bool,
    /// Grid step, metres.
    grid: f32,
    dock: Dock,
    dialog: Option<Dialog>,
    /// Position and size of the dialog at the last frame, for the tests.
    #[cfg(test)]
    dialog_rect: [[f32; 2]; 2],
    checker: Checker,
    problems: Vec<Problem>,
    console: String,
    wake: Wake,
    pick: Option<Pick>,
    quit: bool,
}

impl Editor {
    pub fn new(settings: Settings) -> Self {
        Self {
            docs: Documents::default(),
            project: None,
            settings,
            active: None,
            select: None,
            views: Vec::new(),
            zoom: 8.0,
            tiled: false,
            grid: 1.0,
            dock: Dock::default(),
            dialog: None,
            #[cfg(test)]
            dialog_rect: [[0.0; 2]; 2],
            checker: Checker::default(),
            problems: Vec::new(),
            console: String::new(),
            wake: Arc::new(|| ()),
            pick: None,
            quit: false,
        }
    }

    /// What background threads call to have a frame drawn.
    pub fn set_wake(&mut self, wake: Wake) {
        self.wake = wake;
    }

    pub fn frame(&mut self, ui: &Ui, input: Input) -> Output {
        let mut out = Output::default();
        self.poll_check();
        self.shortcuts(ui, input.keys);
        self.shell(ui, input, &mut out);
        self.dialogs(ui);
        out.pick = self.pick.take();
        out.quit = self.quit;
        out
    }
}

/// The ImGui texture of an image; none until it is uploaded, one frame later.
fn texture(images: &Images, image: &Image, out: &mut Output) -> Option<TextureId> {
    let id = images.get(&image.key).copied();
    if id.is_none() && out.uploads.iter().all(|u| u.key != image.key) {
        out.uploads.push(image.clone());
        out.animating = true;
    }
    id
}

#[cfg(test)]
mod tests {
    use std::path::PathBuf;
    use std::sync::{Mutex, MutexGuard};

    use glam::Vec2;
    use imgui::{Context, Key, MouseButton};

    use super::*;
    use crate::doc::content::Content;
    use crate::doc::project::{Asset, AssetKind};
    use crate::doc::tests::assets;
    use crate::geom::camera::Kind;

    /// A process has a single ImGui context at a time.
    static IMGUI: Mutex<()> = Mutex::new(());

    /// The interface with a simulated mouse and keyboard, without a GPU, on a copy of the assets.
    struct Driver {
        ctx: Context,
        editor: Editor,
        keys: Keys,
        images: Images,
        dir: PathBuf,
        _tmp: tempfile::TempDir,
        _lock: MutexGuard<'static, ()>,
    }

    impl Driver {
        fn new(files: &[&str]) -> Self {
            let lock = IMGUI.lock().unwrap_or_else(|e| e.into_inner());
            let (tmp, dir) = assets();
            let mut editor = Editor::new(Settings::default());
            for f in files {
                editor.open_path(&dir.join(f)).unwrap();
            }
            let mut ctx = Context::create();
            ctx.set_ini_filename(None);
            apply_style(&mut ctx);
            ctx.fonts().build_rgba32_texture();
            ctx.io_mut().display_size = [1440.0, 900.0];
            let (keys, images) = (Keys::default(), Images::new());
            Self { ctx, editor, keys, images, dir, _tmp: tmp, _lock: lock }
        }

        fn frame(&mut self) -> Output {
            self.ctx.io_mut().delta_time = 0.05;
            let ui = self.ctx.new_frame();
            let views = std::array::from_fn(|i| TextureId::new(i + 1));
            let input = Input { views, images: &self.images, keys: self.keys };
            let out = self.editor.frame(ui, input);
            self.ctx.render();
            for i in &out.uploads {
                self.images.insert(i.key, TextureId::new(100 + self.images.len()));
            }
            out
        }

        fn shortcut(&mut self, c: char, shift: bool) -> Output {
            self.keys.shortcut = Some((c, shift));
            let out = self.frame();
            self.keys.shortcut = None;
            self.settle();
            out
        }

        /// Clicks a button of the dialog.
        fn press(&mut self, label: &str) {
            let p = self.find_button(label);
            self.drag(MouseButton::Left, p, Vec2::ZERO);
        }

        /// The centre of the button `label`: buttons are 100 points wide, 6 apart, in one row.
        fn find_button(&mut self, label: &str) -> Vec2 {
            let order = match self.editor.dialog.as_ref().expect("a dialog is open") {
                Dialog::Unsaved(_) => vec!["Save", "Discard", "Cancel"],
                Dialog::Changed(_) => vec!["Reload", "Keep mine"],
                Dialog::Error(_) => vec!["OK"],
                Dialog::Material(_) => vec!["OK", "Cancel"],
                Dialog::Delete(..) => vec!["Delete", "Cancel"],
                _ => vec!["do", "Cancel"],
            };
            let i = order.iter().position(|l| *l == label).unwrap();
            self.settle();
            // The row of buttons is the last of the window.
            let (pos, size) = self.modal_rect();
            pos + Vec2::new(12.0 + 50.0 + 106.0 * i as f32, size.y - 12.0 - 11.0)
        }

        /// Position and size of the dialog on screen.
        fn modal_rect(&self) -> (Vec2, Vec2) {
            let [pos, size] = self.editor.dialog_rect;
            (pos.into(), size.into())
        }

        fn text(&mut self, s: &str) {
            for c in s.chars() {
                self.ctx.io_mut().add_input_character(c);
                self.frame();
            }
        }

        fn key(&mut self, k: Key) {
            self.ctx.io_mut().add_key_event(k, true);
            self.frame();
            self.ctx.io_mut().add_key_event(k, false);
            self.settle();
        }

        fn open(&mut self, kind: AssetKind, name: &str) {
            self.editor.open_asset(&Asset { kind, name: name.into() });
            self.settle();
        }

        fn active(&self) -> &crate::doc::Document {
            self.editor.active.and_then(|id| self.editor.docs.get(id)).expect("a tab is open")
        }

        fn wait_check(&mut self) {
            while self.editor.checker.running() {
                std::thread::sleep(std::time::Duration::from_millis(5));
                self.frame();
            }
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

    #[test]
    fn the_views_answer_to_the_mouse_and_the_keyboard() {
        let mut d = Driver::new(&["scenes/city.scene.json", "objects/car.object.json"]);
        let kinds = |o: &Output| o.views.iter().map(|v| v.kind).collect::<Vec<_>>();
        let all = [Kind::Camera, Kind::Top, Kind::Left, Kind::Right];
        let start = d.settle();
        assert_eq!(kinds(&start), all);
        assert!(!start.animating && !start.quit);
        let (camera, top) = (Vec2::new(360.0, 180.0), Vec2::new(1080.0, 180.0));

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
        let gap = Vec2::new(out.views[0].size.x + 2.0, 160.0);
        let wide = d.drag(MouseButton::Left, gap, Vec2::new(200.0, 0.0));
        assert!((wide.views[0].size.x - out.views[0].size.x - 200.0).abs() < 8.0);

        // The name of a view opens the menu that changes it.
        let label = Vec2::new(wide.views[0].size.x + 14.0, 56.0);
        d.drag(MouseButton::Left, label, Vec2::ZERO);
        let front = label + Vec2::new(30.0, 8.0 + 4.0 * 17.0 + 6.0);
        let out = d.drag(MouseButton::Left, front, Vec2::ZERO);
        assert_eq!(kinds(&out), [Kind::Camera, Kind::Front, Kind::Left, Kind::Right]);

        // Another tab has views of its own; closing it comes back to the first.
        let out = d.drag(MouseButton::Left, Vec2::new(40.0, 35.0), Vec2::ZERO);
        assert_eq!(kinds(&out), all);
        let id = d.editor.active.unwrap();
        assert_eq!(id, 1);
        d.editor.close(id);
        assert_eq!(d.settle().views[1].kind, Kind::Front);
    }

    #[test]
    fn changes_are_undone_saved_and_never_lost_without_asking() {
        let mut d = Driver::new(&["project.json"]);
        d.settle();
        d.open(AssetKind::Texture, "road");
        let path = d.dir.join("textures/road.png");
        let before = std::fs::read(&path).unwrap();
        let other = d.dir.join("other.png");
        image::RgbaImage::from_pixel(64, 16, image::Rgba([9, 8, 7, 255])).save(&other).unwrap();
        let id = d.active().id;

        // Replacing keeps the name, can be undone, and writes nothing before it is saved.
        d.editor.picked(Pick::ReplaceTexture(id), &other);
        d.settle();
        assert!(d.active().history.dirty() && d.active().title == "road.png");
        assert_eq!(std::fs::read(&path).unwrap(), before);
        d.shortcut('z', false);
        assert!(!d.active().history.dirty());
        d.shortcut('z', true);
        assert!(d.active().history.dirty());

        // Closing asks: cancel keeps the tab, discard drops the change.
        d.shortcut('w', false);
        d.press("Cancel");
        assert!(d.editor.dialog.is_none() && d.active().history.dirty());
        d.shortcut('w', false);
        d.key(Key::Escape);
        assert!(d.editor.dialog.is_none() && d.active().history.dirty());
        d.shortcut('w', false);
        d.press("Discard");
        assert!(d.editor.active.is_none());
        assert_eq!(std::fs::read(&path).unwrap(), before);

        // Quitting asks as well, and saving writes.
        d.open(AssetKind::Texture, "road");
        let id = d.active().id;
        d.editor.picked(Pick::ReplaceTexture(id), &other);
        assert!(!d.shortcut('q', false).quit);
        d.press("Save");
        assert!(d.settle().quit);
        assert_eq!(std::fs::read(&path).unwrap(), std::fs::read(&other).unwrap());

        // An image that cannot be a texture is refused.
        image::RgbaImage::new(33, 16).save(&other).unwrap();
        d.editor.picked(Pick::ReplaceTexture(id), &other);
        assert!(matches!(d.editor.dialog, Some(Dialog::Error(_))));
        d.settle();
        d.press("OK");
        assert!(d.editor.dialog.is_none());
    }

    #[test]
    fn a_file_changed_by_another_program_is_reloaded_or_asked_about() {
        let mut d = Driver::new(&["project.json", "objects/car.object.json"]);
        d.settle();
        let path = d.dir.join("objects/car.object.json");
        let text = std::fs::read_to_string(&path).unwrap();
        std::fs::write(&path, text.replace("-0.9", "-0.95")).unwrap();
        let front = |d: &Driver| match &*d.active().history.now {
            Content::Object(o) => o.meshes[0].vertices[0][0],
            _ => panic!(),
        };
        d.editor.focus();
        assert_eq!(front(&d), -0.95, "nothing was unsaved: reloaded");

        let edit = |d: &mut Driver| {
            let id = d.editor.active.unwrap();
            let doc = d.editor.docs.get_mut(id).unwrap();
            doc.history.edit(|c| match c {
                Content::Object(o) => o.meshes[0].vertices[0][0] = -1.5,
                _ => panic!(),
            });
        };
        edit(&mut d);
        std::fs::write(&path, &text).unwrap();
        d.shortcut('s', false);
        assert!(matches!(d.editor.dialog, Some(Dialog::Changed(_))));
        assert_eq!(std::fs::read_to_string(&path).unwrap(), text, "not overwritten");
        d.press("Keep mine");
        assert_eq!(front(&d), -1.5);
        d.shortcut('s', false);
        assert!(!d.active().history.dirty() && std::fs::read_to_string(&path).unwrap() != text);

        edit(&mut d);
        std::fs::write(&path, &text).unwrap();
        d.editor.focus();
        d.settle();
        d.press("Reload");
        assert_eq!(front(&d), -0.9);
    }

    #[test]
    fn assets_are_created_renamed_and_deleted() {
        let mut d = Driver::new(&["project.json"]);
        d.settle();
        d.editor.dialog = Some(Dialog::New(AssetKind::Object, String::new()));
        d.settle();
        d.text("Crate");
        d.key(Key::Enter);
        assert!(d.editor.dialog.is_some(), "capitals are refused");
        (0..5).for_each(|_| d.key(Key::Backspace));
        d.text("crate");
        d.key(Key::Enter);
        assert!(d.editor.dialog.is_none());
        assert_eq!(d.active().title, "crate.object");

        let asset = |name: &str| Asset { kind: AssetKind::Object, name: name.into() };
        d.editor.dialog = Some(Dialog::Rename(asset("crate"), "box".into()));
        d.settle();
        d.press("do");
        assert!(d.dir.join("objects/box.object.json").is_file());
        assert!(!d.dir.join("objects/crate.object.json").exists());
        assert!(d.editor.active.is_none(), "its file is gone");

        d.editor.dialog = Some(Dialog::Delete(asset("box"), Vec::new()));
        d.settle();
        d.press("Delete");
        assert!(!d.dir.join("objects/box.object.json").exists());
        assert!(d.editor.dialog.is_none());
        d.wait_check();
        assert!(d.editor.problems.iter().all(|p| !p.error), "{:?}", d.editor.problems);
    }

    #[test]
    fn materials_are_edited_with_the_history_of_the_project() {
        let mut d = Driver::new(&["test.project.json"]);
        d.settle();
        let n = d.editor.materials().len();
        d.editor.dialog = Some(Dialog::new_material());
        d.settle();
        let (pos, _) = d.modal_rect();
        d.drag(MouseButton::Left, pos + Vec2::new(40.0, 42.0), Vec2::ZERO);
        d.text("gold");
        d.press("OK");
        assert!(d.editor.dialog.is_none());
        assert_eq!(d.editor.materials().last().unwrap().0, "gold");
        assert_eq!(d.editor.docs.dirty().count(), 1, "the file the project extends");
        d.shortcut('s', true);
        assert_eq!(d.editor.docs.dirty().count(), 0);
        let text = std::fs::read_to_string(d.dir.join("project.json")).unwrap();
        assert!(text.contains("\"gold\": { \"color\": \"#808080\" }"));

        // Opened without a change, a material makes nothing to undo.
        d.open(AssetKind::Material, "grass");
        d.press("OK");
        assert_eq!(d.editor.docs.dirty().count(), 0);

        d.editor.open_path(&d.dir.join("project.json").clone()).unwrap();
        d.editor.open_settings();
        d.settle();
        d.editor.edit_materials(|m| drop(m.pop()));
        assert_eq!(d.editor.materials().len(), n);
        d.shortcut('z', false);
        assert_eq!(d.editor.materials().len(), n + 1);
    }

    #[test]
    fn the_browser_opens_what_is_double_clicked() {
        let mut d = Driver::new(&["project.json"]);
        let out = d.frame();
        assert!(out.animating || !out.uploads.is_empty() || !d.images.is_empty());
        d.settle();
        d.editor.dock.height = 600.0;
        d.settle();
        assert!(!d.images.is_empty(), "the textures are shown");
        // The first card, under the row of filters.
        let p = Vec2::new(50.0, 900.0 - 24.0 - 600.0 + 110.0);
        for _ in 0..2 {
            d.ctx.io_mut().add_mouse_pos_event(p.to_array());
            d.frame();
            d.ctx.io_mut().add_mouse_button_event(MouseButton::Left, true);
            d.frame();
            d.ctx.io_mut().add_mouse_button_event(MouseButton::Left, false);
            d.frame();
        }
        d.settle();
        assert_eq!(d.active().title, "city.scene");
    }

    #[test]
    fn problems_are_found_after_saving() {
        let mut d = Driver::new(&["project.json", "objects/car.object.json"]);
        d.settle();
        d.wait_check();
        assert!(d.editor.problems.iter().all(|p| !p.error));
        let id = d.active().id;
        d.editor.docs.get_mut(id).unwrap().history.edit(|c| match c {
            Content::Object(o) => o.meshes[0].faces[0].material = "nothing".into(),
            _ => panic!(),
        });
        d.shortcut('s', false);
        d.wait_check();
        let p = &d.editor.problems[0];
        assert!(p.error && p.text.contains("nothing"));
        assert_eq!(p.file, Some(d.dir.join("objects/car.object.json")));
        assert!(d.editor.console.contains("1 error(s)"));
    }
}
