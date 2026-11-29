//! Shared registries of textures and materials, deduplicated across every source asset, and
//! the resolution of the project's materials by name.

use std::collections::{BTreeMap, BTreeSet, HashMap};
use std::path::PathBuf;

use anyhow::{Context, Result, bail};

use crate::color::Rgb;
use crate::ir::{IrMaterial, IrTexture, MAT_NO_FOG, MAT_UNLIT, MaterialKind, NO_TEXTURE};
use crate::source::project::{MAX_MATERIALS, Material};
use crate::texture;

/// The textures and materials of the compiled game, in the order of their first use.
pub struct Library {
    textures_dir: PathBuf,
    pub textures: Vec<IrTexture>,
    tex_by_name: HashMap<String, usize>,
    pub materials: Vec<IrMaterial>,
    mat_by_key: HashMap<(MaterialKind, u8), usize>,
    /// Warnings of every compile pass, in order.
    pub warnings: Vec<String>,
}

impl Library {
    pub fn new(textures_dir: PathBuf) -> Self {
        Self {
            textures_dir,
            textures: Vec::new(),
            tex_by_name: HashMap::new(),
            materials: Vec::new(),
            mat_by_key: HashMap::new(),
            warnings: Vec::new(),
        }
    }

    /// Index of the texture `name` (`textures/<name>.png`), loading it on first use.
    pub fn texture(&mut self, name: &str) -> Result<usize> {
        if let Some(&i) = self.tex_by_name.get(name) {
            return Ok(i);
        }
        self.check_texture_room()?;
        let path = self.textures_dir.join(format!("{name}.png"));
        if !path.is_file() {
            bail!("texture {name:?} not found (expected {})", path.display());
        }
        let i = self.add_texture(texture::load_png(&path, name)?)?;
        self.tex_by_name.insert(name.to_string(), i);
        Ok(i)
    }

    /// Adds a texture that has no file name (an impostor atlas made by the compiler); returns
    /// its index.
    pub fn add_texture(&mut self, t: IrTexture) -> Result<usize> {
        self.check_texture_room()?;
        self.textures.push(t);
        Ok(self.textures.len() - 1)
    }

    fn check_texture_room(&self) -> Result<()> {
        if self.textures.len() >= usize::from(NO_TEXTURE) {
            bail!("too many textures (max {NO_TEXTURE})");
        }
        Ok(())
    }

    /// The names of the PNG files of the texture folder that no material loaded,
    /// alphabetical (empty when the folder cannot be read).
    pub fn unused_textures(&self) -> Vec<String> {
        let Ok(dir) = std::fs::read_dir(&self.textures_dir) else { return Vec::new() };
        let mut unused: Vec<String> = dir
            .filter_map(|e| e.ok())
            .filter_map(|e| {
                let p = e.path();
                (p.extension()? == "png").then(|| p.file_stem()?.to_str().map(String::from))?
            })
            .filter(|n| !self.textures.iter().any(|t| &t.name == n))
            .collect();
        unused.sort();
        unused
    }

    /// Index of the material with that kind and `MAT_*` flags; identical materials are shared.
    pub fn material(&mut self, kind: MaterialKind, flags: u8, name: &str) -> Result<u8> {
        if let Some(&i) = self.mat_by_key.get(&(kind, flags)) {
            return Ok(i as u8);
        }
        if self.materials.len() >= MAX_MATERIALS {
            bail!("too many distinct materials (max {MAX_MATERIALS})");
        }
        self.materials.push(IrMaterial { name: name.to_string(), kind, flags, color: 0 });
        self.mat_by_key.insert((kind, flags), self.materials.len() - 1);
        Ok((self.materials.len() - 1) as u8)
    }
}

/// A material of the library, and its texture size (width, height) when textured.
pub type Resolved = (u8, Option<(u32, u32)>);

/// The project's materials, added to the library on first use.
pub struct Materials<'a> {
    defs: &'a BTreeMap<String, Material>,
    resolved: HashMap<String, Resolved>,
    /// Names resolved at least once.
    pub used: BTreeSet<String>,
}

impl<'a> Materials<'a> {
    pub fn new(defs: &'a BTreeMap<String, Material>) -> Self {
        Self { defs, resolved: HashMap::new(), used: BTreeSet::new() }
    }

    /// The material `name` of the project.
    pub fn get(&mut self, name: &str, lib: &mut Library) -> Result<Resolved> {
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
