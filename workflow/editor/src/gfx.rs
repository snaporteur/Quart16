//! The GPU device and the drawing of one frame of the interface, into a window's surface or a
//! texture. Every target is a plain (not sRGB) 8-bit format.

use std::path::Path;

use anyhow::{Context as _, Result};
use imgui::{FontConfig, FontGlyphRanges, FontSource};
use imgui_wgpu::{Renderer, RendererConfig, Texture, TextureConfig};

use crate::doc::content::Image;
use crate::ui::{Editor, Images, Input, Keys, Pick, apply_style};
use crate::view::ViewRenderer;

/// Height of the text, points.
const FONT_SIZE: f32 = 13.0;

pub struct Gfx {
    pub device: wgpu::Device,
    queue: wgpu::Queue,
    imgui: Renderer,
    views: ViewRenderer,
    images: Images,
}

/// What a frame asked for, beyond its drawing.
pub struct Asked {
    pub animating: bool,
    pub quit: bool,
    pub pick: Option<Pick>,
    /// The mouse turns the camera: it must not stop at the edges of the screen.
    pub looking: bool,
}

/// The system's clipboard.
struct Clipboard(arboard::Clipboard);

impl imgui::ClipboardBackend for Clipboard {
    fn get(&mut self) -> Option<String> {
        self.0.get_text().ok()
    }

    fn set(&mut self, value: &str) {
        let _ = self.0.set_text(value);
    }
}

/// The ImGui context, with the font for `scale` pixels per point.
pub fn imgui_context(scale: f32, layout: Option<&str>) -> imgui::Context {
    let mut ctx = imgui::Context::create();
    ctx.set_ini_filename(None);
    ctx.io_mut().config_flags |= imgui::ConfigFlags::DOCKING_ENABLE;
    ctx.io_mut().config_windows_move_from_title_bar_only = true;
    if let Ok(c) = arboard::Clipboard::new() {
        ctx.set_clipboard_backend(Clipboard(c));
    }
    apply_style(&mut ctx);
    set_font(&mut ctx, scale);
    if let Some(l) = layout {
        ctx.load_ini_settings(l);
    }
    ctx
}

/// The icons of Boxicons 2.1.4 (`icons/LICENSE`).
const ICONS: &[u8] = include_bytes!("../icons/boxicons.ttf");
const ICON_SIZE: f32 = 22.0;

fn set_font(ctx: &mut imgui::Context, scale: f32) {
    let config = FontConfig { size_pixels: FONT_SIZE * scale, ..Default::default() };
    ctx.fonts().clear();
    ctx.fonts().add_font(&[FontSource::DefaultFontData { config: Some(config) }]);
    ctx.fonts().add_font(&[FontSource::TtfData {
        data: ICONS,
        size_pixels: ICON_SIZE * scale,
        config: Some(FontConfig {
            glyph_ranges: FontGlyphRanges::from_slice(&[0xe900, 0xefff, 0]),
            ..Default::default()
        }),
    }]);
    ctx.io_mut().font_global_scale = 1.0 / scale;
}

impl Gfx {
    pub fn new(
        adapter: &wgpu::Adapter,
        ctx: &mut imgui::Context,
        format: wgpu::TextureFormat,
    ) -> Result<Self> {
        let desc =
            wgpu::DeviceDescriptor { required_limits: adapter.limits(), ..Default::default() };
        let (device, queue) =
            pollster::block_on(adapter.request_device(&desc)).context("no usable GPU device")?;
        let config = RendererConfig { texture_format: format, ..RendererConfig::new_srgb() };
        let mut imgui = Renderer::new(ctx, &device, &queue, config);
        let views = ViewRenderer::new(&device, &queue, &mut imgui);
        Ok(Self { device, queue, imgui, views, images: Images::new() })
    }

    /// The window moved to a screen of another density.
    pub fn set_scale(&mut self, ctx: &mut imgui::Context, scale: f32) {
        set_font(ctx, scale);
        self.imgui.reload_font_texture(ctx, &self.device, &self.queue);
    }

    /// Builds and draws a frame. `cursor` is called with the interface once it is built.
    pub fn frame(
        &mut self,
        ctx: &mut imgui::Context,
        editor: &mut Editor,
        keys: Keys,
        target: &wgpu::TextureView,
        cursor: impl FnOnce(&imgui::Ui),
    ) -> Result<Asked> {
        let ui = ctx.new_frame();
        let textures = self.views.textures();
        let input = Input { views: &textures, images: &self.images, keys };
        let out = editor.frame(ui, input);
        cursor(ui);
        let mut encoder = self.device.create_command_encoder(&Default::default());
        for r in &out.views {
            self.views.draw(&self.device, &self.queue, &mut encoder, &mut self.imgui, r);
        }
        self.views.end_frame();
        out.uploads.iter().for_each(|i| self.upload(i));
        let data = ctx.render();
        {
            let mut pass = encoder.begin_render_pass(&wgpu::RenderPassDescriptor {
                label: Some("interface"),
                color_attachments: &[Some(wgpu::RenderPassColorAttachment {
                    view: target,
                    depth_slice: None,
                    resolve_target: None,
                    ops: wgpu::Operations {
                        load: wgpu::LoadOp::Clear(wgpu::Color::BLACK),
                        store: wgpu::StoreOp::Store,
                    },
                })],
                depth_stencil_attachment: None,
                timestamp_writes: None,
                occlusion_query_set: None,
                multiview_mask: None,
            });
            self.imgui
                .render(data, &self.queue, &self.device, &mut pass)
                .context("cannot draw the interface")?;
        }
        self.queue.submit([encoder.finish()]);
        Ok(Asked { animating: out.animating, quit: out.quit, pick: out.pick, looking: out.looking })
    }

    /// Makes an image available to the next frames, with sharp texels.
    fn upload(&mut self, image: &Image) {
        let [width, height] = image.size;
        let config = TextureConfig {
            size: wgpu::Extent3d { width, height, depth_or_array_layers: 1 },
            label: Some("image"),
            format: Some(wgpu::TextureFormat::Rgba8Unorm),
            sampler_desc: wgpu::SamplerDescriptor::default(),
            ..Default::default()
        };
        let texture = Texture::new(&self.device, &self.imgui, config);
        texture.write(&self.queue, &image.rgba, width, height);
        self.images.insert(image.key, self.imgui.textures.insert(texture));
    }
}

/// Draws the interface without a window and writes it to a PNG file.
pub fn screenshot(mut editor: Editor, [w, h]: [u32; 2], path: &Path) -> Result<()> {
    let instance =
        wgpu::Instance::new(wgpu::InstanceDescriptor::new_without_display_handle_from_env());
    let adapter = pollster::block_on(instance.request_adapter(&Default::default()))
        .context("no graphics adapter")?;
    let mut ctx = imgui_context(1.0, None);
    ctx.io_mut().display_size = [w as f32, h as f32];
    let format = wgpu::TextureFormat::Rgba8Unorm;
    let mut gfx = Gfx::new(&adapter, &mut ctx, format)?;
    let texture = gfx.device.create_texture(&wgpu::TextureDescriptor {
        label: Some("screenshot"),
        size: wgpu::Extent3d { width: w, height: h, depth_or_array_layers: 1 },
        mip_level_count: 1,
        sample_count: 1,
        dimension: wgpu::TextureDimension::D2,
        format,
        usage: wgpu::TextureUsages::RENDER_ATTACHMENT | wgpu::TextureUsages::COPY_SRC,
        view_formats: &[],
    });
    let view = texture.create_view(&Default::default());
    // ImGui needs a few frames to settle the size of its tabs, and the check takes some time.
    let start = std::time::Instant::now();
    while start.elapsed().as_secs() < 3 {
        std::thread::sleep(std::time::Duration::from_millis(16));
        ctx.io_mut().delta_time = 1.0 / 60.0;
        gfx.frame(&mut ctx, &mut editor, Keys::default(), &view, |_| ())?;
    }
    let stride = (w * 4).next_multiple_of(wgpu::COPY_BYTES_PER_ROW_ALIGNMENT);
    let buffer = gfx.device.create_buffer(&wgpu::BufferDescriptor {
        label: Some("screenshot"),
        size: u64::from(stride * h),
        usage: wgpu::BufferUsages::COPY_DST | wgpu::BufferUsages::MAP_READ,
        mapped_at_creation: false,
    });
    let mut encoder = gfx.device.create_command_encoder(&Default::default());
    encoder.copy_texture_to_buffer(
        texture.as_image_copy(),
        wgpu::TexelCopyBufferInfo {
            buffer: &buffer,
            layout: wgpu::TexelCopyBufferLayout {
                offset: 0,
                bytes_per_row: Some(stride),
                rows_per_image: None,
            },
        },
        texture.size(),
    );
    gfx.queue.submit([encoder.finish()]);
    let (tx, rx) = std::sync::mpsc::channel();
    buffer.slice(..).map_async(wgpu::MapMode::Read, move |r| drop(tx.send(r)));
    gfx.device.poll(wgpu::PollType::wait_indefinitely()).context("the GPU does not answer")?;
    rx.recv()?.context("cannot read the screenshot back")?;
    let data = buffer.slice(..).get_mapped_range();
    let pixels: Vec<u8> =
        data.chunks(stride as usize).flat_map(|row| &row[..w as usize * 4]).copied().collect();
    image::save_buffer(path, &pixels, w, h, image::ColorType::Rgba8)
        .with_context(|| format!("cannot write {}", path.display()))
}
