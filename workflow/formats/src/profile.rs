//! `<name>.vehicle.json`, `<name>.actor.json` and `<name>.weapon.json`: how the vehicles, the
//! actors and the weapons of a pool of the project behave (`docs/formats.md` §3.2). The fields are a table, which the checks, the
//! compiler and the editor's form share.

use std::path::Path;

use anyhow::{Context, Result, bail};
use serde::{Deserialize, Serialize};
use serde_json::Value;

use super::errors::Errors;
use super::file::{FORMAT_VERSION, Ordered, check_header, check_name, read_json};
use super::tree::scan_all;

/// What a pool and its profiles are made of.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum ProfileKind {
    Vehicle,
    Actor,
    Weapon,
}

/// Most objects of a pool of weapons: the game keeps rounds of each for every character
/// (`G_MAX_WEAPONS` of `src/game/g_weapon.h`).
pub const MAX_WEAPONS: usize = 8;

/// How a number is compiled.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Unit {
    /// 16.16, truncated like `E_FX_FRAC`.
    Fixed,
    /// Degrees per second, to angle units per second.
    Degrees,
    /// The radius of a turn in metres, to angle units per metre: `65536 / (2 pi R)`.
    Radius,
    /// Seconds, to 1/64 s, rounded to the nearest (`G_WPN_TICK_HZ`).
    Ticks,
    Int,
}

/// A number of a profile. `name` is the one of the engine's struct unless the unit changes it.
#[derive(Debug, Clone, Copy)]
pub struct Field {
    pub name: &'static str,
    pub unit: Unit,
    /// What it is measured in, for the editor.
    pub measure: &'static str,
    pub min: f64,
    pub max: f64,
    /// The value of a new profile.
    pub new: f64,
}

const fn field(
    name: &'static str,
    unit: Unit,
    measure: &'static str,
    [min, max]: [f64; 2],
    new: f64,
) -> Field {
    Field { name, unit, measure, min, max, new }
}

/// Smallest length that is not 0 in 16.16, with a margin.
const SOME: f64 = 0.01;

const VEHICLE: &[Field] = &[
    field("half_w", Unit::Fixed, "m", [SOME, 8.0], 0.9),
    field("half_l", Unit::Fixed, "m", [SOME, 8.0], 2.1),
    field("height", Unit::Fixed, "m", [SOME, 8.0], 1.4),
    field("probe_half", Unit::Fixed, "m", [SOME, 8.0], 0.8),
    field("max_speed", Unit::Fixed, "m/s", [SOME, 40.0], 14.0),
    field("max_reverse", Unit::Fixed, "m/s", [SOME, 40.0], 4.0),
    field("accel", Unit::Fixed, "m/s2", [SOME, 100.0], 7.0),
    field("brake", Unit::Fixed, "m/s2", [SOME, 100.0], 12.0),
    field("rev_accel", Unit::Fixed, "m/s2", [SOME, 100.0], 5.0),
    field("roll", Unit::Fixed, "m/s2", [0.0, 100.0], 2.5),
    field("drag", Unit::Fixed, "1/m", [0.0, 1.0], 0.02),
    field("steer_rate", Unit::Fixed, "1/s", [SOME, 100.0], 5.0),
    field("turn_radius", Unit::Radius, "m", [1.0, 100.0], 5.0),
    field("yaw_rate_max", Unit::Degrees, "deg/s", [1.0, 360.0], 90.0),
    field("bounce", Unit::Fixed, "", [0.0, 1.0], 0.25),
    field("crush_speed", Unit::Fixed, "m/s", [0.0, 1000.0], 3.0),
    field("crush_kill_speed", Unit::Fixed, "m/s", [0.0, 1000.0], 6.0),
    field("crush_damage", Unit::Int, "per m/s", [0.0, 255.0], 17.0),
];

const ACTOR: &[Field] = &[
    field("half_w", Unit::Fixed, "m", [SOME, 2.0], 0.25),
    field("height", Unit::Fixed, "m", [SOME, 8.0], 1.8),
    field("head", Unit::Fixed, "m", [0.0, 8.0], 1.6),
    field("corpse_length", Unit::Fixed, "m", [0.0, 8.0], 1.8),
    field("walk_speed", Unit::Fixed, "m/s", [0.0, 20.0], 4.0),
    field("run_factor", Unit::Fixed, "", [1.0, 5.0], 1.8),
    field("accel", Unit::Fixed, "m/s2", [SOME, 100.0], 24.0),
    field("jump_speed", Unit::Fixed, "m/s", [0.0, 20.0], 4.5),
    field("turn_rate", Unit::Degrees, "deg/s", [1.0, 720.0], 180.0),
    field("max_health", Unit::Int, "", [1.0, 255.0], 100.0),
];

/// The numbers of `g_weapon_def` (`src/game/g_weapon.h`). The range stays within 32 m, which
/// keeps the products of the aim in 64 bits; twice the period still fits a byte (the attackers
/// of the AI shoot half as often).
const WEAPON: &[Field] = &[
    field("damage", Unit::Int, "per hit", [0.0, 255.0], 25.0),
    field("period", Unit::Ticks, "s", [1.0 / 64.0, 127.0 / 64.0], 0.40625),
    field("max_ammo", Unit::Int, "rounds", [1.0, 65535.0], 120.0),
    field("range", Unit::Fixed, "m", [SOME, 32.0], 20.0),
    field("aim_cone", Unit::Degrees, "deg", [0.0, 89.0], 20.0),
];

/// `E_VEHICLE_CORNER_HALF`: the probes of a vehicle are larger.
const CORNER_HALF: f64 = 0.0625;

impl Field {
    /// The number in the generated data.
    pub fn compiled(&self, v: f64) -> i32 {
        // A hair above, so that what is exact in decimal is not one unit below.
        let cut = |v: f64| (v + 1e-6).floor() as i32;
        match self.unit {
            Unit::Fixed => cut(v * 65536.0),
            Unit::Degrees => cut(v / 360.0 * 65536.0),
            Unit::Radius => cut(10430.0 / v),
            Unit::Ticks => (v * 64.0).round() as i32,
            Unit::Int => v as i32,
        }
    }
}

impl ProfileKind {
    pub const ALL: [Self; 3] = [Self::Vehicle, Self::Actor, Self::Weapon];

    pub fn format(self) -> &'static str {
        match self {
            Self::Vehicle => "tinyengine.vehicle",
            Self::Actor => "tinyengine.actor",
            Self::Weapon => "tinyengine.weapon",
        }
    }

    /// What `classes.json` calls a pool of this kind.
    pub fn pool_name(self) -> &'static str {
        match self {
            Self::Vehicle => "vehicles",
            Self::Actor => "actors",
            Self::Weapon => "weapons",
        }
    }

    /// The names of the objects and texts a profile of this kind may name, besides its
    /// numbers.
    pub fn names(self) -> &'static [&'static str] {
        match self {
            Self::Vehicle => &[],
            Self::Actor => &["corpse"],
            Self::Weapon => &["text", "impact"],
        }
    }

    /// Most objects of a pool of this kind.
    pub fn max_pool(self) -> usize {
        match self {
            Self::Weapon => MAX_WEAPONS,
            _ => super::project::MAX_POOL,
        }
    }

    /// File name suffix.
    pub fn suffix(self) -> &'static str {
        match self {
            Self::Vehicle => ".vehicle.json",
            Self::Actor => ".actor.json",
            Self::Weapon => ".weapon.json",
        }
    }

    /// In the names of the generated constants.
    pub fn macro_name(self) -> &'static str {
        match self {
            Self::Vehicle => "VEHICLE",
            Self::Actor => "ACTOR",
            Self::Weapon => "WEAPON",
        }
    }

    pub fn fields(self) -> &'static [Field] {
        match self {
            Self::Vehicle => VEHICLE,
            Self::Actor => ACTOR,
            Self::Weapon => WEAPON,
        }
    }
}

/// A profile: one value per field of its kind.
#[derive(Debug, Clone, PartialEq, Deserialize, Serialize)]
#[serde(try_from = "Ordered<Value>", into = "Ordered<Value>")]
pub struct Profile {
    pub kind: ProfileKind,
    pub values: Vec<f64>,
    /// The object of a dead actor, instead of the game's.
    pub corpse: Option<String>,
    /// A weapon: the text of the project that names it (menus, HUD).
    pub text: Option<String>,
    /// A weapon: the object left where a shot hits, instead of the game's.
    pub impact: Option<String>,
}

impl TryFrom<Ordered<Value>> for Profile {
    type Error = anyhow::Error;

    fn try_from(file: Ordered<Value>) -> Result<Self> {
        let text = |k: &str| file.get(k).and_then(Value::as_str).unwrap_or_default();
        let found = ProfileKind::ALL.into_iter().find(|k| k.format() == text("format"));
        let kind = found.with_context(|| format!("{:?} is not a profile", text("format")))?;
        let version = file.get("version").and_then(Value::as_u64).unwrap_or(0);
        check_header(text("format"), u32::try_from(version).unwrap_or(0), kind.format())?;
        let known = |k: &str| {
            ["format", "version"].contains(&k)
                || kind.names().contains(&k)
                || kind.fields().iter().any(|f| f.name == k)
        };
        if let Some((k, _)) = file.0.iter().find(|x| !known(&x.0)) {
            bail!("unknown field `{k}`");
        }
        let value = |f: &Field| {
            let v = file.get(f.name).with_context(|| format!("missing field `{}`", f.name))?;
            v.as_f64().with_context(|| format!("{}: {v} is not a number", f.name))
        };
        let name = |k: &str| match file.get(k) {
            None => Ok(None),
            Some(Value::String(s)) => Ok(Some(s.clone())),
            Some(v) => bail!("{k}: {v} is not a name"),
        };
        let values = kind.fields().iter().map(value).collect::<Result<_>>()?;
        let (corpse, text, impact) = (name("corpse")?, name("text")?, name("impact")?);
        Ok(Self { kind, values, corpse, text, impact })
    }
}

impl From<Profile> for Ordered<Value> {
    fn from(p: Profile) -> Self {
        let mut out = vec![
            ("format".to_string(), Value::from(p.kind.format())),
            ("version".to_string(), Value::from(FORMAT_VERSION)),
        ];
        out.extend(p.corpse.map(|c| ("corpse".to_string(), Value::from(c))));
        out.extend(p.text.map(|c| ("text".to_string(), Value::from(c))));
        out.extend(p.impact.map(|c| ("impact".to_string(), Value::from(c))));
        for (f, &v) in p.kind.fields().iter().zip(&p.values) {
            let whole = v.fract() == 0.0 && v.abs() < 1e9;
            let v = if whole { Value::from(v as i64) } else { Value::from(v) };
            out.push((f.name.to_string(), v));
        }
        Ordered(out)
    }
}

impl Profile {
    pub fn new(kind: ProfileKind) -> Self {
        let values = kind.fields().iter().map(|f| f.new).collect();
        Self { kind, values, corpse: None, text: None, impact: None }
    }

    /// Reads a profile. [`Profile::check`] says whether it can be compiled.
    pub fn read(path: &Path) -> Result<Self> {
        read_json(path)
    }

    pub fn get(&self, name: &str) -> f64 {
        let i = self.kind.fields().iter().position(|f| f.name == name);
        i.map_or(0.0, |i| self.values[i])
    }

    /// The ranges, and what `e_vehicles_init` and `e_actors_init` would refuse.
    pub fn check(&self) -> Result<()> {
        for (f, &v) in self.kind.fields().iter().zip(&self.values) {
            if !(f.min..=f.max).contains(&v) {
                bail!("{}: {v} is not in {}..={}", f.name, f.min, f.max);
            }
            if f.unit == Unit::Int && v.fract() != 0.0 {
                bail!("{}: {v} is not an integer", f.name);
            }
        }
        for (k, n) in [("corpse", &self.corpse), ("text", &self.text), ("impact", &self.impact)] {
            if let Some(n) = n {
                check_name(n).context(k)?;
            }
        }
        if self.kind == ProfileKind::Vehicle {
            let [w, l, p] = ["half_w", "half_l", "probe_half"].map(|n| self.get(n));
            if l < w {
                bail!("half_l ({l}) is less than half_w ({w})");
            }
            if p <= CORNER_HALF || p > w {
                bail!("probe_half ({p}) must be above {CORNER_HALF} and at most half_w ({w})");
            }
            let fx = |n: &str, v: f64| {
                let f = VEHICLE.iter().find(|f| f.name == n);
                f.map_or(0, |f| f.compiled(v))
            };
            if fx("half_l", l) > 5 * fx("probe_half", p) {
                bail!("half_l ({l}) is more than 5 x probe_half ({p})");
            }
            if self.get("crush_kill_speed") < self.get("crush_speed") {
                bail!("crush_kill_speed is less than crush_speed");
            }
        }
        Ok(())
    }
}

/// Every profile of the assets folder: the vehicles by name, then the actors.
pub fn load_all(assets: &Path) -> Result<Vec<(String, Profile)>> {
    let mut out = Vec::new();
    let mut errors = Errors::default();
    for kind in ProfileKind::ALL {
        for (name, path) in scan_all(assets, kind.suffix())? {
            let read = || {
                let p = Profile::read(&path)?;
                if p.kind != kind {
                    bail!("\"format\" is not {:?}", kind.format());
                }
                p.check()?;
                Ok(p)
            };
            let r = read().with_context(|| format!("invalid profile {}", path.display()));
            if let Some(p) = errors.take(r) {
                out.push((name, p));
            }
        }
    }
    errors.finish()?;
    Ok(out)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn profiles_are_written_as_they_are_read() {
        for kind in ProfileKind::ALL {
            let mut p = Profile::new(kind);
            p.check().unwrap();
            p.corpse = (kind == ProfileKind::Actor).then(|| "body".into());
            p.text = (kind == ProfileKind::Weapon).then(|| "weapon_gun".into());
            p.impact = (kind == ProfileKind::Weapon).then(|| "spark".into());
            let text = crate::write::to_text(&p).unwrap();
            assert_eq!(serde_json::from_str::<Profile>(&text).unwrap(), p);
        }
    }

    #[test]
    fn numbers_compile_like_the_c_macros() {
        let of = |n: &str, v| VEHICLE.iter().find(|f| f.name == n).unwrap().compiled(v);
        assert_eq!(of("half_w", 0.9), 9 * 65536 / 10);
        assert_eq!(of("half_l", 2.1), 21 * 65536 / 10);
        assert_eq!(of("roll", 2.5), 5 * 65536 / 2);
        assert_eq!(of("turn_radius", 5.0), 10430 / 5);
        assert_eq!(of("yaw_rate_max", 90.0), 0x4000);
        assert_eq!(of("crush_damage", 17.0), 17);
        let weapon = |n: &str, v| WEAPON.iter().find(|f| f.name == n).unwrap().compiled(v);
        assert_eq!(weapon("period", 0.40625), 26);
        assert_eq!(weapon("period", 0.125), 8);
        assert_eq!(weapon("range", 20.0), 20 * 65536);
        assert_eq!(weapon("aim_cone", 12.0), 12 * 65536 / 360);
    }

    #[test]
    fn invalid_profiles_are_refused() {
        let with = |kind: ProfileKind, name: &str, v: f64| {
            let mut p = Profile::new(kind);
            let i = kind.fields().iter().position(|f| f.name == name).unwrap();
            p.values[i] = v;
            format!("{:#}", p.check().unwrap_err())
        };
        use ProfileKind::{Actor, Vehicle, Weapon};
        for (kind, name, v, why) in [
            (Vehicle, "max_speed", 41.0, "max_speed"),
            (Vehicle, "half_l", 4.5, "5 x probe_half"),
            (Vehicle, "half_l", 0.5, "less than half_w"),
            (Vehicle, "probe_half", 0.95, "probe_half"),
            (Vehicle, "crush_kill_speed", 1.0, "crush_kill_speed"),
            (Vehicle, "crush_damage", 1.5, "integer"),
            (Actor, "max_health", 0.0, "max_health"),
            (Actor, "max_health", 256.0, "max_health"),
            (Weapon, "range", 33.0, "range"),
            (Weapon, "period", 2.0, "period"),
            (Weapon, "max_ammo", 0.0, "max_ammo"),
        ] {
            let e = with(kind, name, v);
            assert!(e.contains(why), "{e}");
        }
        let read = |f: &dyn Fn(&mut Ordered<Value>)| {
            let mut o: Ordered<Value> = Profile::new(Vehicle).into();
            f(&mut o);
            format!("{:#}", Profile::try_from(o).unwrap_err())
        };
        assert!(read(&|o| drop(o.0.pop())).contains("missing field `crush_damage`"));
        assert!(read(&|o| o.0.push(("wings".into(), 1.into()))).contains("unknown field"));
        assert!(read(&|o| o.0.push(("corpse".into(), "a".into()))).contains("unknown field"));
        assert!(read(&|o| o.0[1].1 = 2.into()).contains("not supported"));
        assert!(read(&|o| o.0[0].1 = "x".into()).contains("not a profile"));
    }
}
