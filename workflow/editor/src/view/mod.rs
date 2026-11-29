//! The renderer of the views: each one is drawn into a texture that ImGui shows. Colours are
//! sRGB values written as they are (the targets are not sRGB formats).

use glam::{Mat4, Vec2, Vec3};
use imgui::TextureId;
use imgui_wgpu::{Renderer, Texture, TextureConfig};
use wgpu::util::DeviceExt;

use crate::geom::camera::{Free, Kind, Ortho};
use crate::geom::grid::{self, Weight};

const FORMAT: wgpu::TextureFormat = wgpu::TextureFormat::Rgba8Unorm;
const DEPTH: wgpu::TextureFormat = wgpu::TextureFormat::Depth32Float;

/// Views on screen at once.
pub const SLOTS: usize = 4;

/// A view to draw this frame.
#[derive(Debug, Clone, Copy)]
pub struct Request {
    /// Which texture it is drawn into.
    pub slot: usize,
    pub kind: Kind,
    /// Size in points, and pixels per point.
    pub size: Vec2,
    pub scale: f32,
    pub free: Free,
    pub ortho: Ortho,
    pub grid: f32,
}

#[repr(C)]
#[derive(Clone, Copy, bytemuck::Pod, bytemuck::Zeroable)]
struct Vertex {
    pos: [f32; 3],
    color: [f32; 3],
}

#[derive(Default)]
struct Geometry {
    lines: Vec<Vertex>,
    tris: Vec<Vertex>,
}

impl Geometry {
    fn line(&mut self, a: Vec3, b: Vec3, color: [f32; 3]) {
        self.lines.extend([a, b].map(|p| Vertex { pos: p.to_array(), color }));
    }

    /// The grid of a 2D view, weakest lines first so that the strong ones stay on top.
    fn grid_2d(&mut self, r: &Request) {
        let (u, v) = r.kind.axes();
        let a = r.ortho.plane_at(r.kind, r.size, Vec2::new(0.0, r.size.y));
        let b = r.ortho.plane_at(r.kind, r.size, Vec2::new(r.size.x, 0.0));
        let step = grid::visible_step(r.grid, r.ortho.zoom);
        for (weight, color) in [
            (Weight::Minor, [0.13; 3]),
            (Weight::Major, [0.28; 3]),
            (Weight::Axis, [0.06, 0.42, 0.42]),
        ] {
            for (x, _) in grid::lines(step, a.x, b.x).filter(|l| l.1 == weight) {
                self.line(u * x + v * a.y, u * x + v * b.y, color);
            }
            for (y, _) in grid::lines(step, a.y, b.y).filter(|l| l.1 == weight) {
                self.line(u * a.x + v * y, u * b.x + v * y, color);
            }
        }
    }

    /// The ground of the camera view: cells of 2 m around the origin.
    fn grid_3d(&mut self) {
        const HALF: f32 = 32.0;
        for (p, w) in grid::lines(2.0, -HALF, HALF) {
            let color = if w == Weight::Axis { [0.06, 0.42, 0.42] } else { [0.25; 3] };
            self.line(Vec3::new(p, 0.0, -HALF), Vec3::new(p, 0.0, HALF), color);
            self.line(Vec3::new(-HALF, 0.0, p), Vec3::new(HALF, 0.0, p), color);
        }
    }

    /// The prototype's content: a box of 4 x 3 x 6 m, filled in the camera view.
    fn sample_box(&mut self, filled: bool) {
        let (lo, hi) = (Vec3::new(-2.0, 0.0, -3.0), Vec3::new(2.0, 3.0, 3.0));
        let corner = |i: usize| {
            Vec3::new(
                if i & 1 == 0 { lo.x } else { hi.x },
                if i & 2 == 0 { lo.y } else { hi.y },
                if i & 4 == 0 { lo.z } else { hi.z },
            )
        };
        for i in 0..8usize {
            for bit in [1, 2, 4] {
                if i & bit == 0 {
                    self.line(corner(i), corner(i | bit), [0.91; 3]);
                }
            }
        }
        if !filled {
            return;
        }
        for (face, color) in [
            ([0, 4, 6, 2], [0.45, 0.40, 0.31]),
            ([1, 3, 7, 5], [0.65, 0.58, 0.45]),
            ([2, 6, 7, 3], [0.78, 0.70, 0.56]),
            ([0, 1, 5, 4], [0.30, 0.27, 0.21]),
            ([4, 5, 7, 6], [0.71, 0.63, 0.50]),
            ([0, 2, 3, 1], [0.54, 0.48, 0.38]),
        ] {
            for k in [0, 1, 2, 0, 2, 3] {
                self.tris.push(Vertex { pos: corner(face[k]).to_array(), color });
            }
        }
    }
}

struct Slot {
    id: TextureId,
    depth: wgpu::TextureView,
    size: [u32; 2],
}

pub struct ViewRenderer {
    lines_2d: wgpu::RenderPipeline,
    lines_3d: wgpu::RenderPipeline,
    tris_3d: wgpu::RenderPipeline,
    layout: wgpu::BindGroupLayout,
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

impl ViewRenderer {
    pub fn new(device: &wgpu::Device, imgui: &mut Renderer) -> Self {
        let shader = device.create_shader_module(wgpu::include_wgsl!("shader.wgsl"));
        let layout = device.create_bind_group_layout(&wgpu::BindGroupLayoutDescriptor {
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
        let pipeline_layout = device.create_pipeline_layout(&wgpu::PipelineLayoutDescriptor {
            label: Some("view"),
            bind_group_layouts: &[Some(&layout)],
            immediate_size: 0,
        });
        let pipeline = |topology, depth_test: bool| {
            // Faces are pushed back a little so that their edges show in front of them.
            let solid = topology == wgpu::PrimitiveTopology::TriangleList;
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
                        attributes: &wgpu::vertex_attr_array![0 => Float32x3, 1 => Float32x3],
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
                    bias: wgpu::DepthBiasState {
                        constant: if solid { 2 } else { 0 },
                        slope_scale: if solid { 1.0 } else { 0.0 },
                        clamp: 0.0,
                    },
                }),
                multisample: Default::default(),
                fragment: Some(wgpu::FragmentState {
                    module: &shader,
                    entry_point: Some("fs"),
                    compilation_options: Default::default(),
                    targets: &[Some(FORMAT.into())],
                }),
                multiview_mask: None,
                cache: None,
            })
        };
        let slots = (0..SLOTS)
            .map(|_| Slot {
                id: imgui.textures.insert(make_color(device, imgui, [1, 1])),
                depth: make_depth(device, [1, 1]),
                size: [1, 1],
            })
            .collect();
        Self {
            lines_2d: pipeline(wgpu::PrimitiveTopology::LineList, false),
            lines_3d: pipeline(wgpu::PrimitiveTopology::LineList, true),
            tris_3d: pipeline(wgpu::PrimitiveTopology::TriangleList, true),
            layout,
            slots,
        }
    }

    /// The ImGui textures of the slots; they stay the same when a view is resized.
    pub fn textures(&self) -> [TextureId; SLOTS] {
        std::array::from_fn(|i| self.slots[i].id)
    }

    pub fn draw(
        &mut self,
        device: &wgpu::Device,
        encoder: &mut wgpu::CommandEncoder,
        imgui: &mut Renderer,
        r: &Request,
    ) {
        let limit = device.limits().max_texture_dimension_2d;
        let size = [r.size.x, r.size.y].map(|s| ((s * r.scale).round() as u32).clamp(1, limit));
        let slot = &mut self.slots[r.slot];
        if slot.size != size {
            imgui.textures.replace(slot.id, make_color(device, imgui, size));
            slot.depth = make_depth(device, size);
            slot.size = size;
        }
        let is_3d = r.kind == Kind::Camera;
        let mut geo = Geometry::default();
        let matrix: Mat4 = if is_3d {
            geo.grid_3d();
            r.free.matrix(r.size)
        } else {
            geo.grid_2d(r);
            r.ortho.matrix(r.kind, r.size)
        };
        geo.sample_box(is_3d);

        let buffer = |contents: &[u8], usage| {
            device.create_buffer_init(&wgpu::util::BufferInitDescriptor {
                label: Some("view"),
                contents,
                usage,
            })
        };
        let uniform =
            buffer(bytemuck::cast_slice(&matrix.to_cols_array()), wgpu::BufferUsages::UNIFORM);
        let lines = buffer(bytemuck::cast_slice(&geo.lines), wgpu::BufferUsages::VERTEX);
        let tris = buffer(bytemuck::cast_slice(&geo.tris), wgpu::BufferUsages::VERTEX);
        let bind = device.create_bind_group(&wgpu::BindGroupDescriptor {
            label: Some("view"),
            layout: &self.layout,
            entries: &[wgpu::BindGroupEntry { binding: 0, resource: uniform.as_entire_binding() }],
        });
        let Some(target) = imgui.textures.get(slot.id) else { return };
        let mut pass = encoder.begin_render_pass(&wgpu::RenderPassDescriptor {
            label: Some("view"),
            color_attachments: &[Some(wgpu::RenderPassColorAttachment {
                view: target.view(),
                depth_slice: None,
                resolve_target: None,
                ops: wgpu::Operations {
                    load: wgpu::LoadOp::Clear(wgpu::Color::BLACK),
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
        if !geo.tris.is_empty() {
            pass.set_pipeline(&self.tris_3d);
            pass.set_vertex_buffer(0, tris.slice(..));
            pass.draw(0..geo.tris.len() as u32, 0..1);
        }
        pass.set_pipeline(if is_3d { &self.lines_3d } else { &self.lines_2d });
        pass.set_vertex_buffer(0, lines.slice(..));
        pass.draw(0..geo.lines.len() as u32, 0..1);
    }
}
