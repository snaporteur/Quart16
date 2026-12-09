//! The ImGui interface. [`Editor`] is the state of the program; [`Editor::frame`] builds one
//! frame and tells what must be drawn or asked to the system.

mod actions;
mod animation;
mod cinematic;
mod dialogs;
mod dock;
mod docking;
mod gamestate;
mod map;
mod material;
mod menu;
mod object;
mod object_forms;
mod object_panel;
mod panel;
mod profile;
mod project;
mod properties;
mod shell;
mod sidebar;
mod style;
mod terrain;
mod texture;
mod timeline;
mod traffic;
mod views;

use std::collections::HashMap;
use std::sync::Arc;

use imgui::{TextureId, Ui};

use crate::check::run::Runner;
use crate::check::{Checker, Problem, Wake};
use crate::doc::Documents;
use crate::doc::content::Image;
use crate::doc::map::Clip;
use crate::doc::object::{Clip as PartClip, Keep, Mapping, Shape};
use crate::doc::project::Project;
use crate::doc::terrain::{Brush, Mode};
use crate::settings::Settings;
use crate::view::Request;
use dialogs::Dialog;
use dock::Dock;
use shell::Panel;
use views::Views;

pub use menu::Action as MenuAction;
#[cfg(target_os = "macos")]
pub use menu::{Entry as MenuEntry, Menu, Shortcut};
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
    /// Movement of the mouse while it is held in place, in points.
    pub look: [f32; 2],
    pub run: bool,
    pub run_game: bool,
    /// The key pressed with Ctrl (Cmd on macOS), by its character, and whether Shift is held.
    pub shortcut: Option<(char, bool)>,
    /// An item chosen in the system's menu bar (macOS), done at the next frame.
    pub menu: Option<MenuAction>,
}

/// A file to choose with the system's dialog.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Pick {
    Project,
    ImportTexture,
    /// Of the panels.
    ImportImage,
    ImportFont,
    /// A folder.
    NewProject,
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
    /// The mouse is turning the camera.
    pub looking: bool,
}

/// What the interface gets from outside, for one frame.
#[derive(Clone, Copy)]
pub struct Input<'a> {
    /// The textures of the views, see [`Request::texture`].
    pub views: &'a [TextureId],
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
    /// The map editors, by document.
    maps: HashMap<usize, map::MapState>,
    /// The object editors, by document.
    objects: HashMap<usize, object::ObjState>,
    /// The Cinematic and Animation windows, by document.
    cines: HashMap<usize, cinematic::CineState>,
    anims: HashMap<usize, animation::AnimState>,
    cast_of: Option<(Vec<usize>, Arc<crate::doc::cutscene::Cast>)>,
    /// The gamestate editors, by document.
    gamestates: HashMap<usize, gamestate::GsState>,
    show_meshes: bool,
    /// Collisions and the other volumes, in objects and on the map.
    show_collisions: bool,
    /// The block tool: its shape, what a block becomes, and the box of the last one by axis.
    shape: Shape,
    role: String,
    /// A block drawn on a map gets collisions.
    block_solid: bool,
    /// The blocks and the zones of the open scenes, and what they were made from.
    shapes_of: HashMap<usize, map::ShapesOf>,
    /// The models of the blocks of the scenes, by name.
    block_models: HashMap<String, map::BlockModel>,
    block_depth: [(f64, f64); 3],
    keep: Keep,
    mapping: Mapping,
    extrude: f64,
    part_clip: PartClip,
    models: map::Models,
    models_stamp: Vec<usize>,
    tool: map::Tool,
    /// The class the entity tool places.
    placing: String,
    /// The object dragged from the content browser.
    dragged: Option<String>,
    clip: Clip,
    brush: Brush,
    /// The texture tool: the current material, and the radius it paints on the terrain.
    material: String,
    no_draw: bool,
    /// The texture tool paints water (the scene flag 8) with its material.
    water: bool,
    /// On a map it paints the faces of blocks, whole blocks, or selects the faces.
    whole_block: bool,
    select_faces: bool,
    /// The library object that was clicked with it: it has no face to paint here.
    texture_hint: Option<String>,
    paint_radius: f32,
    traffic: traffic::Settings,
    runner: Runner,
    /// What the runner does is a build alone.
    building: bool,
    /// Zoom of the texture viewer, and whether it repeats the image.
    zoom: f32,
    tiled: bool,
    /// Grid step, metres.
    grid: f32,
    /// Metres per second of the free camera, in every document.
    fly_speed: f32,
    /// How far the camera views draw the terrain, metres.
    draw_distance: f32,
    dock: Dock,
    settings_ui: project::SettingsState,
    material_draft: Option<material::Draft>,
    profile_draft: Option<profile::Draft>,
    /// The editors of the panels, by document, and the widgets that were copied.
    panels: HashMap<usize, panel::PanelState>,
    widgets: Vec<quart16_formats::ui::Widget>,
    /// A dialog a form asks for while it is drawn.
    ask: std::cell::RefCell<Option<Dialog>>,
    dialog: Option<Dialog>,
    /// The form in the window "Properties", and the one in the window Edit Properties opens,
    /// which is empty without a selection.
    inspector: Option<Dialog>,
    popup: Option<Dialog>,
    popup_open: bool,
    /// The form being shown is the one of the window "Properties".
    in_panel: bool,
    /// The windows around the documents that are shown, and one to bring to the front.
    shown_panels: [bool; Panel::ALL.len()],
    front: Option<Panel>,
    /// A window that is not a view has the focus.
    panel_focused: bool,
    reset_layout: bool,
    status_text: String,
    /// A cell a problem names, to look at in a document.
    look_at_cell: Option<([usize; 2], usize)>,
    checker: Checker,
    problems: Vec<Problem>,
    console: String,
    wake: Wake,
    pick: Option<Pick>,
    quit: bool,
    /// The system's menu bar shows the menus ([`Editor::set_native_menu`]).
    native_menu: bool,
}

impl Editor {
    pub fn new(settings: Settings) -> Self {
        let shown_panels = Panel::shown(settings.layout.as_deref());
        let front = settings.layout.is_none().then_some(Panel::Content);
        Self {
            docs: Documents::default(),
            project: None,
            settings,
            active: None,
            select: None,
            views: Vec::new(),
            maps: HashMap::new(),
            objects: HashMap::new(),
            cines: HashMap::new(),
            anims: HashMap::new(),
            cast_of: None,
            gamestates: HashMap::new(),
            show_meshes: true,
            show_collisions: true,
            shape: Shape::Box,
            role: object::MESH.into(),
            block_solid: true,
            shapes_of: HashMap::new(),
            block_models: HashMap::new(),
            block_depth: [(-1.0, 1.0), (0.0, 2.0), (-1.0, 1.0)],
            keep: Keep::Front,
            mapping: Mapping::default(),
            extrude: 1.0,
            part_clip: PartClip::default(),
            models: HashMap::new(),
            models_stamp: Vec::new(),
            tool: map::Tool::default(),
            placing: map::PROP_STATIC.into(),
            dragged: None,
            clip: Clip::default(),
            brush: Brush { mode: Mode::Raise, radius: 6.0, force: 0.25, weld: true, height: 2.0 },
            material: String::new(),
            no_draw: false,
            water: false,
            whole_block: false,
            select_faces: false,
            texture_hint: None,
            paint_radius: 0.0,
            traffic: traffic::Settings::default(),
            runner: Runner::default(),
            building: false,
            zoom: 8.0,
            tiled: false,
            grid: 1.0,
            fly_speed: views::FLY_SPEED,
            draw_distance: views::DRAW_DISTANCE,
            dock: Dock::default(),
            settings_ui: project::SettingsState::default(),
            material_draft: None,
            profile_draft: None,
            panels: HashMap::new(),
            widgets: Vec::new(),
            ask: Default::default(),
            dialog: None,
            inspector: None,
            popup: None,
            popup_open: false,
            in_panel: false,
            shown_panels,
            front,
            panel_focused: false,
            reset_layout: false,
            status_text: String::new(),
            look_at_cell: None,
            checker: Checker::default(),
            problems: Vec::new(),
            console: String::new(),
            wake: Arc::new(|| ()),
            pick: None,
            quit: false,
            native_menu: false,
        }
    }

    /// The layout of the windows saved by the last run.
    pub fn layout(&self) -> Option<&str> {
        self.settings.layout.as_deref()
    }

    pub fn save_layout(&self, text: &str) {
        let note = Panel::note(&self.shown_panels);
        self.settings.save_layout(&(note + text));
    }

    /// What background threads call to have a frame drawn.
    pub fn set_wake(&mut self, wake: Wake) {
        self.wake = wake;
    }

    pub fn frame(&mut self, ui: &Ui, input: Input) -> Output {
        let mut out = Output::default();
        self.poll_check();
        self.poll_run();
        self.shortcuts(ui, input.keys);
        self.shell(ui, input, &mut out);
        if let Some(d) = self.ask.take() {
            self.dialog = Some(d);
        }
        self.dialogs(ui);
        if ui.is_mouse_released(imgui::MouseButton::Left) {
            self.dragged = None;
            self.dock.end_drag();
        }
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
    use std::cell::RefCell;
    use std::path::PathBuf;
    use std::sync::{Mutex, MutexGuard};

    use glam::{Vec2, Vec3};
    use imgui::{Context, Key, MouseButton};

    use super::*;
    use crate::doc::content::Content;
    use crate::doc::map::{self as mapdoc, Key as DocKey};
    use crate::doc::object as ops;
    use crate::doc::project::{Asset, AssetKind};
    use crate::doc::tests::assets;
    use crate::geom::camera::Kind;

    thread_local! {
        /// Where things are on screen.
        static MARKS: RefCell<Vec<(String, [f32; 2])>> = const { RefCell::new(Vec::new()) };
    }

    pub(super) fn record(name: &str, at: [f32; 2]) {
        MARKS.with_borrow_mut(|m| m.push((name.to_string(), at)));
    }

    /// Records the last item of ImGui.
    pub(super) fn record_item(ui: &Ui, name: &str) {
        let (a, b) = (ui.item_rect_min(), ui.item_rect_max());
        record(name, [(a[0] + b[0]) * 0.5, (a[1] + b[1]) * 0.5]);
    }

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
            ctx.io_mut().config_flags |= imgui::ConfigFlags::DOCKING_ENABLE;
            apply_style(&mut ctx);
            ctx.fonts().build_rgba32_texture();
            ctx.io_mut().display_size = [1440.0, 900.0];
            let (keys, images) = (Keys::default(), Images::new());
            Self { ctx, editor, keys, images, dir, _tmp: tmp, _lock: lock }
        }

        fn frame(&mut self) -> Output {
            self.ctx.io_mut().delta_time = 0.05;
            let ui = self.ctx.new_frame();
            let views: Vec<_> = (1..=16).map(TextureId::new).collect();
            let input = Input { views: &views, images: &self.images, keys: self.keys };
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

        /// The centre of the button `label`, or of what is recorded under that name.
        fn find_button(&mut self, label: &str) -> Vec2 {
            self.settle();
            self.mark(label).unwrap_or_else(|| panic!("{label:?} is not on screen"))
        }

        /// Where something is, if the next frame shows it.
        fn mark(&mut self, label: &str) -> Option<Vec2> {
            MARKS.with_borrow_mut(|m| m.clear());
            self.frame();
            MARKS.with_borrow(|m| m.iter().rev().find(|m| m.0 == label).map(|m| m.1.into()))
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
        let (camera, top) = (Vec2::new(360.0, 180.0), Vec2::new(900.0, 180.0));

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
        let gap = out.views[0].pos + Vec2::new(out.views[0].size.x + 2.0, 110.0);
        let wide = d.drag(MouseButton::Left, gap, Vec2::new(200.0, 0.0));
        assert!((wide.views[0].size.x - out.views[0].size.x - 200.0).abs() < 8.0);

        // The name of a view opens the menu that changes it.
        let label = wide.views[1].pos + Vec2::new(10.0, 10.0);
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
    fn an_item_chosen_in_the_system_menu_bar_acts_at_the_next_frame() {
        let mut d = Driver::new(&["project.json"]);
        d.settle();
        d.open(AssetKind::Texture, "road");
        let other = d.dir.join("other.png");
        image::RgbaImage::from_pixel(64, 16, image::Rgba([9, 8, 7, 255])).save(&other).unwrap();
        let id = d.active().id;
        d.editor.picked(Pick::ReplaceTexture(id), &other);
        d.settle();
        let undo = |e: &Editor| {
            e.menu_model().iter().flat_map(|m| m.entries.clone()).find_map(|e| match e {
                menu::Entry::Item(i) if i.action == MenuAction::Undo => Some(i.enabled),
                _ => None,
            })
        };
        assert_eq!(undo(&d.editor), Some(true));
        d.keys.menu = Some(MenuAction::Undo);
        d.frame();
        d.keys.menu = None;
        assert!(!d.active().history.dirty());
        assert_eq!(undo(&d.editor), Some(false));
        // The Window menu shows and hides the windows around the documents.
        let shown = d.editor.shown_panels[Panel::Console as usize];
        d.keys.menu = Some(MenuAction::Panel(Panel::Console));
        d.frame();
        d.keys.menu = None;
        assert_eq!(d.editor.shown_panels[Panel::Console as usize], !shown);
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
        d.press("Rename");
        assert!(d.dir.join("box.object.json").is_file());
        assert!(!d.dir.join("crate.object.json").exists());
        assert!(d.editor.active.is_none(), "its file is gone");

        d.editor.dialog = Some(Dialog::Delete(asset("box"), Vec::new()));
        d.settle();
        d.press("Delete");
        assert!(!d.dir.join("box.object.json").exists());
        assert!(d.editor.dialog.is_none());
        d.wait_check();
        assert!(d.editor.problems.iter().all(|p| !p.error), "{:?}", d.editor.problems);
    }

    #[test]
    fn materials_are_files_edited_in_a_tab() {
        let mut d = Driver::new(&["project.json"]);
        d.settle();
        let n = d.editor.materials().len();
        let path = d.dir.join("materials/gold.material.json");
        d.editor.show_folder(Some(d.dir.join("materials")));
        d.editor.dialog = Some(Dialog::New(AssetKind::Material, "gold".into()));
        d.settle();
        d.press("Create");
        d.settle();
        assert_eq!(d.active().title, "gold.material");
        assert_eq!(d.editor.materials().len(), n + 1);
        let text = || std::fs::read_to_string(&path).unwrap();
        assert!(text().contains("\"color\": \"#808080\""));
        let gold = |d: &Driver| {
            d.editor.materials().into_iter().find(|m| m.0 == "gold").expect("it is listed").1
        };

        // A change is seen at once, undone, and written when it is saved.
        d.press("Unlit");
        assert!(gold(&d).unlit && d.active().history.dirty() && !text().contains("unlit"));
        d.shortcut('z', false);
        assert!(!gold(&d).unlit && !d.active().history.dirty());
        d.press("Texture");
        assert!(gold(&d).color.is_none() && gold(&d).texture.as_deref() == Some("road"));
        d.shortcut('s', false);
        assert!(text().contains("\"texture\": \"road\"") && !text().contains("color"));
        d.press("Colour");
        assert!(gold(&d).texture.is_none() && gold(&d).color.is_some());
        d.shortcut('z', false);
        assert_eq!(gold(&d).texture.as_deref(), Some("road"));

        // Opened without a change, a material makes nothing to undo.
        d.open(AssetKind::Material, "grass");
        d.settle();
        assert!(!d.active().history.dirty() && !d.active().history.can_undo());

        // It is copied, renamed, moved and deleted like the other files.
        let asset = |name: &str| Asset { kind: AssetKind::Material, name: name.into() };
        let grass = std::fs::read(d.dir.join("materials/grass.material.json")).unwrap();
        assert!(d.editor.file_operation(|p| crate::doc::files::duplicate(
            p,
            &asset("grass"),
            "lawn"
        )));
        assert_eq!(std::fs::read(d.dir.join("materials/lawn.material.json")).unwrap(), grass);
        let to = d.dir.join("scenes");
        d.editor.move_item(&crate::doc::files::Item::Asset(asset("lawn")), &to);
        assert!(to.join("lawn.material.json").is_file());
        assert!(d.editor.file_operation(|p| crate::doc::files::rename(
            p,
            &asset("gold"),
            "silver"
        )));
        assert!(!path.exists() && d.dir.join("materials/silver.material.json").is_file());
        assert!(d.editor.file_operation(|p| crate::doc::files::delete(p, &asset("lawn"))));
        assert!(!to.join("lawn.material.json").exists());
        assert_eq!(d.editor.materials().len(), n + 1);
        d.wait_check();
        assert!(d.editor.problems.iter().all(|p| !p.error), "{:?}", d.editor.problems);
    }

    #[test]
    fn the_browser_opens_what_is_double_clicked() {
        let mut d = Driver::new(&["project.json"]);
        // Every row of the tree is on screen.
        d.ctx.io_mut().display_size = [1440.0, 1400.0];
        d.settle();
        d.press("folder textures");
        d.settle();
        assert!(!d.images.is_empty(), "the textures are shown");
        d.press("path assets");
        assert!(d.mark("city").is_none(), "it is in a folder");
        double_click(&mut d, "card scenes");
        let p = d.find_button("city");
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

    /// Where a point of the world is on screen, in a view.
    fn on_screen(out: &Output, slot: usize, p: Vec3) -> Vec2 {
        let r = out.views.iter().find(|v| v.slot == slot).unwrap();
        let ndc = r.matrix().project_point3(p);
        let local = Vec2::new(ndc.x + 1.0, 1.0 - ndc.y) * 0.5 * r.size;
        r.pos + local
    }

    impl Driver {
        fn form(&mut self) -> &mut properties::EntityForm {
            match &mut self.editor.popup {
                Some(Dialog::Entity(f)) => f,
                _ => panic!("no form"),
            }
        }

        fn map() -> Self {
            let mut d = Self::new(&["project.json", "scenes/test.scene.json"]);
            d.settle();
            d
        }

        fn scene(&self) -> crate::doc::content::Scene {
            self.editor.scene(self.editor.active.unwrap()).unwrap()
        }

        fn state(&mut self) -> &mut super::map::MapState {
            let id = self.editor.active.unwrap();
            self.editor.maps.get_mut(&id).unwrap()
        }

        fn select(&mut self, ids: &[&str]) {
            let list = ids.iter().map(|i| DocKey::Entity(i.to_string())).collect();
            self.state().selection = list;
            self.settle();
        }

        /// Centres the views on a point.
        fn look(&mut self, p: Vec3) -> Output {
            let id = self.editor.active.unwrap();
            self.editor.views.iter_mut().find(|v| v.0 == id).unwrap().1.look_at(p);
            self.settle()
        }

        fn click(&mut self, slot: usize, p: Vec3) -> Output {
            let out = self.settle();
            self.drag(MouseButton::Left, on_screen(&out, slot, p), Vec2::ZERO)
        }

        fn drag_world(&mut self, slot: usize, a: Vec3, b: Vec3) {
            let out = self.settle();
            let (a, b) = (on_screen(&out, slot, a), on_screen(&out, slot, b));
            self.mouse(a);
            self.ctx.io_mut().add_mouse_button_event(MouseButton::Left, true);
            self.settle();
            // Two moves: the first one starts the drag.
            self.mouse((a + b) * 0.5);
            self.mouse(b);
            self.ctx.io_mut().add_mouse_button_event(MouseButton::Left, false);
            self.settle();
        }

        fn pos(&self, id: &str) -> Vec3 {
            mapdoc::position(&self.scene(), &DocKey::Entity(id.into()))
        }
    }

    fn e(id: &str) -> DocKey {
        DocKey::Entity(id.into())
    }

    #[test]
    fn things_are_selected_moved_and_turned_in_the_views() {
        let mut d = Driver::map();
        let a = d.pos("building_a_001");
        d.look(a);
        d.click(1, a);
        assert_eq!(d.state().selection, [e("building_a_001")]);

        // Dragged in the top view it lands on the grid, whatever the mouse does.
        d.drag_world(1, a, a + Vec3::new(3.2, 0.0, -1.9));
        assert_eq!(d.pos("building_a_001"), Vec3::new(15.0, a.y, 10.0));
        d.shortcut('z', false);
        assert_eq!(d.pos("building_a_001"), a);

        // In the left view the mouse moves along Z and Y.
        d.drag_world(2, a + Vec3::Y, a + Vec3::new(0.0, 3.0, 2.0));
        assert_eq!(d.pos("building_a_001") - a, Vec3::new(0.0, 1.75, 2.0));
        d.shortcut('z', false);

        // Clicking again shows the handles that turn it.
        d.click(1, a);
        let b = {
            let s = d.scene();
            let m = d.editor.model("building_a").unwrap();
            mapdoc::transform(&s, &e("building_a_001")).transform_point3(m.max)
        };
        let corner = Vec3::new(b.x, 0.0, b.z);
        let r = corner - a;
        d.drag_world(1, corner, a + Vec3::new(r.z, 0.0, -r.x));
        assert_eq!(mapdoc::entity(&d.scene(), "building_a_001").unwrap().yaw, 90.0);
        assert_eq!(d.pos("building_a_001"), a, "it turns in place");

        // Shift copies.
        let n = mapdoc::keys(&d.scene()).len();
        d.ctx.io_mut().add_key_event(Key::ModShift, true);
        d.drag_world(1, a, a + Vec3::X * 20.0);
        d.ctx.io_mut().add_key_event(Key::ModShift, false);
        assert_eq!(mapdoc::keys(&d.scene()).len(), n + 1);
        assert_eq!((d.pos("building_a_001"), d.pos("building_a_004")), (a, a + Vec3::X * 20.0));
        d.key(Key::Delete);
        assert_eq!(mapdoc::keys(&d.scene()).len(), n);
    }

    #[test]
    fn several_things_are_selected_copied_and_nudged() {
        let mut d = Driver::map();
        let a = d.pos("phone");
        d.look(a);
        // A rectangle around the phone only takes what is inside.
        d.drag_world(1, a - Vec3::new(2.0, 0.0, 2.0), a + Vec3::new(2.0, 0.0, 2.0));
        assert_eq!(d.state().selection, [e("phone")]);
        d.ctx.io_mut().add_mouse_pos_event([1000.0, 200.0]);
        d.key(Key::RightArrow);
        assert_eq!(d.pos("phone"), a + Vec3::X);

        d.select(&["building_a_001", "guard_1"]);
        d.shortcut('c', false);
        d.shortcut('v', false);
        assert_eq!(d.state().selection, [e("building_a_004"), e("guard_001")]);
        d.shortcut('x', false);
        assert!(mapdoc::entity(&d.scene(), "guard_001").is_none());
        assert!(mapdoc::entity(&d.scene(), "guard_1").is_some());
        d.select(&["phone"]);
        d.key(Key::Escape);
        assert!(d.state().selection.is_empty());
    }

    #[test]
    fn the_camera_view_picks_what_it_shows() {
        let mut d = Driver::map();
        let a = d.pos("building_a_001");
        d.look(a + Vec3::Y);
        d.click(0, a + Vec3::Y);
        assert_eq!(d.state().selection, [e("building_a_001")]);
        // A hidden loadgroup cannot be picked.
        let g = d.pos("guard_1");
        d.look(g);
        d.click(1, g);
        assert_eq!(d.state().selection, [e("guard_1")]);
        d.state().hidden.push(Some("mission_01".into()));
        d.settle();
        d.click(1, g);
        assert!(!d.state().selection.contains(&e("guard_1")));
    }

    #[test]
    fn objects_spawns_and_points_are_placed() {
        let mut d = Driver::map();
        let at = Vec3::new(31.0, 0.0, 30.0);
        d.look(at);
        d.editor.tool = super::map::Tool::Entity;
        // Scenery is always the same object at first. Its properties change it, and the
        // identifier made from it.
        d.click(1, at);
        assert_eq!(d.state().selection, [e("block_long_001")]);
        d.shortcut('\n', false);
        let s = d.scene();
        d.form().set_object(&s, "streetlamp");
        d.press("OK");
        assert_eq!(d.state().selection, [e("streetlamp_001")]);
        let p = d.pos("streetlamp_001");
        assert_eq!((p.x, p.z), (31.0, 30.0));
        assert_eq!(p.y, mapdoc::ground(&d.scene(), 31.0, 30.0));
        assert!(mapdoc::entity(&d.scene(), "streetlamp_001").unwrap().class.is_none());

        // In the camera view, on what is under the mouse.
        d.click(0, Vec3::new(28.0, 0.0, 30.0));
        let p = d.pos("block_long_001");
        assert!((p - Vec3::new(28.0, p.y, 30.0)).length() < 1.01, "{p}");

        d.editor.placing = super::map::INFO_SPAWN.into();
        d.click(1, at + Vec3::Z * 3.0);
        assert_eq!(d.scene().file.spawns["spawn_001"].pos, [31.0, 33.0]);

        d.state().group = Some("mission_01".into());
        d.editor.placing = "logic_relay".into();
        d.click(1, at + Vec3::X * 3.0);
        assert!(d.editor.dialog.is_none(), "nothing to ask");
        let k = e("logic_relay_001");
        assert_eq!(mapdoc::group_of(&d.scene(), &k).as_deref(), Some("mission_01"));

        // A class brings what it needs: a zone, the first value of an enum, or its properties.
        d.state().group = None;
        d.editor.placing = "trigger_once".into();
        d.click(1, at - Vec3::X * 4.0);
        assert!(mapdoc::entity(&d.scene(), "trigger_once_001").unwrap().zone.is_some());
        d.editor.placing = "npc_spawner".into();
        d.click(1, at - Vec3::X * 7.0);
        let s = d.scene();
        assert_eq!(mapdoc::entity(&s, "npc_spawner_001").unwrap().keys["type"], "player");
        d.editor.placing = "trigger_changescene".into();
        d.click(1, at - Vec3::Z * 3.0);
        assert!(matches!(d.editor.popup, Some(Dialog::Entity(_))), "it needs a scene");
        d.key(Key::Escape);
        d.key(Key::Delete);

        // The button opens the properties of the selection.
        d.select(&["streetlamp_001"]);
        d.press("Edit Properties");
        assert!(matches!(d.editor.popup, Some(Dialog::Entity(_))));
        d.key(Key::Escape);

        // What was placed compiles.
        d.shortcut('s', false);
        d.wait_check();
        assert!(d.editor.problems.iter().all(|p| !p.error), "{:?}", d.editor.problems);
    }

    #[test]
    fn properties_open_and_keep_what_they_do_not_change() {
        let mut d = Driver::map();
        for id in ["building_a_001", "phone", "door_room", "guard_1", "deadline"] {
            d.select(&[id]);
            let before = format!("{:?}", mapdoc::entity(&d.scene(), id));
            d.shortcut('\n', false);
            assert!(matches!(d.editor.popup, Some(Dialog::Entity(_))), "{id}");
            d.press("OK");
            assert!(d.editor.popup.is_none(), "{id}");
            assert_eq!(format!("{:?}", mapdoc::entity(&d.scene(), id)), before, "{id}");
        }
        assert!(!d.active().history.dirty(), "nothing to save");

        // Without a selection, the map's.
        d.select(&[]);
        d.shortcut('\n', false);
        assert!(matches!(d.editor.popup, Some(Dialog::Map(_))));
        d.key(Key::Escape);

        // A double click opens them too.
        let a = d.pos("building_a_001");
        let out = d.look(a);
        let p = on_screen(&out, 1, a);
        d.mouse(p);
        for _ in 0..2 {
            for down in [true, false] {
                d.ctx.io_mut().add_mouse_button_event(MouseButton::Left, down);
                d.frame();
            }
        }
        assert!(matches!(d.editor.popup, Some(Dialog::Entity(_))));
    }

    #[test]
    fn a_class_makes_an_entity_of_an_object() {
        let mut d = Driver::map();
        d.select(&["building_a_001"]);
        d.shortcut('\n', false);
        d.form().set("prop_dynamic", "landmark");
        d.press("OK");
        let s = d.scene();
        let i = mapdoc::entity(&s, "building_a_001").unwrap();
        assert_eq!(i.class.as_deref(), Some("prop_dynamic"));
        assert_eq!((i.name.as_deref(), i.keys.len()), (Some("landmark"), 0), "defaults stay out");

        // Back to scenery: nothing of the entity stays.
        d.shortcut('\n', false);
        d.form().set("prop_static", "landmark");
        d.press("OK");
        let s = d.scene();
        let i = mapdoc::entity(&s, "building_a_001").unwrap();
        assert!(i.class.is_none() && i.name.is_none());

        // A class that needs a zone gets one, and a required key is asked for.
        d.select(&["text_done"]);
        d.shortcut('\n', false);
        d.form().set("trigger_once", "");
        d.press("OK");
        assert!(mapdoc::entity(&d.scene(), "text_done").unwrap().zone.is_some());
        d.shortcut('\n', false);
        d.form().set("npc_spawner", "");
        d.press("OK");
        assert!(d.editor.popup.is_some(), "the type of actor is missing");
    }

    /// The classes of the engine added with the police and the doors come through the class
    /// list: an object becomes a door or an item, and what is saved compiles.
    #[test]
    fn a_door_and_an_item_are_made_of_objects() {
        let mut d = Driver::map();
        d.select(&["building_a_001"]);
        d.shortcut('\n', false);
        d.form().set("func_door_rotating", "gate");
        d.press("OK");
        let s = d.scene();
        let i = mapdoc::entity(&s, "building_a_001").unwrap();
        assert_eq!(i.class.as_deref(), Some("func_door_rotating"));
        d.select(&["ramp_001"]);
        d.shortcut('\n', false);
        d.form().set("item_pickup", "bonus");
        d.press("OK");
        let s = d.scene();
        let i = mapdoc::entity(&s, "ramp_001").unwrap();
        assert_eq!(i.class.as_deref(), Some("item_pickup"));
        d.shortcut('s', false);
        d.settle();
        assert!(d.mark("problem 0").is_none(), "what was saved compiles");
    }

    #[test]
    fn an_identifier_follows_the_object_only_when_it_was_generated() {
        let mut d = Driver::map();
        let s = d.scene();
        let has = |d: &Driver, id: &str| mapdoc::entity(&d.scene(), id).is_some();
        d.select(&["building_a_001"]);
        d.shortcut('\n', false);
        d.form().set_object(&s, "streetlamp");
        d.form().set_object(&s, "ramp");
        let wanted = mapdoc::new_id(&s, "ramp");
        d.press("OK");
        assert!(has(&d, &wanted) && wanted != "ramp_001", "{wanted}");
        assert!(!has(&d, "building_a_001"));

        // One that was written stays.
        d.select(&["door_room"]);
        d.shortcut('\n', false);
        let s = d.scene();
        d.form().set_object(&s, "ramp");
        d.press("OK");
        assert!(has(&d, "door_room"));
    }

    #[test]
    fn the_properties_stay_open_and_follow_the_selection() {
        let mut d = Driver::map();
        d.select(&["building_a_001"]);
        d.shortcut('\n', false);
        let start = d.form().clone().pos();
        // What moves on the map moves in the form.
        let id = d.editor.active.unwrap();
        let k = [e("building_a_001")];
        d.editor.edit_scene(id, |s| mapdoc::translate(s, &k, Vec3::X * 2.0));
        d.settle();
        assert_eq!(d.form().pos()[0], start[0] + 2.0);
        // Another selection: what was typed is applied.
        d.form().set("prop_dynamic", "tower");
        d.select(&["ramp_001"]);
        assert_eq!(d.form().id, "ramp_001");
        let s = d.scene();
        let i = mapdoc::entity(&s, "building_a_001").unwrap();
        assert_eq!(i.name.as_deref(), Some("tower"));
        assert_eq!(i.pos[0], start[0] + 2.0);
        // Without a selection there is only a message, until the next one.
        d.select(&[]);
        assert!(d.editor.popup_open && d.editor.popup.is_none());
        d.select(&["ramp_001"]);
        assert_eq!(d.form().id, "ramp_001");
        d.press("Cancel");
        assert!(!d.editor.popup_open);
        assert!(d.editor.popup.is_none());
        // The keys of the map answer again once the map has the focus.
        let at = d.pos("ramp_001");
        d.look(at);
        d.click(1, at);
        d.key(Key::Delete);
        assert!(mapdoc::entity(&d.scene(), "ramp_001").is_none());
    }

    #[test]
    fn documents_are_shown_side_by_side_where_the_layout_puts_them() {
        let mut d = Driver::new(&["scenes/test.scene.json", "objects/car.object.json"]);
        let title = |n: &str| format!("###doc {}", d.dir.join(n).display());
        let ini = format!(
            "[Window][{}]\nPos=20,60\nSize=500,300\n\n[Window][{}]\nPos=540,60\nSize=500,300\n\n",
            title("scenes/test.scene.json"),
            title("objects/car.object.json")
        );
        d.ctx.load_ini_settings(&ini);
        let out = d.settle();
        assert_eq!(out.views.len(), 8);
        let mut textures: Vec<_> = out.views.iter().map(|v| v.texture).collect();
        textures.sort();
        textures.dedup();
        assert_eq!(textures.len(), 8, "each view has its own");
        // The one that is clicked is the one the menus act on.
        for (first, name) in [(0, "test.scene"), (4, "car.object")] {
            let at = out.views[first + 1].pos + out.views[first + 1].size * 0.5;
            d.drag(MouseButton::Left, at, Vec2::ZERO);
            assert_eq!(d.active().title, name);
        }
        d.editor.reset_layout = true;
        d.settle();
        assert_eq!(d.settle().views.len(), 4, "back in the same tabs");
    }

    #[test]
    fn the_windows_on_the_side_fit_the_document() {
        let mut d = Driver::new(&["scenes/test.scene.json", "objects/car.object.json"]);
        d.settle();
        let side = ["Class to place", "LoadGroups", "Tool"];
        let sizes = |d: &mut Driver| side.map(|p| d.mark(p));
        let [place, groups, tool] = sizes(&mut d);
        assert!(place.is_none() && groups.is_none(), "an object");
        assert!(tool.unwrap().y > 700.0, "alone, it takes the column");
        let map = d.editor.docs.list.iter().find(|x| x.title == "test.scene").unwrap().id;
        d.editor.select = Some(map);
        d.settle();
        let [place, groups, tool] = sizes(&mut d);
        assert!(tool.is_none() && place.unwrap().x == groups.unwrap().x, "a scene");
        // The brush has settings.
        d.editor.tool = super::map::Tool::Displacement;
        d.settle();
        assert!(sizes(&mut d).iter().all(|p| p.is_some()));
        assert_eq!(d.active().title, "test.scene");
    }

    #[test]
    fn the_docked_properties_stay_and_are_empty_without_a_selection() {
        let mut d = Driver::map();
        d.editor.shown_panels[Panel::Properties as usize] = true;
        d.editor.front = Some(Panel::Properties);
        d.select(&[]);
        assert!(d.editor.inspector.is_none() && !d.editor.popup_open);
        let set = |d: &mut Driver, name: &str| match &mut d.editor.inspector {
            Some(Dialog::Entity(f)) => f.set("prop_dynamic", name),
            _ => panic!("no form"),
        };
        let name =
            |d: &Driver| mapdoc::entity(&d.scene(), "building_a_001").and_then(|i| i.name.clone());
        d.select(&["building_a_001"]);
        set(&mut d, "one");
        d.press("Revert");
        assert_eq!(name(&d), None);
        set(&mut d, "two");
        d.press("Apply");
        assert_eq!(name(&d).as_deref(), Some("two"));
        assert!(d.editor.inspector.is_some(), "it stays");
        // Deselecting applies, and empties it.
        set(&mut d, "three");
        d.select(&[]);
        assert_eq!(name(&d).as_deref(), Some("three"));
        assert!(d.editor.inspector.is_none());
        // Deleting the selection brings nothing back.
        d.select(&["building_a_001"]);
        set(&mut d, "four");
        let id = d.editor.active.unwrap();
        d.editor.edit_scene(id, |s| mapdoc::remove(s, &[e("building_a_001")]));
        d.select(&[]);
        assert!(mapdoc::entity(&d.scene(), "building_a_001").is_none());
        // The other window is separate, and shows the same thing.
        d.select(&["ramp_001"]);
        d.shortcut('\n', false);
        assert!(d.editor.popup.is_some() && d.editor.inspector.is_some());
        d.form().set("prop_dynamic", "slope");
        d.press("OK");
        assert!(!d.editor.popup_open);
        assert!(d.editor.inspector.is_some());
        let i = mapdoc::entity(&d.scene(), "ramp_001").cloned().unwrap();
        assert_eq!(i.name.as_deref(), Some("slope"));

        let text = Panel::note(&d.editor.shown_panels);
        assert_eq!(Panel::shown(Some(&text)), d.editor.shown_panels);
        let hidden = Panel::note(&Panel::shown(None));
        assert_eq!(Panel::shown(Some(&hidden)), Panel::shown(None));
    }

    #[test]
    fn a_saved_layout_is_found_again() {
        let mut d = Driver::new(&["scenes/test.scene.json"]);
        let wide = d.settle().views[0].size;
        let mut ini = String::new();
        d.ctx.save_ini_settings(&mut ini);
        drop(d);
        let width = |l: &str| l.split("SizeRef=").nth(1)?.split(',').next()?.parse::<f32>().ok();
        let right = ini.lines().find(|l| l.contains("ID=0x00000002")).and_then(width).unwrap();
        let moved = ini.replace(&format!("SizeRef={right},"), &format!("SizeRef={},", right * 2.0));
        let mut d = Driver::new(&["scenes/test.scene.json"]);
        d.ctx.load_ini_settings(&moved);
        assert!(d.settle().views[0].size.x < wide.x - 50.0, "the right column is wider");
    }

    #[test]
    fn a_problem_leads_to_its_cell() {
        let mut d = Driver::map();
        d.editor.go_to(&Problem {
            error: true,
            text: String::new(),
            file: Some(d.dir.join("scenes/test.scene.json")),
            entity: None,
            cell: Some([4, 7]),
        });
        let out = d.settle();
        let c = out.views[1].ortho.center;
        assert_eq!((c.x, c.z), (9.0, 15.0));
    }

    #[test]
    fn loadgroups_are_made_filled_saved_and_deleted() {
        let mut d = Driver::map();
        let id = d.editor.active.unwrap();
        d.editor.dialog = Some(Dialog::NewGroup(id, "extra".into()));
        d.settle();
        d.press("Create");
        assert_eq!(d.state().group.as_deref(), Some("extra"));
        d.editor.edit_scene(id, |s| mapdoc::set_group(s, &[e("ramp_001")], Some("extra")));
        d.shortcut('s', false);
        let file = d.dir.join("scenes/test.extra.group.json");
        assert!(std::fs::read_to_string(&file).unwrap().contains("ramp_001"));
        let scene = std::fs::read_to_string(d.dir.join("scenes/test.scene.json")).unwrap();
        assert!(!scene.contains("ramp_001"));
        d.editor.edit_scene(id, |s| mapdoc::set_group(s, &[e("ramp_001")], None));
        d.editor.dialog = Some(Dialog::Group(id, "extra".into(), false));
        d.settle();
        d.press("Delete");
        d.shortcut('s', false);
        assert!(!file.exists(), "{:?}", d.editor.console);
    }

    #[test]
    fn map_properties_change_the_size_and_can_be_undone() {
        let mut d = Driver::map();
        let id = d.editor.active.unwrap();
        d.editor.edit_scene(id, |s| mapdoc::resize(s, [48, 32]));
        d.settle();
        d.shortcut('s', false);
        let s = crate::doc::content::Content::load(
            crate::doc::Kind::Scene,
            &d.dir.join("scenes/test.scene.json"),
        );
        let Ok(Content::Scene(s)) = s else { panic!() };
        assert_eq!((s.file.size, s.grids.corners.len()), ([48, 32], 48 * 32));
        d.shortcut('z', false);
        d.shortcut('s', false);
        assert_eq!(d.scene().file.size, [32, 32]);
    }

    #[test]
    fn the_terrain_is_shaped_and_painted() {
        let mut d = Driver::map();
        let at = Vec3::new(44.0, 0.0, 20.0);
        d.look(at);
        let height = |d: &Driver| mapdoc::ground(&d.scene(), 44.0, 20.0);
        let before = height(&d);
        d.editor.tool = super::map::Tool::Displacement;
        d.click(1, at);
        assert!(height(&d) > before, "{before}");
        assert!(d.state().work.is_none());
        d.shortcut('z', false);
        assert_eq!(height(&d), before, "a stroke is one step");
        d.ctx.io_mut().add_key_event(Key::ModShift, true);
        d.shortcut('z', true);
        d.ctx.io_mut().add_key_event(Key::ModShift, false);
        d.shortcut('z', false);
        // In the camera view too, and not in the side views.
        d.click(0, at);
        assert!(height(&d) > before);
        let n = d.scene().grids.clone();
        d.click(2, at);
        assert_eq!(*n, *d.scene().grids);
        d.shortcut('z', false);

        d.editor.tool = super::map::Tool::Texture;
        d.editor.material = "concrete".into();
        let at = at + Vec3::new(0.7, 0.0, 0.7);
        d.click(1, at);
        let cell = |d: &Driver| {
            let s = d.scene();
            let i = crate::doc::terrain::cell_at(s.file.size, Vec2::new(44.5, 20.5)).unwrap();
            s.file.terrain.materials[usize::from(s.grids.ground[i])].clone()
        };
        assert_eq!(cell(&d), "concrete");
        d.editor.material = "lamp_pole".into();
        d.drag_world(1, at, at + Vec3::X * 6.0);
        assert_eq!(cell(&d), "lamp_pole");
        assert!(d.scene().file.terrain.materials.contains(&"lamp_pole".to_string()));
        d.shortcut('z', false);
        assert_eq!(cell(&d), "concrete", "a stroke is one step");
        d.shortcut('s', false);
        d.wait_check();
        assert!(d.editor.problems.iter().all(|p| !p.error), "{:?}", d.editor.problems);
    }

    /// Milestone M4: a new map with relief and roads compiles.
    #[test]
    fn a_new_map_with_relief_and_roads_compiles() {
        let mut d = Driver::new(&["project.json"]);
        d.editor.dialog = Some(Dialog::New(AssetKind::Scene, "valley".into()));
        d.settle();
        d.press("Create");
        assert_eq!(d.active().title, "valley.scene");
        d.look(Vec3::new(32.0, 4.0, 32.0));
        let paint = |d: &mut Driver, m: &str| {
            d.editor.tool = super::map::Tool::Texture;
            d.editor.material = m.into();
        };
        paint(&mut d, "grass");
        d.editor.paint_radius = 32.0;
        d.click(1, Vec3::new(32.0, 4.0, 32.0));
        let id = d.editor.active.unwrap();
        d.editor.edit_scene(id, |s| {
            let t = Arc::make_mut(&mut s.traffic);
            let units = quart16_formats::traffic::units;
            for (id, z) in [(1, 4.0), (2, 60.0)] {
                let (x, z) = (units(32.0), units(z));
                t.nodes.push(quart16_formats::traffic::Node {
                    id,
                    flags: 0,
                    x,
                    y: 64,
                    z,
                    radius: 0,
                });
            }
            let (width, speed) = (quart16_formats::traffic::LANE_WIDTH, 0);
            let link = quart16_formats::traffic::Link { a: 1, b: 2, ab: 1, ba: 1, width, speed };
            t.links.push(link);
        });
        d.editor.tool = super::map::Tool::Displacement;
        d.editor.brush.force = 2.0;
        d.click(1, Vec3::new(24.0, 4.0, 28.0));
        assert!(mapdoc::ground(&d.scene(), 24.0, 28.0) > 5.0);
        d.shortcut('s', true);
        let mut file =
            quart16_formats::project::ProjectFile::read(&d.dir.join("project.json")).unwrap();
        file.scenes = None;
        quart16_formats::write::save(&d.dir.join("project.json"), &file).unwrap();
        let c = quart16_compiler::compile::compile(&d.dir).unwrap();
        let k = c.game.scenes.iter().position(|s| s.name == "valley").unwrap();
        assert!(!c.game.scenes[k].roads.lanes.is_empty(), "roads");
        assert!(c.game.scenes[k].map.chunks.iter().any(|c| !c.slopes.is_empty()), "relief");
    }

    /// A new map gets roads and pavements in the editor alone, and compiles.
    #[test]
    fn roads_and_pavements_are_drawn_in_the_views() {
        use super::map::Tool as T;
        let mut d = Driver::new(&["project.json"]);
        d.editor.dialog = Some(Dialog::New(AssetKind::Scene, "town".into()));
        d.settle();
        d.press("Create");
        d.look(Vec3::new(32.0, 4.0, 32.0));
        let id = d.editor.active.unwrap();
        for slot in 0..4 {
            let v = d.editor.views.iter_mut().find(|v| v.0 == id).unwrap();
            v.1.ortho_mut(slot).zoom = 8.0;
        }
        d.editor.tool = T::Traffic;
        let at = |x: f32, z: f32| Vec3::new(x, 4.0, z);
        // A chain of three nodes, closed by clicking the first one again.
        for (x, z) in [(8.0, 20.0), (56.0, 20.0), (32.0, 47.0), (8.0, 20.0)] {
            d.click(1, at(x, z));
        }
        let t = d.scene().traffic;
        assert_eq!((t.nodes.len(), t.links.len()), (3, 3));
        assert!(t.nodes.iter().all(|n| n.pos()[1] == 4.0), "on the ground");
        // Escape ends the road; the next click starts another one.
        d.key(Key::Escape);
        d.click(1, at(56.0, 44.0));
        assert_eq!(d.scene().traffic.links.len(), 3);
        d.key(Key::Delete);
        assert_eq!(d.scene().traffic.nodes.len(), 3);
        // A node is dragged, in one step.
        d.editor.traffic.mode = super::traffic::Mode::Edit;
        d.drag_world(1, at(56.0, 20.0), at(54.0, 18.0));
        assert_eq!(d.scene().traffic.nodes[1].pos(), [54.0, 4.0, 18.0]);
        d.shortcut('z', false);
        assert_eq!(d.scene().traffic.nodes[1].pos(), [56.0, 4.0, 20.0]);
        // A road is chosen, and split from its panel.
        d.click(1, at(32.0, 20.0));
        assert_eq!(d.state().traffic.chosen, Some(crate::doc::traffic::Pick::Road(1, 2)));
        d.press("Split");
        assert_eq!(d.scene().traffic.links.len(), 4);
        // The camera view too, on the ground under the mouse.
        d.editor.traffic.mode = super::traffic::Mode::Draw;
        d.key(Key::Escape);
        let n = d.scene().traffic.nodes.len();
        d.click(0, at(37.0, 34.0));
        assert_eq!(d.scene().traffic.nodes.len(), n + 1);
        d.key(Key::Delete);

        d.editor.tool = T::Walk;
        d.editor.traffic.radius = 5.0;
        d.drag_world(1, at(30.0, 30.0), at(35.0, 30.0));
        let painted = |d: &Driver| d.scene().grids.walk.iter().filter(|w| **w == 1).count();
        assert!(painted(&d) > 20);
        d.shortcut('z', false);
        assert_eq!(painted(&d), 0, "a stroke is one step");
        d.shortcut('z', true);
        d.shortcut('s', true);
        let mut file =
            quart16_formats::project::ProjectFile::read(&d.dir.join("project.json")).unwrap();
        file.scenes = None;
        quart16_formats::write::save(&d.dir.join("project.json"), &file).unwrap();
        let c = quart16_compiler::compile::compile(&d.dir).unwrap();
        let town = c.game.scenes.iter().find(|s| s.name == "town").unwrap();
        assert_eq!((town.roads.nodes.len(), town.roads.lanes.len()), (4, 8));
        let walk = |c: &quart16_compiler::ir::IrCell| c.flags & 0x40 != 0;
        assert!(town.map.chunks.iter().flat_map(|c| &c.cells).any(walk));
        // Closed and opened again, it is the same.
        let path = d.dir.join("town.scene.json");
        let again = Content::load(crate::doc::Kind::Scene, &path).unwrap();
        let Content::Scene(again) = again else { panic!() };
        assert_eq!((again.traffic, again.grids), (d.scene().traffic, d.scene().grids));
    }

    /// From a point A to a point B, in any direction, whatever the other views show.
    #[test]
    fn a_block_goes_from_where_it_is_pressed_to_where_it_is_released() {
        use super::map::Tool as T;
        for map in [true, false] {
            let mut d = if map { Driver::map() } else { Driver::modelling() };
            d.editor.tool = T::Block;
            let c = if map { Vec3::new(31.0, 2.0, 30.0) } else { Vec3::new(0.0, 2.0, 0.0) };
            d.look(c);
            let block = |d: &Driver| {
                let id = d.editor.active.unwrap();
                d.editor.objects[&id].block.map(|b| (b.0.as_vec3(), b.1.as_vec3()))
            };
            for slot in [1, 2, 3] {
                // The other views are elsewhere.
                let out = d.settle();
                let other = out.views[slot % 3 + 1].clone();
                let at = other.pos + other.size * 0.5;
                d.drag(MouseButton::Right, at, Vec2::new(70.0, 40.0));
                for (i, j) in [(1.0, 1.0), (-1.0, 1.0), (1.0, -1.0), (-1.0, -1.0)] {
                    let out = d.settle();
                    let (u, v) = out.views[slot].kind.axes();
                    let depth = u.cross(v).abs();
                    let a = out.views[slot].ortho.center.round() - u * i - v * j;
                    let b = a + u * (3.0 * i) + v * (2.0 * j);
                    d.drag_world(slot, a, b);
                    let (lo, hi) = block(&d).expect("a block is drawn");
                    let flat = Vec3::ONE - depth;
                    assert_eq!(lo * flat, a.min(b) * flat, "map {map} view {slot} {a} {b}");
                    assert_eq!(hi * flat, a.max(b) * flat, "map {map} view {slot} {a} {b}");
                    assert!(((hi - lo) * depth).element_sum() > 0.0);
                    d.key(Key::Escape);
                    assert!(block(&d).is_none());
                }
            }
            // Dragged by its inside it moves, in any view; outside, another one is drawn.
            d.look(c);
            d.drag_world(1, c, c + Vec3::new(3.0, 0.0, 3.0));
            let (lo, hi) = block(&d).unwrap();
            let m = (lo + hi) * 0.5;
            d.drag_world(2, m, m + Vec3::new(0.0, 1.0, 1.0));
            let by = Vec3::new(0.0, 1.0, 1.0);
            assert_eq!(block(&d).unwrap(), (lo + by, hi + by));
            d.drag_world(1, c - Vec3::X * 4.0, c - Vec3::X * 2.0 - Vec3::Z * 2.0);
            assert_eq!(block(&d).unwrap().0.x, c.x - 4.0);
        }
    }

    /// Milestone M6: blocks in a map.
    #[test]
    fn blocks_are_drawn_edited_and_built_in_a_map() {
        use super::map::Tool as T;
        let mut d = Driver::map();
        d.editor.grid = 1.0;
        d.look(Vec3::new(31.0, 0.0, 30.0));
        d.editor.material = "concrete".into();
        d.editor.tool = T::Block;
        let y = mapdoc::ground(&d.scene(), 29.0, 28.0);
        d.drag_world(1, Vec3::new(29.0, 0.0, 28.0), Vec3::new(33.0, 0.0, 30.0));
        assert!(d.scene().blocks.is_empty(), "not before it is confirmed");
        d.key(Key::Enter);
        let b = e("block_001");
        assert!(d.state().selection.iter().eq([&b]));
        let size = |d: &mut Driver, k: &DocKey| {
            let id = d.editor.active.unwrap();
            let all = d.editor.shapes(id).unwrap();
            ops::bounds(&all.object, &all.parts(std::slice::from_ref(k))).unwrap()
        };
        let y = f64::from(y);
        let v = glam::DVec3::new;
        assert_eq!(size(&mut d, &b), (v(29.0, y, 28.0), v(33.0, y + 2.0, 30.0)));
        // It is drawn, and picked, like any object.
        d.editor.tool = T::Select;
        d.settle();
        assert!(d.editor.model("test_block_001").is_some());

        // A handle stretches it; the rest moves it on the grid.
        d.drag_world(1, Vec3::new(33.0, 0.0, 29.0), Vec3::new(35.0, 0.0, 29.0));
        assert_eq!(size(&mut d, &b).1.x, 35.0);
        d.drag_world(1, Vec3::new(32.0, 0.0, 29.5), Vec3::new(33.0, 0.0, 29.5));
        assert_eq!(size(&mut d, &b).0.x, 30.0, "its corners are on the grid");
        d.shortcut('z', false);
        d.shortcut('z', false);
        assert_eq!(size(&mut d, &b).1.x, 33.0);

        // Cut in two entities.
        d.editor.tool = T::Clip;
        d.editor.keep = ops::Keep::Both;
        d.drag_world(1, Vec3::new(31.0, 0.0, 32.0), Vec3::new(31.0, 0.0, 26.0));
        d.key(Key::Enter);
        assert_eq!(d.state().selection.len(), 2);
        assert_eq!(d.scene().blocks.len(), 2);

        // A vertex: the collision follows the mesh.
        d.editor.tool = T::Select;
        let b = d.state().selection[0].clone();
        d.state().selection = vec![b.clone()];
        d.editor.tool = T::Vertex;
        d.settle();
        let (lo, hi) = size(&mut d, &b);
        let top = Vec3::new(lo.x as f32, hi.y as f32, hi.z as f32);
        d.drag_world(2, top, top + Vec3::Y);
        assert_eq!(size(&mut d, &b).1.y, hi.y + 1.0);
        let DocKey::Entity(id) = &b else { panic!() };
        let o = crate::doc::shapes::block(&d.scene(), id).unwrap().clone();
        let heights = o.volumes[0].check().unwrap().top;
        assert!(heights.contains(&3.0) && heights.contains(&2.0), "{heights:?}");

        // A face is textured from the camera view, the ground beside it painted.
        d.editor.tool = T::Texture;
        d.editor.material = "road".into();
        d.settle();
        let c = (lo + hi) * 0.5;
        let face = Vec3::new(c.x as f32, (y + 2.5) as f32, c.z as f32);
        d.click(0, face);
        let painted = |d: &Driver| {
            let o = crate::doc::shapes::block(&d.scene(), id).unwrap().clone();
            o.meshes.iter().flat_map(|m| &m.faces).filter(|f| f.material == "road").count()
        };
        assert_eq!(painted(&d), 1);
        assert!(
            d.scene().blocks.iter().any(|b| b.1.meshes[0].faces.iter().any(|f| f.uv.is_some()))
        );

        // From above and from the side as well, and the ground is left alone.
        let ground = d.scene().grids.clone();
        let mid = Vec3::new(c.x as f32, c.y as f32, c.z as f32);
        d.look(mid);
        d.click(1, mid);
        assert_eq!(painted(&d), 2);
        d.click(2, mid);
        assert_eq!(painted(&d), 3);
        d.click(2, mid);
        assert_eq!((painted(&d), &*d.scene().grids), (3, &*ground));
        // The whole block; Alt takes a material; selecting paints nothing.
        d.editor.material = "grass".into();
        d.editor.whole_block = true;
        d.click(1, mid);
        assert_eq!(painted(&d), 0);
        d.editor.whole_block = false;
        d.editor.material = "concrete".into();
        d.ctx.io_mut().add_key_event(Key::ModAlt, true);
        d.click(1, mid);
        d.ctx.io_mut().add_key_event(Key::ModAlt, false);
        assert_eq!(d.editor.material, "grass");
        d.press("Select faces");
        let steps = d.active().history.now.clone();
        d.click(1, mid);
        assert_eq!(d.obj().faces.len(), 1);
        assert!(Arc::ptr_eq(&steps, &d.active().history.now));
        d.press("Paint");
        assert!(d.obj().faces.is_empty());
        // Beside the block the ground is painted; a library object is not painted through.
        d.editor.material = "grass".into();
        d.click(1, mid + Vec3::new(8.0, 0.0, 3.0));
        assert!(d.scene().grids != ground);
        d.shortcut('z', false);
        let ground = d.scene().grids.clone();
        let at = d.pos("building_a_001");
        d.look(at);
        d.click(1, at);
        assert_eq!(d.editor.texture_hint.as_deref(), Some("building_a"));
        assert!(d.scene().grids == ground);
        d.look(mid);

        // Copies have their own object, and are grouped in one.
        d.editor.tool = T::Select;
        d.settle();
        d.shortcut('c', false);
        d.shortcut('v', false);
        assert_eq!(d.scene().blocks.len(), 3);
        let copy = d.state().selection[0].clone();
        d.state().selection = vec![b.clone(), copy];
        d.shortcut('g', false);
        assert_eq!(d.scene().blocks.len(), 2);
        assert!(d.state().selection.iter().eq([&b]));

        // A class that needs a zone makes one of a block.
        let other = d.scene().blocks[1].0.clone();
        let other =
            mapdoc::entities(&d.scene()).find(|x| x.1.object == other).unwrap().1.id.clone();
        let other = if e(&other) == b {
            let first = d.scene().blocks[0].0.clone();
            mapdoc::entities(&d.scene()).find(|x| x.1.object == first).unwrap().1.id.clone()
        } else {
            other
        };
        let before = size(&mut d, &e(&other));
        d.select(&[&other]);
        d.shortcut('\n', false);
        d.form().set("trigger_once", "");
        d.press("OK");
        let s = d.scene();
        let i = mapdoc::entity(&s, &other).unwrap();
        assert!(i.zone.is_some() && i.object.is_empty());
        assert_eq!(s.blocks.len(), 1);
        assert_eq!(size(&mut d, &e(&other)), before);

        d.shortcut('s', false);
        d.wait_check();
        assert!(d.editor.problems.iter().all(|p| !p.error), "{:?}", d.editor.problems);
        let files = std::fs::read_dir(d.dir.join("objects/maps/test")).unwrap().count();
        assert_eq!(files, 1);
        // Undo after saving brings the files back.
        d.shortcut('z', false);
        d.shortcut('s', false);
        assert_eq!(std::fs::read_dir(d.dir.join("objects/maps/test")).unwrap().count(), 2);
        d.select(&[]);
        d.editor.tool = T::Clip;
        d.drag_world(1, Vec3::new(31.0, 0.0, 32.0), Vec3::new(31.0, 0.0, 26.0));
        d.key(Key::Enter);
        assert!(matches!(d.editor.dialog, Some(Dialog::Error(_))), "nothing to cut");
    }

    impl Driver {
        /// The object editor on a new object, without its first block.
        fn modelling() -> Self {
            let mut d = Self::new(&["project.json"]);
            d.editor.dialog = Some(Dialog::New(AssetKind::Object, "made".into()));
            d.settle();
            d.press("Create");
            d.settle();
            let id = d.editor.active.unwrap();
            d.editor.edit_object(id, |o| {
                o.volumes.clear();
                Ok(())
            });
            d.look(Vec3::new(0.0, 1.0, 0.0));
            d
        }

        fn object(&self) -> quart16_formats::object::Object {
            self.editor.object(self.editor.active.unwrap()).unwrap()
        }

        fn obj(&mut self) -> &mut super::object::ObjState {
            let id = self.editor.active.unwrap();
            self.editor.objects.get_mut(&id).unwrap()
        }

        fn tool(&mut self, t: super::map::Tool) {
            self.editor.tool = t;
            self.settle();
        }

        /// Draws a block in the top view and creates it.
        fn block(&mut self, role: &str, a: Vec3, b: Vec3) {
            self.tool(super::map::Tool::Block);
            self.editor.role = role.into();
            self.editor.block_depth[1] = (f64::from(a.y), f64::from(b.y));
            self.drag_world(1, a, b);
            self.key(Key::Enter);
        }

        fn size(&self, part: ops::Part) -> [f64; 3] {
            let (a, b) = ops::bounds(&self.object(), &[part]).unwrap();
            (b - a).to_array()
        }

        fn saved_and_valid(&mut self) {
            self.shortcut('s', false);
            self.wait_check();
            assert!(self.editor.problems.iter().all(|p| !p.error), "{:?}", self.editor.problems);
        }
    }

    const M0: ops::Part = ops::Part::Mesh(0);

    #[test]
    fn blocks_are_drawn_moved_resized_and_turned() {
        let mut d = Driver::modelling();
        d.block("mesh", Vec3::new(-2.0, 0.0, -1.0), Vec3::new(2.0, 3.0, 1.0));
        assert_eq!(d.object().meshes.len(), 1);
        assert_eq!(d.size(M0), [4.0, 3.0, 2.0]);
        assert_eq!(d.obj().selection, [M0]);

        d.tool(super::map::Tool::Select);
        // The middle of the right side makes it wider, in the top view.
        d.drag_world(1, Vec3::new(2.0, 0.0, 0.0), Vec3::new(4.2, 0.0, 0.0));
        assert_eq!(d.size(M0), [6.0, 3.0, 2.0]);
        // A corner in the left view: along Z and Y.
        d.drag_world(2, Vec3::new(0.0, 3.0, 1.0), Vec3::new(0.0, 4.0, 2.0));
        assert_eq!(d.size(M0), [6.0, 4.0, 3.0]);
        // Z goes the other way in the right view.
        d.drag_world(3, Vec3::new(0.0, 2.0, 2.0), Vec3::new(0.0, 2.0, 1.0));
        assert_eq!(d.size(M0), [6.0, 4.0, 2.0]);

        let at = |d: &Driver| ops::bounds(&d.object(), &[M0]).unwrap().0;
        let a = at(&d);
        d.drag_world(1, Vec3::new(0.0, 0.0, 0.4), Vec3::new(1.1, 0.0, 2.3));
        assert_eq!(at(&d) - a, glam::DVec3::new(1.0, 0.0, 2.0));
        d.shortcut('z', false);

        // A second click turns the handles into rotation ones.
        d.click(1, Vec3::new(0.0, 0.0, 0.3));
        d.drag_world(1, Vec3::new(4.0, 0.0, 1.0), Vec3::new(2.0, 0.0, -3.0));
        let s = d.size(M0);
        assert!((s[0] - 2.0).abs() < 1e-3 && (s[2] - 6.0).abs() < 1e-3, "{s:?}");
        d.shortcut('z', false);

        d.shortcut('c', false);
        d.shortcut('v', false);
        assert_eq!(d.object().meshes.len(), 2);
        d.key(Key::Delete);
        assert_eq!(d.object().meshes.len(), 1);
        d.saved_and_valid();
    }

    #[test]
    fn a_line_cuts_meshes_and_collisions() {
        let mut d = Driver::modelling();
        let (a, b) = (Vec3::new(-2.0, 0.0, -2.0), Vec3::new(2.0, 2.0, 2.0));
        d.block("mesh", a, b);
        d.block("collision", a, b);
        assert_eq!(d.object().volumes.len(), 1);
        d.tool(super::map::Tool::Clip);
        d.obj().selection.clear();
        // Seen from the west, a slanted roof: what is on the left of the line stays.
        d.drag_world(2, Vec3::new(0.0, 0.0, 2.0), Vec3::new(0.0, 2.0, -2.0));
        assert!(d.obj().line.is_some());
        d.key(Key::Enter);
        let o = d.object();
        assert!(d.obj().line.is_none() && o.meshes.len() == 1);
        assert!(o.meshes[0].faces.len() == 5, "a wedge: {:?}", o.meshes[0].faces.len());
        let v = o.volumes[0].check().unwrap();
        assert_eq!(v.role, quart16_formats::volume::Role::Collision);
        assert!(v.top.iter().any(|t| *t < 0.1) || v.bottom.iter().any(|t| *t > 1.9));
        d.saved_and_valid();
        d.shortcut('z', false);
        d.editor.keep = Keep::Both;
        d.drag_world(1, Vec3::new(0.0, 0.0, -3.0), Vec3::new(0.0, 0.0, 3.0));
        d.key(Key::Enter);
        let o = d.object();
        assert_eq!((o.meshes.len(), o.volumes.len()), (2, 2));
        d.saved_and_valid();
    }

    #[test]
    fn vertices_shape_meshes_and_custom_collisions() {
        let mut d = Driver::modelling();
        let (a, b) = (Vec3::new(-2.0, 0.0, -2.0), Vec3::new(2.0, 2.0, 2.0));
        d.block("mesh", a, b);
        d.tool(super::map::Tool::Vertex);
        // In the left view the two vertices at the corner go together.
        d.drag_world(2, Vec3::new(0.0, 2.0, 2.0), Vec3::new(0.0, 1.0, 2.0));
        assert_eq!(d.obj().verts.len(), 2);
        let low = |d: &Driver| d.object().meshes[0].vertices.iter().filter(|v| v[1] == 1.0).count();
        assert_eq!((low(&d), d.object().meshes[0].faces.len()), (2, 6));
        d.shortcut('z', false);

        // A custom collision: the same on a volume.
        d.editor.show_meshes = false;
        d.block("collision", a, b);
        d.tool(super::map::Tool::Vertex);
        d.drag_world(2, Vec3::new(0.0, 2.0, 2.0), Vec3::new(0.0, 1.0, 2.0));
        let top = d.object().volumes[0].check().unwrap().top;
        assert_eq!(top.iter().filter(|t| **t == 1.0).count(), 2, "{top:?}");
        // What would not be a prism is refused, with a reason.
        d.obj().verts.clear();
        d.drag_world(1, Vec3::new(2.0, 0.0, 2.0), Vec3::new(-3.0, 0.0, -3.0));
        assert!(matches!(d.editor.dialog, Some(Dialog::Error(_))));
        d.key(Key::Escape);
        assert_eq!(d.object().volumes[0].check().unwrap().top, top);
        d.saved_and_valid();
    }

    #[test]
    fn faces_take_materials_mappings_and_are_extruded() {
        let mut d = Driver::modelling();
        d.editor.material = "grass".into();
        d.block("mesh", Vec3::new(-2.0, 0.0, -2.0), Vec3::new(2.0, 2.0, 2.0));
        d.tool(super::map::Tool::Texture);
        let top = Vec3::new(0.0, 2.0, 0.0);
        d.click(0, top);
        let face = d.obj().faces.clone();
        assert_eq!(face.len(), 1);
        let id = d.editor.active.unwrap();
        d.editor.on_faces(id, |o, l| l.iter().for_each(|&f| ops::set_material(o, f, "road")));
        let o = d.object();
        assert_eq!(ops::material(&o, face[0]).as_deref(), Some("road"));
        let ops::Face::Mesh(_, k) = face[0] else { panic!() };
        assert!(o.meshes[0].faces[k].uv.is_some(), "a textured face is given coordinates");
        // Shift paints, Alt takes.
        d.ctx.io_mut().add_key_event(Key::ModAlt, true);
        d.click(0, top);
        d.ctx.io_mut().add_key_event(Key::ModAlt, false);
        assert_eq!(d.editor.material, "road");
        d.editor.on_faces(id, |o, l| l.iter().for_each(|&f| ops::extrude(o, f, 1.0)));
        assert_eq!(d.size(M0), [4.0, 3.0, 4.0]);
        d.editor.material = "concrete".into();
        d.ctx.io_mut().add_key_event(Key::ModShift, true);
        d.click(0, top + Vec3::Y);
        d.ctx.io_mut().add_key_event(Key::ModShift, false);
        assert_eq!(ops::material(&d.object(), face[0]).as_deref(), Some("concrete"));
        d.saved_and_valid();
    }

    #[test]
    fn collisions_are_made_shown_and_described() {
        let mut d = Driver::new(&["project.json", "objects/streetlamp.object.json"]);
        d.settle();
        let id = d.editor.active.unwrap();
        assert!(d.object().volumes.is_empty());
        d.editor.make_collisions(id, |o, l| Ok(ops::collision_boxes(o, l, false)));
        assert_eq!(d.object().volumes[0].role, "collision");
        d.shortcut('\n', false);
        assert!(matches!(d.editor.popup, Some(Dialog::Part(_))));
        let before = format!("{:?}", d.object());
        d.press("OK");
        assert!(d.editor.dialog.is_none());
        assert_eq!(format!("{:?}", d.object()), before, "OK without a change");
        d.obj().selection.clear();
        d.shortcut('\n', false);
        assert!(matches!(d.editor.popup, Some(Dialog::Object(_))));
        d.press("OK");
        assert_eq!(format!("{:?}", d.object()), before);
        d.saved_and_valid();

        // The map shows it, and it blocks: it is in the model's hidden edges.
        d.editor.open_path(&d.dir.join("scenes/city.scene.json")).unwrap();
        d.settle();
        let m = d.editor.model("streetlamp").unwrap();
        assert!(m.upright && m.hidden.len() == 12);
        let lines = |d: &mut Driver| {
            d.settle().views[1].layers.iter().map(|l| l.edges.len()).sum::<usize>()
        };
        let with = lines(&mut d);
        d.editor.show_collisions = false;
        assert!(lines(&mut d) < with);
    }

    /// Every object of the demo opens, and OK in its properties changes nothing.
    #[test]
    fn the_properties_of_every_object_keep_it() {
        let mut d = Driver::new(&["project.json"]);
        for name in ["player", "car", "door", "building_a", "ramp", "corpse"] {
            d.open(AssetKind::Object, name);
            let before = format!("{:?}", d.object());
            let id = d.editor.active.unwrap();
            d.editor.object_properties(id);
            d.settle();
            d.press("OK");
            assert_eq!(format!("{:?}", d.object()), before, "{name}");
            for p in ops::parts(&d.object()) {
                d.obj().selection = vec![p];
                d.shortcut('\n', false);
                d.press("OK");
                assert_eq!(format!("{:?}", d.object()), before, "{name} {p:?}");
            }
            assert!(!d.active().history.dirty(), "{name}");
        }
    }

    /// Milestone M5: a building and a car are modelled from nothing, with the tools.
    #[test]
    fn a_building_and_a_car_are_modelled_from_nothing() {
        let mut d = Driver::modelling();
        d.editor.material = "building_a_wall".into();
        d.block("mesh", Vec3::new(-4.0, 0.0, -4.0), Vec3::new(4.0, 9.0, 4.0));
        d.editor.material = "building_a_rooftop".into();
        d.block("mesh", Vec3::new(-1.0, 9.0, -1.0), Vec3::new(1.0, 10.0, 1.0));
        let id = d.editor.active.unwrap();
        d.obj().selection.clear();
        d.editor.make_collisions(id, |o, l| Ok(ops::collision_boxes(o, l, true)));
        assert_eq!((d.object().meshes.len(), d.object().volumes.len()), (2, 2));
        d.saved_and_valid();

        let mut d = {
            drop(d);
            Driver::modelling()
        };
        d.editor.grid = 0.5;
        d.editor.material = "car_body".into();
        d.block("mesh", Vec3::new(-1.0, 0.0, -2.0), Vec3::new(1.0, 1.0, 2.0));
        d.block("mesh", Vec3::new(-1.0, 1.0, -1.0), Vec3::new(1.0, 1.5, 1.5));
        // The windscreen is slanted with the vertex tool, then gets its material.
        d.tool(super::map::Tool::Vertex);
        d.drag_world(2, Vec3::new(0.0, 1.5, -1.0), Vec3::new(0.0, 1.5, 0.0));
        let o = d.object();
        let front = o.meshes[1].faces.iter().position(|f| {
            let z = |i: &usize| o.meshes[1].vertices[*i][2];
            f.v.iter().all(|i| z(i) <= 0.0) && f.v.len() == 4
        });
        let id = d.editor.active.unwrap();
        d.editor.edit_object(id, |o| {
            ops::set_material(o, ops::Face::Mesh(1, front.unwrap()), "car_windscreen");
            Ok(())
        });
        d.saved_and_valid();
        let m = crate::geom::mesh::Model::new(&d.object());
        assert!(m.materials.contains(&"car_windscreen".to_string()) && m.tris.len() == 24);
    }

    impl Driver {
        fn story() -> Self {
            let mut d = Self::new(&["project.json", "gamestates/story.gamestate.json"]);
            d.settle();
            d
        }

        fn gs(&self) -> crate::doc::gamestate::Gamestates {
            self.editor.gamestates_of(self.editor.active.unwrap()).unwrap()
        }

        fn gs_at(&mut self, machine: &str, row: crate::doc::gamestate::Row) {
            let id = self.editor.active.unwrap();
            let s = self.editor.gamestates.entry(id).or_default();
            (s.machine, s.row) = (machine.into(), row);
            self.settle();
        }
    }

    #[test]
    fn looking_at_gamestates_changes_nothing() {
        use crate::doc::gamestate::Row;
        // A sub-gamestate opens the document of its main one.
        let mut d = Driver::new(&["project.json", "gamestates/mission_01.gamestate.json"]);
        d.settle();
        assert_eq!(d.active().title, "story.gamestate");
        let id = d.editor.active.unwrap();
        assert_eq!(d.editor.gamestates[&id].machine, "mission_01");
        for (m, g) in d.gs().files {
            let states = g.states.0.iter().map(|s| Row::State(s.0.clone()));
            for row in [Row::General, Row::All].into_iter().chain(states) {
                d.gs_at(&m, row.clone());
                let n = d.gs().rules(&m, &row).map_or(0, |r| r.len());
                for k in 0..n {
                    let at = d.find_button(&format!("rule {k}"));
                    d.drag(MouseButton::Left, at, Vec2::ZERO);
                    d.press("Edit rule");
                    let Some(Dialog::Rule(f)) = &d.editor.popup else { panic!("no rule") };
                    let before = format!("{:?}", f.rule);
                    d.settle();
                    let Some(Dialog::Rule(f)) = &d.editor.popup else { panic!("no rule") };
                    assert_eq!(format!("{:?}", f.rule), before);
                    d.press("OK");
                }
            }
        }
        assert!(!d.active().history.dirty());
    }

    #[test]
    fn a_field_being_typed_in_is_one_step_to_undo() {
        use crate::doc::gamestate::Row;
        let mut d = Driver::story();
        d.gs_at("mission_01", Row::General);
        let at = d.find_button("variable kills");
        d.drag(MouseButton::Left, at, Vec2::ZERO);
        d.text("12");
        assert!(!d.active().history.dirty(), "the field has the focus");
        d.key(Key::Enter);
        let kills = |d: &Driver| d.gs().get("mission_01").unwrap().vars.0[0].1;
        assert_eq!(kills(&d), 12);
        d.shortcut('z', false);
        assert_eq!(kills(&d), 0);
        assert!(!d.active().history.dirty());
        // Saving takes what is being typed.
        d.drag(MouseButton::Left, at, Vec2::ZERO);
        d.text("7");
        d.settle();
        d.shortcut('s', false);
        let file = d.dir.join("gamestates/mission_01.gamestate.json");
        assert!(std::fs::read_to_string(file).unwrap().contains("\"kills\": 7"));
    }

    /// Milestone M7: a story is made from nothing in the editor, and compiles.
    #[test]
    fn a_gamestate_with_a_sub_gamestate_is_made_from_nothing() {
        use crate::doc::gamestate::Row;
        use serde_json::json;
        let mut d = Driver::new(&["project.json"]);
        d.settle();
        d.editor.dialog = Some(Dialog::New(AssetKind::Gamestate, "quest".into()));
        d.settle();
        d.press("Create");
        assert_eq!(d.active().title, "quest.gamestate");
        let id = d.editor.active.unwrap();
        let button = |d: &mut Driver, b: &str, name: &str| {
            d.press(b);
            d.text(name);
            d.key(Key::Enter);
            assert!(d.editor.dialog.is_none(), "{b}");
        };
        button(&mut d, "New state", "fight");
        assert_eq!(d.editor.gamestates[&id].row, Row::State("fight".into()));
        button(&mut d, "+ Sub-gamestate", "duel");
        assert_eq!(d.editor.gamestates[&id].machine, "duel");
        assert!(d.gs().get("duel").is_some());
        button(&mut d, "New result", "won");
        button(&mut d, "New variable", "hits");

        // Rules, through their window.
        let rule = |d: &mut Driver,
                    row: Row,
                    machine: &str,
                    f: &dyn Fn(&mut quart16_formats::logic::Rule)| {
            d.gs_at(machine, row);
            d.press("New rule");
            let Some(Dialog::Rule(r)) = &mut d.editor.popup else { panic!("no rule") };
            f(&mut r.rule);
            d.press("OK");
        };
        rule(&mut d, Row::State("start".into()), "quest", &|r| {
            r.output = Some("test/phone.OnPressed".into());
            r.actions = vec![json!({ "goto": "fight" })];
        });
        rule(&mut d, Row::State("fight".into()), "quest", &|r| {
            (r.output, r.result) = (None, Some("won".into()));
            r.actions = vec![
                json!({ "send": "test/text_done", "input": "Show" }),
                json!({ "goto": "start" }),
            ];
        });
        rule(&mut d, Row::State("start".into()), "duel", &|r| {
            r.output = Some("test/guard_*.OnDeath".into());
            r.actions = vec![json!({ "add": "hits", "value": 1 })];
        });
        rule(&mut d, Row::All, "duel", &|r| {
            (r.output, r.var, r.op, r.value) =
                (None, Some("hits".into()), Some(">=".into()), Some(2));
            r.actions = vec![json!({ "finish": "won" })];
        });
        // A rename is followed everywhere.
        d.gs_at("duel", Row::General);
        d.press("Rename result won");
        (0..3).for_each(|_| d.key(Key::Backspace));
        d.key(Key::End);
        (0..3).for_each(|_| d.key(Key::Backspace));
        d.text("victory");
        d.key(Key::Enter);
        let text = format!("{:?}", d.gs());
        assert!(text.contains("victory") && !text.contains("\"won\""), "{text}");
        d.settle();
        assert!(d.mark("problem 0").is_none());

        // The project starts it in place of the story.
        d.editor.open_path(&d.dir.join("gamestates/story.gamestate.json")).unwrap();
        d.settle();
        d.press("Started with the game");
        assert!(d.editor.settings_file().unwrap().gamestates.is_empty(), "its scene starts it");
        d.press("start test");
        d.editor.select = Some(id);
        d.settle();
        d.gs_at("quest", Row::General);
        d.press("Started with the game");
        d.shortcut('s', true);
        assert!(d.dir.join("duel.gamestate.json").is_file());
        let c = quart16_compiler::compile::compile_with(&d.dir, &crate::doc::tests::small());
        let c = c.unwrap_or_else(|e| panic!("{e:#}"));
        let names: Vec<_> = c.game.logic.machines.iter().map(|m| m.name.clone()).collect();
        assert_eq!(names, ["quest", "duel"]);

        // A sub-gamestate nothing runs stays in the tree, unattached.
        let file = d.active().path.clone();
        d.editor.docs.get_mut(id).unwrap().history.edit(|c| {
            let Content::Gamestate(g) = c else { panic!() };
            g.set_run(&file, "quest", "fight", None).unwrap();
        });
        assert_eq!(d.gs().unattached(), ["duel"]);
        assert!(d.gs().get("duel").is_some());
        d.settle();
        assert!(d.mark("problem 0").is_some(), "its result is not known any more");
    }

    impl Driver {
        fn double_click(&mut self, p: Vec2) {
            self.mouse(p);
            for _ in 0..2 {
                for down in [true, false] {
                    self.ctx.io_mut().add_mouse_button_event(MouseButton::Left, down);
                    self.frame();
                }
            }
            // The next click is another one.
            (0..20).for_each(|_| drop(self.frame()));
        }

        fn front(&mut self, p: Panel) {
            self.editor.front = Some(p);
            self.settle();
        }

        fn named(&mut self, button: &str, name: &str) {
            self.press(button);
            self.text(name);
            self.key(Key::Enter);
            assert!(self.editor.dialog.is_none(), "{button}");
            self.settle();
        }

        /// Types in a field.
        fn fill(&mut self, mark: &str, value: &str) {
            let at = self.find_button(mark);
            self.drag(MouseButton::Left, at, Vec2::ZERO);
            self.ctx.io_mut().add_key_event(Key::ModCtrl, true);
            self.frame();
            self.ctx.io_mut().add_key_event(Key::A, true);
            self.frame();
            self.ctx.io_mut().add_key_event(Key::A, false);
            self.ctx.io_mut().add_key_event(Key::ModCtrl, false);
            self.frame();
            self.text(value);
            self.key(Key::Enter);
        }
    }

    /// Milestone M8: a cutscene is made in the editor, and compiles.
    #[test]
    fn a_cutscene_is_made_from_nothing() {
        use crate::doc::cutscene::{self as cops, Lane};
        let mut d = Driver::map();
        let id = d.editor.active.unwrap();
        assert_eq!(d.scene().cutscenes.len(), 1, "only those of the scene");
        d.front(Panel::Cinematic);
        d.named("New cutscene", "meet");
        let cut =
            |d: &Driver| d.scene().cutscenes.iter().find(|c| c.0 == "meet").unwrap().1.clone();
        assert_eq!((cut(&d).scene.as_str(), cut(&d).duration), ("test", 5.0));
        // Looking at it changes nothing.
        let now = d.active().history.now.clone();
        d.settle();
        assert!(Arc::ptr_eq(&now, &d.active().history.now));

        // Two camera keys: where the free camera is, and one added on the line.
        d.look(Vec3::new(31.0, 1.0, 30.0));
        d.press("Key from the free camera");
        let eye = d.editor.views.iter().find(|v| v.0 == id).unwrap().1.free();
        assert_eq!(cut(&d).camera.len(), 1);
        assert!((Vec3::from(cut(&d).camera[0].pos.map(|v| v as f32)) - eye.pos).length() < 0.02);
        let at = d.find_button("lane 0");
        d.double_click(at);
        assert_eq!(cut(&d).camera.len(), 2);
        assert!((cut(&d).camera[1].t - 2.5).abs() < 0.06, "{}", cut(&d).camera[1].t);
        // Its position is dragged in the top view, the camera's path follows.
        let p = Vec3::from(cut(&d).camera[1].pos.map(|v| v as f32));
        d.look(p);
        let step = Vec3::new(2.0, 0.0, 0.0);
        let steps = d.active().history.now.clone();
        d.drag_world(1, p, p + step);
        let q = Vec3::from(cut(&d).camera[1].pos.map(|v| v as f32));
        assert!((q.x - p.x - 2.0).abs() < 0.6 && (q.y - p.y).abs() < 0.02, "{p} {q}");
        d.shortcut('z', false);
        assert!(Arc::ptr_eq(&steps, &d.active().history.now), "one step to undo");

        // An actor, the player, a subtitle and an event.
        d.ctx.io_mut().add_mouse_pos_event([5.0, 895.0]);
        let empty = |d: &mut Driver| {
            let at = d.find_button("lane 0") - Vec2::new(30.0, 0.0);
            d.drag(MouseButton::Left, at, Vec2::ZERO);
            (0..20).for_each(|_| drop(d.frame()));
        };
        empty(&mut d);
        d.named("+ Actor", "vendor");
        assert_eq!(cut(&d).actors["vendor"].object.as_deref(), Some("pedestrian"));
        assert_eq!(cut(&d).actors["vendor"].keys.len(), 1);
        empty(&mut d);
        d.press("+ Player");
        assert!(cut(&d).actors["player"].object.is_none());
        empty(&mut d);
        d.press("+ Subtitle");
        empty(&mut d);
        d.press("+ Event");
        assert_eq!((cut(&d).subtitles.len(), cut(&d).events.len()), (1, 1));

        // A key is moved on the line, and copied.
        let lanes = cops::lanes(&cut(&d));
        let row = lanes.iter().position(|l| *l == Lane::Actor("player".into())).unwrap();
        let t = cut(&d).actors["player"].keys[0].t;
        let at = d.find_button(&format!("key {row} 0"));
        d.drag(MouseButton::Left, at, Vec2::new(60.0, 0.0));
        let moved = cut(&d).actors["player"].keys[0].t;
        assert!(moved > t + 0.05, "{t} {moved}");
        d.front(Panel::Cinematic);
        let at = d.find_button("ruler");
        d.drag(MouseButton::Left, at, Vec2::new(-80.0, 0.0));
        assert!(d.editor.cines[&id].line.time < moved);
        d.press("Copy to the play head");
        assert_eq!(cut(&d).actors["player"].keys.len(), 2);

        // The camera view looks through the cutscene's camera, and plays.
        d.press("look");
        let out = d.settle();
        let (pos, _) = cops::camera(&cut(&d), d.editor.cines[&id].line.time).unwrap();
        assert!((out.views[0].free.pos - pos.as_vec3()).length() < 1e-3);
        let before = d.editor.cines[&id].line.time;
        d.press("play");
        assert!(d.frame().animating && d.editor.cines[&id].line.time > before);
        d.press("play");
        assert!(d.mark("cut problem").is_none());
        d.shortcut('s', false);
        assert!(d.dir.join("cutscenes/meet.cutscene.json").is_file());
        d.wait_check();
        assert!(d.editor.problems.iter().all(|p| !p.error), "{:?}", d.editor.problems);

        // A rename is followed by the entities that play it; a deletion can be undone.
        d.editor.edit_scene(id, |s| {
            let i =
                serde_json::json!({ "id": "cine", "class": "point_cutscene", "keys": { "cutscene": "meet" } });
            s.file.entities.push(serde_json::from_value(i).unwrap());
        });
        d.editor.cut_named(id, cinematic::CutName::Rename("meet".into()), "greet");
        d.settle();
        let s = d.scene();
        assert_eq!(mapdoc::entity(&s, "cine").unwrap().keys["cutscene"], "greet");
        d.shortcut('s', false);
        assert!(d.dir.join("cutscenes/greet.cutscene.json").is_file());
        assert!(!d.dir.join("cutscenes/meet.cutscene.json").exists());
        d.front(Panel::Cinematic);
        d.press("Delete");
        assert_eq!(d.scene().cutscenes.len(), 1);
        d.shortcut('z', false);
        assert_eq!(d.scene().cutscenes.len(), 2);
        d.editor.cut_named(id, cinematic::CutName::New, "intro");
        assert!(matches!(d.editor.dialog, Some(Dialog::Error(_))), "another scene has it");
    }

    #[test]
    fn an_animation_is_made_and_its_parts_are_turned_in_the_views() {
        let mut d = Driver::new(&["project.json", "objects/player.object.json"]);
        d.settle();
        let id = d.editor.active.unwrap();
        d.front(Panel::Animation);
        let rest = d.settle();
        d.named("New animation", "wave");
        let anim = |d: &Driver| {
            let o = d.editor.object(id).unwrap();
            o.character.unwrap().animations.into_iter().find(|a| a.name == "wave").unwrap()
        };
        assert_eq!(anim(&d).keys.len(), 1);
        let now = d.active().history.now.clone();
        d.settle();
        assert!(Arc::ptr_eq(&now, &d.active().history.now), "showing it changes nothing");
        // A key on the line, then angles typed in it.
        let at = d.find_button("lane 0");
        d.double_click(at);
        assert_eq!(anim(&d).keys.len(), 2);
        d.fill("angles arm_r", "90");
        let t = anim(&d).keys[1].t;
        assert!((t - 0.5).abs() < 0.06);
        assert_eq!(anim(&d).keys[1].angles_of("arm_r"), [90.0, 0.0, 0.0]);
        // Between keys a change makes one.
        let at = d.find_button("ruler");
        d.drag(MouseButton::Left, at, Vec2::new(100.0, 0.0));
        d.fill("angles head", "20");
        assert_eq!(anim(&d).keys.len(), 3);
        assert_eq!(anim(&d).keys[2].angles_of("head")[0], 20.0);
        d.shortcut('z', false);
        assert_eq!(anim(&d).keys.len(), 2, "one step to undo");

        // A leg is dragged around its joint in the left view.
        let at = d.find_button("key 0 0");
        d.drag(MouseButton::Left, at, Vec2::ZERO);
        let out = d.settle();
        let foot = Vec3::new(-0.1, 0.1, 0.0);
        let p = on_screen(&out, 2, foot);
        d.drag(MouseButton::Left, p, Vec2::new(60.0, 0.0));
        let legs: Vec<f64> = ["leg_l", "leg_r"].map(|l| anim(&d).keys[0].angles_of(l)[0]).into();
        let turned = legs.iter().find(|a| **a != 0.0).copied().unwrap_or(0.0);
        assert!(turned.abs() >= 5.0 && turned % 5.0 == 0.0, "{legs:?}");
        assert_eq!(d.editor.anims[&id].part, if legs[0] != 0.0 { "leg_l" } else { "leg_r" });
        // Seen from the west, the foot goes where the mouse takes it: south, backwards.
        assert!(turned < 0.0, "{turned}");
        // Nothing of the object itself moved.
        assert_eq!(rest.views.len(), d.settle().views.len());
        let meshes = |d: &Driver| format!("{:?}", d.editor.object(id).unwrap().meshes);
        let file = d.dir.join("objects/player.object.json");
        let o = quart16_formats::object::Object::read(&file).unwrap();
        assert_eq!(meshes(&d), format!("{:?}", o.meshes));
        d.saved_and_valid();
        d.front(Panel::Animation);
        d.press("Delete");
        assert!(
            d.editor
                .object(id)
                .unwrap()
                .character
                .unwrap()
                .animations
                .iter()
                .all(|a| a.name != "wave")
        );
    }

    fn folder_path(d: &Driver, f: &str) -> PathBuf {
        d.dir.join(f)
    }

    /// Drags what is under a point onto another one, in several movements.
    fn drag_onto(d: &mut Driver, from: Vec2, to: Vec2) {
        d.drag(MouseButton::Left, from, to - from);
    }

    #[test]
    fn folders_are_made_filled_renamed_and_deleted() {
        let mut d = Driver::new(&["project.json", "scenes/test.scene.json"]);
        // Every row of the tree is on screen: what is scrolled away takes no drop.
        d.ctx.io_mut().display_size = [1440.0, 1400.0];
        d.settle();
        let root = d.dir.clone();
        d.editor.dialog = Some(Dialog::NewFolder(root.clone(), String::new()));
        d.settle();
        d.text("world");
        d.key(Key::Enter);
        let file = quart16_formats::tree::FolderFile::read(&root.join("world/folder.json"));
        assert_eq!(file.unwrap().id, "world");
        // A new asset goes to the folder that is shown.
        d.editor.dialog = Some(Dialog::New(AssetKind::Object, "crate".into()));
        d.settle();
        d.press("Create");
        assert!(root.join("world/crate.object.json").is_file());
        assert!(d.mark("crate").is_some() && d.mark("pistol").is_none(), "what the folder holds");

        // A scene moves whole, and its open document follows it.
        d.editor.open_path(&root.join("scenes/test.scene.json")).unwrap();
        d.press("folder scenes");
        let (from, to) = (d.find_button("test"), d.find_button("folder world"));
        drag_onto(&mut d, from, to);
        for f in ["scene.json", "scene.walk.pgm", "scene.traffic.bin", "mission_01.group.json"] {
            assert!(root.join(format!("world/test.{f}")).is_file(), "{f}");
            assert!(!root.join(format!("scenes/test.{f}")).exists(), "{f}");
        }
        let doc = d.editor.docs.list.iter().find(|x| x.title == "test.scene").unwrap();
        assert_eq!(doc.path, folder_path(&d, "world/test.scene.json"));
        assert!(!doc.changed_on_disk());
        let id = doc.id;
        let pos = Vec3::new(30.0, 4.0, 30.0);
        d.editor.edit_scene(id, |s| {
            mapdoc::add_spawn(s, "added".into(), pos);
            s.cutscenes.iter_mut().for_each(|c| c.1.duration += 1.0);
        });
        assert!(d.editor.save_all());
        let text = std::fs::read_to_string(root.join("world/test.scene.json")).unwrap();
        assert!(text.contains("added") && !root.join("scenes/test.scene.json").exists());
        assert!(root.join("cutscenes/talk.cutscene.json").is_file(), "the cutscene stays");

        // A folder goes into another one, then is renamed.
        let (from, to) = (d.find_button("folder cutscenes"), d.find_button("folder world"));
        drag_onto(&mut d, from, to);
        assert!(
            root.join("world/cutscenes/talk.cutscene.json").is_file(),
            "{:?}",
            d.editor.dialog.is_some()
        );
        d.editor.rename_folder(&root.join("world"), "earth");
        d.settle();
        assert!(d.editor.dialog.is_none());
        assert!(root.join("earth/crate.object.json").is_file());
        let f = quart16_formats::tree::FolderFile::read(&root.join("earth/folder.json"));
        assert_eq!(f.unwrap().id, "world", "the id stays");
        let doc = d.editor.docs.get(id).unwrap();
        assert_eq!(doc.path, folder_path(&d, "earth/test.scene.json"));
        d.wait_check();
        assert!(d.editor.problems.iter().all(|p| !p.error), "{:?}", d.editor.problems);
        quart16_compiler::compile::compile_with(&d.dir, &crate::doc::tests::small()).unwrap();

        // What the format needs stays, and a folder that holds something too.
        let delete = |d: &mut Driver, f: &str| {
            let path = d.dir.join(f);
            let ok = d.editor.file_operation(|p| crate::doc::files::delete_folder(p, &path));
            d.editor.dialog = None;
            ok
        };
        assert!(!delete(&mut d, "earth") && !delete(&mut d, "fonts") && !delete(&mut d, "objects"));
        let empty = root.join("earth/empty");
        assert!(d.editor.file_operation(|p| {
            crate::doc::files::create_folder(p, &root.join("earth"), "empty").map(drop)
        }));
        assert!(delete(&mut d, "earth/empty") && !empty.exists());
        // Into itself, or where it makes no sense.
        use crate::doc::files::Item;
        for (item, to) in [
            (Item::Folder(d.dir.join("earth")), "earth/cutscenes"),
            (Item::Asset(Asset { kind: AssetKind::Texture, name: "road".into() }), "fonts"),
            (Item::Folder(d.dir.join("objects")), "earth"),
        ] {
            let to = d.dir.join(to);
            d.editor.move_item(&item, &to);
            assert!(matches!(d.editor.dialog, Some(Dialog::Error(_))), "{item:?}");
            d.editor.dialog = None;
        }
    }

    #[test]
    fn gamestates_and_cutscenes_are_edited_in_any_folder() {
        let mut d = Driver::new(&["project.json"]);
        d.settle();
        let far = d.dir.join("a/b");
        assert!(d.editor.file_operation(|p| {
            let a = crate::doc::files::create_folder(p, &p.dir, "a")?;
            crate::doc::files::create_folder(p, &a, "b").map(drop)
        }));
        use crate::doc::files::Item;
        let item = |kind, name: &str| Item::Asset(Asset { kind, name: name.into() });
        // A sub-gamestate is not listed, but its file moves with the folder it is in.
        d.editor.move_item(&item(AssetKind::Gamestate, "story"), &far);
        d.editor.move_item(&item(AssetKind::Cutscene, "talk"), &far);
        assert!(d.editor.dialog.is_none());
        d.open(AssetKind::Gamestate, "story");
        assert_eq!(d.gs().files.len(), 3, "the missions are found where they are");
        let id = d.editor.active.unwrap();
        d.editor.docs.get_mut(id).unwrap().history.edit(|c| {
            let Content::Gamestate(g) = c else { panic!() };
            g.get_mut("mission_01").unwrap().vars.0[0].1 = 5;
        });
        assert!(d.editor.save_all());
        let text = std::fs::read_to_string(d.dir.join("gamestates/mission_01.gamestate.json"));
        assert!(text.unwrap().contains("\"kills\": 5"));
        assert!(!far.join("mission_01.gamestate.json").exists());
        // Opening a cutscene opens its scene.
        d.open(AssetKind::Cutscene, "talk");
        assert_eq!(d.active().title, "test.scene");
        let id = d.editor.active.unwrap();
        assert_eq!(d.editor.cutscene(id).unwrap().scene, "test");
        d.editor.edit_scene(id, |s| s.cutscenes[0].1.duration += 1.0);
        assert!(d.editor.save_all());
        assert!(!d.dir.join("cutscenes/talk.cutscene.json").exists());
        assert!(far.join("talk.cutscene.json").is_file());
    }

    #[test]
    fn folders_have_a_colour_and_their_ids_are_unique() {
        let mut d = Driver::new(&["project.json"]);
        let path = d.dir.join("objects");
        assert!(d.editor.file_operation(|p| {
            crate::doc::files::set_color(p, &path, Some("#5b8c3a".into()))
        }));
        let file = quart16_formats::tree::FolderFile::read(&path.join("folder.json")).unwrap();
        assert_eq!((file.id.as_str(), file.color.as_deref()), ("objects", Some("#5b8c3a")));
        // A folder copied by another program has the id of the first one.
        std::fs::copy(path.join("folder.json"), d.dir.join("scenes/folder.json")).unwrap();
        d.editor.focus();
        d.editor.check();
        d.wait_check();
        let p = d.editor.problems.iter().find(|p| p.text.contains("have the id")).unwrap();
        assert!(!p.error);
    }

    #[test]
    fn project_settings_are_edited_undone_and_compiled() {
        let mut d = Driver::new(&["project.json"]);
        d.editor.open_settings();
        d.settle();
        assert_eq!(d.active().title, "Project Settings");
        for s in ["Objects", "Texts", "Font", "Budgets", "Classes", "Game"] {
            d.press(s);
        }
        assert!(!d.active().history.dirty(), "looking changes nothing");
        let file = |d: &Driver| d.editor.settings_file().unwrap();
        d.press("Every scene");
        assert_eq!(file(&d).scenes, None);
        d.press("Every scene");
        assert_eq!(
            file(&d).scenes.unwrap(),
            ["bends", "city", "features", "test", "test_room", "title"]
        );
        d.press("box city");
        assert!(file(&d).scenes.unwrap().contains(&"city".into()), "the start scene stays");
        d.press("box bends");
        assert!(!file(&d).scenes.unwrap().contains(&"bends".into()));
        d.shortcut('z', false);
        assert!(file(&d).scenes.unwrap().contains(&"bends".into()));

        // A text being typed is one step, and saving takes it.
        d.press("Texts");
        let at = d.find_button("text hud_health");
        d.drag(MouseButton::Left, at, Vec2::ZERO);
        d.key(Key::End);
        d.text("XY");
        assert_eq!(file(&d).texts.unwrap().get("hud_health").unwrap(), "Vie");
        d.shortcut('s', false);
        let text = std::fs::read_to_string(d.dir.join("project.json")).unwrap();
        assert!(text.contains("VieXY"), "{text}");
        d.key(Key::Enter);
        d.editor.dialog = Some(Dialog::New(AssetKind::Text, "extra".into()));
        d.settle();
        d.press("Create");
        assert!(file(&d).texts.unwrap().get("extra").is_some());
        assert!(d.mark("settings problem").is_none());
        // What the compiler refuses is said at once.
        d.editor.edit_settings(|f| f.objects.0.retain(|o| o.0 != "player"));
        assert!(d.mark("settings problem").is_some());
        d.shortcut('z', false);
        assert!(d.mark("settings problem").is_none());
        assert!(d.editor.save_all());
        quart16_compiler::compile::compile(&d.dir).unwrap();
    }

    #[test]
    fn pools_are_edited_undone_and_compiled() {
        use quart16_formats::profile::ProfileKind;
        let mut d = Driver::new(&["project.json"]);
        d.editor.open_settings();
        d.settle();
        d.press("Objects");
        let cars = |d: &Driver| {
            let f = d.editor.settings_file().unwrap();
            f.objects.get("car").map(|r| r.items().to_vec()).unwrap_or_default()
        };
        assert!(!d.active().history.dirty());
        d.press("car add");
        assert_eq!(cars(&d).len(), 2);
        assert_eq!((cars(&d)[1].profile.as_str(), cars(&d)[1].weight), ("sedan", 1));
        assert!(d.mark("settings problem").is_none());
        assert!(d.editor.save_all());
        quart16_compiler::compile::compile(&d.dir).unwrap();
        d.press("car remove 0");
        d.press("car remove 0");
        assert!(cars(&d).is_empty(), "a pool may be empty");
        assert!(d.mark("settings problem").is_none());
        d.shortcut('z', false);
        assert_eq!(cars(&d).len(), 1);
        // A profile that is gone is said at once.
        d.editor.edit_settings(|f| {
            for r in f.objects.0.iter_mut().filter(|r| r.0 == "car") {
                if let quart16_formats::project::RoleObjects::Pool(l) = &mut r.1 {
                    l[0].profile = "gone".into();
                }
            }
        });
        d.settle();
        assert!(d.mark("settings problem").is_some());
        d.shortcut('z', false);

        // A profile is edited in a tab of its own.
        let kind = AssetKind::Profile(ProfileKind::Vehicle);
        d.press("car edit 0");
        assert_eq!(d.active().title, "sedan.vehicle");
        assert!(!d.active().history.can_undo(), "looking changes nothing");
        d.editor.dialog = Some(Dialog::New(kind, "van".into()));
        d.settle();
        d.press("Create");
        d.settle();
        assert_eq!(d.active().title, "van.vehicle");
        let at = d.find_button("field max_speed");
        d.drag(MouseButton::Left, at, Vec2::ZERO);
        d.key(Key::End);
        d.text("9");
        d.key(Key::Enter);
        d.settle();
        let Content::Profile(p) = &*d.active().history.now else { panic!("a profile") };
        assert!((p.get("max_speed") - 14.0009).abs() < 1e-9, "{}", p.get("max_speed"));
        d.shortcut('z', false);
        assert!(!d.active().history.dirty());
    }

    #[test]
    fn weapons_are_a_pool_with_profiles_in_tabs() {
        let mut d = Driver::new(&["project.json"]);
        d.editor.open_settings();
        d.settle();
        d.press("Objects");
        let weapons = |d: &Driver| {
            let f = d.editor.settings_file().unwrap();
            f.objects.get("weapon").map(|r| r.items().to_vec()).unwrap_or_default()
        };
        assert_eq!(weapons(&d).len(), 2);
        assert!(d.mark("weapon add").is_some(), "the pool shows like the others");
        // The window is too short for its button: the tab it opens.
        let kind = AssetKind::Profile(quart16_formats::profile::ProfileKind::Weapon);
        d.editor.open_asset(&Asset { kind, name: "rifle".into() });
        d.settle();
        assert_eq!(d.active().title, "rifle.weapon");
        let Content::Profile(p) = &*d.active().history.now else { panic!("a profile") };
        assert_eq!((p.text.as_deref(), p.get("period")), (Some("weapon_rifle"), 0.125));
        assert!(d.mark("field text").is_some() && d.mark("field impact").is_some());
        // Nine weapons are too many.
        d.editor.edit_settings(|f| {
            for r in f.objects.0.iter_mut().filter(|r| r.0 == "weapon") {
                if let quart16_formats::project::RoleObjects::Pool(l) = &mut r.1 {
                    let one = l[0].clone();
                    l.clear();
                    for o in
                        ["pistol", "rifle", "car", "player", "corpse", "impact", "ramp", "door"]
                    {
                        l.push(quart16_formats::project::PoolItem {
                            object: o.into(),
                            ..one.clone()
                        });
                    }
                    l.push(quart16_formats::project::PoolItem {
                        object: "streetlamp".into(),
                        ..one
                    });
                }
            }
        });
        d.editor.open_settings();
        d.settle();
        assert!(d.mark("settings problem").is_some());
    }

    fn ui_panel(d: &Driver) -> quart16_formats::ui::Panel {
        d.editor.panel(d.editor.active.unwrap()).unwrap()
    }

    /// A pixel of the calculator's screen, where the tab shows it.
    fn pixel(d: &mut Driver, x: f32, y: f32) -> Vec2 {
        let (at, zoom) = (d.find_button("screen"), d.find_button("pixel").x);
        at + Vec2::new(x + 0.5, y + 0.5) * zoom
    }

    #[test]
    fn widgets_are_drawn_moved_resized_and_undone() {
        let mut d = Driver::new(&["project.json"]);
        d.settle();
        d.open(AssetKind::Panel, "title");
        let zoom = d.find_button("pixel").x;
        let first = ui_panel(&d);
        assert!(!d.active().history.dirty(), "looking changes nothing");

        // Drawn from A to B; the grid is 2 pixels.
        d.press("tool Button");
        let from = pixel(&mut d, 20.0, 160.0);
        d.drag(MouseButton::Left, from, Vec2::new(60.0, 20.0) * zoom);
        let w = ui_panel(&d).widgets.last().unwrap().clone();
        assert_eq!(
            (w.pos, w.size, w.id.as_deref()),
            ([20, 160], Some([60, 20]), Some("button_001"))
        );
        assert_eq!(ui_panel(&d).widgets.len(), first.widgets.len() + 1);

        // Moved, then its right side.
        let at = pixel(&mut d, 40.0, 170.0);
        d.drag(MouseButton::Left, at, Vec2::new(10.0, 6.0) * zoom);
        assert_eq!(ui_panel(&d).widgets.last().unwrap().pos, [30, 166]);
        let side = pixel(&mut d, 90.0, 176.0) - Vec2::splat(zoom * 0.5);
        d.drag(MouseButton::Left, side, Vec2::new(20.0, 0.0) * zoom);
        let w = ui_panel(&d).widgets.last().unwrap().clone();
        assert_eq!((w.pos, w.size), ([30, 166], Some([80, 20])));
        d.key(Key::RightArrow);
        assert_eq!(ui_panel(&d).widgets.last().unwrap().pos, [32, 166]);

        // Each of them is one step.
        for _ in 0..4 {
            d.shortcut('z', false);
        }
        assert!(!d.active().history.dirty());
        assert_eq!(ui_panel(&d).widgets.len(), first.widgets.len());
        d.shortcut('z', true);

        // Copied, pasted, deleted.
        let at = pixel(&mut d, 40.0, 170.0);
        d.drag(MouseButton::Left, at, Vec2::ZERO);
        d.shortcut('c', false);
        d.shortcut('v', false);
        assert_eq!(ui_panel(&d).buttons().last().unwrap().id.as_deref(), Some("button_002"));
        d.key(Key::Delete);
        // The title's own buttons ("play", "continue") and the one drawn.
        assert_eq!(ui_panel(&d).buttons().count(), first.buttons().count() + 1);
        d.shortcut('s', false);
        assert!(!d.active().history.dirty());
        quart16_compiler::compile::compile_with(&d.dir, &crate::doc::tests::small()).unwrap();
    }

    #[test]
    fn a_panel_is_created_as_a_menu_or_an_overlay() {
        use quart16_formats::ui::{Background, PanelType};
        let mut d = Driver::new(&["project.json"]);
        d.settle();
        for (kind, name) in [("Overlay", "score"), ("Menu", "pause")] {
            d.editor.dialog = Some(Dialog::NewPanel(PanelType::Menu, name.into()));
            d.settle();
            d.press(kind);
            d.press("Create");
            assert!(d.editor.dialog.is_none());
            assert_eq!(d.active().title, format!("{name}.ui"));
        }
        assert_eq!(ui_panel(&d).kind, PanelType::Menu);
        // Without a selection the properties are the panel's.
        d.editor.shown_panels = [true; Panel::ALL.len()];
        d.editor.properties();
        d.settle();
        d.press("Opaque");
        assert_eq!(ui_panel(&d).background, Background::Opaque);
        assert!(d.active().history.dirty(), "kept once the mouse is up");
        d.press("shown");
        assert!(ui_panel(&d).shown);
        d.shortcut('z', false);
        assert!(!ui_panel(&d).shown && ui_panel(&d).background == Background::Opaque);
        // An overlay takes no button.
        d.open(AssetKind::Panel, "score");
        d.press("tool Button");
        let at = pixel(&mut d, 20.0, 20.0);
        d.drag(MouseButton::Left, at, Vec2::new(90.0, 60.0));
        assert!(ui_panel(&d).widgets.is_empty());
    }

    #[test]
    fn a_button_is_renamed_where_gamestates_name_it() {
        let mut d = Driver::new(&["project.json"]);
        d.settle();
        d.open(AssetKind::Panel, "title");
        d.editor.properties();
        let at = pixel(&mut d, 160.0, 139.0);
        d.drag(MouseButton::Left, at, Vec2::ZERO);
        d.press("Rename...");
        assert!(matches!(d.editor.dialog, Some(Dialog::Rename(..))));
        d.editor.dialog = None;
        d.settle();
        let asset = Asset { kind: AssetKind::Button, name: "title/play".into() };
        d.editor.dialog = Some(Dialog::Rename(asset, "start".into()));
        d.settle();
        d.press("Rename");
        assert!(d.editor.dialog.is_none());
        let main = std::fs::read_to_string(d.dir.join("gamestates/main.gamestate.json")).unwrap();
        assert!(main.contains("ui/title/start.OnPressed") && !main.contains("play"));
        assert_eq!(ui_panel(&d).buttons().next().unwrap().id.as_deref(), Some("start"));
        // The lists of the gamestates and of the outputs have them.
        let n = properties::Names::of_gamestate(&d.editor, 0);
        assert!(n.far.contains(&("ui/title/start".into(), "ui_button".into())));
        let has = |t: &str, o: &str| n.outputs_of(t).iter().any(|x| x.0 == o);
        assert!(has("ui/title", "OnCancel") && has("ui/title/start", "OnPressed"));
    }

    #[test]
    fn a_text_is_renamed_where_it_is_used() {
        let mut d = Driver::new(&["project.json"]);
        d.settle();
        let asset = |n: &str| Asset { kind: AssetKind::Text, name: n.into() };
        d.editor.dialog = Some(Dialog::Rename(asset("obj_goal"), "goal".into()));
        d.settle();
        d.press("Rename");
        assert!(d.editor.dialog.is_none());
        let text = std::fs::read_to_string(d.dir.join("project.json")).unwrap();
        assert!(text.contains("\"goal\"") && !text.contains("obj_goal"));
        quart16_compiler::compile::compile_with(&d.dir, &crate::doc::tests::small()).unwrap();
        // One the C code names stays.
        d.editor.dialog = Some(Dialog::Rename(asset("debug_fps"), "rate".into()));
        d.settle();
        d.press("Rename");
        assert!(matches!(d.editor.dialog, Some(Dialog::Error(_))));
    }

    #[test]
    fn map_properties_have_the_start_and_the_sun() {
        let mut d = Driver::map();
        let id = d.editor.active.unwrap();
        let s = d.scene();
        d.editor.dialog = Some(Dialog::Map(Box::new(properties::MapForm::new(id, &s))));
        d.settle();
        d.press("OK");
        assert_eq!(format!("{:?}", d.scene().file), format!("{:?}", s.file), "nothing changes");
        d.editor.edit_scene(id, |s| {
            s.file.environment.sun.ambient = 0.9;
            s.file.start.spawn = Some("from_room".into());
        });
        assert!(d.editor.save_all());
        let c = quart16_compiler::compile::compile_with(&d.dir, &crate::doc::tests::small());
        let g = c.unwrap().game;
        assert_eq!(g.start().ambient, 230);
        assert!(g.scenes.iter().find(|s| s.name == "test_room").unwrap().relight);
        assert!(d.editor.look(id).is_some());
    }

    #[test]
    fn a_new_project_compiles() {
        let _d = Driver::new(&["project.json"]);
        let tmp = tempfile::tempdir().unwrap();
        let dir = tmp.path().join("game");
        // A git repository made first is still an empty folder.
        std::fs::create_dir_all(dir.join(".git")).unwrap();
        std::fs::write(dir.join(".gitignore"), "build/\n").unwrap();
        let path = crate::doc::files::new_project(&dir).unwrap();
        let c = quart16_compiler::compile::compile(&dir).unwrap();
        assert_eq!((c.game.start().name.as_str(), c.game.prefabs.len()), ("main", 1));
        assert!(c.warnings.is_empty(), "{:?}", c.warnings);
        let p = Project::open(&path).unwrap();
        assert!(p.folder_problems().is_empty() && p.folders.iter().all(|f| f.file.is_some()));
        assert!(crate::doc::files::new_project(&dir).is_err(), "not empty");
        assert!(crate::doc::files::new_project(&dir.join("inside")).is_err(), "in a project");
    }

    #[test]
    fn every_scene_is_checked_even_out_of_the_game() {
        let mut d = Driver::new(&["project.json"]);
        d.wait_check();
        assert!(d.editor.problems.iter().all(|p| !p.error), "{:?}", d.editor.problems);
        let path = d.dir.join("scenes/test.scene.json");
        let text = std::fs::read_to_string(&path).unwrap();
        std::fs::write(&path, text.replacen("\"ramp\"", "\"gone\"", 1)).unwrap();
        d.editor.check();
        d.wait_check();
        let p = d.editor.problems.iter().find(|p| p.error).unwrap().clone();
        assert_eq!((p.file, p.entity.as_deref()), (Some(path), Some("ramp_001")), "{}", p.text);
    }

    fn double_click(d: &mut Driver, label: &str) {
        let p = d.find_button(label);
        d.ctx.io_mut().add_mouse_pos_event(p.to_array());
        d.frame();
        for _ in 0..2 {
            for down in [true, false] {
                d.ctx.io_mut().add_mouse_button_event(MouseButton::Left, down);
                d.frame();
            }
        }
        d.settle();
        // The next click is not a third one.
        (0..10).for_each(|_| drop(d.frame()));
    }

    #[test]
    fn the_browser_is_walked_like_folders() {
        let mut d = Driver::new(&["project.json"]);
        d.settle();
        assert!(d.mark("card scenes").is_some() && d.mark("car").is_none());
        double_click(&mut d, "card objects");
        assert!(d.mark("car").is_some() && d.mark("card scenes").is_none());
        assert!(d.mark("city").is_none() && d.mark("grass").is_none());
        // Every file is there, those another one runs included.
        d.press("path assets");
        double_click(&mut d, "card gamestates");
        assert!(d.mark("story").is_some() && d.mark("mission_01").is_some());
        double_click(&mut d, "mission_01");
        assert_eq!(d.active().title, "story.gamestate");
        // The materials are files like the others.
        d.press("path assets");
        double_click(&mut d, "card materials");
        assert!(d.mark("grass").is_some() && d.mark("story").is_none());
        d.press("folder assets");
        assert!(d.mark("grass").is_none() && d.mark("card scenes").is_some());

        // What is dropped on a part of the path goes up, to the assets folder here.
        double_click(&mut d, "card objects");
        let (from, to) = (d.find_button("car"), d.find_button("path assets"));
        drag_onto(&mut d, from, to);
        assert!(d.dir.join("car.object.json").is_file());
        assert!(!d.dir.join("objects/car.object.json").exists());
        assert!(d.mark("car").is_none());
        d.press("path assets");
        assert!(d.mark("car").is_some(), "a file of the assets folder itself");
        // New files go where one is; refreshing does not forget it.
        d.editor.refresh().unwrap();
        d.editor.dialog = Some(Dialog::New(AssetKind::Object, "here".into()));
        d.settle();
        d.press("Create");
        assert!(d.dir.join("here.object.json").is_file() && d.mark("here").is_some());
        d.wait_check();
        assert!(d.editor.problems.iter().all(|p| !p.error), "{:?}", d.editor.problems);
    }

    #[test]
    fn a_search_looks_in_every_folder() {
        let mut d = Driver::new(&["project.json"]);
        d.editor.show_folder(Some(d.dir.join("scenes")));
        d.settle();
        d.editor.search_for("car");
        assert!(d.mark("car").is_some() && d.mark("car_body").is_some(), "objects and materials");
        assert!(d.mark("city").is_none() && d.mark("card scenes").is_none());
        d.editor.search_for("");
        assert!(d.mark("city").is_some() && d.mark("car").is_none(), "back where one was");
    }
}
