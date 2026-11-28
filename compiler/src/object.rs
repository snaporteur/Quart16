//! `objects/<name>.object.json` → the meshes of one prefab (`docs/formats.md` §5).
//!
//! Version 1 of this compiler reads `lod`, `meshes` and `far_mesh`. The `volumes` and
//! `attachments` keys are accepted only empty, and `character` not at all: they come with
//! later steps of `docs/formats.md` §10.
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
    /// The far LOD mesh: absent (a generated box when the full mesh has more than
    /// [`BOX_LOD_MIN_TRIS`] triangles), `"none"` (the full mesh is drawn up to `lod[1]`), or an
    /// authored mesh inside the full mesh's bounds.
    #[serde(default)]
    pub far_mesh: Option<serde_json::Value>,
    #[serde(default)]
    pub meshes: Vec<MeshDef>,
    /// Not in this version yet (docs/formats.md §10, step 4): must be empty.
    #[serde(default)]
    pub volumes: Vec<serde_json::Value>,
    /// Not in this version yet (docs/formats.md §10, step 6): must be empty.
    #[serde(default)]
    pub attachments: Vec<serde_json::Value>,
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
        if !self.volumes.is_empty() {
            bail!("\"volumes\" are not implemented yet (docs/formats.md §10, step 4)");
        }
        if !self.attachments.is_empty() {
            bail!("\"attachments\" are not implemented yet (docs/formats.md §10, step 6)");
        }
        if self.meshes.is_empty() {
            bail!("an object needs at least one mesh in \"meshes\"");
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

/// Builds the full mesh of an object (all its meshes merged), with the size warning.
pub fn full_mesh(
    name: &str,
    obj: &Object,
    mats: &mut Materials,
    lib: &mut Library,
    light: &Lighting,
) -> Result<IrMesh> {
    let meshes: Vec<&MeshDef> = obj.meshes.iter().collect();
    let tris = triangles(&meshes, mats, lib)?;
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
