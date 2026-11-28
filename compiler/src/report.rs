//! Budget report and budget checks.

use std::fmt::Write as _;

use anyhow::{Result, bail};

use crate::emit_c;
use crate::ir::{FOG_LEVELS, IrGame, LIGHT_LEVELS};

#[derive(Debug, Clone, Copy)]
pub struct Limits {
    pub flash_bytes: usize,
    pub max_tris_per_object: u32,
    pub max_verts_per_object: u32,
}

fn kib(b: usize) -> String {
    format!("{:.1} KiB", b as f64 / 1024.0)
}

pub fn report(g: &IrGame, limits: &Limits) -> String {
    let s = emit_c::sizes(g);
    let total = s.total();
    let ninst: usize = g.map.chunks.iter().map(|c| c.instances.len()).sum();
    let ntris: usize = g.meshes.iter().map(|m| m.faces.len()).sum();
    let nverts: usize = g.meshes.iter().map(|m| m.verts.len()).sum();
    let texels: usize = g.textures.iter().map(|t| t.texels.len()).sum();
    let mut o = String::new();
    let _ = writeln!(o, "Budget report (32-bit target, struct padding included)");
    let _ = writeln!(o, "  {:<10} {:>9}  {:>10}  detail", "section", "bytes", "");
    let mut row = |name: &str, b: usize, detail: String| {
        let _ = writeln!(o, "  {name:<10} {b:>9}  {:>10}  {detail}", kib(b));
    };
    row("meshes", s.meshes, format!("{} meshes, {ntris} tris, {nverts} verts", g.meshes.len()));
    row("textures", s.textures, format!("{} textures, {texels} texels", g.textures.len()));
    row(
        "palettes",
        s.palettes,
        format!(
            "1 palette, 256 colours ({} used) + shade LUT {FOG_LEVELS}x{LIGHT_LEVELS} rows \
             ({} unique) x {}",
            g.palette_used,
            g.shade_lut.shade.len() / g.shade_lut.ncolors,
            g.shade_lut.ncolors
        ),
    );
    row(
        "chunks",
        s.chunks,
        format!(
            "{}x{} chunks, {} cells, {ninst} instances",
            g.map.cw,
            g.map.ch,
            g.map.chunks.len() * 256
        ),
    );
    row("pvs", s.pvs, format!("{} visibility masks (64 B per chunk)", s.pvs / 2));
    row(
        "roads",
        s.roads,
        format!(
            "{} nodes ({} dead ends), {} lanes, {} component(s)",
            g.roads.nodes.len(),
            g.roads.dead_ends(),
            g.roads.lanes.len(),
            g.roads.components.len()
        ),
    );
    row(
        "volumes",
        s.volumes,
        format!(
            "{} volumes, {} chunk refs, {} props, {} zone tags",
            g.map.volumes.len(),
            g.map.chunks.iter().map(|c| c.vols.len()).sum::<usize>(),
            g.map.props.len(),
            g.map.tags.len()
        ),
    );
    row(
        "tables",
        s.tables,
        format!("{} materials, {} objects, game data", g.materials.len(), g.prefabs.len()),
    );
    let _ = writeln!(
        o,
        "  {:<10} {total:>9}  {:>10}  budget {} ({:.1}%)",
        "total",
        kib(total),
        kib(limits.flash_bytes),
        total as f64 * 100.0 / limits.flash_bytes as f64
    );
    let _ = writeln!(o);
    let _ = writeln!(
        o,
        "  {:<14} {:>5} {:>6} {:>7} {:>9} {:>9}  lod full/far/impostor",
        "object", "tris", "verts", "bytes", "far tris", "radius"
    );
    for p in &g.prefabs {
        let m = &g.meshes[usize::from(p.mesh_full)];
        let box_mesh = p.mesh_box.map(|b| &g.meshes[usize::from(b)]);
        let bytes = emit_c::mesh_bytes(m) + box_mesh.map_or(0, emit_c::mesh_bytes);
        let box_tris = box_mesh.map_or("-".to_string(), |b| b.faces.len().to_string());
        let d = p.lod_dist.map(|v| f64::from(v) / 65536.0);
        let _ = writeln!(
            o,
            "  {:<14} {:>5} {:>6} {:>7} {:>9} {:>7.2} m  {:.0}/{:.0}/{:.0} m",
            p.name,
            m.faces.len(),
            m.verts.len(),
            bytes,
            box_tris,
            f64::from(m.radius) / 65536.0,
            d[0],
            d[1],
            d[2],
        );
    }
    let _ = writeln!(
        o,
        "  limits: {} tris and {} verts per object",
        limits.max_tris_per_object, limits.max_verts_per_object
    );
    o
}

/// One line per PVS eye level: how many neighbour chunks the masks cull.
pub fn pvs_line(s: &crate::pvs::PvsStats) -> String {
    let mut lines = Vec::new();
    for (l, h) in crate::ir::PVS_EYE_HEIGHTS_M.iter().enumerate() {
        let (c, v) = (s.candidates[l], s.visible[l]);
        let culled = if c == 0 { 0.0 } else { 100.0 * (c - v) as f64 / c as f64 };
        lines.push(format!(
            "PVS, eyes up to {h} m: {v} of {c} (eye region, neighbour chunk) pairs potentially \
             visible, {culled:.0}% culled"
        ));
    }
    lines.join("\n")
}

/// The road graph in one line, plus one line per connected component when there are several
/// (a car cannot drive from one to another).
pub fn roads_line(r: &crate::roads::IrRoads) -> String {
    let mut s = format!(
        "Road graph: {} nodes ({} dead ends), {} lanes, {} B of flash, {}",
        r.nodes.len(),
        r.dead_ends(),
        r.lanes.len(),
        emit_c::roads_bytes(r),
        match r.components.len() {
            0 => "empty".to_string(),
            1 => "connected".to_string(),
            n => format!("{n} components:"),
        }
    );
    if r.components.len() > 1 {
        for (i, c) in r.components.iter().enumerate() {
            let n = &r.nodes[usize::from(c[0])];
            let _ = write!(
                s,
                "\n  component {i}: {} nodes, first node at ({:.1}, {:.1}) m",
                c.len(),
                f64::from(n.x) / 16.0,
                f64::from(n.z) / 16.0
            );
        }
    }
    s
}

/// Fails with every exceeded budget listed.
pub fn check(g: &IrGame, limits: &Limits) -> Result<()> {
    let mut errors = Vec::new();
    let total = emit_c::sizes(g).total();
    if total > limits.flash_bytes {
        errors.push(format!(
            "flash budget exceeded: {total} bytes ({}) > {} bytes ({})",
            kib(total),
            limits.flash_bytes,
            kib(limits.flash_bytes)
        ));
    }
    for p in &g.prefabs {
        let m = &g.meshes[usize::from(p.mesh_full)];
        if m.faces.len() > limits.max_tris_per_object as usize {
            errors.push(format!(
                "object {:?}: {} triangles > max_tris_per_object {}",
                p.name,
                m.faces.len(),
                limits.max_tris_per_object
            ));
        }
        if m.verts.len() > limits.max_verts_per_object as usize {
            errors.push(format!(
                "object {:?}: {} vertices > max_verts_per_object {}",
                p.name,
                m.verts.len(),
                limits.max_verts_per_object
            ));
        }
    }
    if !errors.is_empty() {
        bail!("budget check failed:\n  - {}", errors.join("\n  - "));
    }
    Ok(())
}
