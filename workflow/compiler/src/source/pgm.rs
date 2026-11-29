//! Binary PGM images (Netpbm `P5`, maximum value 255): the terrain grids of a scene
//! (`docs/formats.md` §4.1). One byte per pixel, rows from top to bottom.

use std::path::Path;

use anyhow::{Context, Result, bail};

/// A grey image: `width * height` bytes, row-major from the top-left pixel.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Pgm {
    pub width: usize,
    pub height: usize,
    pub pixels: Vec<u8>,
}

impl Pgm {
    /// Parses a binary PGM. The header is `P5`, the width, the height and 255, separated by
    /// whitespace, with `#` comments up to the end of their line; one whitespace byte ends it.
    pub fn parse(data: &[u8]) -> Result<Self> {
        let mut pos = 0usize;
        let mut token = || -> Result<String> {
            loop {
                match data.get(pos) {
                    Some(b'#') => {
                        while data.get(pos).is_some_and(|&b| b != b'\n') {
                            pos += 1;
                        }
                    }
                    Some(b) if b.is_ascii_whitespace() => pos += 1,
                    Some(_) => break,
                    None => bail!("the PGM header ends too early"),
                }
            }
            let start = pos;
            while data.get(pos).is_some_and(|b| !b.is_ascii_whitespace() && *b != b'#') {
                pos += 1;
            }
            Ok(String::from_utf8_lossy(&data[start..pos]).into_owned())
        };
        if token()? != "P5" {
            bail!("not a binary PGM image (it must start with \"P5\")");
        }
        let mut number = |what: &str| -> Result<usize> {
            let t = token()?;
            t.parse().with_context(|| format!("PGM {what} {t:?} is not a number"))
        };
        let width = number("width")?;
        let height = number("height")?;
        let max = number("maximum value")?;
        if max != 255 {
            bail!("PGM maximum value {max}: only 255 (one byte per pixel) is read");
        }
        if !data.get(pos).is_some_and(|b| b.is_ascii_whitespace()) {
            bail!("the PGM header must end with one whitespace byte");
        }
        let pixels = &data[pos + 1..];
        if pixels.len() != width * height {
            bail!(
                "{width}x{height} PGM holds {} bytes of pixels, expected {}",
                pixels.len(),
                width * height
            );
        }
        Ok(Self { width, height, pixels: pixels.to_vec() })
    }

    pub fn load(path: &Path) -> Result<Self> {
        let data =
            std::fs::read(path).with_context(|| format!("cannot read {}", path.display()))?;
        Self::parse(&data).with_context(|| format!("invalid PGM image {}", path.display()))
    }

    /// The file bytes: `P5\n<w> <h>\n255\n` and the pixels.
    #[cfg(test)]
    pub fn to_bytes(&self) -> Vec<u8> {
        let mut out = format!("P5\n{} {}\n255\n", self.width, self.height).into_bytes();
        out.extend_from_slice(&self.pixels);
        out
    }

    /// Writes the image, for the tests that need scene files.
    #[cfg(test)]
    pub fn save(&self, path: &Path) -> Result<()> {
        std::fs::write(path, self.to_bytes())
            .with_context(|| format!("cannot write {}", path.display()))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn round_trip_and_comments() {
        let p = Pgm { width: 3, height: 2, pixels: vec![0, 1, 2, 253, 254, 255] };
        assert_eq!(Pgm::parse(&p.to_bytes()).unwrap(), p);
        let mut d = b"P5 # heights\n3\t2 # size\n255\n".to_vec();
        d.extend_from_slice(&p.pixels);
        assert_eq!(Pgm::parse(&d).unwrap(), p);
    }

    #[test]
    fn errors_are_clear() {
        let e = |d: &[u8]| format!("{:#}", Pgm::parse(d).unwrap_err());
        assert!(e(b"P2\n1 1\n255\n0").contains("binary PGM"));
        assert!(e(b"P5\n1 1\n65535\n00").contains("only 255"));
        assert!(e(b"P5\n2 2\n255\n\x00\x01\x02").contains("expected 4"));
        assert!(e(b"P5\nx 2\n255\n").contains("width"));
        assert!(e(b"P5\n2").contains("too early"));
    }
}
