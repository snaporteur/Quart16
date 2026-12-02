//! The volumes of the placed objects → the scene's blocking volumes and zones (`e_volume`),
//! listed by every chunk under them (`e_volref`), and the hiding ones for the PVS.

use anyhow::{Context, Result, bail};

use super::MapContext;
use super::instances::Placed;
use crate::ir::{
    CELL_NO_FLOOR, CHUNK_CELLS, CHUNK_SIZE_M, IrInstance, IrMap, IrPlane, IrVolRef, IrVolume,
    VOL_BLOCKS, VOL_ZONE, degrees_to_angle, m_to_8_8, rotate_y, to_fx,
};
use crate::source::scene::Scene;
use crate::source::volume::{Role, Volume, fit_plane};

/// Fills `map.volumes`, `map.occluders` and the chunks' volume lists, instance after instance.
/// `map.tags` must be set.
pub(super) fn place(
    map: &mut IrMap,
    scene: &Scene,
    placed: &Placed,
    ctx: &MapContext,
) -> Result<()> {
    let cw = usize::from(map.cw);
    for (si, &(ci, k)) in placed.slots.iter().enumerate() {
        let i = map.chunks[ci].instances[k];
        let corner = ((ci % cw) as f64 * CHUNK_SIZE_M, (ci / cw) as f64 * CHUNK_SIZE_M);
        for (vi, v) in ctx.prefab_volumes[usize::from(i.prefab)].iter().enumerate() {
            let flags = if v.role.blocks() {
                VOL_BLOCKS
            } else if v.role == Role::Zone {
                VOL_ZONE
            } else {
                0
            };
            if flags == 0 && !v.role.occludes() {
                continue;
            }
            let tag = v
                .tag
                .as_ref()
                .map_or(0, |t| map.tags.binary_search(t).expect("every tag is listed") as u8 + 1);
            let (pts, bottom, top) = in_world(v, &i, corner)
                .with_context(|| format!("instance {:?}, volume {vi}", scene.instances[si].id))?;
            let vol = IrVolume {
                pts,
                bottom,
                top,
                instance: placed.index[si],
                flags,
                tag,
                entity: i.entity,
            };
            if i.entity != 0 && flags == VOL_BLOCKS && over_hole(map, &vol) {
                bail!(
                    "entity {:?} can disappear but stands on cells without a floor",
                    scene.instances[si].id
                );
            }
            // What can disappear never hides what is behind it.
            if v.role.occludes() && i.entity == 0 {
                map.occluders.push(vol.clone());
            }
            if flags != 0 {
                add(map, vol)?;
            }
        }
    }
    for p in &scene.points {
        let Some(zone) = &p.zone else { continue };
        let err = || format!("entity {:?}: zone", p.id);
        let v = zone.volume().with_context(err)?;
        // A position 8.8 in the cell of the point.
        let corner = (p.pos[0].floor(), p.pos[2].floor());
        let q = |x: f64| m_to_8_8(x).with_context(err);
        let at = IrInstance {
            prefab: 0,
            x: q(p.pos[0] - corner.0)?,
            y: q(p.pos[1])?,
            z: q(p.pos[2] - corner.1)?,
            yaw: degrees_to_angle(p.yaw),
            pitch: 0,
            roll: 0,
            entity: p.entity,
            reach: 0,
        };
        let (pts, bottom, top) = in_world(&v, &at, corner).with_context(err)?;
        let (instance, flags, tag, entity) = (u16::MAX, VOL_ZONE, 0, p.entity);
        add(map, IrVolume { pts, bottom, top, instance, flags, tag, entity })?;
    }
    Ok(())
}

/// Whether the bounding box of `vol` overlaps a cell the terrain does not draw.
fn over_hole(map: &IrMap, vol: &IrVolume) -> bool {
    let mn = |k: usize| i64::from(vol.pts.iter().map(|p| p[k]).min().unwrap()) >> 17;
    let mx = |k: usize| (i64::from(vol.pts.iter().map(|p| p[k]).max().unwrap()) - 1) >> 17;
    (mn(1)..=mx(1)).any(|z| {
        (mn(0)..=mx(0)).any(|x| map.cell(x, z).is_some_and(|c| c.flags & CELL_NO_FLOOR != 0))
    })
}

/// The base points (16.16 world metres), the bottom plane and the top plane of `v`.
type Prism = (Vec<[i32; 2]>, IrPlane, IrPlane);

/// `v` placed like the mesh of instance `i` (its 8.8 position and its `e_angle`), `(ox, oz)`
/// being the corner of its chunk.
fn in_world(v: &Volume, i: &IrInstance, (ox, oz): (f64, f64)) -> Result<Prism> {
    let px = ox + f64::from(i.x) / 256.0;
    let pz = oz + f64::from(i.z) / 256.0;
    let py = f64::from(i.y) / 256.0;
    let base: Vec<[f64; 2]> = v
        .base
        .iter()
        .map(|&[x, z]| {
            let (rx, rz) = rotate_y(x, z, i.yaw);
            [px + rx, pz + rz]
        })
        .collect();
    let plane = |hs: &[f64]| -> Result<IrPlane> {
        let hs: Vec<f64> = hs.iter().map(|h| h + py).collect();
        let (h0, gx, gz) = fit_plane(&base, &hs)?;
        Ok(IrPlane { h0: to_fx(h0), gx: to_fx(gx), gz: to_fx(gz) })
    };
    let pts = base.iter().map(|p| [to_fx(p[0]), to_fx(p[1])]).collect();
    Ok((pts, plane(&v.bottom)?, plane(&v.top)?))
}

/// Appends a volume to the map and to the chunks under its bounding box.
fn add(map: &mut IrMap, vol: IrVolume) -> Result<()> {
    if map.volumes.len() >= usize::from(u16::MAX) {
        bail!("the scene has more than 65535 volumes");
    }
    let n = CHUNK_CELLS as i32;
    let (cw, cells_w, cells_h) = (i32::from(map.cw), i32::from(map.cw) * n, i32::from(map.ch) * n);
    // The cells of the base's bounding box, clipped to the map (a 16.16 position in metres
    // shifted by 17 is a cell of 2 m).
    let mn = |k: usize| vol.pts.iter().map(|p| p[k]).min().unwrap();
    let mx = |k: usize| vol.pts.iter().map(|p| p[k]).max().unwrap();
    let x0 = (mn(0) >> 17).max(0);
    let z0 = (mn(1) >> 17).max(0);
    let x1 = ((mx(0) - 1) >> 17).min(cells_w - 1);
    let z1 = ((mx(1) - 1) >> 17).min(cells_h - 1);
    let id = map.volumes.len() as u16;
    if x0 <= x1 && z0 <= z1 {
        for kz in z0 / n..=z1 / n {
            for kx in x0 / n..=x1 / n {
                let (bx, bz) = (kx * n, kz * n);
                let local = |v: i32, b: i32| (v - b).clamp(0, n - 1) as u8;
                map.chunks[(kz * cw + kx) as usize].vols.push(IrVolRef {
                    volume: id,
                    x0: local(x0, bx),
                    z0: local(z0, bz),
                    x1: local(x1, bx),
                    z1: local(z1, bz),
                });
            }
        }
    }
    map.volumes.push(vol);
    Ok(())
}
