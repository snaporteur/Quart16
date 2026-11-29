//! The cutscenes and their tracks.

use std::fmt::Write as _;

use super::layout::{
    E_CUT_ACTOR, E_CUT_CAMERA, E_CUT_EVENT, E_CUT_POSE, E_CUT_SUBTITLE, E_CUTSCENE,
};
use super::literals::{c_string, comment, fx, ptr_or_null, struct_array};
use crate::ir::IrGame;

/// `s_cutscenes` and their tracks.
pub(super) fn cutscenes(o: &mut String, g: &IrGame) {
    if g.cutscenes.is_empty() {
        return;
    }
    let mut rows = Vec::new();
    for (i, c) in g.cutscenes.iter().enumerate() {
        let _ = writeln!(o, "\n/* Cutscene {i}: {}. Times in 16.16 s. */", comment(&c.name));
        if !c.camera.is_empty() {
            let keys: Vec<String> = c
                .camera
                .iter()
                .map(|k| {
                    E_CUT_CAMERA.init(&[
                        ("t", fx(k.t)),
                        ("pos", format!("{{{}}}", k.pos.map(fx).join(", "))),
                        ("target", format!("{{{}}}", k.target.map(fx).join(", "))),
                        ("ease", k.ease.to_string()),
                    ])
                })
                .collect();
            struct_array(o, &E_CUT_CAMERA, &format!("s_cut{i}_camera"), &keys, |_| "camera".into());
        }
        let mut actors = Vec::new();
        for (j, a) in c.actors.iter().enumerate() {
            let keys: Vec<String> = a
                .keys
                .iter()
                .map(|k| {
                    E_CUT_POSE.init(&[
                        ("t", fx(k.t)),
                        ("pos", format!("{{{}}}", k.pos.map(fx).join(", "))),
                        ("yaw", k.yaw.to_string()),
                        ("anim", k.anim.to_string()),
                    ])
                })
                .collect();
            let name = format!("s_cut{i}_keys{j}");
            struct_array(o, &E_CUT_POSE, &name, &keys, |_| comment(&a.name));
            actors.push(E_CUT_ACTOR.init(&[
                ("keys", name),
                ("nkeys", a.keys.len().to_string()),
                ("prefab", a.prefab.to_string()),
                ("flags", a.flags.to_string()),
            ]));
        }
        if !actors.is_empty() {
            struct_array(o, &E_CUT_ACTOR, &format!("s_cut{i}_actors"), &actors, |j| {
                comment(&c.actors[j].name)
            });
        }
        if !c.events.is_empty() {
            let events: Vec<String> = c
                .events
                .iter()
                .map(|&(t, id)| E_CUT_EVENT.init(&[("t", fx(t)), ("id", id.to_string())]))
                .collect();
            struct_array(o, &E_CUT_EVENT, &format!("s_cut{i}_events"), &events, |j| {
                comment(&g.events[usize::from(c.events[j].1)])
            });
        }
        if !c.subtitles.is_empty() {
            let subs: Vec<String> = c
                .subtitles
                .iter()
                .map(|s| {
                    E_CUT_SUBTITLE.init(&[
                        ("t", fx(s.t)),
                        ("duration", fx(s.duration)),
                        (
                            "speaker",
                            s.speaker.as_ref().map_or("NULL".to_string(), |sp| c_string(sp)),
                        ),
                        ("text", c_string(&s.text)),
                    ])
                })
                .collect();
            struct_array(o, &E_CUT_SUBTITLE, &format!("s_cut{i}_subtitles"), &subs, |j| {
                j.to_string()
            });
        }
        let list = |n: usize, what: &str| ptr_or_null(n > 0, format!("s_cut{i}_{what}"));
        rows.push(E_CUTSCENE.init(&[
            ("camera", list(c.camera.len(), "camera")),
            ("actors", list(c.actors.len(), "actors")),
            ("events", list(c.events.len(), "events")),
            ("subtitles", list(c.subtitles.len(), "subtitles")),
            ("duration", fx(c.duration)),
            ("ncamera", c.camera.len().to_string()),
            ("nactors", c.actors.len().to_string()),
            ("nevents", c.events.len().to_string()),
            ("nsubtitles", c.subtitles.len().to_string()),
            ("scene", c.scene.to_string()),
        ]));
    }
    let _ = writeln!(o, "\n/* Every cutscene, alphabetical (DATA_CUTSCENE_*). */");
    struct_array(o, &E_CUTSCENE, "s_cutscenes", &rows, |i| comment(&g.cutscenes[i].name));
}
