//! The placed objects of a scene → the instances of each chunk (`e_instance`) with their
//! global indices, and the chunks' bounding boxes.

use anyhow::{Context, Result, bail};

use super::{MapContext, Sphere};
use crate::ir::{
    CHUNK_SIZE_M, HEIGHT_STEP_M, IrChunk, IrInstance, degrees_to_angle, m_to_8_8, rotate_ypr,
};
use crate::source::errors::Errors;
use crate::source::scene::{Instance, Scene};
use crate::source::volume::Role;

/// Where the instances of a scene ended up.
pub(super) struct Placed {
    /// `(chunk, position in the chunk)` of each instance, in scene order.
    pub slots: Vec<(usize, usize)>,
    /// Global index of each instance, in scene order: they are numbered chunk after chunk,
    /// in each chunk's order.
    pub index: Vec<u16>,
}

/// Puts every instance of `scene` in its chunk (`cw` x `ch` chunks) and computes the chunks'
/// bounding boxes.
pub(super) fn place(
    scene: &Scene,
    chunks: &mut [IrChunk],
    (cw, ch): (usize, usize),
    ctx: &MapContext,
) -> Result<Placed> {
    let mut slots = Vec::with_capacity(scene.instances.len());
    let mut errors = Errors::default();
    for inst in &scene.instances {
        let placed =
            instance(inst, (cw, ch), ctx).with_context(|| format!("instance {:?}", inst.id));
        let Some((chunk, placed)) = errors.take(placed) else { continue };
        slots.push((chunk, chunks[chunk].instances.len()));
        chunks[chunk].instances.push(placed);
    }
    errors.finish()?;

    for chunk in chunks.iter_mut() {
        if chunk.instances.len() > usize::from(u16::MAX) {
            bail!("a chunk has more than 65535 instances");
        }
        chunk_bounds(chunk, ctx.prefab_spheres);
    }

    let mut first = Vec::with_capacity(chunks.len());
    let mut total = 0usize;
    for c in chunks.iter() {
        first.push(total);
        total += c.instances.len();
    }
    if total > usize::from(u16::MAX) {
        bail!("the scene has more than 65535 instances");
    }
    let index = slots.iter().map(|&(c, k)| (first[c] + k) as u16).collect();
    Ok(Placed { slots, index })
}

/// The chunk of an instance and the instance in that chunk's space.
fn instance(
    inst: &Instance,
    (cw, ch): (usize, usize),
    ctx: &MapContext,
) -> Result<(usize, IrInstance)> {
    let prefab = *ctx.prefab_index.get(&inst.object).with_context(|| {
        let mut known: Vec<_> = ctx.prefab_index.keys().cloned().collect();
        known.sort();
        format!("unknown object {:?} (known: {})", inst.object, known.join(", "))
    })?;
    let chunk_m = CHUNK_SIZE_M;
    let [wx, y, wz] = inst.pos;
    if wx < 0.0 || wz < 0.0 || wx >= cw as f64 * chunk_m || wz >= ch as f64 * chunk_m {
        bail!("position ({wx:.2}, {wz:.2}) m is outside the scene");
    }
    let (cx, cz) = ((wx / chunk_m).floor() as usize, (wz / chunk_m).floor() as usize);
    let x = m_to_8_8(wx - cx as f64 * chunk_m).expect("inside the chunk");
    let z = m_to_8_8(wz - cz as f64 * chunk_m).expect("inside the chunk");
    let y = m_to_8_8(y).with_context(|| format!("y = {y} m is out of range"))?;
    let yaw = degrees_to_angle(inst.yaw);
    let (pitch, roll) = (degrees_to_angle(inst.pitch), degrees_to_angle(inst.roll));
    if (pitch != 0 || roll != 0)
        && ctx.prefab_volumes[usize::from(prefab)]
            .iter()
            .any(|v| v.role.blocks() || v.role == Role::Zone)
    {
        bail!(
            "object {:?} has blocking volumes or zones, which stay upright: it cannot have a \
             pitch or a roll",
            inst.object
        );
    }
    let reach = reach(inst, &ctx.prefab_spheres[usize::from(prefab)]);
    let reach = (reach * 256.0).ceil().min(f64::from(u16::MAX)) as u16;
    let entity = inst.entity;
    Ok((cz * cw + cx, IrInstance { prefab, x, y, z, yaw, pitch, roll, entity, reach }))
}

/// How far a door may take the points of its object: the length of its slide, or across the
/// circle it turns in.
fn reach(inst: &Instance, s: &Sphere) -> f64 {
    let key = |k: &str| inst.keys.get(k).and_then(|v| v.as_f64()).unwrap_or(0.0);
    match inst.class.as_deref() {
        Some("func_door") => key("x").hypot(key("y")).hypot(key("z")),
        Some("func_door_rotating") => 2.0 * (s.center[0].hypot(s.center[2]) + s.radius),
        _ => 0.0,
    }
}

/// Bounding box of the cells (the whole chunk footprint, from the lowest to the highest cell
/// top) and of the instances' bounding spheres, in chunk space (8.8 m, rounded outward).
pub(super) fn chunk_bounds(chunk: &mut IrChunk, spheres: &[Sphere]) {
    let mut lo = [0.0, f64::INFINITY, 0.0];
    let mut hi = [CHUNK_SIZE_M, f64::NEG_INFINITY, CHUNK_SIZE_M];
    for c in &chunk.cells {
        let y = f64::from(c.height) * HEIGHT_STEP_M;
        lo[1] = lo[1].min(y);
        hi[1] = hi[1].max(y);
    }
    for i in &chunk.instances {
        let s = spheres[usize::from(i.prefab)];
        let [rx, ry, rz] = rotate_ypr(s.center, i.yaw, i.pitch, i.roll);
        let c =
            [f64::from(i.x) / 256.0 + rx, f64::from(i.y) / 256.0 + ry, f64::from(i.z) / 256.0 + rz];
        for k in 0..3 {
            let r = s.radius + f64::from(i.reach) / 256.0;
            lo[k] = lo[k].min(c[k] - r);
            hi[k] = hi[k].max(c[k] + r);
        }
    }
    let q = |v: f64| (v * 256.0).clamp(f64::from(i16::MIN), f64::from(i16::MAX));
    chunk.bmin = lo.map(|v| q(v).floor() as i16);
    chunk.bmax = hi.map(|v| q(v).ceil() as i16);
}
