//! The renderer of the views: each one is drawn into a texture that ImGui shows. Colours are
//! sRGB values written as they are (the targets are not sRGB formats).

use std::collections::HashMap;
use std::sync::Arc;
use std::sync::atomic::{AtomicU64, Ordering};

use glam::{Mat4, Vec2, Vec3};
use imgui::TextureId;
use imgui_wgpu::{Renderer, Texture, TextureConfig};
use wgpu::util::DeviceExt;

use crate::doc::content::Image;
use crate::geom::camera::{Free, Kind, Ortho};
use crate::geom::grid::{self, Weight};

const FORMAT: wgpu::TextureFormat = wgpu::TextureFormat::Rgba8Unorm;
const DEPTH: wgpu::TextureFormat = wgpu::TextureFormat::Depth32Float;

/// Views of a document.
pub const SLOTS: usize = 4;

#[repr(C)]
#[derive(Debug, Clone, Copy, bytemuck::Pod, bytemuck::Zeroable)]
pub struct Vertex {
    pub pos: [f32; 3],
    pub color: [f32; 3],
    pub uv: [f32; 2],
}

/// Lines, two vertices each.
pub type Lines = Vec<Vertex>;

pub fn line(out: &mut Lines, a: Vec3, b: Vec3, color: [f32; 3]) {
    out.extend([a, b].map(|p| Vertex { pos: p.to_array(), color, uv: [0.0; 2] }));
}

/// Something to draw that stays the same from a frame to the next.
#[derive(Default)]
pub struct Layer {
    /// Identifies the content: the GPU buffers are kept as long as it is asked for.
    id: u64,
    /// Triangles, by texture; none is plain colour.
    pub faces: Vec<(Option<Image>, Vec<Vertex>)>,
    /// The edges, drawn in the 2D views.
    pub edges: Lines,
    /// Lines of the camera view.
    pub marks: Lines,
}

impl Layer {
    pub fn new() -> Self {
        static NEXT: AtomicU64 = AtomicU64::new(1);
        Self { id: NEXT.fetch_add(1, Ordering::Relaxed), ..Self::default() }
    }

    /// The triangles of a texture.
    pub fn faces(&mut self, image: Option<&Image>) -> &mut Vec<Vertex> {
        let key = |i: Option<&Image>| i.map(|i| i.key);
        let found = self.faces.iter().position(|f| key(f.0.as_ref()) == key(image));
        let i = found.unwrap_or_else(|| {
            self.faces.push((image.cloned(), Vec::new()));
            self.faces.len() - 1
        });
        &mut self.faces[i].1
    }
}

/// A view to draw this frame.
#[derive(Clone)]
pub struct Request {
    /// Its number in its document, and the texture it is drawn into.
    pub slot: usize,
    pub texture: usize,
    /// Where it is on screen, in points.
    #[cfg_attr(not(test), expect(dead_code))]
    pub pos: Vec2,
    pub kind: Kind,
    /// Size in points, and pixels per point.
    pub size: Vec2,
    pub scale: f32,
    pub free: Free,
    pub ortho: Ortho,
    pub grid: f32,
    /// Background of the camera view.
    pub sky: [f32; 3],
    /// Draw the ground grid in the camera view.
    pub floor: bool,
    pub layers: Vec<Arc<Layer>>,
    /// Lines over everything: the selection and the tools.
    pub overlay: Lines,
}

impl Request {
    pub fn matrix(&self) -> Mat4 {
        match self.kind {
            Kind::Camera => self.free.matrix(self.size),
            _ => self.ortho.matrix(self.kind, self.size),
        }
    }
}

/// The grid of a 2D view, weakest lines first so that the strong ones stay on top.
fn grid_2d(out: &mut Lines, r: &Request) {
    let (u, v) = r.kind.axes();
    let a = r.ortho.plane_at(r.kind, r.size, Vec2::new(0.0, r.size.y));
    let b = r.ortho.plane_at(r.kind, r.size, Vec2::new(r.size.x, 0.0));
    let step = grid::visible_step(r.grid, r.ortho.zoom);
    for (weight, color) in
        [(Weight::Minor, [0.13; 3]), (Weight::Major, [0.28; 3]), (Weight::Axis, [0.06, 0.42, 0.42])]
    {
        for (x, _) in grid::lines(step, a.x, b.x).filter(|l| l.1 == weight) {
            line(out, u * x + v * a.y, u * x + v * b.y, color);
        }
        for (y, _) in grid::lines(step, a.y, b.y).filter(|l| l.1 == weight) {
            line(out, u * a.x + v * y, u * b.x + v * y, color);
        }
    }
}

/// The ground of the camera view: cells of 2 m around the origin.
fn grid_3d(out: &mut Lines) {
    const HALF: f32 = 32.0;
    for (p, w) in grid::lines(2.0, -HALF, HALF) {
        let color = if w == Weight::Axis { [0.06, 0.42, 0.42] } else { [0.25; 3] };
        line(out, Vec3::new(p, 0.0, -HALF), Vec3::new(p, 0.0, HALF), color);
        line(out, Vec3::new(-HALF, 0.0, p), Vec3::new(HALF, 0.0, p), color);
    }
}

struct Slot {
    id: TextureId,
    depth: wgpu::TextureView,
    size: [u32; 2],
}

/// A vertex buffer and its number of vertices.
type Buffer = (wgpu::Buffer, u32);

struct GpuLayer {
    /// The texture of each, 0 for none.
    faces: Vec<(u64, Buffer)>,
    edges: Buffer,
    marks: Buffer,
    /// Asked for since the last [`ViewRenderer::end_frame`].
    used: bool,
}

pub struct ViewRenderer {
    lines_2d: wgpu::RenderPipeline,
    lines_3d: wgpu::RenderPipeline,
    /// Lines over everything, in any view.
    lines_top: wgpu::RenderPipeline,
    faces: wgpu::RenderPipeline,
    globals: wgpu::BindGroupLayout,
    image: wgpu::BindGroupLayout,
    sampler: wgpu::Sampler,
    /// By [`Image::key`]; 0 is a white texel.
    images: HashMap<u64, wgpu::BindGroup>,
    layers: HashMap<u64, GpuLayer>,
    slots: Vec<Slot>,
}

fn extent([width, height]: [u32; 2]) -> wgpu::Extent3d {
    wgpu::Extent3d { width, height, depth_or_array_layers: 1 }
}

fn make_color(device: &wgpu::Device, imgui: &Renderer, size: [u32; 2]) -> Texture {
    let config = TextureConfig {
        size: extent(size),
        label: Some("view"),
        format: Some(FORMAT),
        usage: wgpu::TextureUsages::RENDER_ATTACHMENT | wgpu::TextureUsages::TEXTURE_BINDING,
        ..Default::default()
    };
    Texture::new(device, imgui, config)
}

fn make_depth(device: &wgpu::Device, size: [u32; 2]) -> wgpu::TextureView {
    device
        .create_texture(&wgpu::TextureDescriptor {
            label: Some("view depth"),
            size: extent(size),
            mip_level_count: 1,
            sample_count: 1,
            dimension: wgpu::TextureDimension::D2,
            format: DEPTH,
            usage: wgpu::TextureUsages::RENDER_ATTACHMENT,
            view_formats: &[],
        })
        .create_view(&Default::default())
}

fn vertices(device: &wgpu::Device, v: &[Vertex]) -> Buffer {
    let buffer = device.create_buffer_init(&wgpu::util::BufferInitDescriptor {
        label: Some("view"),
        contents: bytemuck::cast_slice(v),
        usage: wgpu::BufferUsages::VERTEX,
    });
    (buffer, v.len() as u32)
}

/// Draws a buffer, unless it is empty.
fn draw(pass: &mut wgpu::RenderPass, pipeline: &wgpu::RenderPipeline, (buffer, n): &Buffer) {
    if *n > 0 {
        pass.set_pipeline(pipeline);
        pass.set_vertex_buffer(0, buffer.slice(..));
        pass.draw(0..*n, 0..1);
    }
}

impl ViewRenderer {
    pub fn new(device: &wgpu::Device, queue: &wgpu::Queue, imgui: &mut Renderer) -> Self {
        let shader = device.create_shader_module(wgpu::include_wgsl!("shader.wgsl"));
        let globals = device.create_bind_group_layout(&wgpu::BindGroupLayoutDescriptor {
            label: Some("view"),
            entries: &[wgpu::BindGroupLayoutEntry {
                binding: 0,
                visibility: wgpu::ShaderStages::VERTEX,
                ty: wgpu::BindingType::Buffer {
                    ty: wgpu::BufferBindingType::Uniform,
                    has_dynamic_offset: false,
                    min_binding_size: None,
                },
                count: None,
            }],
        });
        let image = device.create_bind_group_layout(&wgpu::BindGroupLayoutDescriptor {
            label: Some("view image"),
            entries: &[
                wgpu::BindGroupLayoutEntry {
                    binding: 0,
                    visibility: wgpu::ShaderStages::FRAGMENT,
                    ty: wgpu::BindingType::Texture {
                        sample_type: wgpu::TextureSampleType::Float { filterable: true },
                        view_dimension: wgpu::TextureViewDimension::D2,
                        multisampled: false,
                    },
                    count: None,
                },
                wgpu::BindGroupLayoutEntry {
                    binding: 1,
                    visibility: wgpu::ShaderStages::FRAGMENT,
                    ty: wgpu::BindingType::Sampler(wgpu::SamplerBindingType::Filtering),
                    count: None,
                },
            ],
        });
        let sampler = device.create_sampler(&wgpu::SamplerDescriptor {
            label: Some("view"),
            address_mode_u: wgpu::AddressMode::Repeat,
            address_mode_v: wgpu::AddressMode::Repeat,
            ..Default::default()
        });
        let pipeline_layout = device.create_pipeline_layout(&wgpu::PipelineLayoutDescriptor {
            label: Some("view"),
            bind_group_layouts: &[Some(&globals), Some(&image)],
            immediate_size: 0,
        });
        let pipeline = |solid: bool, depth_test: bool| {
            let topology = match solid {
                true => wgpu::PrimitiveTopology::TriangleList,
                false => wgpu::PrimitiveTopology::LineList,
            };
            device.create_render_pipeline(&wgpu::RenderPipelineDescriptor {
                label: Some("view"),
                layout: Some(&pipeline_layout),
                vertex: wgpu::VertexState {
                    module: &shader,
                    entry_point: Some("vs"),
                    compilation_options: Default::default(),
                    buffers: &[wgpu::VertexBufferLayout {
                        array_stride: size_of::<Vertex>() as u64,
                        step_mode: wgpu::VertexStepMode::Vertex,
                        attributes: &wgpu::vertex_attr_array![
                            0 => Float32x3, 1 => Float32x3, 2 => Float32x2],
                    }],
                },
                primitive: wgpu::PrimitiveState {
                    topology,
                    cull_mode: solid.then_some(wgpu::Face::Back),
                    ..Default::default()
                },
                depth_stencil: Some(wgpu::DepthStencilState {
                    format: DEPTH,
                    depth_write_enabled: Some(depth_test),
                    depth_compare: Some(if depth_test {
                        wgpu::CompareFunction::LessEqual
                    } else {
                        wgpu::CompareFunction::Always
                    }),
                    stencil: Default::default(),
                    // Faces are pushed back a little so that lines show in front of them.
                    bias: wgpu::DepthBiasState {
                        constant: if solid { 2 } else { 0 },
                        slope_scale: if solid { 1.0 } else { 0.0 },
                        clamp: 0.0,
                    },
                }),
                multisample: Default::default(),
                fragment: Some(wgpu::FragmentState {
                    module: &shader,
                    entry_point: Some(if solid { "fs_face" } else { "fs_line" }),
                    compilation_options: Default::default(),
                    targets: &[Some(FORMAT.into())],
                }),
                multiview_mask: None,
                cache: None,
            })
        };
        let mut out = Self {
            lines_2d: pipeline(false, false),
            lines_3d: pipeline(false, true),
            lines_top: pipeline(false, false),
            faces: pipeline(true, true),
            globals,
            image,
            sampler,
            images: HashMap::new(),
            layers: HashMap::new(),
            slots: Vec::new(),
        };
        out.add_slots(device, imgui, SLOTS);
        out.add_image(device, queue, 0, [1, 1], &[255; 4]);
        out
    }

    /// The ImGui textures of the slots; they stay the same when a view is resized.
    pub fn textures(&self) -> Vec<TextureId> {
        self.slots.iter().map(|s| s.id).collect()
    }

    /// Makes sure there are `n` textures.
    fn add_slots(&mut self, device: &wgpu::Device, imgui: &mut Renderer, n: usize) {
        while self.slots.len() < n {
            self.slots.push(Slot {
                id: imgui.textures.insert(make_color(device, imgui, [1, 1])),
                depth: make_depth(device, [1, 1]),
                size: [1, 1],
            });
        }
    }

    fn add_image(
        &mut self,
        device: &wgpu::Device,
        queue: &wgpu::Queue,
        key: u64,
        size: [u32; 2],
        rgba: &[u8],
    ) {
        let texture = device.create_texture_with_data(
            queue,
            &wgpu::TextureDescriptor {
                label: Some("view image"),
                size: extent(size),
                mip_level_count: 1,
                sample_count: 1,
                dimension: wgpu::TextureDimension::D2,
                format: FORMAT,
                usage: wgpu::TextureUsages::TEXTURE_BINDING,
                view_formats: &[],
            },
            wgpu::util::TextureDataOrder::LayerMajor,
            rgba,
        );
        let bind = device.create_bind_group(&wgpu::BindGroupDescriptor {
            label: Some("view image"),
            layout: &self.image,
            entries: &[
                wgpu::BindGroupEntry {
                    binding: 0,
                    resource: wgpu::BindingResource::TextureView(
                        &texture.create_view(&Default::default()),
                    ),
                },
                wgpu::BindGroupEntry {
                    binding: 1,
                    resource: wgpu::BindingResource::Sampler(&self.sampler),
                },
            ],
        });
        self.images.insert(key, bind);
    }

    /// Sends what a layer needs to the GPU, unless it is there.
    fn prepare(&mut self, device: &wgpu::Device, queue: &wgpu::Queue, l: &Layer) {
        for i in l.faces.iter().filter_map(|f| f.0.as_ref()) {
            if !self.images.contains_key(&i.key) {
                self.add_image(device, queue, i.key, i.size, &i.rgba);
            }
        }
        let layer = self.layers.entry(l.id).or_insert_with(|| GpuLayer {
            faces: l
                .faces
                .iter()
                .map(|(i, v)| (i.as_ref().map_or(0, |i| i.key), vertices(device, v)))
                .collect(),
            edges: vertices(device, &l.edges),
            marks: vertices(device, &l.marks),
            used: true,
        });
        layer.used = true;
    }

    /// Frees the layers no view of this frame asked for.
    pub fn end_frame(&mut self) {
        self.layers.retain(|_, l| std::mem::take(&mut l.used));
    }

    pub fn draw(
        &mut self,
        device: &wgpu::Device,
        queue: &wgpu::Queue,
        encoder: &mut wgpu::CommandEncoder,
        imgui: &mut Renderer,
        r: &Request,
    ) {
        let limit = device.limits().max_texture_dimension_2d;
        let size = [r.size.x, r.size.y].map(|s| ((s * r.scale).round() as u32).clamp(1, limit));
        self.add_slots(device, imgui, r.texture + 1);
        let slot = &mut self.slots[r.texture];
        if slot.size != size {
            imgui.textures.replace(slot.id, make_color(device, imgui, size));
            slot.depth = make_depth(device, size);
            slot.size = size;
        }
        for l in &r.layers {
            self.prepare(device, queue, l);
        }
        let is_3d = r.kind == Kind::Camera;
        let mut grid = Lines::new();
        match is_3d {
            true if r.floor => grid_3d(&mut grid),
            true => {}
            false => grid_2d(&mut grid, r),
        }
        let grid = vertices(device, &grid);
        let overlay = vertices(device, &r.overlay);
        let uniform = device.create_buffer_init(&wgpu::util::BufferInitDescriptor {
            label: Some("view"),
            contents: bytemuck::cast_slice(&r.matrix().to_cols_array()),
            usage: wgpu::BufferUsages::UNIFORM,
        });
        let bind = device.create_bind_group(&wgpu::BindGroupDescriptor {
            label: Some("view"),
            layout: &self.globals,
            entries: &[wgpu::BindGroupEntry { binding: 0, resource: uniform.as_entire_binding() }],
        });
        let slot = &self.slots[r.texture];
        let Some(target) = imgui.textures.get(slot.id) else { return };
        let [red, green, blue] = if is_3d { r.sky.map(f64::from) } else { [0.0; 3] };
        let mut pass = encoder.begin_render_pass(&wgpu::RenderPassDescriptor {
            label: Some("view"),
            color_attachments: &[Some(wgpu::RenderPassColorAttachment {
                view: target.view(),
                depth_slice: None,
                resolve_target: None,
                ops: wgpu::Operations {
                    load: wgpu::LoadOp::Clear(wgpu::Color { r: red, g: green, b: blue, a: 1.0 }),
                    store: wgpu::StoreOp::Store,
                },
            })],
            depth_stencil_attachment: Some(wgpu::RenderPassDepthStencilAttachment {
                view: &slot.depth,
                depth_ops: Some(wgpu::Operations {
                    load: wgpu::LoadOp::Clear(1.0),
                    store: wgpu::StoreOp::Discard,
                }),
                stencil_ops: None,
            }),
            timestamp_writes: None,
            occlusion_query_set: None,
            multiview_mask: None,
        });
        pass.set_bind_group(0, &bind, &[]);
        pass.set_bind_group(1, &self.images[&0], &[]);
        let layers: Vec<&GpuLayer> =
            r.layers.iter().filter_map(|l| self.layers.get(&l.id)).collect();
        if is_3d {
            for (key, buffer) in layers.iter().flat_map(|l| &l.faces) {
                pass.set_bind_group(1, &self.images[key], &[]);
                draw(&mut pass, &self.faces, buffer);
            }
            pass.set_bind_group(1, &self.images[&0], &[]);
            draw(&mut pass, &self.lines_3d, &grid);
            layers.iter().for_each(|l| draw(&mut pass, &self.lines_3d, &l.marks));
        } else {
            draw(&mut pass, &self.lines_2d, &grid);
            layers.iter().for_each(|l| draw(&mut pass, &self.lines_2d, &l.edges));
        }
        draw(&mut pass, &self.lines_top, &overlay);
    }
}
