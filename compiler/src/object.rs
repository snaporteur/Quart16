//! `objects/<name>.object.json` → the meshes of one prefab (`docs/formats.md` §5).
//!
//! This compiler reads `lod`, `meshes`, `far_mesh` and `volumes`. `attachments` is
//! accepted only empty, and `character` not at all: they come with step 6 of
//! `docs/formats.md` §10.
//!
//! Volumes ([`Volume`]) are prisms over a convex base: the drawn ones (`solid`, `detail`)
//! add their faces to the full mesh after the meshes; the blocking ones (`solid`,
//! `collision`) and the zones go to the engine (`e_volume`), and `occluder` volumes (with
//! the blocking ones) hide what is behind them for the PVS.
//!
//! Every mesh of an object is merged into its full mesh, in order. Each face is a convex
//! polygon, counter-clockwise seen from outside, triangulated as a fan around its first vertex
//! (`v[0], v[i], v[i + 1]`). Texture coordinates are in texture repeats, `[0, 0]` the top left
//! corner of the image and `v` growing downward.

use std::collections::{BTreeSet, HashMap};
use std::path::Path;

use anyhow::{Context, Result, bail};
use serde::Deserialize;

use crate::color::Rgb;
use crate::ir::{DRAW_DISTANCE_M, IrMesh, MAT_NO_FOG, MAT_UNLIT, MaterialKind};
use crate::library::Library;
use crate::mesh::{self, Lighting, RawTri};
use crate::project::{Material, check_header};

/// `format` value of an object file.
pub const OBJECT_FORMAT: &str = "tinyengine.object";

/// Widest object footprint (X or Z extent of its full mesh) without a warning, in metres.
pub const MAX_OBJECT_SIZE_M: f64 = 16.0;

#[derive(Debug, Clone, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Object {
    pub format: String,
    pub version: u32,
    /// `[full, far, impostor]` maximum LOD depths in metres (increasing, the last at most the
    /// draw distance). Beyond the last one the instance is hidden.
    #[serde(default = "default_lod")]
    pub lod: [f64; 3],
    /// The far LOD mesh, drawn from `lod[0]` to `lod[1]`: absent (a generated box when the
    /// full mesh has more than [`BOX_LOD_MIN_TRIS`] triangles and `lod[1] > lod[0]`),
    /// `"none"` (no far mesh: the impostor level starts at `lod[0]`), or an authored mesh
    /// inside the full mesh's bounds.
    #[serde(default)]
    pub far_mesh: Option<serde_json::Value>,
    #[serde(default)]
    pub meshes: Vec<MeshDef>,
    #[serde(default)]
    pub volumes: Vec<VolumeDef>,
    /// Not in this version yet (docs/formats.md §10, step 6): must be empty.
    #[serde(default)]
    pub attachments: Vec<serde_json::Value>,
    /// A limbed character: its meshes are grouped in rigid parts (docs/formats.md §5.5).
    pub character: Option<CharacterDef>,
    /// Sprites drawn at the impostor level instead of a box (docs/formats.md §5.3).
    pub impostor: Option<ImpostorDef>,
}

#[derive(Debug, Clone, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct CharacterDef {
    /// Parents before their children.
    pub parts: Vec<PartDef>,
    #[serde(default)]
    pub animations: Vec<AnimDef>,
}

#[derive(Debug, Clone, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct ImpostorDef {
    /// Sprite size in texels: powers of two, 8 to 64 wide, 8 to 128 high (default 16 x 32).
    #[serde(default = "default_sprite")]
    pub size: [u32; 2],
    /// Directions around the character: 4, 8 or 16 (default 8).
    #[serde(default = "default_dirs")]
    pub directions: u32,
    /// Store half the directions and mirror the others (a symmetric character).
    #[serde(default)]
    pub mirror: bool,
    /// The poses; default: the rest pose only.
    #[serde(default)]
    pub frames: Vec<FrameDef>,
}

fn default_sprite() -> [u32; 2] {
    [16, 32]
}
fn default_dirs() -> u32 {
    8
}

#[derive(Debug, Clone, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct FrameDef {
    /// An animation of the object's character, or none for the rest pose.
    pub animation: Option<String>,
    /// Seconds into it.
    #[serde(default)]
    pub t: f64,
}

#[derive(Debug, Clone, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct PartDef {
    pub name: String,
    /// The part it follows, or none for a root.
    pub parent: Option<String>,
    /// The point it turns around, metres from the character's origin.
    pub joint: [f64; 3],
    /// Name of one of the object's meshes (measured from the character's origin).
    pub mesh: String,
}

#[derive(Debug, Clone, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct AnimDef {
    pub name: String,
    /// Seconds (at most 65).
    pub duration: f64,
    #[serde(default, rename = "loop")]
    pub looping: bool,
    pub keys: Vec<KeyDef>,
}

#[derive(Debug, Clone, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct KeyDef {
    /// Seconds from the start, increasing.
    pub t: f64,
    /// `[pitch, yaw, roll]` in degrees per part name; a part left out is at rest (0, 0, 0).
    #[serde(default)]
    pub angles: std::collections::BTreeMap<String, [f64; 3]>,
}

impl ImpostorDef {
    /// Checks the sprite settings; `animations` are the object's character animations
    /// (empty without a character).
    pub fn check(&self, animations: &[AnimDef]) -> Result<()> {
        let [w, h] = self.size;
        if !w.is_power_of_two()
            || !h.is_power_of_two()
            || !(8..=64).contains(&w)
            || !(8..=128).contains(&h)
        {
            bail!("size {w}x{h}: powers of two, 8 to 64 wide and 8 to 128 high");
        }
        if ![4, 8, 16].contains(&self.directions) {
            bail!("directions must be 4, 8 or 16");
        }
        for f in &self.frames {
            if let Some(a) = &f.animation {
                let anim = animations.iter().find(|x| &x.name == a).with_context(|| {
                    format!("frame: no animation is named {a:?} (only a character has animations)")
                })?;
                if !(0.0..=anim.duration).contains(&f.t) {
                    bail!("frame {a:?}: t must be within its duration");
                }
            }
        }
        Ok(())
    }
}

/// Most parts of a character (`E_CHARACTER_MAX_PARTS`).
pub const MAX_PARTS: usize = 16;

impl CharacterDef {
    /// Checks the skeleton and the animations against the object's meshes; returns the
    /// parent index of each part (255 for a root).
    pub fn check(&self, meshes: &[MeshDef]) -> Result<Vec<u8>> {
        let n = self.parts.len();
        if n == 0 || n > MAX_PARTS {
            bail!("a character has 1 to {MAX_PARTS} parts, got {n}");
        }
        let mut parents = Vec::new();
        let mut used = std::collections::HashSet::new();
        for (i, p) in self.parts.iter().enumerate() {
            crate::project::check_name(&p.name).with_context(|| format!("part {i}"))?;
            if self.parts[..i].iter().any(|q| q.name == p.name) {
                bail!("two parts are named {:?}", p.name);
            }
            parents.push(match &p.parent {
                None => 255,
                Some(q) => self.parts[..i].iter().position(|x| x.name == *q).with_context(|| {
                    format!("part {:?}: its parent {q:?} must be a part listed before it", p.name)
                })? as u8,
            });
            if !meshes.iter().any(|m| m.name == p.mesh) {
                bail!("part {:?}: mesh {:?} is not in \"meshes\"", p.name, p.mesh);
            }
            if !used.insert(p.mesh.as_str()) {
                bail!("mesh {:?} belongs to two parts", p.mesh);
            }
        }
        if let Some(m) = meshes.iter().find(|m| !used.contains(m.name.as_str())) {
            bail!("mesh {:?} belongs to no part (every mesh of a character is a part)", m.name);
        }
        let mut names = std::collections::HashSet::new();
        for a in &self.animations {
            let ctx = || format!("animation {:?}", a.name);
            crate::project::check_name(&a.name).with_context(ctx)?;
            if !names.insert(a.name.as_str()) {
                bail!("two animations are named {:?}", a.name);
            }
            if !(a.duration > 0.0 && a.duration <= 65.0) {
                bail!("{}: duration must be in (0, 65] seconds", ctx());
            }
            if a.keys.is_empty() {
                bail!("{}: needs at least one key", ctx());
            }
            for (k, key) in a.keys.iter().enumerate() {
                if !(0.0..=a.duration).contains(&key.t) || (k > 0 && key.t <= a.keys[k - 1].t) {
                    bail!("{}: key times must increase within 0..=duration", ctx());
                }
                if let Some(p) =
                    key.angles.keys().find(|p| !self.parts.iter().any(|q| &q.name == *p))
                {
                    bail!("{}: no part is named {p:?}", ctx());
                }
            }
        }
        Ok(parents)
    }
}

/// A volume as written in the file (docs/formats.md §5.1).
#[derive(Debug, Clone, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct VolumeDef {
    /// `solid`, `detail`, `collision`, `zone` or `occluder`.
    pub role: String,
    /// Zones only: `DATA_TAG_<TAG>`.
    pub tag: Option<String>,
    /// 3 to 8 points `[x, z]` of a convex polygon, metres from the object's origin.
    pub base: Vec<[f64; 2]>,
    /// A height, or one per base point (coplanar).
    pub bottom: serde_json::Value,
    pub top: serde_json::Value,
    /// Drawn roles: one material name, or `{ "top", "sides", "bottom" }`; `"none"` hides.
    pub material: Option<serde_json::Value>,
    /// Metres per texture repeat (default 2, one repeat per cell like the terrain).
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
    pub fn drawn(self) -> bool {
        matches!(self, Role::Solid | Role::Detail)
    }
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

/// Tolerance of the coplanarity and convexity checks, in metres.
const VOLUME_EPS: f64 = 1e-6;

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
            (Some(t), _) => crate::project::check_name(t).context("tag")?,
            _ => {}
        }
        let n = self.base.len();
        if !(3..=8).contains(&n) {
            bail!("the base has {n} points, it needs 3 to 8");
        }
        let heights = |v: &serde_json::Value, what: &str| -> Result<Vec<f64>> {
            match v {
                serde_json::Value::Number(x) => Ok(vec![x.as_f64().unwrap(); n]),
                serde_json::Value::Array(a) if a.len() == n => a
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
        let materials = if role.drawn() {
            let name = |v: &serde_json::Value| -> Result<Option<String>> {
                match v.as_str() {
                    Some("none") => Ok(None),
                    Some(s) => Ok(Some(s.to_string())),
                    None => bail!("a material is a name, got {v}"),
                }
            };
            match &self.material {
                None => bail!("a drawn volume ({}) needs a \"material\"", self.role),
                Some(v @ serde_json::Value::String(_)) => {
                    let m = name(v)?;
                    [m.clone(), m.clone(), m]
                }
                Some(serde_json::Value::Object(o)) => {
                    if let Some(k) =
                        o.keys().find(|k| !["top", "sides", "bottom"].contains(&k.as_str()))
                    {
                        bail!("material: unknown face {k:?} (top, sides, bottom)");
                    }
                    let get =
                        |k: &str| -> Result<Option<String>> { o.get(k).map_or(Ok(None), name) };
                    [get("top")?, get("sides")?, get("bottom")?]
                }
                Some(v) => bail!("material must be a name or {{top, sides, bottom}}, got {v}"),
            }
        } else {
            if self.material.is_some() || self.uv_scale.is_some() {
                bail!("a {} volume is not drawn: no material", self.role);
            }
            [None, None, None]
        };
        let uv_scale = self.uv_scale.unwrap_or(2.0);
        if uv_scale <= 0.0 {
            bail!("uv_scale must be positive");
        }
        Ok(Volume { role, tag: self.tag.clone(), base, bottom, top, materials, uv_scale })
    }
}

/// The faces of a drawn volume, as raw triangles in object space.
pub fn volume_triangles(
    v: &Volume,
    mats: &mut Materials,
    lib: &mut Library,
) -> Result<Vec<RawTri>> {
    let n = v.base.len();
    let p = |i: usize, y: f64| [v.base[i][0], y, v.base[i][1]];
    let mut tris = Vec::new();
    let mut push = |pts: [[f64; 3]; 3], uvs: [[f64; 2]; 3], m: &str| -> Result<()> {
        let (material, tex) = mats.get(m, lib)?;
        let uv = tex.map(|size| (uvs, size));
        tris.push(RawTri { p: pts, uv, material });
        Ok(())
    };
    let s = v.uv_scale;
    let cap_uv = |q: [f64; 3]| [q[0] / s, q[2] / s];
    if let Some(m) = &v.materials[0] {
        for i in 1..n - 1 {
            let q = [p(0, v.top[0]), p(i, v.top[i]), p(i + 1, v.top[i + 1])];
            push(q, q.map(cap_uv), m)?;
        }
    }
    if let Some(m) = &v.materials[1] {
        let mut along = 0.0;
        for i in 0..n {
            let j = (i + 1) % n;
            let len = ((v.base[j][0] - v.base[i][0]).powi(2)
                + (v.base[j][1] - v.base[i][1]).powi(2))
            .sqrt();
            let (ab, bb, bt, at) =
                (p(i, v.bottom[i]), p(j, v.bottom[j]), p(j, v.top[j]), p(i, v.top[i]));
            let uv = |q: [f64; 3], u: f64| [u / s, -q[1] / s];
            let (u0, u1) = (along, along + len);
            push([ab, bb, bt], [uv(ab, u0), uv(bb, u1), uv(bt, u1)], m)?;
            push([ab, bt, at], [uv(ab, u0), uv(bt, u1), uv(at, u0)], m)?;
            along = u1;
        }
    }
    if let Some(m) = &v.materials[2] {
        for i in 1..n - 1 {
            let q = [p(0, v.bottom[0]), p(i + 1, v.bottom[i + 1]), p(i, v.bottom[i])];
            push(q, q.map(cap_uv), m)?;
        }
    }
    Ok(tris)
}

/// Full meshes with at most this many triangles get no generated far mesh.
pub const BOX_LOD_MIN_TRIS: usize = 12;

fn default_lod() -> [f64; 3] {
    [16.0, 24.0, DRAW_DISTANCE_M]
}

#[derive(Debug, Clone, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct MeshDef {
    /// Unique in the object.
    pub name: String,
    /// Metres from the object's origin.
    pub vertices: Vec<[f64; 3]>,
    pub faces: Vec<FaceDef>,
}

#[derive(Debug, Clone, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct FaceDef {
    /// Vertex numbers of a convex polygon, counter-clockwise seen from outside.
    pub v: Vec<usize>,
    /// A material of the project file.
    pub material: String,
    /// One `[u, v]` per vertex, in texture repeats; needed by textured materials only.
    pub uv: Option<Vec<[f64; 2]>>,
    /// Also draw the back of the face.
    #[serde(default)]
    pub double_sided: bool,
}

/// What an object needs from the project: its materials, resolved into the library on first
/// use.
pub struct Materials<'a> {
    pub defs: &'a std::collections::BTreeMap<String, Material>,
    resolved: HashMap<String, (u8, Option<(u32, u32)>)>,
    /// Names resolved at least once.
    pub used: BTreeSet<String>,
}

impl<'a> Materials<'a> {
    pub fn new(defs: &'a std::collections::BTreeMap<String, Material>) -> Self {
        Self { defs, resolved: HashMap::new(), used: BTreeSet::new() }
    }

    /// Library material index of the material `name`, and its texture size when textured.
    pub fn get(&mut self, name: &str, lib: &mut Library) -> Result<(u8, Option<(u32, u32)>)> {
        if let Some(&r) = self.resolved.get(name) {
            return Ok(r);
        }
        let def = self
            .defs
            .get(name)
            .with_context(|| format!("material {name:?} is not in the project's \"materials\""))?;
        let flags = if def.unlit { MAT_UNLIT } else { 0 } | if def.no_fog { MAT_NO_FOG } else { 0 };
        let r = match (&def.texture, &def.color) {
            (Some(t), _) => {
                let ti = lib.texture(t).with_context(|| format!("material {name:?}"))?;
                let size = (lib.textures[ti].width, lib.textures[ti].height);
                (lib.material(MaterialKind::Texture(ti), flags, name)?, Some(size))
            }
            (None, Some(c)) => {
                let c = Rgb::parse_hex(c).with_context(|| format!("material {name:?}"))?;
                (lib.material(MaterialKind::Flat(c), flags, name)?, None)
            }
            (None, None) => unreachable!("validated by the project"),
        };
        self.resolved.insert(name.to_string(), r);
        self.used.insert(name.to_string());
        Ok(r)
    }
}

/// The far LOD mesh an object asks for.
pub enum FarMesh {
    /// Generated box when the full mesh has more than [`BOX_LOD_MIN_TRIS`] triangles.
    Auto,
    /// No far mesh.
    None,
    /// An authored mesh.
    Mesh(Box<MeshDef>),
}

impl Object {
    pub fn load(path: &Path) -> Result<Self> {
        let o: Object = crate::project::read_json(path)?;
        o.validate().with_context(|| format!("invalid object {}", path.display()))?;
        Ok(o)
    }

    fn validate(&self) -> Result<()> {
        check_header(&self.format, self.version, OBJECT_FORMAT)?;
        let l = self.lod;
        if !(0.0 < l[0] && l[0] <= l[1] && l[1] <= l[2] && l[2] <= DRAW_DISTANCE_M) {
            bail!(
                "lod must be [full, far, impostor] with 0 < full <= far <= impostor <= \
                 {DRAW_DISTANCE_M} (the draw distance), got {l:?}"
            );
        }
        for (i, v) in self.volumes.iter().enumerate() {
            v.check().with_context(|| format!("volume {i}"))?;
        }
        if !self.attachments.is_empty() {
            bail!("\"attachments\" are not implemented yet (docs/formats.md §10, step 6)");
        }
        if let Some(c) = &self.character {
            c.check(&self.meshes).context("character")?;
        }
        if let Some(im) = &self.impostor {
            let anims = self.character.as_ref().map_or(&[][..], |c| &c.animations[..]);
            im.check(anims).context("impostor")?;
        }
        if self.meshes.is_empty()
            && !self
                .volumes
                .iter()
                .any(|v| v.role != "collision" && v.role != "zone" && v.role != "occluder")
        {
            bail!("an object needs something drawn: a mesh, or a solid or detail volume");
        }
        let mut seen = std::collections::HashSet::new();
        for m in &self.meshes {
            if !seen.insert(m.name.as_str()) {
                bail!("two meshes are named {:?}", m.name);
            }
        }
        self.far().map(|_| ())
    }

    pub fn far(&self) -> Result<FarMesh> {
        match &self.far_mesh {
            None => Ok(FarMesh::Auto),
            Some(serde_json::Value::String(s)) if s == "none" => Ok(FarMesh::None),
            Some(serde_json::Value::String(s)) => {
                bail!("far_mesh: {s:?} is not a mesh; the only keyword is \"none\"")
            }
            Some(v) => {
                Ok(FarMesh::Mesh(Box::new(serde_json::from_value(v.clone()).context("far_mesh")?)))
            }
        }
    }
}

/// Triangulates meshes into raw triangles (metres, texture repeats resolved to texels later).
pub fn triangles(
    meshes: &[&MeshDef],
    mats: &mut Materials,
    lib: &mut Library,
) -> Result<Vec<RawTri>> {
    let mut tris = Vec::new();
    for m in meshes {
        for (fi, f) in m.faces.iter().enumerate() {
            let ctx = || format!("mesh {:?}, face {fi}", m.name);
            if f.v.len() < 3 {
                bail!("{}: a face needs at least 3 vertices, it has {}", ctx(), f.v.len());
            }
            if let Some(&bad) = f.v.iter().find(|&&i| i >= m.vertices.len()) {
                bail!("{}: vertex {bad} does not exist (the mesh has {})", ctx(), m.vertices.len());
            }
            let (material, tex) = mats.get(&f.material, lib).with_context(ctx)?;
            let uv = match (tex, &f.uv) {
                (Some(size), Some(uv)) => {
                    if uv.len() != f.v.len() {
                        bail!("{}: {} uv for {} vertices", ctx(), uv.len(), f.v.len());
                    }
                    Some((uv, size))
                }
                (Some(_), None) => {
                    bail!("{}: material {:?} is textured, the face needs \"uv\"", ctx(), f.material)
                }
                (None, _) => None,
            };
            let mut push = |a: usize, b: usize, c: usize| {
                let p = [m.vertices[f.v[a]], m.vertices[f.v[b]], m.vertices[f.v[c]]];
                let uv = uv.map(|(uv, size)| ([uv[a], uv[b], uv[c]], size));
                tris.push(RawTri { p, uv, material });
            };
            for i in 1..f.v.len() - 1 {
                push(0, i, i + 1);
            }
            if f.double_sided {
                for i in 1..f.v.len() - 1 {
                    push(0, i + 1, i);
                }
            }
        }
    }
    Ok(tris)
}

/// The parts of a character object: each part's mesh around its joint (pushed to `meshes`)
/// and its animations, quantized.
pub fn character(
    name: &str,
    obj: &Object,
    mats: &mut Materials,
    lib: &mut Library,
    light: &Lighting,
    meshes: &mut Vec<IrMesh>,
) -> Result<Option<crate::ir::IrCharacter>> {
    use crate::ir::{IrAnim, IrCharacter, IrPart, m_to_8_8};
    let Some(c) = &obj.character else { return Ok(None) };
    let parents = c.check(&obj.meshes)?;
    let mut parts = Vec::new();
    for (i, p) in c.parts.iter().enumerate() {
        let def = obj.meshes.iter().find(|m| m.name == p.mesh).unwrap();
        let mut local = def.clone();
        for v in &mut local.vertices {
            for (c, j) in v.iter_mut().zip(p.joint) {
                *c -= j;
            }
        }
        let tris = triangles(&[&local], mats, lib)?;
        let m = mesh::build_mesh(&format!("{name} {}", p.name), &tris, light, &mut lib.warnings)?;
        let base =
            if parents[i] == 255 { [0.0; 3] } else { c.parts[usize::from(parents[i])].joint };
        let mut joint = [0i16; 3];
        for k in 0..3 {
            joint[k] = m_to_8_8(p.joint[k] - base[k])
                .with_context(|| format!("part {:?}: joint out of range", p.name))?;
        }
        parts.push(IrPart {
            name: p.name.clone(),
            mesh: meshes.len() as u16,
            joint,
            parent: parents[i],
        });
        meshes.push(m);
    }
    let anims: Vec<IrAnim> = c
        .animations
        .iter()
        .map(|a| {
            let mut angles = Vec::new();
            for key in &a.keys {
                for p in &c.parts {
                    let ang = key.angles.get(&p.name).copied().unwrap_or([0.0; 3]);
                    angles.extend(ang.map(crate::project::degrees_to_angle));
                }
            }
            IrAnim {
                name: a.name.clone(),
                times: a.keys.iter().map(|k| (k.t * 1000.0).round() as u16).collect(),
                angles,
                duration: crate::ir::to_fx(a.duration),
                looping: a.looping,
            }
        })
        .collect();
    Ok(Some(IrCharacter { parts, anims }))
}

/// Renders the impostor sprites of an object (a character posed for each frame, else its
/// full mesh) into an atlas texture and an unlit material.
pub fn impostor(
    name: &str,
    obj: &Object,
    mats: &mut Materials,
    lib: &mut Library,
    light: &Lighting,
) -> Result<Option<crate::ir::IrImpostor>> {
    use crate::impostor::render;
    use crate::ir::{IrImpostor, MaterialKind, to_fx};
    let Some(im) = &obj.impostor else { return Ok(None) };
    let animations = obj.character.as_ref().map_or(&[][..], |c| &c.animations[..]);
    // The frames, sorted by animation then time; anim 255 is the rest pose.
    let mut frames: Vec<(u8, u16, f64, Option<usize>)> = if im.frames.is_empty() {
        vec![(255, 0, 0.0, None)]
    } else {
        im.frames
            .iter()
            .map(|f| match &f.animation {
                None => (255, 0, 0.0, None),
                Some(a) => {
                    let k = animations.iter().position(|x| &x.name == a).unwrap();
                    (k as u8, (f.t * 1000.0).round() as u16, f.t, Some(k))
                }
            })
            .collect()
    };
    frames.sort_by(|a, b| (a.0, a.1).cmp(&(b.0, b.1)));
    if frames.len() > 255 {
        bail!("an impostor has at most 255 frames");
    }
    let poses = match &obj.character {
        Some(c) => character_poses(c, obj, &frames, mats, lib)?,
        None => {
            let rest = full_triangles(obj, mats, lib)?;
            vec![rest; frames.len()]
        }
    };
    let dirs = im.directions as usize;
    let stored = if im.mirror { dirs / 2 + 1 } else { dirs };
    let size = (im.size[0] as usize, im.size[1] as usize);
    let s = render(name, &poses, dirs, stored, size, lib, light)?;
    let ti = lib.add_texture(s.atlas)?;
    let material =
        lib.material(MaterialKind::Texture(ti), crate::ir::MAT_UNLIT, &format!("{name} sprites"))?;
    Ok(Some(IrImpostor {
        material,
        ndirs: dirs as u8,
        mirror: im.mirror,
        frames: frames.iter().map(|f| (f.0, f.1)).collect(),
        width: to_fx(s.width),
        height: to_fx(s.height),
        bottom: to_fx(s.bottom),
        sprite_w: s.sprite.0 as u8,
        sprite_h: s.sprite.1 as u8,
        cols: s.cols as u8,
    }))
}

/// The triangles of a character in the pose of each frame (`(anim, ms, seconds, animation)`).
fn character_poses(
    c: &CharacterDef,
    obj: &Object,
    frames: &[(u8, u16, f64, Option<usize>)],
    mats: &mut Materials,
    lib: &mut Library,
) -> Result<Vec<Vec<RawTri>>> {
    use crate::impostor::{PosePart, posed};
    let parents = c.check(&obj.meshes)?;
    // The parts around their joints, the joints from their parents (in metres).
    let mut parts = Vec::new();
    for (i, p) in c.parts.iter().enumerate() {
        let def = obj.meshes.iter().find(|m| m.name == p.mesh).unwrap();
        let mut local = def.clone();
        for v in &mut local.vertices {
            for (x, j) in v.iter_mut().zip(p.joint) {
                *x -= j;
            }
        }
        let base =
            if parents[i] == 255 { [0.0; 3] } else { c.parts[usize::from(parents[i])].joint };
        parts.push(PosePart {
            tris: triangles(&[&local], mats, lib)?,
            joint: std::array::from_fn(|k| p.joint[k] - base[k]),
            parent: parents[i],
        });
    }
    let poses = frames
        .iter()
        .map(|&(_, _, t, k)| {
            let angles: Vec<[f64; 3]> = match k {
                None => vec![[0.0; 3]; c.parts.len()],
                Some(k) => {
                    let a = &c.animations[k];
                    // The keys around t, interpolated like the engine (no wrap needed: t is
                    // within the duration; after the last key a looping animation heads back
                    // to its first).
                    let i = a.keys.iter().rposition(|key| key.t <= t).unwrap_or(0);
                    let (k0, k1, t1) = match a.keys.get(i + 1) {
                        Some(n) => (&a.keys[i], n, n.t),
                        None if a.looping => (&a.keys[i], &a.keys[0], a.duration),
                        None => (&a.keys[i], &a.keys[i], a.keys[i].t),
                    };
                    let f = if t1 > k0.t { (t - k0.t) / (t1 - k0.t) } else { 0.0 };
                    c.parts
                        .iter()
                        .map(|p| {
                            let g = |k: &KeyDef| k.angles.get(&p.name).copied().unwrap_or([0.0; 3]);
                            let (x, y) = (g(k0), g(k1));
                            std::array::from_fn(|n| x[n] + (y[n] - x[n]) * f)
                        })
                        .collect()
                }
            };
            posed(&parts, &angles)
        })
        .collect();
    Ok(poses)
}

/// The triangles of an object's full mesh: all its meshes, then its drawn volumes.
fn full_triangles(obj: &Object, mats: &mut Materials, lib: &mut Library) -> Result<Vec<RawTri>> {
    let meshes: Vec<&MeshDef> = obj.meshes.iter().collect();
    let mut tris = triangles(&meshes, mats, lib)?;
    for (i, v) in obj.volumes.iter().enumerate() {
        let v = v.check().with_context(|| format!("volume {i}"))?;
        if v.role.drawn() {
            tris.extend(volume_triangles(&v, mats, lib).with_context(|| format!("volume {i}"))?);
        }
    }
    Ok(tris)
}

/// Builds the full mesh of an object (all its meshes merged), with the size warning.
pub fn full_mesh(
    name: &str,
    obj: &Object,
    mats: &mut Materials,
    lib: &mut Library,
    light: &Lighting,
) -> Result<IrMesh> {
    let tris = full_triangles(obj, mats, lib)?;
    let m = mesh::build_mesh(name, &tris, light, &mut lib.warnings)?;
    let size = |k: usize| f64::from(i32::from(m.bmax[k]) - i32::from(m.bmin[k])) / 256.0;
    if size(0) > MAX_OBJECT_SIZE_M || size(2) > MAX_OBJECT_SIZE_M {
        lib.warnings.push(format!(
            "object {name:?} is {:.1} x {:.1} m; keep objects within {MAX_OBJECT_SIZE_M} m \
             (culling and fog work per chunk)",
            size(0),
            size(2)
        ));
    }
    Ok(m)
}
