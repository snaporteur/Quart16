//! The root of the representation: the scenes and the whole game (`e_game_data`).

use crate::color::Rgb;

use super::{
    IrCutscene, IrFont, IrGround, IrLogic, IrMap, IrMaterial, IrMesh, IrPrefab, IrRoads, IrTexture,
    LIGHT_LEVELS,
};

/// A place where the player can appear (`e_spawn`).
#[derive(Debug, Clone, Copy)]
pub struct IrSpawn {
    /// World position, 16.16 metres.
    pub pos: [i32; 3],
    /// Counter-clockwise `e_angle`, 0 = facing -Z.
    pub yaw: u16,
}

/// One scene: its world, its environment and its spawns.
#[derive(Debug, Clone)]
pub struct IrScene {
    pub name: String,
    pub sky: Rgb,
    /// Colour of full fog (the shade LUT blends towards it).
    pub fog_color: Rgb,
    /// View depths where the fog starts and where it is full, 16.16 metres.
    pub fog_start: i32,
    pub fog_end: i32,
    /// Index into [`IrGame::luts`].
    pub lut: usize,
    pub map: IrMap,
    /// Road graph; empty when the scene has no traffic.
    pub roads: IrRoads,
    /// The default spawn (`start`, else the first one): `e_game_data.spawn_pos`.
    pub spawn: IrSpawn,
    /// Every spawn, alphabetical: `DATA_SPAWN_<SCENE>_<NAME>` is the index.
    pub spawns: Vec<(String, IrSpawn)>,
    /// Follow camera distance, 16.16 metres; 0 = the game's default.
    pub camera_dist: i32,
    /// Unit vector pointing towards the sun, 16.16.
    pub sun_dir: [i32; 3],
    /// Ambient light, 0–255.
    pub ambient: u8,
    /// Its light is not the one of the faces of the meshes.
    pub relight: bool,
}

/// The packed shade LUT (`e_palette.shade` / `rows`, see `palette.rs`): the rows
/// (deduplicated, `ncolors` entries each) and, for each of the `FOG_LEVELS × LIGHT_LEVELS`
/// rows, its offset in `shade`.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ShadeLut {
    pub shade: Vec<u16>,
    pub rows: Vec<u16>,
    pub ncolors: usize,
}

impl ShadeLut {
    /// Row `(fog, light)` as a slice of `ncolors` colours.
    pub fn row(&self, fog: usize, light: usize) -> &[u16] {
        let o = usize::from(self.rows[fog * LIGHT_LEVELS + light]);
        &self.shade[o..o + self.ncolors]
    }
}

/// A shade LUT and the fog colour it blends to.
#[derive(Debug, Clone)]
pub struct IrLut {
    pub fog: Rgb,
    pub lut: ShadeLut,
}

/// A compiled game: everything the C files hold.
#[derive(Debug, Clone)]
pub struct IrGame {
    /// RGB565 palette, always [`PALETTE_SIZE`](super::PALETTE_SIZE) entries; entry 0 is
    /// transparent (holds the sky).
    pub palette: Vec<u16>,
    /// Number of palette entries actually used (the rest are padding).
    pub palette_used: usize,
    /// One shade LUT per distinct fog colour (scenes without fog share the first).
    pub luts: Vec<IrLut>,
    pub textures: Vec<IrTexture>,
    pub materials: Vec<IrMaterial>,
    pub meshes: Vec<IrMesh>,
    pub prefabs: Vec<IrPrefab>,
    /// Terrain materials of every scene (for `data.h` names; cells store the material).
    pub grounds: Vec<IrGround>,
    pub player_prefab: u16,
    /// The prefab of each role of `classes.json` that takes one (`DATA_OBJECT_<ROLE>`).
    pub roles: Vec<(String, Option<u16>)>,
    /// The pools, one per other role (`DATA_POOL_<ROLE>`).
    pub pools: Vec<IrPool>,
    /// `DATA_<KIND>_PROFILE_<NAME>_<FIELD>`.
    pub profiles: Vec<IrProfile>,
    /// The project's font, if it names one.
    pub font: Option<IrFont>,
    /// `(name, text)` in alphabetical order (`DATA_TEXT_<NAME>`).
    pub texts: Vec<(String, String)>,
    /// Cutscenes of the compiled scenes, alphabetical (`DATA_CUTSCENE_<NAME>`).
    pub cutscenes: Vec<IrCutscene>,
    /// Event names of the cutscenes, alphabetical (`DATA_EVENT_<NAME>`).
    pub events: Vec<String>,
    /// The cutscene played when the game starts (`start.cutscene` of its scene).
    pub intro: Option<usize>,
    /// The entities and the gamestates; without entities there is no logic.
    pub logic: IrLogic,
    /// Scenes in alphabetical order (`DATA_SCENE_<NAME>`).
    pub scenes: Vec<IrScene>,
    /// Index of the start scene (`g_game_data`).
    pub start: usize,
}

/// `E_NO_PREFAB`.
pub const NO_PREFAB: u16 = 0xFFFF;

/// The objects a role draws from.
#[derive(Debug, Clone)]
pub struct IrPool {
    pub name: String,
    pub items: Vec<IrPoolItem>,
}

/// An object of a pool.
#[derive(Debug, Clone)]
pub struct IrPoolItem {
    pub object: String,
    pub prefab: u16,
    pub profile: String,
    /// Times it is listed in the pool's picks.
    pub weight: u32,
}

/// The numbers of a profile, for the code of the game.
#[derive(Debug, Clone)]
pub struct IrProfile {
    /// `VEHICLE` or `ACTOR`.
    pub kind: &'static str,
    pub name: String,
    pub values: Vec<(String, i32)>,
}

impl IrGame {
    /// The start scene.
    pub fn start(&self) -> &IrScene {
        &self.scenes[self.start]
    }
}
