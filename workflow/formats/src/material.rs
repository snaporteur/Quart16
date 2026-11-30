//! `materials/<name>.material.json`: a surface, of one colour or with a texture
//! (`docs/formats.md` §3.1). Its name has no meaning, it is only what the scenes and the objects
//! call it.

use std::collections::BTreeMap;
use std::path::Path;

use anyhow::{Context, Result, bail};
use serde::{Deserialize, Serialize};

use super::errors::Errors;
use super::file::{FORMAT_VERSION, check_header, read_json};
use super::tree::scan_all;

/// `format` value of a material file.
pub const MATERIAL_FORMAT: &str = "tinyengine.material";

/// File name suffix of a material.
pub const MATERIAL_SUFFIX: &str = ".material.json";

/// Most materials of one project (`e_material` indices are a `uint8_t`).
pub const MAX_MATERIALS: usize = 256;

/// The name that hides a face: no material has it.
pub const NO_MATERIAL: &str = "none";

/// The content of a material file: exactly one of `color` or `texture`.
#[derive(Debug, Clone, PartialEq, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct Material {
    pub format: String,
    pub version: u32,
    /// Flat colour `#rrggbb`.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub color: Option<String>,
    /// Texture name: `<name>.png`.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub texture: Option<String>,
    /// Always full light, ignoring the sun (`E_MAT_UNLIT`).
    #[serde(default, skip_serializing_if = "crate::file::is_false")]
    pub unlit: bool,
    /// Never fogged (`E_MAT_NO_FOG`).
    #[serde(default, skip_serializing_if = "crate::file::is_false")]
    pub no_fog: bool,
}

impl Material {
    /// A material of one colour, `#rrggbb`.
    pub fn flat(color: &str) -> Self {
        Self {
            format: MATERIAL_FORMAT.into(),
            version: FORMAT_VERSION,
            color: Some(color.into()),
            texture: None,
            unlit: false,
            no_fog: false,
        }
    }

    /// Reads and checks a material file.
    pub fn read(path: &Path) -> Result<Self> {
        let m: Self = read_json(path)?;
        m.check().with_context(|| format!("invalid material {}", path.display()))?;
        Ok(m)
    }

    fn check(&self) -> Result<()> {
        check_header(&self.format, self.version, MATERIAL_FORMAT)?;
        if self.color.is_some() == self.texture.is_some() {
            bail!("set exactly one of `color` or `texture`");
        }
        Ok(())
    }
}

/// Every material of the assets folder, by name.
pub fn load_all(assets: &Path) -> Result<BTreeMap<String, Material>> {
    let files = scan_all(assets, MATERIAL_SUFFIX)?;
    if files.len() > MAX_MATERIALS {
        bail!("too many materials ({}, max {MAX_MATERIALS})", files.len());
    }
    let mut out = BTreeMap::new();
    let mut errors = Errors::default();
    for (name, path) in files {
        let r = if name == NO_MATERIAL {
            Err(anyhow::anyhow!(
                "{}: {NO_MATERIAL:?} is reserved (it hides a volume face) and cannot name a material",
                path.display()
            ))
        } else {
            Material::read(&path)
        };
        if let Some(m) = errors.take(r) {
            out.insert(name, m);
        }
    }
    errors.finish()?;
    Ok(out)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn load(files: &[(&str, &str)]) -> Result<BTreeMap<String, Material>> {
        let t = tempfile::tempdir().unwrap();
        for (name, keys) in files {
            let f = t.path().join(name);
            std::fs::create_dir_all(f.parent().unwrap()).unwrap();
            let text = format!("{{\"format\": \"tinyengine.material\", \"version\": 1{keys}}}");
            std::fs::write(f, text).unwrap();
        }
        load_all(t.path())
    }

    #[test]
    fn materials_are_found_in_any_folder() {
        let m = load(&[
            ("a.material.json", ", \"color\": \"#5b8c3a\""),
            ("x/y/b.material.json", ", \"texture\": \"road\", \"unlit\": true, \"no_fog\": true"),
        ])
        .unwrap();
        assert_eq!(m["a"], Material::flat("#5b8c3a"));
        assert_eq!(m["b"].texture.as_deref(), Some("road"));
        assert!(m["b"].color.is_none() && m["b"].unlit && m["b"].no_fog);
    }

    #[test]
    fn invalid_materials_are_refused() {
        let color = ", \"color\": \"#000000\"";
        for (files, why) in [
            (vec![("a.material.json", "")], "exactly one"),
            (
                vec![("a.material.json", ", \"color\": \"#000000\", \"texture\": \"t\"")],
                "exactly one",
            ),
            (vec![("a.material.json", ", \"colour\": \"#000000\"")], "unknown field"),
            (vec![("none.material.json", color)], "reserved"),
            (vec![("x/a.material.json", color), ("y/a.material.json", color)], "a.material.json"),
        ] {
            let e = format!("{:#}", load(&files).unwrap_err());
            assert!(e.contains(why), "{e}");
        }
    }
}
