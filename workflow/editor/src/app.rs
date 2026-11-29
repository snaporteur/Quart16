//! The window and its events. A frame is drawn only after an event, or while something moves.

use std::sync::Arc;
use std::time::Instant;

use anyhow::{Context as _, Result};
use imgui_winit_support::{HiDpiMode, WinitPlatform};
use winit::application::ApplicationHandler;
use winit::dpi::LogicalSize;
use winit::event::{ElementState, Event, KeyEvent, MouseScrollDelta, WindowEvent};
use winit::event_loop::{ActiveEventLoop, ControlFlow, EventLoop};
use winit::keyboard::{Key, KeyCode, PhysicalKey};
use winit::window::{Window, WindowId};

use crate::gfx::{Gfx, imgui_context};
use crate::ui::{Editor, Keys};

/// Frames drawn after an event: ImGui shows some changes one or two frames late.
const FRAMES_PER_EVENT: u32 = 3;
/// Points of a trackpad movement that count as one notch of a wheel.
const POINTS_PER_NOTCH: f32 = 40.0;

/// Opens the window and runs until it closes.
pub fn run(editor: Editor) -> Result<()> {
    let event_loop = EventLoop::new().context("cannot start the window system")?;
    event_loop.set_control_flow(ControlFlow::Wait);
    let mut app = App { editor, win: None, result: Ok(()) };
    event_loop.run_app(&mut app)?;
    app.result
}

struct App {
    editor: Editor,
    win: Option<Win>,
    result: Result<()>,
}

struct Win {
    window: Arc<Window>,
    surface: wgpu::Surface<'static>,
    config: wgpu::SurfaceConfiguration,
    gfx: Gfx,
    ctx: imgui::Context,
    platform: WinitPlatform,
    keys: Keys,
    last_frame: Instant,
    /// Frames still to draw.
    pending: u32,
}

impl Win {
    fn new(event_loop: &ActiveEventLoop) -> Result<Self> {
        let attributes = Window::default_attributes()
            .with_title("tinyengine editor")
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
        let mut ctx = imgui_context(window.scale_factor() as f32);
        let mut platform = WinitPlatform::new(&mut ctx);
        platform.attach_window(ctx.io_mut(), &window, HiDpiMode::Default);
        let gfx = Gfx::new(&adapter, &mut ctx, config.format)?;
        surface.configure(&gfx.device, &config);
        let (keys, last_frame, pending) = (Keys::default(), Instant::now(), FRAMES_PER_EVENT);
        Ok(Self { window, surface, config, gfx, ctx, platform, keys, last_frame, pending })
    }

    fn key(&mut self, e: &KeyEvent) {
        let down = e.state == ElementState::Pressed;
        if let PhysicalKey::Code(code) = e.physical_key {
            match code {
                KeyCode::KeyW => self.keys.forward = down,
                KeyCode::KeyS => self.keys.back = down,
                KeyCode::KeyA => self.keys.left = down,
                KeyCode::KeyD => self.keys.right = down,
                KeyCode::KeyE => self.keys.up = down,
                KeyCode::KeyQ => self.keys.down = down,
                KeyCode::Space if !e.repeat => self.keys.maximize |= down,
                _ => {}
            }
        }
        // The brackets by their place or by their character: some layouts have them elsewhere.
        let is = |code, c: &str| {
            e.physical_key == PhysicalKey::Code(code) || e.logical_key == Key::Character(c.into())
        };
        self.keys.finer |= down && is(KeyCode::BracketLeft, "[");
        self.keys.coarser |= down && is(KeyCode::BracketRight, "]");
    }

    /// Draws a frame. Returns whether the editor wants to quit.
    fn draw(&mut self, editor: &mut Editor) -> Result<bool> {
        use wgpu::CurrentSurfaceTexture as T;
        let frame = match self.surface.get_current_texture() {
            T::Success(f) | T::Suboptimal(f) => f,
            T::Timeout | T::Occluded => return Ok(false),
            T::Outdated | T::Lost => {
                self.surface.configure(&self.gfx.device, &self.config);
                self.pending = FRAMES_PER_EVENT;
                return Ok(false);
            }
            T::Validation => anyhow::bail!("the window's surface is not valid"),
        };
        let now = Instant::now();
        self.ctx.io_mut().update_delta_time(now - self.last_frame);
        self.last_frame = now;
        self.platform.prepare_frame(self.ctx.io_mut(), &self.window)?;
        let target = frame.texture.create_view(&Default::default());
        let (platform, window) = (&mut self.platform, &self.window);
        let (animating, quit) =
            self.gfx.frame(&mut self.ctx, editor, self.keys, &target, |ui| {
                platform.prepare_render(ui, window);
            })?;
        frame.present();
        self.keys = Keys { finer: false, coarser: false, maximize: false, ..self.keys };
        if animating {
            self.pending = self.pending.max(1);
        }
        Ok(quit)
    }
}

impl App {
    fn fail(&mut self, event_loop: &ActiveEventLoop, e: anyhow::Error) {
        self.result = Err(e);
        event_loop.exit();
    }
}

impl ApplicationHandler for App {
    fn resumed(&mut self, event_loop: &ActiveEventLoop) {
        if self.win.is_none() {
            match Win::new(event_loop) {
                Ok(w) => self.win = Some(w),
                Err(e) => self.fail(event_loop, e),
            }
        }
    }

    fn window_event(&mut self, event_loop: &ActiveEventLoop, id: WindowId, event: WindowEvent) {
        let Some(win) = &mut self.win else { return };
        if let WindowEvent::RedrawRequested = event {
            win.pending = win.pending.saturating_sub(1);
            match win.draw(&mut self.editor) {
                Ok(true) => event_loop.exit(),
                Ok(false) => {}
                Err(e) => self.fail(event_loop, e),
            }
            return;
        }
        win.pending = FRAMES_PER_EVENT;
        match &event {
            WindowEvent::CloseRequested => event_loop.exit(),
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
                win.keys.modifier = m.control_key() || m.alt_key() || m.super_key();
            }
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

    fn about_to_wait(&mut self, _: &ActiveEventLoop) {
        if let Some(win) = &self.win
            && win.pending > 0
        {
            win.window.request_redraw();
        }
    }
}
