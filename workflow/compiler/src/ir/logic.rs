//! The entities and the gamestates (`e_logic_data`); `logic.rs` builds them. Fields are those of
//! the C structs of the same name.

/// "None" of the 16-bit indices (`E_LOGIC_NONE`).
pub const LOGIC_NONE: u16 = 0xFFFF;

/// `e_ent`.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct IrEnt {
    /// `<scene>_<id>`, for `DATA_ENT_<SCENE>_<ID>`.
    pub name: String,
    pub pos: [i32; 3],
    pub yaw: u16,
    pub instance: u16,
    pub first_key: u16,
    pub first_output: u16,
    pub slot: u16,
    pub group: u16,
    pub cls: u8,
    pub scene: u8,
    pub noutputs: u8,
    pub flags: u8,
}

/// `e_ent_output`.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct IrOutput {
    pub param: i32,
    pub delay: i32,
    pub target: u16,
    pub once: u16,
    pub output: u8,
    pub input: u8,
    pub to: u8,
    pub flags: u8,
}

/// `e_loadgroup`.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct IrGroup {
    /// `<scene>_<name>`, for `DATA_GROUP_<SCENE>_<NAME>`.
    pub name: String,
    pub first_ent: u16,
    pub nents: u16,
    pub scene: u8,
    pub start_loaded: bool,
}

/// `e_gs_rule`.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct IrRule {
    pub time: i32,
    pub arg: u16,
    pub kind: u8,
    /// First index and count, like every pair below.
    pub conds: (u16, u8),
    pub actions: (u16, u8),
}

/// `e_gs_cond`.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct IrCond {
    pub value: i32,
    pub index: u16,
    pub op: u8,
    pub cmp: u8,
}

/// `e_gs_action`.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct IrAction {
    pub value: i32,
    pub delay: i32,
    pub target: u16,
    pub op: u8,
    pub input: u8,
    pub to: u8,
}

/// `e_gs_state`.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct IrState {
    pub name: String,
    pub rules: (u16, u8),
    pub enter: (u16, u8),
    pub exit: (u16, u8),
    pub groups: (u16, u8),
    pub data: (u16, u8),
    pub run: u16,
}

/// `e_gs_machine`.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct IrMachine {
    pub name: String,
    pub states: (u16, u8),
    pub rules: (u16, u8),
    pub groups: (u16, u8),
    pub data: (u16, u8),
    pub vars: (u16, u8),
    pub start: u16,
}

/// `e_logic_data`, and the names of `data.h`.
#[derive(Debug, Clone, Default)]
pub struct IrLogic {
    pub ents: Vec<IrEnt>,
    /// How many of them, the last ones, are panels and buttons.
    pub ui_ents: usize,
    pub outputs: Vec<IrOutput>,
    pub keys: Vec<i32>,
    pub groups: Vec<IrGroup>,
    pub machines: Vec<IrMachine>,
    pub states: Vec<IrState>,
    pub rules: Vec<IrRule>,
    pub conds: Vec<IrCond>,
    pub actions: Vec<IrAction>,
    /// `(value, key)`.
    pub data: Vec<(i32, u8)>,
    pub lists: Vec<u16>,
    /// `(name, initial value)`.
    pub vars: Vec<(String, i32)>,
    pub slots: Vec<u16>,
    pub roots: Vec<u16>,
    pub nonce: u16,
    pub flags: Vec<String>,
    /// `<machine>_<result>`.
    pub results: Vec<String>,
    /// Engine names, checked against the C enums: `(C constant, value)`.
    pub engine: Vec<(String, usize)>,
    /// The game's `DATA_*` constants about classes: `(name, value)`.
    pub defines: Vec<(String, usize)>,
    /// The texts written in parameters (`docs/formats.md` §9.2), cut into lines: the game's
    /// texts after the project's, without a name.
    pub lines: Vec<String>,
}
