//! Object sources → prefabs. For each object, in order: its full mesh, the flat material of
//! its mean colour, its far level, its limbed character and its sprite impostors.
//!
//! One file per step: [`triangles`] (meshes and volumes → triangles), [`mesh`] (triangles →
//! quantized meshes), [`character`], [`impostor`] (with its software renderer, [`render`]).

mod character;
mod impostor;
mod mesh;
mod render;
mod triangles;

use std::collections::HashMap;

use anyhow::{Context, Result, bail};

use crate::color::Rgb;
use crate::ir::{DRAW_DISTANCE_M, IrMesh, IrPrefab, MaterialKind, to_fx};
use crate::library::{Library, Materials, Resolved};
use crate::light::Lighting;
use crate::map::Sphere;
use crate::pvs::PrefabBox;
use crate::source::ObjectSource;
use crate::source::errors::Errors;
use crate::source::object::{BOX_LOD_MIN_TRIS, FarMesh, MeshDef, Object};
use crate::source::volume::Volume;

/// Widest object footprint (X or Z extent of its full mesh) without a warning, in metres.
const MAX_OBJECT_SIZE_M: f64 = 16.0;

/// What building a prefab reads and fills besides the object itself.
pub struct Resources<'a> {
    pub materials: Materials<'a>,
    pub library: Library,
    pub light: Lighting,
}

impl Resources<'_> {
    /// The project material `name`, added to the library on first use.
    pub fn material(&mut self, name: &str) -> Result<Resolved> {
        self.materials.get(name, &mut self.library)
    }
}

/// The prefabs of the game, in object order.
#[derive(Default)]
pub struct Prefabs {
    pub list: Vec<IrPrefab>,
    /// Every mesh, in the order the prefabs added them.
    pub meshes: Vec<IrMesh>,
    /// The checked volumes of each prefab's object, indexed like `list`.
    pub volumes: Vec<Vec<Volume>>,
}

impl Prefabs {
    /// Builds one prefab per object, in order. `fog_end_m` is the depth of full fog in the
    /// start scene: an object that vanishes before it gets a warning.
    pub fn build(objects: Vec<ObjectSource>, fog_end_m: f64, res: &mut Resources) -> Result<Self> {
        let mut prefabs = Self::default();
        let mut errors = Errors::default();
        for o in objects {
            errors.take(prefabs.add(o, fog_end_m, res));
        }
        errors.finish()?;
        if prefabs.list.len() > usize::from(u16::MAX) {
            bail!("too many objects");
        }
        Ok(prefabs)
    }

    fn add(&mut self, o: ObjectSource, fog_end_m: f64, res: &mut Resources) -> Result<()> {
        let prefabs = self;
        let ObjectSource { name, path, object } = o;
        let ctx = || format!("object {name:?} ({})", path.display());

        let full = full_mesh(&name, &object, res).with_context(ctx)?;
        let impostor_material = mean_material(&name, &full, res)?;
        let far = match object.far().with_context(ctx)? {
            FarMesh::None => None,
            FarMesh::Auto
                if full.faces.len() > BOX_LOD_MIN_TRIS && object.lod[1] > object.lod[0] =>
            {
                let label = format!("{name} box");
                mesh::box_mesh(&label, full.bmin, full.bmax, impostor_material, &res.light)?
            }
            FarMesh::Auto => None,
            FarMesh::Mesh(def) => {
                Some(authored_far_mesh(&name, &def, &full, res).with_context(ctx)?)
            }
        };
        if object.lod[2] < fog_end_m {
            res.library.warnings.push(format!(
                "object {name:?}: its last LOD depth {} m is below the full-fog depth \
                 {fog_end_m} m (fog.end, or the draw distance {DRAW_DISTANCE_M} m without \
                 fog), so it vanishes before full fog (pop-out)",
                object.lod[2]
            ));
        }
        prefabs.volumes.push(object.checked_volumes().with_context(ctx)?);

        let mesh_full = prefabs.add_mesh(full);
        let character =
            character::build(&name, &object, res, &mut prefabs.meshes).with_context(ctx)?;
        let impostor = impostor::build(&name, &object, res).with_context(ctx)?;
        let mesh_box = far.map(|m| prefabs.add_mesh(m));
        prefabs.list.push(IrPrefab {
            name,
            mesh_full,
            mesh_box,
            lod_dist: object.lod.map(to_fx),
            impostor_material,
            character,
            impostor,
        });
        Ok(())
    }

    fn add_mesh(&mut self, m: IrMesh) -> u16 {
        self.meshes.push(m);
        (self.meshes.len() - 1) as u16
    }

    /// Prefab index by object name.
    pub fn index(&self) -> HashMap<String, u16> {
        self.list.iter().enumerate().map(|(i, p)| (p.name.clone(), i as u16)).collect()
    }

    fn full_meshes(&self) -> impl Iterator<Item = &IrMesh> {
        self.list.iter().map(|p| &self.meshes[usize::from(p.mesh_full)])
    }

    /// Bounding sphere of each prefab's full mesh, metres.
    pub fn spheres(&self) -> Vec<Sphere> {
        self.full_meshes()
            .map(|m| Sphere {
                center: m.center.map(|v| f64::from(v) / 256.0),
                radius: f64::from(m.radius) / 65536.0,
            })
            .collect()
    }

    /// Bounding box of each prefab's full mesh, metres.
    pub fn boxes(&self) -> Vec<PrefabBox> {
        self.full_meshes()
            .map(|m| (m.bmin.map(|v| f64::from(v) / 256.0), m.bmax.map(|v| f64::from(v) / 256.0)))
            .collect()
    }
}

/// The full mesh of an object (all its meshes and drawn volumes merged), with the size
/// warning.
fn full_mesh(name: &str, obj: &Object, res: &mut Resources) -> Result<IrMesh> {
    let tris = triangles::of_object(obj, res)?;
    let m = mesh::build_mesh(name, &tris, &res.light, &mut res.library.warnings)?;
    let size = |k: usize| f64::from(i32::from(m.bmax[k]) - i32::from(m.bmin[k])) / 256.0;
    if size(0) > MAX_OBJECT_SIZE_M || size(2) > MAX_OBJECT_SIZE_M {
        res.library.warnings.push(format!(
            "object {name:?} is {:.1} x {:.1} m; keep objects within {MAX_OBJECT_SIZE_M} m \
             (culling and fog work per chunk)",
            size(0),
            size(2)
        ));
    }
    Ok(m)
}

/// The flat material with the area-weighted mean colour of a mesh's source materials, drawn
/// at the box and impostor levels.
fn mean_material(name: &str, full: &IrMesh, res: &mut Resources) -> Result<u8> {
    let lib = &mut res.library;
    let (mut s, mut w) = ([0f64; 3], 0f64);
    for f in &full.faces {
        let c = lib.materials[usize::from(f.material)].source_color(&lib.textures);
        let a = f64::from(f.area);
        s[0] += f64::from(c.r) * a;
        s[1] += f64::from(c.g) * a;
        s[2] += f64::from(c.b) * a;
        w += a;
    }
    let q = |v: f64| (v / w).round() as u8;
    let mean = Rgb::new(q(s[0]), q(s[1]), q(s[2]));
    lib.material(MaterialKind::Flat(mean), 0, &format!("{name} impostor"))
}

/// The mesh an object's `far_mesh` describes, which must stay within the full mesh's bounds.
fn authored_far_mesh(
    name: &str,
    def: &MeshDef,
    full: &IrMesh,
    res: &mut Resources,
) -> Result<IrMesh> {
    let tris = triangles::of_meshes(&[def], res)?;
    let name = format!("{name} far");
    let m = mesh::build_mesh(&name, &tris, &res.light, &mut res.library.warnings)?;
    if (0..3).any(|k| m.bmin[k] < full.bmin[k] || m.bmax[k] > full.bmax[k]) {
        bail!(
            "far_mesh goes outside the full mesh's bounding box (the engine culls and picks \
             the LOD with the full mesh's bounds)"
        );
    }
    Ok(m)
}
