//! The tracks of a cutscene (`e_cutscene`); `cutscene.rs` builds them. Times are 16.16
//! seconds, positions world 16.16 metres.

/// A camera key (`e_cut_camera`).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct IrCameraKey {
    pub t: i32,
    pub pos: [i32; 3],
    /// The point looked at.
    pub target: [i32; 3],
    /// `EASE_*`: how to get here from the key before.
    pub ease: u8,
}

/// A key of an actor (`e_cut_pose`).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct IrPoseKey {
    pub t: i32,
    pub pos: [i32; 3],
    pub yaw: u16,
    /// Animation index in the actor's character, -1: rest pose.
    pub anim: i16,
}

/// An actor and its keys (`e_cut_actor`).
#[derive(Debug, Clone)]
pub struct IrActor {
    pub name: String,
    /// Index into [`IrGame::prefabs`](super::IrGame::prefabs).
    pub prefab: u16,
    /// `ACTOR_*`.
    pub flags: u8,
    pub keys: Vec<IrPoseKey>,
}

/// A subtitle (`e_cut_subtitle`).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct IrSubtitle {
    pub t: i32,
    /// 0: waits for the player.
    pub duration: i32,
    pub speaker: Option<String>,
    /// Wrapped: lines separated by `\n`.
    pub text: String,
}

/// A cutscene.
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
