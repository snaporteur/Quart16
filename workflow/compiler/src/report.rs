//! Budget report and budget checks.

use std::fmt::Write as _;

use anyhow::{Result, bail};

use crate::compile::{Compiled, PvsStats};
use crate::emit_c;
use crate::ir::{FOG_LEVELS, IrGame, IrRoads, IrScene, LIGHT_LEVELS, PVS_EYE_HEIGHTS_M};
use crate::source::project::Budget;

/// The budgets a compiled game is checked against.
#[derive(Debug, Clone, Copy)]
pub struct Limits {
    pub flash_bytes: usize,
    pub max_tris_per_object: u32,
    pub max_verts_per_object: u32,
}

impl From<&Budget> for Limits {
    /// The limits of a project's `budget`.
    fn from(b: &Budget) -> Self {
        Self {
            flash_bytes: b.flash_kb as usize * 1024,
            max_tris_per_object: b.max_tris_per_object,
            max_verts_per_object: b.max_verts_per_object,
        }
    }
}

fn kib(b: usize) -> String {
    format!("{:.1} KiB", b as f64 / 1024.0)
}

/// The whole report of a compilation: the size of the game ([`report`]), then for each scene
/// its PVS and road graph lines.
pub fn full_report(c: &Compiled, limits: &Limits) -> String {
    let mut o = report(&c.game, limits);
    for (k, sc) in c.game.scenes.iter().enumerate() {
        let _ = writeln!(o, "Scene {}:", sc.name);
        if c.scenes[k].pvs {
            let _ = writeln!(o, "{}", pvs_line(&c.pvs[k]));
        }
        if !sc.roads.nodes.is_empty() {
            let _ = writeln!(o, "{}", roads_line(&sc.roads));
        }
    }
    o
}

/// The flash bytes of each section of the game, and the size of each object.
pub fn report(g: &IrGame, limits: &Limits) -> String {
    let s = emit_c::sizes(g);
    let total = s.total();
    let sum = |f: &dyn Fn(&IrScene) -> usize| g.scenes.iter().map(f).sum::<usize>();
    let ninst = sum(&|sc| sc.map.chunks.iter().map(|c| c.instances.len()).sum());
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
    let l0 = &g.luts[0].lut;
    row(
        "palettes",
        s.palettes,
        format!(
            "{} palette(s), 256 colours ({} used) + shade LUT {FOG_LEVELS}x{LIGHT_LEVELS} rows \
             ({} unique) x {}",
            g.luts.len(),
            g.palette_used,
            l0.shade.len() / l0.ncolors,
            l0.ncolors
        ),
    );
    let st = g.start();
    row(
        "chunks",
        s.chunks,
        format!(
            "{} scene(s); start {}x{} chunks, {} cells; {ninst} instances",
            g.scenes.len(),
            st.map.cw,
            st.map.ch,
            st.map.chunks.len() * 256
        ),
    );
    row("pvs", s.pvs, "visibility masks (64 B per chunk, 128 B more with the far view)".into());
    row(
        "roads",
        s.roads,
        format!(
            "start scene: {} nodes ({} dead ends), {} lanes, {} component(s)",
            st.roads.nodes.len(),
            st.roads.dead_ends(),
            st.roads.lanes.len(),
            st.roads.components.len()
        ),
    );
    row(
        "volumes",
        s.volumes,
        format!(
            "{} volumes, {} chunk refs, {} props, {} zone tags",
            sum(&|sc| sc.map.volumes.len()),
            sum(&|sc| sc.map.chunks.iter().map(|c| c.vols.len()).sum()),
            sum(&|sc| sc.map.props.len()),
            st.map.tags.len()
        ),
    );
    row(
        "tables",
        s.tables,
        format!(
            "{} materials, {} objects, {} scene(s) with their spawns",
            g.materials.len(),
            g.prefabs.len(),
            g.scenes.len()
        ),
    );
    let l = &g.logic;
    if !l.ents.is_empty() {
        row(
            "logic",
            s.logic,
            format!(
                "{} entities, {} messages, {} loadgroup(s), {} gamestate(s)",
                l.ents.len(),
                l.outputs.len(),
                l.groups.len(),
                l.machines.len()
            ),
        );
    }
    if !g.ui.panels.is_empty() {
        let widgets: usize = g.ui.panels.iter().map(|p| p.widgets.len()).sum();
        row(
            "ui",
            s.ui,
            format!(
                "{} panel(s), {widgets} widgets, {} image(s)",
                g.ui.panels.len(),
                g.ui.images.len()
            ),
        );
    }
    row(
        "text",
        s.text,
        format!(
            "{} glyphs, {} text(s)",
            g.font.as_ref().map_or(0, |f| f.codes.len()),
            g.texts.len()
        ),
    );
    row(
        "cutscenes",
        s.cutscenes,
        format!("{} cutscene(s), {} event name(s)", g.cutscenes.len(), g.events.len()),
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
pub fn pvs_line(s: &PvsStats) -> String {
    let mut lines = Vec::new();
    for (l, h) in PVS_EYE_HEIGHTS_M.iter().enumerate() {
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
pub fn roads_line(r: &IrRoads) -> String {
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
