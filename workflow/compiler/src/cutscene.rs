//! `cutscenes/<name>.cutscene.json` → the camera, actor, event and subtitle tracks of an
//! `e_cutscene` (`docs/formats.md` §6, §7).

use std::collections::{BTreeMap, BTreeSet};
use std::path::Path;

use anyhow::{Context, Result, bail};
use serde::Deserialize;

use crate::font::{self, IrFont};
use crate::ir::{IrMap, IrPrefab, to_fx};
use crate::project::{self, check_header, check_name};
use crate::scene;

/// `format` value of a cutscene file.
pub const CUTSCENE_FORMAT: &str = "tinyengine.cutscene";
/// The actor that stands for the player's character.
pub const PLAYER_ACTOR: &str = "player";
/// `E_CUTSCENE_MAX_ACTORS` (`src/engine/core/e_config.h`).
pub const MAX_ACTORS: usize = 12;
/// Width of a subtitle in pixels: the screen less the box's margin and padding on both sides
/// (`E_SUBTITLE_MARGIN`, `E_SUBTITLE_PAD`, 4 px each) and 7 px for the waiting mark.
pub const SUBTITLE_W: usize = font::SCREEN_W - 2 * 4 - 2 * 4 - 7;
/// Most lines of a subtitle's text (the speaker has its own line above).
pub const SUBTITLE_LINES: usize = 2;
/// Longest cutscene, in seconds.
pub const MAX_DURATION_S: f64 = 3600.0;
/// Steepest camera pitch, in degrees up or down.
pub const MAX_PITCH_DEG: f64 = 80.0;
/// Farthest coordinate of a cutscene position, in metres (differences must fit an `e_fx`).
pub const MAX_COORD_M: f64 = 16000.0;

/// `E_CUT_*`.
pub const EASE_LINEAR: u8 = 0;
pub const EASE_SMOOTH: u8 = 1;
pub const EASE_CUT: u8 = 2;
/// `E_CUT_ACTOR_PLAYER`.
pub const ACTOR_PLAYER: u8 = 0x01;

#[derive(Debug, Clone, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Cutscene {
    pub format: String,
    pub version: u32,
    /// The scene it plays in.
    pub scene: String,
    /// Seconds, waits not counted.
    pub duration: f64,
    #[serde(default)]
    pub camera: Vec<CameraKey>,
    #[serde(default)]
    pub actors: BTreeMap<String, Actor>,
    #[serde(default)]
    pub events: Vec<Event>,
    #[serde(default)]
    pub subtitles: Vec<Subtitle>,
}

#[derive(Debug, Clone, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct CameraKey {
    pub t: f64,
    pub pos: [f64; 3],
    /// The point looked at.
    pub target: [f64; 3],
    /// How to get here from the key before: `linear` (default), `smooth` or `cut`.
    pub ease: Option<String>,
}

#[derive(Debug, Clone, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Actor {
    /// The object drawn; none for the reserved actor `player`.
    pub object: Option<String>,
    pub keys: Vec<ActorKey>,
}

#[derive(Debug, Clone, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct ActorKey {
    pub t: f64,
    /// `[x, z]` (on the terrain) or `[x, y, z]`, metres.
    pub pos: Vec<f64>,
    #[serde(default)]
    pub yaw: f64,
    /// An animation of the actor's character, from this key on; absent: as before.
    pub animation: Option<String>,
}

#[derive(Debug, Clone, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Event {
    pub t: f64,
    pub name: String,
}

#[derive(Debug, Clone, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Subtitle {
    pub t: f64,
    pub duration: Option<f64>,
    /// `true`: the cutscene waits for the player.
    pub wait: Option<bool>,
    pub speaker: Option<String>,
    pub text: String,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct IrCameraKey {
    pub t: i32,
    pub pos: [i32; 3],
    pub target: [i32; 3],
    pub ease: u8,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct IrPoseKey {
    pub t: i32,
    pub pos: [i32; 3],
    pub yaw: u16,
    /// Animation index in the actor's character, -1: rest pose.
    pub anim: i16,
}

#[derive(Debug, Clone)]
pub struct IrActor {
    pub name: String,
    pub prefab: u16,
    /// `ACTOR_*`.
    pub flags: u8,
    pub keys: Vec<IrPoseKey>,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct IrSubtitle {
    pub t: i32,
    /// 0: waits for the player.
    pub duration: i32,
    pub speaker: Option<String>,
    /// Wrapped: lines separated by `\n`.
    pub text: String,
}

#[derive(Debug, Clone)]
pub struct IrCutscene {
    pub name: String,
    /// Scene index (`DATA_SCENE_*`).
    pub scene: u16,
    pub duration: i32,
    pub camera: Vec<IrCameraKey>,
    pub actors: Vec<IrActor>,
    /// `(t, event id)`.
    pub events: Vec<(i32, u16)>,
    pub subtitles: Vec<IrSubtitle>,
}

/// What a cutscene is checked against.
pub struct Known<'a> {
    pub prefabs: &'a [IrPrefab],
    pub player_prefab: u16,
    pub font: Option<&'a IrFont>,
    /// The compiled scenes' names and maps, in scene order.
    pub scenes: &'a [(&'a str, &'a IrMap)],
}

/// Every cutscene of `assets_dir/cutscenes` that plays in a compiled scene, alphabetical,
/// and the names of their events, alphabetical (`DATA_EVENT_<NAME>` is the index). A cutscene
/// of a scene that exists but is not compiled is left out.
pub fn load_all(assets_dir: &Path, ctx: &Known) -> Result<(Vec<IrCutscene>, Vec<String>)> {
    let dir = assets_dir.join("cutscenes");
    if !dir.is_dir() {
        return Ok((Vec::new(), Vec::new()));
    }
    let mut kept = Vec::new();
    for (name, path) in project::scan(&dir, ".cutscene.json")? {
        let cut: Cutscene = project::read_json(&path)?;
        let err = || format!("cutscene {name:?} ({})", path.display());
        check_header(&cut.format, cut.version, CUTSCENE_FORMAT).with_context(err)?;
        match ctx.scenes.iter().position(|(n, _)| *n == cut.scene) {
            Some(scene) => kept.push((name, path, cut, scene)),
            None => {
                check_name(&cut.scene).with_context(err)?;
                let file = assets_dir.join("scenes").join(format!("{}.scene.json", cut.scene));
                if !file.is_file() {
                    bail!("{}: there is no scene {:?}", err(), cut.scene);
                }
            }
        }
    }
    let events: Vec<String> = kept
        .iter()
        .flat_map(|(_, _, c, _)| c.events.iter().map(|e| e.name.clone()))
        .collect::<BTreeSet<_>>()
        .into_iter()
        .collect();
    if kept.len() > usize::from(u16::MAX) || events.len() > usize::from(u16::MAX) {
        bail!("too many cutscenes or events");
    }
    let mut out = Vec::new();
    for (name, path, cut, scene) in kept {
        let c = build(&name, &cut, scene, &events, ctx)
            .with_context(|| format!("cutscene {name:?} ({})", path.display()))?;
        out.push(c);
    }
    Ok((out, events))
}

fn coords(p: [f64; 3]) -> Result<[i32; 3]> {
    if p.iter().any(|v| !v.is_finite() || v.abs() > MAX_COORD_M) {
        bail!("position {p:?} is out of range (at most {MAX_COORD_M} m)");
    }
    Ok(p.map(to_fx))
}

/// The time of a key: in `0..=duration`, and after the one before (strictly, unless `equal`).
fn time(t: f64, duration: f64, before: &mut Option<i32>, equal: bool) -> Result<i32> {
    if !(0.0..=duration).contains(&t) {
        bail!("t {t} is outside the cutscene (0 to {duration} s)");
    }
    let fx = to_fx(t);
    if let Some(b) = *before
        && (fx < b || (!equal && fx == b))
    {
        bail!("t {t} is out of order: each list is sorted by t");
    }
    *before = Some(fx);
    Ok(fx)
}

fn build(
    name: &str,
    cut: &Cutscene,
    scene: usize,
    events: &[String],
    ctx: &Known,
) -> Result<IrCutscene> {
    let d = cut.duration;
    if !(d > 0.0 && d <= MAX_DURATION_S) || to_fx(d) == 0 {
        bail!("duration must be in 0..={MAX_DURATION_S} s, got {d}");
    }
    let map = ctx.scenes[scene].1;

    let mut camera = Vec::new();
    let mut before = None;
    for (i, k) in cut.camera.iter().enumerate() {
        let err = || format!("camera key {i}");
        let t = time(k.t, d, &mut before, false).with_context(err)?;
        let ease = match k.ease.as_deref() {
            None | Some("linear") => EASE_LINEAR,
            Some("smooth") => EASE_SMOOTH,
            Some("cut") => EASE_CUT,
            Some(e) => bail!("{}: ease {e:?} is not \"linear\", \"smooth\" or \"cut\"", err()),
        };
        let pos = coords(k.pos).with_context(err)?;
        let target = coords(k.target).with_context(err)?;
        let [dx, dy, dz] = [0, 1, 2].map(|a| k.target[a] - k.pos[a]);
        let flat = dx.hypot(dz);
        if flat.hypot(dy) < 0.05 {
            bail!("{}: pos and target are the same point", err());
        }
        let pitch = dy.atan2(flat).to_degrees();
        if pitch.abs() > MAX_PITCH_DEG + 1e-9 {
            bail!("{}: it looks {pitch:.0} degrees up or down (at most {MAX_PITCH_DEG})", err());
        }
        camera.push(IrCameraKey { t, pos, target, ease });
    }

    if cut.actors.len() > MAX_ACTORS {
        bail!("{} actors (at most {MAX_ACTORS})", cut.actors.len());
    }
    let mut actors = Vec::new();
    for (actor_name, a) in &cut.actors {
        let err = || format!("actor {actor_name:?}");
        check_name(actor_name).with_context(err)?;
        let (prefab, flags) = if actor_name == PLAYER_ACTOR {
            if a.object.is_some() {
                bail!("{}: it is the player's character and takes no `object`", err());
            }
            (ctx.player_prefab, ACTOR_PLAYER)
        } else {
            let object = a.object.as_deref().with_context(|| format!("{}: no `object`", err()))?;
            let i =
                ctx.prefabs.iter().position(|p| p.name == object).with_context(|| {
                    format!("{}: {object:?} is not an object of objects/", err())
                })?;
            (i as u16, 0)
        };
        if a.keys.is_empty() {
            bail!("{}: it needs at least one key", err());
        }
        let character = ctx.prefabs[usize::from(prefab)].character.as_ref();
        let mut keys = Vec::new();
        let mut before = None;
        let mut anim = -1i16;
        for (i, k) in a.keys.iter().enumerate() {
            let err = || format!("actor {actor_name:?}, key {i}");
            let t = time(k.t, d, &mut before, false).with_context(err)?;
            let p = match k.pos[..] {
                [x, y, z] => [x, y, z],
                [x, z] => {
                    let y = scene::ground_height(map, x, z)
                        .with_context(|| format!("{}: ({x}, {z}) m is outside the scene", err()))?;
                    [x, y, z]
                }
                _ => bail!("{}: pos must be [x, z] or [x, y, z]", err()),
            };
            if let Some(n) = &k.animation {
                let ch = character.with_context(|| {
                    format!("{}: the object has no `character`, so no animation", err())
                })?;
                let found = ch.anims.iter().position(|x| x.name == *n).with_context(|| {
                    let known: Vec<&str> = ch.anims.iter().map(|x| x.name.as_str()).collect();
                    format!("{}: no animation {n:?} (it has: {})", err(), known.join(", "))
                })?;
                anim = found as i16;
            }
            let pos = coords(p).with_context(err)?;
            keys.push(IrPoseKey { t, pos, yaw: project::degrees_to_angle(k.yaw), anim });
        }
        actors.push(IrActor { name: actor_name.clone(), prefab, flags, keys });
    }

    let mut ir_events = Vec::new();
    let mut before = None;
    for (i, e) in cut.events.iter().enumerate() {
        let err = || format!("event {i} ({:?})", e.name);
        check_name(&e.name).with_context(err)?;
        let t = time(e.t, d, &mut before, true).with_context(err)?;
        let id = events.binary_search(&e.name).ok().with_context(err)?;
        ir_events.push((t, id as u16));
    }

    let mut subtitles: Vec<IrSubtitle> = Vec::new();
    let mut before = None;
    for (i, s) in cut.subtitles.iter().enumerate() {
        let err = || format!("subtitle {i} ({:?})", s.text);
        let t = time(s.t, d, &mut before, false).with_context(err)?;
        let duration = match (s.duration, s.wait) {
            (Some(len), None) => {
                if !(len > 0.0 && s.t + len <= d + 1e-9) || to_fx(len) == 0 {
                    bail!("{}: duration {len} must be positive and end by {d} s", err());
                }
                to_fx(len)
            }
            (None, Some(true)) => 0,
            _ => bail!("{}: give exactly one of `duration` or `\"wait\": true`", err()),
        };
        if let Some(last) = subtitles.last()
            && t < last.t + last.duration
        {
            bail!("{}: it starts before the one before it has left the screen", err());
        }
        let font = ctx.font.with_context(|| format!("{}: the project has no `font`", err()))?;
        let cols = SUBTITLE_W / usize::from(font.w);
        if let Some(sp) = &s.speaker {
            if sp.is_empty() || sp.contains('\n') || sp.chars().count() > cols {
                bail!("{}: the speaker must be one line of 1 to {cols} characters", err());
            }
            font::check_text(font, sp).with_context(err)?;
        }
        let text = wrap(&s.text, cols).with_context(err)?;
        font::check_text(font, &text).with_context(err)?;
        subtitles.push(IrSubtitle { t, duration, speaker: s.speaker.clone(), text });
    }

    Ok(IrCutscene {
        name: name.to_string(),
        scene: scene as u16,
        duration: to_fx(d),
        camera,
        actors,
        events: ir_events,
        subtitles,
    })
}

/// Wraps `text` into at most [`SUBTITLE_LINES`] lines of `cols` characters, breaking at
/// spaces (a no-break space holds its words together) and at the `\n` of the text.
pub fn wrap(text: &str, cols: usize) -> Result<String> {
    let mut lines: Vec<String> = Vec::new();
    for part in text.split('\n') {
        let mut line = String::new();
        let mut len = 0;
        for word in part.split(' ').filter(|w| !w.is_empty()) {
            let n = word.chars().count();
            if n > cols {
                bail!("the word {word:?} is wider than a subtitle ({cols} characters)");
            }
            if len > 0 && len + 1 + n > cols {
                lines.push(std::mem::take(&mut line));
                len = 0;
            }
            if len > 0 {
                line.push(' ');
                len += 1;
            }
            line.push_str(word);
            len += n;
        }
        if line.is_empty() {
            bail!("the text has an empty line");
        }
        lines.push(line);
    }
    if lines.len() > SUBTITLE_LINES {
        bail!(
            "the text takes {} lines of {cols} characters (at most {SUBTITLE_LINES}): cut it \
             into two subtitles",
            lines.len()
        );
    }
    Ok(lines.join("\n"))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn subtitles_wrap_at_spaces() {
        assert_eq!(wrap("un deux trois", 20).unwrap(), "un deux trois");
        assert_eq!(wrap("un deux trois", 8).unwrap(), "un deux\ntrois");
        assert_eq!(wrap("  un   deux ", 20).unwrap(), "un deux");
        assert_eq!(wrap("un\ndeux", 20).unwrap(), "un\ndeux");
        // A no-break space keeps "?" with its word.
        assert_eq!(wrap("ça va\u{a0}?", 5).unwrap(), "ça\nva\u{a0}?");
        assert!(wrap("un deux trois quatre", 7).unwrap_err().to_string().contains("3 lines"));
        assert!(wrap("anticonstitutionnel", 8).unwrap_err().to_string().contains("wider"));
        assert!(wrap("", 8).is_err());
        assert!(wrap("a\n\nb", 8).is_err());
    }

    #[test]
    fn times_are_sorted_and_inside_the_cutscene() {
        let mut b = None;
        assert!(time(0.0, 5.0, &mut b, false).is_ok());
        assert!(time(0.0, 5.0, &mut b, false).is_err());
        assert!(time(0.0, 5.0, &mut b, true).is_ok());
        assert!(time(5.0, 5.0, &mut b, false).is_ok());
        assert!(time(4.0, 5.0, &mut b, true).is_err());
        assert!(time(6.0, 5.0, &mut b, true).is_err());
        assert!(time(-1.0, 5.0, &mut None, true).is_err());
    }
}
