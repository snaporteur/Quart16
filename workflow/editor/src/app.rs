//! The window and its events. A frame is drawn only after an event, or while something moves.

use std::path::PathBuf;
use std::sync::{Arc, Mutex};
use std::time::Instant;

use anyhow::{Context as _, Result};
use imgui_winit_support::{HiDpiMode, WinitPlatform};
use winit::application::ApplicationHandler;
use winit::dpi::LogicalSize;
use winit::event::{
    DeviceEvent, DeviceId, ElementState, Event, KeyEvent, MouseScrollDelta, WindowEvent,
};
use winit::event_loop::{ActiveEventLoop, ControlFlow, EventLoop, EventLoopProxy};
use winit::keyboard::{Key, KeyCode, NamedKey, PhysicalKey};
use winit::window::{CursorGrabMode, Window, WindowId};

use crate::gfx::{Asked, Gfx, imgui_context};
use crate::ui::{Editor, Keys, Pick};

/// Frames drawn after an event: ImGui shows some changes one or two frames late.
const FRAMES_PER_EVENT: u32 = 3;
/// Points of a trackpad movement that count as one notch of a wheel.
const POINTS_PER_NOTCH: f32 = 40.0;

/// What other threads send to the window.
enum Wake {
    /// Draw a frame.
    Redraw,
    /// A file was chosen in the system's dialog.
    Picked(Pick, PathBuf),
    /// An item was chosen in the system's menu bar.
    #[cfg(target_os = "macos")]
    Menu(muda::MenuId),
}

/// Opens the window and runs until it closes.
pub fn run(mut editor: Editor) -> Result<()> {
    let mut builder = EventLoop::<Wake>::with_user_event();
    // The default menu of macOS would quit on Cmd+Q without asking about the unsaved changes.
    #[cfg(target_os = "macos")]
    winit::platform::macos::EventLoopBuilderExtMacOS::with_default_menu(&mut builder, false);
    let event_loop = builder.build().context("cannot start the window system")?;
    event_loop.set_control_flow(ControlFlow::Wait);
    let proxy = event_loop.create_proxy();
    let wake = Mutex::new(proxy.clone());
    editor.set_wake(Arc::new(move || {
        if let Ok(p) = wake.lock() {
            let _ = p.send_event(Wake::Redraw);
        }
    }));
    #[cfg(target_os = "macos")]
    {
        let menu = Mutex::new(proxy.clone());
        muda::MenuEvent::set_event_handler(Some(move |e: muda::MenuEvent| {
            if let Ok(p) = menu.lock() {
                let _ = p.send_event(Wake::Menu(e.id));
            }
        }));
    }
    let mut app = App {
        editor,
        win: None,
        proxy,
        result: Ok(()),
        #[cfg(target_os = "macos")]
        menu: crate::menu_bar::NativeMenu::default(),
    };
    event_loop.run_app(&mut app)?;
    app.result
}

struct App {
    editor: Editor,
    win: Option<Win>,
    proxy: EventLoopProxy<Wake>,
    result: Result<()>,
    /// The system's menu bar, which shows the editor's menus.
    #[cfg(target_os = "macos")]
    menu: crate::menu_bar::NativeMenu,
}

struct Win {
    window: Arc<Window>,
    surface: wgpu::Surface<'static>,
    config: wgpu::SurfaceConfiguration,
    gfx: Gfx,
    ctx: imgui::Context,
    platform: WinitPlatform,
    keys: Keys,
    shift: bool,
    looking: bool,
    /// Cmd on macOS, Ctrl elsewhere.
    command: bool,
    last_frame: Instant,
    /// Frames still to draw.
    pending: u32,
}

impl Win {
    fn new(event_loop: &ActiveEventLoop, layout: Option<&str>) -> Result<Self> {
        let attributes = Window::default_attributes()
            .with_title("quart16 editor")
            .with_inner_size(LogicalSize::new(1440.0, 900.0))
            .with_min_inner_size(LogicalSize::new(640.0, 400.0));
        let window = Arc::new(event_loop.create_window(attributes).context("no window")?);
        let display = Box::new(event_loop.owned_display_handle());
        let instance = wgpu::Instance::new(
            wgpu::InstanceDescriptor::new_with_display_handle_from_env(display),
        );
        let surface = instance.create_surface(window.clone()).context("no surface")?;
        let adapter = pollster::block_on(instance.request_adapter(&wgpu::RequestAdapterOptions {
            compatible_surface: Some(&surface),
            ..Default::default()
        }))
        .context("no graphics adapter")?;
        let size = window.inner_size();
        let mut config = surface
            .get_default_config(&adapter, size.width.max(1), size.height.max(1))
            .context("the graphics adapter cannot draw in the window")?;
        config.format = surface
            .get_capabilities(&adapter)
            .formats
            .into_iter()
            .find(|f| {
                matches!(f, wgpu::TextureFormat::Bgra8Unorm | wgpu::TextureFormat::Rgba8Unorm)
            })
            .context("the window has no 8-bit format")?;
        let mut ctx = imgui_context(window.scale_factor() as f32, layout);
        let mut platform = WinitPlatform::new(&mut ctx);
        platform.attach_window(ctx.io_mut(), &window, HiDpiMode::Default);
        let gfx = Gfx::new(&adapter, &mut ctx, config.format)?;
        surface.configure(&gfx.device, &config);
        let (keys, last_frame, pending) = (Keys::default(), Instant::now(), FRAMES_PER_EVENT);
        let (shift, command, looking) = (false, false, false);
        Ok(Self {
            window,
            surface,
            config,
            gfx,
            ctx,
            platform,
            keys,
            shift,
            command,
            looking,
            last_frame,
            pending,
        })
    }

    fn key(&mut self, e: &KeyEvent) {
        let down = e.state == ElementState::Pressed;
        // macOS does not tell that a key is released while Cmd is held.
        let held = down && !self.command;
        if let PhysicalKey::Code(code) = e.physical_key {
            match code {
                KeyCode::KeyW => self.keys.forward = held,
                KeyCode::KeyS => self.keys.back = held,
                KeyCode::KeyA => self.keys.left = held,
                KeyCode::KeyD => self.keys.right = held,
                KeyCode::KeyE => self.keys.up = held,
                KeyCode::KeyQ => self.keys.down = held,
                KeyCode::F5 if !e.repeat => self.keys.run_game |= down,
                KeyCode::F9 if !e.repeat => self.keys.run |= down,
                KeyCode::Space if !e.repeat => self.keys.maximize |= down,
                _ => {}
            }
        }
        // Shortcuts by their character, which the layout places.
        if let Key::Character(c) = &e.logical_key
            && down
            && self.command
            && let Some(c) = c.chars().next()
        {
            self.keys.shortcut = Some((c.to_ascii_lowercase(), self.shift));
        }
        if down && self.command && e.logical_key == Key::Named(NamedKey::Enter) {
            self.keys.shortcut = Some(('\n', false));
        }
        // The brackets by their place or by their character: some layouts have them elsewhere.
        let is = |code, c: &str| {
            e.physical_key == PhysicalKey::Code(code) || e.logical_key == Key::Character(c.into())
        };
        self.keys.finer |= down && is(KeyCode::BracketLeft, "[");
        self.keys.coarser |= down && is(KeyCode::BracketRight, "]");
    }

    /// Holds the mouse where it is while it turns the camera, when the system can.
    fn grab(&self, on: bool) {
        let mode = if on { CursorGrabMode::Locked } else { CursorGrabMode::None };
        if self.window.set_cursor_grab(mode).is_ok() {
            self.window.set_cursor_visible(!on);
        }
    }

    /// Draws a frame.
    fn draw(&mut self, editor: &mut Editor) -> Result<Asked> {
        const NOTHING: Asked = Asked { animating: false, quit: false, pick: None, looking: false };
        use wgpu::CurrentSurfaceTexture as T;
        let frame = match self.surface.get_current_texture() {
            T::Success(f) | T::Suboptimal(f) => f,
            T::Timeout | T::Occluded => return Ok(NOTHING),
            T::Outdated | T::Lost => {
                self.surface.configure(&self.gfx.device, &self.config);
                self.pending = FRAMES_PER_EVENT;
                return Ok(NOTHING);
            }
            T::Validation => anyhow::bail!("the window's surface is not valid"),
        };
        let now = Instant::now();
        self.ctx.io_mut().update_delta_time(now - self.last_frame);
        self.last_frame = now;
        self.platform.prepare_frame(self.ctx.io_mut(), &self.window)?;
        let target = frame.texture.create_view(&Default::default());
        let (platform, window) = (&mut self.platform, &self.window);
        let asked = self.gfx.frame(&mut self.ctx, editor, self.keys, &target, |ui| {
            platform.prepare_render(ui, window);
        })?;
        frame.present();
        if self.ctx.io().want_save_ini_settings {
            let mut text = String::new();
            self.ctx.save_ini_settings(&mut text);
            editor.save_layout(&text);
            self.ctx.io_mut().want_save_ini_settings = false;
        }
        self.keys = Keys {
            finer: false,
            coarser: false,
            maximize: false,
            shortcut: None,
            run: false,
            run_game: false,
            menu: None,
            look: [0.0; 2],
            ..self.keys
        };
        if asked.looking != self.looking {
            self.looking = asked.looking;
            self.grab(asked.looking);
        }
        if asked.animating {
            self.pending = self.pending.max(1);
        }
        Ok(asked)
    }
}

impl App {
    /// Brings the system's menu bar in step with the editor.
    #[cfg(target_os = "macos")]
    fn sync_menu(&mut self) {
        self.menu.sync(self.editor.menu_model(), self.editor.menus_blocked());
    }

    fn fail(&mut self, event_loop: &ActiveEventLoop, e: anyhow::Error) {
        self.result = Err(e);
        event_loop.exit();
    }
}

/// The system's menu bar catches Cmd+Z, Cmd+C... before the window sees them: gives them to
/// ImGui, so that a text field being typed in still undoes, copies and pastes. A field takes
/// them; elsewhere ImGui does nothing with them and [`Keys::menu`] does the editor's action.
#[cfg(target_os = "macos")]
fn text_edit_keys(io: &mut imgui::Io, action: crate::ui::MenuAction, command: bool, shift: bool) {
    use crate::ui::MenuAction as A;
    use imgui::Key;
    let (key, with_shift) = match action {
        A::Undo => (Key::Z, false),
        A::Redo => (Key::Z, true),
        A::Cut => (Key::X, false),
        A::Copy => (Key::C, false),
        A::Paste => (Key::V, false),
        _ => return,
    };
    io.add_key_event(Key::ModSuper, true);
    io.add_key_event(Key::ModShift, with_shift);
    io.add_key_event(key, true);
    io.add_key_event(key, false);
    io.add_key_event(Key::ModShift, shift);
    io.add_key_event(Key::ModSuper, command);
}

/// Shows the system's dialog without blocking; the answer comes as an event.
fn pick(pick: Pick, window: &Window, proxy: EventLoopProxy<Wake>) {
    let dialog = rfd::AsyncFileDialog::new().set_parent(window);
    let dialog = match pick {
        Pick::Project => dialog.set_title("Open project").add_filter("Project", &["json"]),
        Pick::ImportTexture => dialog.set_title("Import texture").add_filter("PNG", &["png"]),
        Pick::ImportImage => dialog.set_title("Import image").add_filter("PNG", &["png"]),
        Pick::ImportFont => dialog.set_title("Import font").add_filter("PNG", &["png"]),
        Pick::NewProject => dialog.set_title("Folder of the new project"),
        Pick::ReplaceTexture(_) => dialog.set_title("Replace texture").add_filter("PNG", &["png"]),
    };
    // The dialog is created on this thread, as macOS wants, and waited for on another.
    let wait = move |file: Option<rfd::FileHandle>| {
        if let Some(file) = file {
            let _ = proxy.send_event(Wake::Picked(pick, file.path().to_path_buf()));
        }
    };
    if pick == Pick::NewProject {
        let answer = dialog.set_can_create_directories(true).pick_folder();
        std::thread::spawn(move || wait(pollster::block_on(answer)));
    } else {
        let answer = dialog.pick_file();
        std::thread::spawn(move || wait(pollster::block_on(answer)));
    }
}

impl ApplicationHandler<Wake> for App {
    fn resumed(&mut self, event_loop: &ActiveEventLoop) {
        if self.win.is_none() {
            match Win::new(event_loop, self.editor.layout()) {
                Ok(w) => self.win = Some(w),
                Err(e) => return self.fail(event_loop, e),
            }
            #[cfg(target_os = "macos")]
            {
                self.editor.set_native_menu(true);
                self.sync_menu();
            }
        }
    }

    fn window_event(&mut self, event_loop: &ActiveEventLoop, id: WindowId, event: WindowEvent) {
        let Some(win) = &mut self.win else { return };
        if let WindowEvent::RedrawRequested = event {
            win.pending = win.pending.saturating_sub(1);
            match win.draw(&mut self.editor) {
                Ok(asked) => {
                    if asked.quit {
                        let mut text = String::new();
                        win.ctx.save_ini_settings(&mut text);
                        self.editor.save_layout(&text);
                        event_loop.exit();
                    }
                    if let Some(p) = asked.pick {
                        pick(p, &win.window, self.proxy.clone());
                    }
                    #[cfg(target_os = "macos")]
                    self.sync_menu();
                }
                Err(e) => self.fail(event_loop, e),
            }
            return;
        }
        win.pending = FRAMES_PER_EVENT;
        match &event {
            WindowEvent::CloseRequested => self.editor.request_quit(),
            WindowEvent::Resized(s) if s.width > 0 && s.height > 0 => {
                (win.config.width, win.config.height) = (s.width, s.height);
                win.surface.configure(&win.gfx.device, &win.config);
            }
            WindowEvent::ScaleFactorChanged { scale_factor, .. } => {
                win.gfx.set_scale(&mut win.ctx, *scale_factor as f32);
            }
            WindowEvent::KeyboardInput { event, .. } => win.key(event),
            WindowEvent::ModifiersChanged(m) => {
                let m = m.state();
                win.shift = m.shift_key();
                win.command =
                    if cfg!(target_os = "macos") { m.super_key() } else { m.control_key() };
                win.keys.modifier = m.control_key() || m.alt_key() || m.super_key();
            }
            WindowEvent::Focused(true) => self.editor.focus(),
            // A key released while the window is in the background sends nothing.
            WindowEvent::Focused(false) => win.keys = Keys::default(),
            // The ImGui platform turns any trackpad movement into a whole notch.
            WindowEvent::MouseWheel { delta, .. } => {
                let notches = match delta {
                    MouseScrollDelta::LineDelta(x, y) => [*x, *y],
                    MouseScrollDelta::PixelDelta(p) => {
                        let p = p.to_logical::<f32>(win.window.scale_factor());
                        [p.x / POINTS_PER_NOTCH, p.y / POINTS_PER_NOTCH]
                    }
                };
                win.ctx.io_mut().add_mouse_wheel_event(notches);
                return;
            }
            _ => {}
        }
        let event: Event<()> = Event::WindowEvent { window_id: id, event };
        win.platform.handle_event(win.ctx.io_mut(), &win.window, &event);
    }

    fn user_event(&mut self, _: &ActiveEventLoop, event: Wake) {
        match event {
            Wake::Redraw => {}
            Wake::Picked(pick, path) => self.editor.picked(pick, &path),
            #[cfg(target_os = "macos")]
            Wake::Menu(id) => {
                if let (Some(action), Some(win)) = (self.menu.action(&id), &mut self.win) {
                    if action.is_text_edit() {
                        text_edit_keys(win.ctx.io_mut(), action, win.command, win.shift);
                    }
                    win.keys.menu = Some(action);
                }
            }
        }
        if let Some(win) = &mut self.win {
            win.pending = FRAMES_PER_EVENT;
        }
    }

    fn device_event(&mut self, _: &ActiveEventLoop, _: DeviceId, event: DeviceEvent) {
        if let (Some(win), DeviceEvent::MouseMotion { delta }) = (&mut self.win, event)
            && win.looking
        {
            win.keys.look[0] += delta.0 as f32;
            win.keys.look[1] += delta.1 as f32;
            win.pending = FRAMES_PER_EVENT;
        }
    }

    fn about_to_wait(&mut self, _: &ActiveEventLoop) {
        if let Some(win) = &self.win
            && win.pending > 0
        {
            win.window.request_redraw();
        }
    }
}
