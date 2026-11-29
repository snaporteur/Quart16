struct Globals { matrix: mat4x4<f32> };
@group(0) @binding(0) var<uniform> globals: Globals;

struct Out { @builtin(position) pos: vec4<f32>, @location(0) color: vec3<f32> };

@vertex
fn vs(@location(0) pos: vec3<f32>, @location(1) color: vec3<f32>) -> Out {
    return Out(globals.matrix * vec4<f32>(pos, 1.0), color);
}

@fragment
fn fs(in: Out) -> @location(0) vec4<f32> {
    return vec4<f32>(in.color, 1.0);
}
