//! `<name>.ui.json`: a panel of the user interface, a menu or an overlay (`docs/formats.md` §11),
//! and the images it shows (`<name>.image.png`).

use std::path::Path;

use anyhow::{Context, Result, bail};
use serde::{Deserialize, Serialize};

use super::errors::Errors;
use super::file::{FORMAT_VERSION, check_header, check_name, is_false, read_json};
use super::scene::Output;
use super::tree::scan_all;

/// `format` value of a panel.
pub const UI_FORMAT: &str = "tinyengine.ui";

/// File name suffix of a panel.
pub const UI_SUFFIX: &str = ".ui.json";

/// What the names of the panels start with, where an entity is named: no scene may be called so.
pub const UI_PREFIX: &str = "ui";

/// The classes of a panel and of a button (the engine's `classes.json`).
pub const PANEL_CLASS: &str = "ui_panel";
pub const BUTTON_CLASS: &str = "ui_button";

/// Limits of `core/e_config.h`.
pub const MAX_PANELS: usize = 32;
pub const MAX_WIDGETS: usize = 64;
pub const MAX_VALUES: usize = 32;

/// The screen, in pixels (`E_SCREEN_W`, `E_SCREEN_H`).
pub const SCREEN: [i32; 2] = [320, 222];

/// The buttons that can open a menu, in the order of `E_BTN_*`.
pub const BUTTONS: [&str; 12] =
    ["UP", "DOWN", "LEFT", "RIGHT", "A", "B", "X", "Y", "L", "R", "START", "SELECT"];

/// The comparisons of `visible`, in the order of `E_GS_EQ`...
pub const COMPARISONS: [&str; 6] = ["==", "!=", "<", "<=", ">", ">="];

#[derive(Debug, Clone, Copy, PartialEq, Eq, Deserialize, Serialize)]
#[serde(rename_all = "lowercase")]
pub enum PanelType {
    /// Takes the buttons; has a focus.
    Menu,
    /// Drawn over the game, which goes on and keeps the buttons.
    Overlay,
}

/// What a menu draws behind its widgets.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq, Deserialize, Serialize)]
#[serde(rename_all = "lowercase")]
pub enum Background {
    #[default]
    None,
    /// The game, darker.
    Dim,
    /// One colour: the game is not drawn at all.
    Opaque,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Deserialize, Serialize)]
#[serde(rename_all = "lowercase")]
pub enum WidgetType {
    Rect,
    Text,
    Image,
    Bar,
    Button,
}

impl WidgetType {
    pub const ALL: [Self; 5] = [Self::Rect, Self::Text, Self::Image, Self::Bar, Self::Button];

    pub fn name(self) -> &'static str {
        match self {
            Self::Rect => "rect",
            Self::Text => "text",
            Self::Image => "image",
            Self::Bar => "bar",
            Self::Button => "button",
        }
    }

    /// Whether `size` goes with it; the others have their content's.
    pub fn has_size(self) -> bool {
        matches!(self, Self::Rect | Self::Bar | Self::Button)
    }
}

/// Where the text is from `pos`, for a text.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq, Deserialize, Serialize)]
#[serde(rename_all = "lowercase")]
pub enum Align {
    #[default]
    Left,
    Center,
    Right,
}

/// "Only there while `value op to`".
#[derive(Debug, Clone, PartialEq, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct Visible {
    pub value: String,
    #[serde(default = "equal", skip_serializing_if = "is_equal")]
    pub op: String,
    pub to: i32,
}

fn equal() -> String {
    "==".into()
}

fn is_equal(s: &String) -> bool {
    s == "=="
}

fn is_default<T: Default + PartialEq>(x: &T) -> bool {
    *x == T::default()
}

/// A piece of a panel, drawn in the order of the file.
#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct Widget {
    #[serde(rename = "type")]
    pub kind: WidgetType,
    /// A button's name, unique in its panel.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub id: Option<String>,
    /// Pixels: the top left corner, but for an aligned text (its middle or its right).
    pub pos: [i32; 2],
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub size: Option<[i32; 2]>,
    /// Text, button: `{value}`, `{@value}` (the text it numbers) and `{text:name}` are replaced.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub text: Option<String>,
    #[serde(default, skip_serializing_if = "is_default")]
    pub align: Align,
    /// Rect, bar: what fills it. Text, button: what is behind it, nothing without.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub color: Option<String>,
    /// Text, button (white without). Bar: what is behind it, nothing without.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub text_color: Option<String>,
    /// The two colours of a button that has the focus.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub focus_color: Option<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub focus_text_color: Option<String>,
    /// Rect: darkens what is behind it instead of filling it.
    #[serde(default, skip_serializing_if = "is_false")]
    pub dim: bool,
    /// Image: `<image>.image.png`.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub image: Option<String>,
    /// Bar: the value it shows, full at `max`.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub value: Option<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub max: Option<i32>,
    /// Button: starts disabled.
    #[serde(default, skip_serializing_if = "is_false")]
    pub disabled: bool,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub visible: Option<Visible>,
    /// Button.
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub outputs: Vec<Output>,
}

impl Widget {
    /// A new widget of a type, at `pos`, as the editor adds it. An image has no name yet.
    pub fn new(kind: WidgetType, pos: [i32; 2], size: [i32; 2]) -> Self {
        let color = |c: &str| Some(c.to_string());
        let mut w = Self {
            kind,
            id: None,
            pos,
            size: kind.has_size().then_some(size),
            text: None,
            align: Align::Left,
            color: None,
            text_color: None,
            focus_color: None,
            focus_text_color: None,
            dim: false,
            image: None,
            value: None,
            max: None,
            disabled: false,
            visible: None,
            outputs: Vec::new(),
        };
        match kind {
            WidgetType::Rect => w.color = color("#202030"),
            WidgetType::Text => w.text = Some("Text".into()),
            WidgetType::Image => w.image = Some(String::new()),
            WidgetType::Bar => {
                w.color = color("#40c040");
                w.text_color = color("#202020");
                w.value = Some(String::new());
                w.max = Some(100);
            }
            WidgetType::Button => {
                w.text = Some("Button".into());
                w.color = color("#303040");
                w.focus_color = color("#f0c040");
                w.focus_text_color = color("#000000");
            }
        }
        w
    }

    fn check(&self) -> Result<()> {
        use WidgetType::*;
        let k = self.kind;
        let given = [
            ("id", self.id.is_some(), k == Button),
            ("size", self.size.is_some(), k.has_size()),
            ("text", self.text.is_some(), matches!(k, Text | Button)),
            ("align", self.align != Align::Left, k == Text),
            ("color", self.color.is_some(), k != Image),
            ("text_color", self.text_color.is_some(), matches!(k, Text | Bar | Button)),
            ("focus_color", self.focus_color.is_some(), k == Button),
            ("focus_text_color", self.focus_text_color.is_some(), k == Button),
            ("dim", self.dim, k == Rect),
            ("image", self.image.is_some(), k == Image),
            ("value", self.value.is_some(), k == Bar),
            ("max", self.max.is_some(), k == Bar),
            ("disabled", self.disabled, k == Button),
            ("outputs", !self.outputs.is_empty(), k == Button),
        ];
        if let Some((name, ..)) = given.iter().find(|(_, set, ok)| *set && !ok) {
            bail!("`{name}` does not go with a {}", k.name());
        }
        let need = |name: &str, there: bool| {
            if there { Ok(()) } else { bail!("a {} needs `{name}`", k.name()) }
        };
        match k {
            Rect => need("color", self.color.is_some() || self.dim)?,
            Text => need("text", self.text.is_some())?,
            Image => need("image", self.image.is_some())?,
            Bar => {
                need("color", self.color.is_some())?;
                need("value", self.value.is_some())?;
                if self.max.unwrap_or(0) < 1 {
                    bail!("a bar needs a `max` of 1 or more");
                }
            }
            Button => {
                check_name(self.id.as_deref().context("a button needs an `id`")?)?;
                need("text", self.text.is_some())?;
            }
        }
        if k.has_size() {
            let s = self.size.with_context(|| format!("a {} needs a `size`", k.name()))?;
            if (0..2).any(|i| !(1..=SCREEN[i]).contains(&s[i])) {
                bail!("size {s:?} is not in 1..={SCREEN:?}");
            }
        }
        if self.pos.iter().any(|p| !(-1024..=1024).contains(p)) {
            bail!("pos {:?} is too far from the screen", self.pos);
        }
        for c in [&self.color, &self.text_color, &self.focus_color, &self.focus_text_color]
            .into_iter()
            .flatten()
        {
            check_color(c)?;
        }
        if let Some(v) = &self.visible
            && !COMPARISONS.contains(&v.op.as_str())
        {
            bail!("unknown comparison {:?}", v.op);
        }
        Ok(())
    }
}

fn check_color(c: &str) -> Result<()> {
    let hex = c.strip_prefix('#').filter(|h| h.len() == 6);
    if !hex.is_some_and(|h| h.bytes().all(|b| b.is_ascii_hexdigit())) {
        bail!("invalid colour {c:?}: expected #rrggbb");
    }
    Ok(())
}

/// A panel file.
#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct Panel {
    pub format: String,
    pub version: u32,
    #[serde(rename = "type")]
    pub kind: PanelType,
    /// Menu: the game stands still while it is there.
    #[serde(default = "yes", skip_serializing_if = "is_yes")]
    pub pause: bool,
    #[serde(default, skip_serializing_if = "is_default")]
    pub background: Background,
    /// The colour of an opaque background (black without).
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub color: Option<String>,
    /// Menu: the button that shows it while there is no other.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub open: Option<String>,
    /// There from the start.
    #[serde(default, skip_serializing_if = "is_false")]
    pub shown: bool,
    /// Overlay: the ones with a smaller number are drawn first.
    #[serde(default, skip_serializing_if = "is_default")]
    pub order: i32,
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub outputs: Vec<Output>,
    #[serde(default)]
    pub widgets: Vec<Widget>,
}

fn yes() -> bool {
    true
}

fn is_yes(b: &bool) -> bool {
    *b
}

impl Panel {
    pub fn new(kind: PanelType) -> Self {
        Self {
            format: UI_FORMAT.into(),
            version: FORMAT_VERSION,
            kind,
            pause: true,
            background: Background::None,
            color: None,
            open: None,
            shown: false,
            order: 0,
            outputs: Vec::new(),
            widgets: Vec::new(),
        }
    }

    /// Reads and checks a panel alone.
    pub fn read(path: &Path) -> Result<Self> {
        let p: Self = read_json(path)?;
        p.check().with_context(|| format!("invalid panel {}", path.display()))?;
        Ok(p)
    }

    pub fn check(&self) -> Result<()> {
        check_header(&self.format, self.version, UI_FORMAT)?;
        match self.kind {
            PanelType::Menu => {
                if self.order != 0 {
                    bail!("`order` is for overlays");
                }
            }
            PanelType::Overlay => {
                if !self.pause || self.background != Background::None || self.open.is_some() {
                    bail!("`pause`, `background` and `open` are for menus");
                }
                if self.widgets.iter().any(|w| w.kind == WidgetType::Button) {
                    bail!("an overlay has no buttons: make it a menu");
                }
            }
        }
        match (&self.color, self.background) {
            (Some(c), Background::Opaque) => check_color(c)?,
            (Some(_), _) => bail!("`color` goes with an opaque background"),
            _ => {}
        }
        if let Some(b) = &self.open
            && !BUTTONS.contains(&b.as_str())
        {
            bail!("unknown button {b:?} (known: {})", BUTTONS.join(", "));
        }
        if self.widgets.len() > MAX_WIDGETS {
            bail!("{} widgets, more than {MAX_WIDGETS}", self.widgets.len());
        }
        let mut errors = Errors::default();
        for (i, w) in self.widgets.iter().enumerate() {
            let twice = w.id.is_some() && self.widgets[..i].iter().any(|o| o.id == w.id);
            let r =
                if twice { Err(anyhow::anyhow!("there are two {:?}", w.id)) } else { w.check() };
            errors.take(r.with_context(|| format!("widget {}", i + 1)));
        }
        errors.finish()
    }

    pub fn buttons(&self) -> impl Iterator<Item = &Widget> {
        self.widgets.iter().filter(|w| w.kind == WidgetType::Button)
    }
}

/// Every panel of the assets folder, by name.
pub fn load_all(assets: &Path) -> Result<Vec<(String, Panel)>> {
    let files = scan_all(assets, UI_SUFFIX)?;
    if files.len() > MAX_PANELS {
        bail!("too many panels ({}, max {MAX_PANELS})", files.len());
    }
    let mut errors = Errors::default();
    let mut out = Vec::new();
    for (name, path) in files {
        if let Some(p) = errors.take(Panel::read(&path)) {
            out.push((name, p));
        }
    }
    errors.finish()?;
    Ok(out)
}

/// A part of the text of a widget.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Piece {
    Text(String),
    /// `{name}`: a value, as a number.
    Value(String),
    /// `{@name}`: the text of the project that a value numbers.
    ValueText(String),
    /// `{text:name}`: a text of the project.
    Named(String),
    /// `{@}`: the text the panel was last shown with (the parameter of its input `Show`).
    Shown,
}

/// Cuts the text of a widget; a lone `{` is an error.
pub fn pieces(text: &str) -> Result<Vec<Piece>> {
    let mut out = Vec::new();
    let mut rest = text;
    while let Some((head, tail)) = rest.split_once('{') {
        if !head.is_empty() {
            out.push(Piece::Text(head.into()));
        }
        let (name, after) =
            tail.split_once('}').with_context(|| format!("{text:?}: `{{` without `}}`"))?;
        if name == "@" {
            out.push(Piece::Shown);
            rest = after;
            continue;
        }
        let (piece, name) = if let Some(n) = name.strip_prefix('@') {
            (Piece::ValueText(n.into()), n)
        } else if let Some(n) = name.strip_prefix("text:") {
            (Piece::Named(n.into()), n)
        } else {
            (Piece::Value(name.into()), name)
        };
        check_name(name).with_context(|| format!("text {text:?}"))?;
        out.push(piece);
        rest = after;
    }
    if !rest.is_empty() {
        out.push(Piece::Text(rest.into()));
    }
    Ok(out)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn panel(body: &str) -> Result<Panel> {
        let p: Panel =
            serde_json::from_str(&format!(r#"{{"format":"tinyengine.ui","version":1,{body}}}"#))?;
        p.check()?;
        Ok(p)
    }

    #[test]
    fn panels_are_read_and_written_back() {
        let p = panel(
            r##""type":"menu","pause":false,"background":"opaque","color":"#102030","open":"SELECT",
            "widgets":[{"type":"button","id":"a","pos":[1,2],"size":[30,12],"text":"Go {x}",
              "visible":{"value":"x","op":">","to":1},
              "outputs":[{"on":"OnPressed","target":"!self","input":"Disable"}]},
              {"type":"text","pos":[1,2],"text":"t","align":"center"}]"##,
        )
        .unwrap();
        let text = serde_json::to_string(&p).unwrap();
        let again: Panel = serde_json::from_str(&text).unwrap();
        assert_eq!(serde_json::to_string(&again).unwrap(), text);
        assert!(!text.contains("null") && !text.contains("disabled"));
        for kind in WidgetType::ALL {
            let mut w = Widget::new(kind, [0, 0], [10, 10]);
            if kind == WidgetType::Button {
                w.id = Some("b".into());
            }
            w.check().unwrap();
        }
    }

    #[test]
    fn invalid_panels_are_refused() {
        let button = r#"{"type":"button","id":"a","pos":[0,0],"size":[9,9],"text":"a"}"#;
        for (body, why) in [
            (format!(r#""type":"overlay","widgets":[{button}]"#), "no buttons"),
            (format!(r#""type":"menu","widgets":[{button},{button}]"#), "two"),
            (r#""type":"overlay","open":"A""#.into(), "for menus"),
            (r#""type":"menu","order":1"#.into(), "for overlays"),
            (r#""type":"menu","open":"Q""#.into(), "unknown button"),
            (r##""type":"menu","color":"#000000""##.into(), "opaque"),
            (r#""type":"menu","widgets":[{"type":"rect","pos":[0,0],"size":[9,9]}]"#.into(), "color"),
            (r#""type":"menu","widgets":[{"type":"text","pos":[0,0],"text":"a","size":[1,1]}]"#.into(), "does not go"),
            (r##""type":"menu","widgets":[{"type":"rect","pos":[0,0],"size":[0,9],"color":"#000000"}]"##.into(), "not in"),
            (r##""type":"menu","widgets":[{"type":"rect","pos":[0,0],"size":[9,9],"color":"red"}]"##.into(), "invalid colour"),
        ] {
            let e = format!("{:#}", panel(&body).unwrap_err());
            assert!(e.contains(why), "{e}");
        }
    }

    #[test]
    fn texts_are_cut() {
        let t = |s: &str| Piece::Text(s.into());
        assert_eq!(
            pieces("Vie {hp} {@w}{text:a}").unwrap(),
            [
                t("Vie "),
                Piece::Value("hp".into()),
                t(" "),
                Piece::ValueText("w".into()),
                Piece::Named("a".into())
            ]
        );
        assert!(pieces("").unwrap().is_empty());
        assert!(pieces("a {b").is_err() && pieces("{B}").is_err());
    }
}
