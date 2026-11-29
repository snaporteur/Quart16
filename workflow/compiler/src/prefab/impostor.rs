//! The sprite impostors of an object (`docs/formats.md` §5.3): the frames its file asks for,
//! rendered into an atlas texture drawn with an unlit material.

use anyhow::{Result, bail};

use super::{Resources, character, render, triangles};
use crate::ir::{IrImpostor, MAT_UNLIT, MaterialKind, REST_ANIM, to_fx};
use crate::source::object::Object;

/// A pose the sprites show.
struct Frame {
    /// Animation index in the character, or [`REST_ANIM`].
    anim: u8,
    /// Time in the animation, milliseconds.
    ms: u16,
    /// Animation index and time in seconds, or none for the rest pose.
    pose: Option<(usize, f64)>,
}

/// The frames of an object that has an `impostor`, sorted by animation then time; without
/// listed frames, the rest pose only.
fn frames(obj: &Object) -> Vec<Frame> {
    let rest = || Frame { anim: REST_ANIM, ms: 0, pose: None };
    let Some(im) = &obj.impostor else { return Vec::new() };
    if im.frames.is_empty() {
        return vec![rest()];
    }
    let animations = obj.character.as_ref().map_or(&[][..], |c| &c.animations[..]);
    let mut frames: Vec<Frame> = im
        .frames
        .iter()
        .map(|f| match &f.animation {
            None => rest(),
            Some(a) => {
                let k = animations
                    .iter()
                    .position(|x| &x.name == a)
                    .expect("checked with the impostor");
                Frame { anim: k as u8, ms: (f.t * 1000.0).round() as u16, pose: Some((k, f.t)) }
            }
        })
        .collect();
    frames.sort_by_key(|f| (f.anim, f.ms));
    frames
}

/// The sprites of an object, if it has an `impostor`: its character posed for each frame,
/// else its full mesh.
pub fn build(name: &str, obj: &Object, res: &mut Resources) -> Result<Option<IrImpostor>> {
    let Some(im) = &obj.impostor else { return Ok(None) };
    let frames = frames(obj);
    if frames.len() > 255 {
        bail!("an impostor has at most 255 frames");
    }
    let poses = match &obj.character {
        Some(c) => {
            let wanted: Vec<_> = frames.iter().map(|f| f.pose).collect();
            character::poses(c, obj, &wanted, res)?
        }
        None => vec![triangles::of_object(obj, res)?; frames.len()],
    };
    let dirs = im.directions as usize;
    let stored = if im.mirror { dirs / 2 + 1 } else { dirs };
    let size = (im.size[0] as usize, im.size[1] as usize);
    let s = render::render(name, &poses, dirs, stored, size, &res.library, &res.light)?;
    let texture = res.library.add_texture(s.atlas)?;
    let material = res.library.material(
        MaterialKind::Texture(texture),
        MAT_UNLIT,
        &format!("{name} sprites"),
    )?;
    Ok(Some(IrImpostor {
        material,
        ndirs: dirs as u8,
        mirror: im.mirror,
        frames: frames.iter().map(|f| (f.anim, f.ms)).collect(),
        width: to_fx(s.width),
        height: to_fx(s.height),
        bottom: to_fx(s.bottom),
        sprite_w: s.sprite.0 as u8,
        sprite_h: s.sprite.1 as u8,
        cols: s.cols as u8,
    }))
}
