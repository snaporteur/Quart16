//! Shared registries of textures and materials, deduplicated across every source asset.

use std::collections::HashMap;
use std::path::PathBuf;

use anyhow::{Result, bail};

use crate::ir::{IrMaterial, IrTexture, MaterialKind, NO_TEXTURE};
use crate::texture;

pub struct Library {
    textures_dir: PathBuf,
    pub textures: Vec<IrTexture>,
    tex_by_name: HashMap<String, usize>,
    pub materials: Vec<IrMaterial>,
    mat_by_key: HashMap<(MaterialKind, u8), usize>,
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
        if self.textures.len() >= usize::from(NO_TEXTURE) {
            bail!("too many textures (max {NO_TEXTURE})");
        }
        let path = self.textures_dir.join(format!("{name}.png"));
        if !path.is_file() {
            bail!("texture {name:?} not found (expected {})", path.display());
        }
        let t = texture::load_png(&path, name)?;
        self.textures.push(t);
        self.tex_by_name.insert(name.to_string(), self.textures.len() - 1);
        Ok(self.textures.len() - 1)
    }

    /// Adds a texture made by the compiler (an impostor atlas); returns its index.
    pub fn add_texture(&mut self, t: IrTexture) -> Result<usize> {
        if self.textures.len() >= usize::from(NO_TEXTURE) {
            bail!("too many textures (max {NO_TEXTURE})");
        }
        self.textures.push(t);
        Ok(self.textures.len() - 1)
    }

    /// Index of the material with that kind and `MAT_*` flags; identical materials are shared.
    pub fn material(&mut self, kind: MaterialKind, flags: u8, name: &str) -> Result<u8> {
        if let Some(&i) = self.mat_by_key.get(&(kind, flags)) {
            return Ok(i as u8);
        }
        if self.materials.len() >= 256 {
            bail!("too many distinct materials (max 256)");
        }
        self.materials.push(IrMaterial { name: name.to_string(), kind, flags, color: 0 });
        self.mat_by_key.insert((kind, flags), self.materials.len() - 1);
        Ok((self.materials.len() - 1) as u8)
    }
}
