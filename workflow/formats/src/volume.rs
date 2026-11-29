//! Volumes of an object: prisms over a convex base (`docs/formats.md` §5.1).
//!
//! The drawn ones (`solid`, `detail`) add their faces to the full mesh; the blocking ones
//! (`solid`, `collision`) and the zones go to the engine (`e_volume`); `occluder` volumes
//! (with the blocking ones) hide what is behind them for the PVS.

use anyhow::{Context, Result, bail};
use serde::{Deserialize, Serialize};
use serde_json::Value;

use super::file::check_name;

/// Tolerance of the coplanarity and convexity checks, in metres.
const VOLUME_EPS: f64 = 1e-6;

/// A volume as written in the file.
#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct VolumeDef {
    /// `solid`, `detail`, `collision`, `zone` or `occluder`.
    pub role: String,
    /// Zones only: `DATA_TAG_<TAG>`.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub tag: Option<String>,
    /// 3 to 8 points `[x, z]` of a convex polygon, metres from the object's origin.
    pub base: Vec<[f64; 2]>,
    /// A height, or one per base point (coplanar).
    pub bottom: Value,
    pub top: Value,
    /// Drawn roles: one material name, or `{ "top", "sides", "bottom" }`; `"none"` hides.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub material: Option<Value>,
    /// Metres per texture repeat (default 2, one repeat per cell like the terrain).
    #[serde(skip_serializing_if = "Option::is_none")]
    pub uv_scale: Option<f64>,
}

/// What a volume does.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Role {
    Solid,
    Detail,
    Collision,
    Zone,
    Occluder,
}

impl Role {
    /// Its faces are part of the object's mesh.
    pub fn drawn(self) -> bool {
        matches!(self, Role::Solid | Role::Detail)
    }
    /// Blocks movement and the ray.
    pub fn blocks(self) -> bool {
        matches!(self, Role::Solid | Role::Collision)
    }
    /// Hides what is behind it for the PVS.
    pub fn occludes(self) -> bool {
        matches!(self, Role::Solid | Role::Collision | Role::Occluder)
    }
}

/// A checked volume in object space: the base counter-clockwise seen from above (the
/// interior is where `(b - a) x (p - a) <= 0` on X/Z), one bottom and top height per point.
#[derive(Debug, Clone, PartialEq)]
pub struct Volume {
    pub role: Role,
    pub tag: Option<String>,
    pub base: Vec<[f64; 2]>,
    pub bottom: Vec<f64>,
    pub top: Vec<f64>,
    /// Materials of the top, the sides and the bottom (`None`: not drawn).
    pub materials: [Option<String>; 3],
    pub uv_scale: f64,
}

/// The plane `(h0, gx, gz)` through `heights` over `base`, with `h = h0 + gx (x - x0) +
/// gz (z - z0)` and `(x0, z0)` the first point; an error when they are not coplanar.
pub fn fit_plane(base: &[[f64; 2]], heights: &[f64]) -> Result<(f64, f64, f64)> {
    let [x0, z0] = base[0];
    let h0 = heights[0];
    if heights.iter().all(|&h| (h - h0).abs() <= VOLUME_EPS) {
        return Ok((h0, 0.0, 0.0));
    }
    // Two edges from point 0 that are not parallel give the plane.
    let n = base.len();
    for i in 1..n {
        for j in i + 1..n {
            let (ax, az, ah) = (base[i][0] - x0, base[i][1] - z0, heights[i] - h0);
            let (bx, bz, bh) = (base[j][0] - x0, base[j][1] - z0, heights[j] - h0);
            let det = ax * bz - az * bx;
            if det.abs() < VOLUME_EPS {
                continue;
            }
            let gx = (ah * bz - az * bh) / det;
            let gz = (ax * bh - ah * bx) / det;
            for k in 0..n {
                let h = h0 + gx * (base[k][0] - x0) + gz * (base[k][1] - z0);
                if (h - heights[k]).abs() > 1e-4 {
                    bail!("the heights {heights:?} are not on one plane");
                }
            }
            return Ok((h0, gx, gz));
        }
    }
    bail!("the base has no area")
}

impl VolumeDef {
    /// Checks the volume and puts it in the [`Volume`] form.
    pub fn check(&self) -> Result<Volume> {
        let role = match self.role.as_str() {
            "solid" => Role::Solid,
            "detail" => Role::Detail,
            "collision" => Role::Collision,
            "zone" => Role::Zone,
            "occluder" => Role::Occluder,
            r => bail!("role {r:?}: use solid, detail, collision, zone or occluder"),
        };
        match (&self.tag, role) {
            (None, Role::Zone) => bail!("a zone needs a \"tag\""),
            (Some(_), r) if r != Role::Zone => bail!("only a zone has a \"tag\""),
            (Some(t), _) => check_name(t).context("tag")?,
            _ => {}
        }
        let (base, bottom, top) = self.prism()?;
        let materials = self.face_materials(role)?;
        let uv_scale = self.uv_scale.unwrap_or(2.0);
        if uv_scale <= 0.0 {
            bail!("uv_scale must be positive");
        }
        Ok(Volume { role, tag: self.tag.clone(), base, bottom, top, materials, uv_scale })
    }

    /// The checked base, counter-clockwise from above, with its bottom and top heights.
    #[allow(clippy::type_complexity)]
    fn prism(&self) -> Result<(Vec<[f64; 2]>, Vec<f64>, Vec<f64>)> {
        let n = self.base.len();
        if !(3..=8).contains(&n) {
            bail!("the base has {n} points, it needs 3 to 8");
        }
        let heights = |v: &Value, what: &str| -> Result<Vec<f64>> {
            match v {
                Value::Number(x) => Ok(vec![x.as_f64().unwrap(); n]),
                Value::Array(a) if a.len() == n => a
                    .iter()
                    .map(|x| x.as_f64().with_context(|| format!("{what}: {x} is not a number")))
                    .collect(),
                _ => bail!("{what} must be a height or one height per base point ({n})"),
            }
        };
        let (mut base, mut bottom, mut top) =
            (self.base.clone(), heights(&self.bottom, "bottom")?, heights(&self.top, "top")?);
        // Signed area on X/Z: negative when counter-clockwise seen from above.
        let area: f64 = (0..n)
            .map(|i| {
                let (a, b) = (base[i], base[(i + 1) % n]);
                a[0] * b[1] - b[0] * a[1]
            })
            .sum();
        if area.abs() < VOLUME_EPS {
            bail!("the base has no area");
        }
        if area > 0.0 {
            // Either direction is accepted; the engine wants counter-clockwise from above.
            base.reverse();
            bottom.reverse();
            top.reverse();
        }
        for i in 0..n {
            let (a, b, c) = (base[i], base[(i + 1) % n], base[(i + 2) % n]);
            let cross = (b[0] - a[0]) * (c[1] - b[1]) - (b[1] - a[1]) * (c[0] - b[0]);
            if cross > VOLUME_EPS {
                bail!("the base {:?} is not convex", self.base);
            }
        }
        if (0..n).any(|i| top[i] < bottom[i] - VOLUME_EPS) {
            bail!("the top is below the bottom");
        }
        fit_plane(&base, &bottom).context("bottom")?;
        fit_plane(&base, &top).context("top")?;
        Ok((base, bottom, top))
    }

    /// The materials of the top, the sides and the bottom of a volume of role `role`.
    fn face_materials(&self, role: Role) -> Result<[Option<String>; 3]> {
        if !role.drawn() {
            if self.material.is_some() || self.uv_scale.is_some() {
                bail!("a {} volume is not drawn: no material", self.role);
            }
            return Ok([None, None, None]);
        }
        let name = |v: &Value| -> Result<Option<String>> {
            match v.as_str() {
                Some("none") => Ok(None),
                Some(s) => Ok(Some(s.to_string())),
                None => bail!("a material is a name, got {v}"),
            }
        };
        match &self.material {
            None => bail!("a drawn volume ({}) needs a \"material\"", self.role),
            Some(v @ Value::String(_)) => {
                let m = name(v)?;
                Ok([m.clone(), m.clone(), m])
            }
            Some(Value::Object(o)) => {
                if let Some(k) =
                    o.keys().find(|k| !["top", "sides", "bottom"].contains(&k.as_str()))
                {
                    bail!("material: unknown face {k:?} (top, sides, bottom)");
                }
                let get = |k: &str| -> Result<Option<String>> { o.get(k).map_or(Ok(None), name) };
                Ok([get("top")?, get("sides")?, get("bottom")?])
            }
            Some(v) => bail!("material must be a name or {{top, sides, bottom}}, got {v}"),
        }
    }
}

/// A triangle of a drawn volume, counter-clockwise seen from outside.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct VolumeTri<'a> {
    pub p: [[f64; 3]; 3],
    /// In texture repeats.
    pub uv: [[f64; 2]; 3],
    pub material: &'a str,
}

impl Volume {
    /// The faces it draws, in object space: the top, the sides, the bottom.
    pub fn triangles(&self) -> Vec<VolumeTri<'_>> {
        let n = self.base.len();
        let p = |i: usize, y: f64| [self.base[i][0], y, self.base[i][1]];
        let s = self.uv_scale;
        let cap_uv = |q: [f64; 3]| [q[0] / s, q[2] / s];
        let mut tris = Vec::new();
        if let Some(material) = &self.materials[0] {
            for i in 1..n - 1 {
                let p = [p(0, self.top[0]), p(i, self.top[i]), p(i + 1, self.top[i + 1])];
                tris.push(VolumeTri { p, uv: p.map(cap_uv), material });
            }
        }
        if let Some(material) = &self.materials[1] {
            let mut along = 0.0;
            for i in 0..n {
                let j = (i + 1) % n;
                let len = ((self.base[j][0] - self.base[i][0]).powi(2)
                    + (self.base[j][1] - self.base[i][1]).powi(2))
                .sqrt();
                let (ab, bb) = (p(i, self.bottom[i]), p(j, self.bottom[j]));
                let (bt, at) = (p(j, self.top[j]), p(i, self.top[i]));
                let uv = |q: [f64; 3], u: f64| [u / s, -q[1] / s];
                let (u0, u1) = (along, along + len);
                let first = [uv(ab, u0), uv(bb, u1), uv(bt, u1)];
                tris.push(VolumeTri { p: [ab, bb, bt], uv: first, material });
                let second = [uv(ab, u0), uv(bt, u1), uv(at, u0)];
                tris.push(VolumeTri { p: [ab, bt, at], uv: second, material });
                along = u1;
            }
        }
        if let Some(material) = &self.materials[2] {
            for i in 1..n - 1 {
                let b = &self.bottom;
                let p = [p(0, b[0]), p(i + 1, b[i + 1]), p(i, b[i])];
                tris.push(VolumeTri { p, uv: p.map(cap_uv), material });
            }
        }
        tris
    }
}
