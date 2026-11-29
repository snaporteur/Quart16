//! `objects/<name>.object.json`: one model, with its meshes, levels of detail, volumes,
//! limbed character and sprite impostors (`docs/formats.md` §5).
//!
//! Every mesh of an object is merged into its full mesh, in order, followed by the faces of its
//! drawn volumes. Each face is a convex polygon, counter-clockwise seen from outside,
//! triangulated as a fan around its first vertex (`v[0], v[i], v[i + 1]`). Texture coordinates
//! are in texture repeats, `[0, 0]` the top left corner of the image and `v` growing downward.
//!
//! `attachments` (§5.4) are not implemented: the list must be empty.

use std::collections::HashSet;
use std::path::Path;

use anyhow::{Context, Result, bail};
use serde::{Deserialize, Serialize};

use super::character::{CharacterDef, ImpostorDef};
use super::file::{check_header, read_json};
use super::volume::{Volume, VolumeDef};
use crate::DRAW_DISTANCE_M;

/// `format` value of an object file.
pub const OBJECT_FORMAT: &str = "tinyengine.object";

/// File name suffix of an object.
pub const OBJECT_SUFFIX: &str = ".object.json";

/// Folder of `objects/` with one subfolder per scene: the objects drawn in the map editor, which
/// belong to that scene. They are compiled with it only.
pub const MAP_BLOCKS: &str = "maps";

/// Full meshes with at most this many triangles get no generated far mesh.
pub const BOX_LOD_MIN_TRIS: usize = 12;

/// The content of an object file.
#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct Object {
    pub format: String,
    pub version: u32,
    /// `[full, far, impostor]` maximum LOD depths in metres (increasing, the last at most the
    /// draw distance). Beyond the last one the instance is hidden.
    #[serde(default = "default_lod")]
    pub lod: [f64; 3],
    /// The far LOD mesh, drawn from `lod[0]` to `lod[1]`, as written: read it with
    /// [`Object::far`].
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub far_mesh: Option<serde_json::Value>,
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub meshes: Vec<MeshDef>,
    /// The volumes as written: read them with [`Object::checked_volumes`].
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub volumes: Vec<VolumeDef>,
    /// Not implemented: must be empty.
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub attachments: Vec<serde_json::Value>,
    /// A limbed character: its meshes are grouped in rigid parts (docs/formats.md §5.5).
    #[serde(skip_serializing_if = "Option::is_none")]
    pub character: Option<CharacterDef>,
    /// Sprites drawn at the impostor level instead of a box (docs/formats.md §5.3).
    #[serde(skip_serializing_if = "Option::is_none")]
    pub impostor: Option<ImpostorDef>,
}

/// A named polygon mesh.
#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct MeshDef {
    /// Unique in the object.
    pub name: String,
    /// Metres from the object's origin.
    pub vertices: Vec<[f64; 3]>,
    pub faces: Vec<FaceDef>,
}

/// A face of a mesh.
#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct FaceDef {
    /// Vertex numbers of a convex polygon, counter-clockwise seen from outside.
    pub v: Vec<usize>,
    /// A material of the project file.
    pub material: String,
    /// One `[u, v]` per vertex, in texture repeats; needed by textured materials only.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub uv: Option<Vec<[f64; 2]>>,
    /// Also draw the back of the face.
    #[serde(default, skip_serializing_if = "crate::file::is_false")]
    pub double_sided: bool,
}

/// The far LOD mesh an object asks for.
#[derive(Debug, Clone)]
pub enum FarMesh {
    /// No `far_mesh` key: a generated box when the full mesh has more than
    /// [`BOX_LOD_MIN_TRIS`] triangles and `lod[1] > lod[0]`.
    Auto,
    /// `"none"`: no far mesh, the impostor level starts at `lod[0]`.
    None,
    /// An authored mesh, inside the full mesh's bounds.
    Mesh(Box<MeshDef>),
}

fn default_lod() -> [f64; 3] {
    [16.0, 24.0, DRAW_DISTANCE_M]
}

impl Object {
    /// Reads an object file without checking what it holds: an editor must open what it saved.
    pub fn read(path: &Path) -> Result<Self> {
        let o: Object = read_json(path)?;
        check_header(&o.format, o.version, OBJECT_FORMAT)
            .with_context(|| format!("invalid object {}", path.display()))?;
        Ok(o)
    }

    /// Loads and checks an object file.
    pub fn load(path: &Path) -> Result<Self> {
        let o: Object = read_json(path)?;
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
        let volumes = self.checked_volumes()?;
        if !self.attachments.is_empty() {
            bail!("\"attachments\" are not implemented (docs/formats.md §5.4)");
        }
        if let Some(c) = &self.character {
            c.check(&self.meshes).context("character")?;
        }
        if let Some(im) = &self.impostor {
            let anims = self.character.as_ref().map_or(&[][..], |c| &c.animations[..]);
            im.check(anims).context("impostor")?;
        }
        if self.meshes.is_empty() && !volumes.iter().any(|v| v.role.drawn()) {
            bail!("an object needs something drawn: a mesh, or a solid or detail volume");
        }
        let mut seen = HashSet::new();
        for m in &self.meshes {
            if !seen.insert(m.name.as_str()) {
                bail!("two meshes are named {:?}", m.name);
            }
        }
        self.far().map(|_| ())
    }

    /// The volumes, checked and in their [`Volume`] form.
    pub fn checked_volumes(&self) -> Result<Vec<Volume>> {
        self.volumes
            .iter()
            .enumerate()
            .map(|(i, v)| v.check().with_context(|| format!("volume {i}")))
            .collect()
    }

    /// The far LOD mesh the `far_mesh` key asks for.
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
