struct Globals { matrix: mat4x4<f32> };
@group(0) @binding(0) var<uniform> globals: Globals;
@group(1) @binding(0) var image: texture_2d<f32>;
@group(1) @binding(1) var texels: sampler;

struct Out {
    @builtin(position) pos: vec4<f32>,
    @location(0) color: vec3<f32>,
    @location(1) uv: vec2<f32>,
};

@vertex
fn vs(@location(0) pos: vec3<f32>, @location(1) color: vec3<f32>, @location(2) uv: vec2<f32>) -> Out {
    return Out(globals.matrix * vec4<f32>(pos, 1.0), color, uv);
}

@fragment
fn fs_line(in: Out) -> @location(0) vec4<f32> {
    return vec4<f32>(in.color, 1.0);
}

@fragment
fn fs_face(in: Out) -> @location(0) vec4<f32> {
    let t = textureSample(image, texels, in.uv);
    // Half transparent is the limit of the engine's colour key.
    if t.a < 0.5 { discard; }
    return vec4<f32>(t.rgb * in.color, 1.0);
}
