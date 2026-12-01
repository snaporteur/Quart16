//! The user interface (`e_ui_data`); `ui.rs` builds it. Fields are those of the C structs.

/// "None" of the 8-bit indices (`E_UI_NONE`).
pub const UI_NONE: u8 = 0xFF;

/// `e_ui_image`.
#[derive(Debug, Clone)]
pub struct IrImage {
    pub name: String,
    pub w: u16,
    pub h: u16,
    pub transparent: bool,
    /// RGB565; entry 0 is never drawn.
    pub palette: Vec<u16>,
    pub texels: Vec<u8>,
}

/// `e_ui_widget`.
#[derive(Debug, Clone)]
pub struct IrWidget {
    pub text: Option<String>,
    pub max: i32,
    pub cond_value: i32,
    pub x: i16,
    pub y: i16,
    pub w: u16,
    pub h: u16,
    pub color: u16,
    pub text_color: u16,
    pub focus_color: u16,
    pub focus_text_color: u16,
    pub ent: u16,
    pub image: u16,
    pub kind: u8,
    pub align: u8,
    pub flags: u8,
    pub value: u8,
    pub cond: u8,
    pub cmp: u8,
    pub nav: [u8; 4],
}

/// `e_ui_panel`.
#[derive(Debug, Clone)]
pub struct IrPanel {
    /// For `DATA_UI_PANEL_<NAME>`.
    pub name: String,
    pub widgets: Vec<IrWidget>,
    pub ent: u16,
    pub menu: bool,
    pub pause: bool,
    pub shown: bool,
    pub background: u8,
    pub color: u16,
    /// `E_BTN_*` bit, 0 without.
    pub open: u16,
}

/// `e_ui_data`, and the names of `data.h`.
#[derive(Debug, Clone, Default)]
pub struct IrUi {
    /// Alphabetical.
    pub panels: Vec<IrPanel>,
    /// The ones the panels use, in the order found.
    pub images: Vec<IrImage>,
    /// The overlays, in the order they are drawn.
    pub overlays: Vec<u8>,
    /// For `DATA_UI_VALUE_<NAME>`.
    pub values: Vec<String>,
}
