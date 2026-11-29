//! The rules every source file shares: JSON reading, the `format` and `version` header,
//! resource names and folder scanning (`docs/formats.md` §2).

use std::marker::PhantomData;
use std::path::{Path, PathBuf};

use anyhow::{Context, Result, bail};
use serde::de::{DeserializeOwned, MapAccess, Visitor};
use serde::ser::{Serialize, SerializeMap, Serializer};
use serde::{Deserialize, Deserializer};

/// Version 1 of every source format.
pub const FORMAT_VERSION: u32 = 1;

/// Reads and parses a JSON file into `T`, with the file name and the line in the error.
pub fn read_json<T: DeserializeOwned>(path: &Path) -> Result<T> {
    let text =
        std::fs::read_to_string(path).with_context(|| format!("cannot read {}", path.display()))?;
    serde_json::from_str(&text).with_context(|| format!("invalid JSON file {}", path.display()))
}

/// Checks the `format` and `version` keys every source file starts with.
pub fn check_header(format: &str, version: u32, expected: &str) -> Result<()> {
    check_version(format, version, expected, FORMAT_VERSION)
}

/// Same as [`check_header`], for a format at another version.
pub fn check_version(format: &str, version: u32, expected: &str, supported: u32) -> Result<()> {
    if format != expected {
        bail!("\"format\" is {format:?}, expected {expected:?}");
    }
    if version != supported {
        bail!("\"version\" {version} is not supported (this compiler reads version {supported})");
    }
    Ok(())
}

/// A JSON object whose keys keep the order of the file.
#[derive(Debug, Clone)]
pub struct Ordered<T>(pub Vec<(String, T)>);

impl<T> Default for Ordered<T> {
    fn default() -> Self {
        Self(Vec::new())
    }
}

impl<T> Ordered<T> {
    pub fn get(&self, name: &str) -> Option<&T> {
        self.0.iter().find(|(n, _)| n == name).map(|(_, v)| v)
    }
    pub fn is_empty(&self) -> bool {
        self.0.is_empty()
    }
    pub fn position(&self, name: &str) -> Option<usize> {
        self.0.iter().position(|(n, _)| n == name)
    }
}

impl<'de, T: Deserialize<'de>> Deserialize<'de> for Ordered<T> {
    fn deserialize<D: Deserializer<'de>>(d: D) -> Result<Self, D::Error> {
        struct V<T>(PhantomData<T>);
        impl<'de, T: Deserialize<'de>> Visitor<'de> for V<T> {
            type Value = Ordered<T>;
            fn expecting(&self, f: &mut std::fmt::Formatter) -> std::fmt::Result {
                f.write_str("an object")
            }
            fn visit_map<A: MapAccess<'de>>(self, mut m: A) -> Result<Self::Value, A::Error> {
                let mut out: Vec<(String, T)> = Vec::new();
                while let Some((k, v)) = m.next_entry::<String, T>()? {
                    if out.iter().any(|(n, _)| *n == k) {
                        return Err(serde::de::Error::custom(format!("{k:?} is given twice")));
                    }
                    out.push((k, v));
                }
                Ok(Ordered(out))
            }
        }
        d.deserialize_map(V(PhantomData))
    }
}

impl<T: Serialize> Serialize for Ordered<T> {
    fn serialize<S: Serializer>(&self, s: S) -> Result<S::Ok, S::Error> {
        let mut m = s.serialize_map(Some(self.0.len()))?;
        for (k, v) in &self.0 {
            m.serialize_entry(k, v)?;
        }
        m.end()
    }
}

/// The default of an optional flag, left out of the written files.
pub(crate) fn is_false(b: &bool) -> bool {
    !*b
}

/// The default of an optional number, left out of the written files.
pub(crate) fn is_zero(x: &f64) -> bool {
    *x == 0.0
}

/// Resource names (file names, materials, spawns, instance ids): `[a-z0-9_]+`.
pub fn check_name(name: &str) -> Result<()> {
    if name.is_empty()
        || !name.bytes().all(|b| b.is_ascii_lowercase() || b.is_ascii_digit() || b == b'_')
    {
        bail!("{name:?} is not a valid name: use lower-case letters, digits and `_`");
    }
    Ok(())
}

/// The resource files of `dir` with the suffix `suffix` (e.g. `.object.json`), as
/// `(name, path)` sorted by name: the compiler assigns indices in this order.
pub fn scan(dir: &Path, suffix: &str) -> Result<Vec<(String, PathBuf)>> {
    let mut out = Vec::new();
    let rd = std::fs::read_dir(dir).with_context(|| format!("cannot read {}", dir.display()))?;
    for e in rd {
        let p = e?.path();
        let Some(file) = p.file_name().and_then(|f| f.to_str()) else { continue };
        if let Some(name) = file.strip_suffix(suffix) {
            check_name(name).with_context(|| format!("file {}", p.display()))?;
            out.push((name.to_string(), p));
        }
    }
    out.sort();
    Ok(out)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn names_are_checked() {
        assert!(check_name("block_tall2").is_ok());
        assert!(check_name("Block").is_err());
        assert!(check_name("a-b").is_err());
        assert!(check_name("").is_err());
    }

    #[test]
    fn headers_are_checked() {
        assert!(check_header("tinyengine.scene", 1, "tinyengine.scene").is_ok());
        assert!(check_header("tinyengine.object", 1, "tinyengine.scene").is_err());
        assert!(check_header("tinyengine.scene", 2, "tinyengine.scene").is_err());
    }
}
