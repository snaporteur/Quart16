//! The generated files, and how they compare with what an assets directory holds.
//!
//! Textures are compared pixel by pixel (the same image may be encoded in several ways), the
//! terrain grids byte by byte.

use std::io::ErrorKind;
use std::path::Path;

use anyhow::{Context, Result};
use image::{ImageFormat, RgbaImage};

use crate::terrain::Grid;

/// What a generated path must hold.
enum Content {
    /// A PNG image.
    Texture(RgbaImage),
    /// A binary PGM image.
    Grid(Grid),
    /// Any other file, compared byte by byte.
    Bytes(Vec<u8>),
    /// Nothing: an optional file that the generated map does without.
    NoFile,
}

/// One path the tool is responsible for.
pub struct Asset {
    /// Relative to the assets directory, with `/` separators.
    pub path: String,
    content: Content,
}

/// How an assets directory compares with an [`Asset`].
#[derive(Debug, PartialEq, Eq)]
pub enum State {
    UpToDate,
    Missing,
    /// The file exists with other contents; the text says what differs.
    Differs(String),
    /// The file exists but the generated map has none.
    Unwanted,
}

impl Asset {
    pub fn texture(path: String, image: RgbaImage) -> Self {
        Self { path, content: Content::Texture(image) }
    }

    pub fn grid(path: String, grid: Grid) -> Self {
        Self { path, content: Content::Grid(grid) }
    }

    pub fn bytes(path: String, bytes: Vec<u8>) -> Self {
        Self { path, content: Content::Bytes(bytes) }
    }

    pub fn no_file(path: String) -> Self {
        Self { path, content: Content::NoFile }
    }

    /// Whether the asset is a file to write (not the absence of one).
    pub fn is_file(&self) -> bool {
        !matches!(self.content, Content::NoFile)
    }

    /// Reads the file in `dir` and compares it.
    pub fn state(&self, dir: &Path) -> Result<State> {
        let file = dir.join(&self.path);
        let found = match std::fs::read(&file) {
            Ok(bytes) => Some(bytes),
            Err(e) if e.kind() == ErrorKind::NotFound => None,
            Err(e) => return Err(e).with_context(|| format!("cannot read {}", file.display())),
        };
        Ok(match (&self.content, found) {
            (Content::NoFile, None) => State::UpToDate,
            (Content::NoFile, Some(_)) => State::Unwanted,
            (_, None) => State::Missing,
            (Content::Texture(image), Some(bytes)) => compare_texture(image, &bytes),
            (Content::Grid(grid), Some(bytes)) => compare_grid(grid, &bytes),
            (Content::Bytes(want), Some(bytes)) if *want == bytes => State::UpToDate,
            (Content::Bytes(_), Some(_)) => State::Differs("other bytes".into()),
        })
    }

    /// Writes the file into `dir`, creating its directory. Does nothing for the absence of a
    /// file.
    pub fn write(&self, dir: &Path) -> Result<()> {
        if !self.is_file() {
            return Ok(());
        }
        let file = dir.join(&self.path);
        if let Some(parent) = file.parent() {
            std::fs::create_dir_all(parent)
                .with_context(|| format!("cannot create {}", parent.display()))?;
        }
        match &self.content {
            Content::Texture(image) => image.save_with_format(&file, ImageFormat::Png)?,
            Content::Grid(grid) => std::fs::write(&file, grid.to_pgm())?,
            Content::Bytes(bytes) => std::fs::write(&file, bytes)?,
            Content::NoFile => {}
        }
        Ok(())
    }
}

/// Compares a generated texture with the bytes of a PNG file, as 8-bit RGBA pixels.
fn compare_texture(expected: &RgbaImage, file: &[u8]) -> State {
    let found = match image::load_from_memory_with_format(file, ImageFormat::Png) {
        Ok(image) => image.to_rgba8(),
        Err(e) => return State::Differs(format!("not a readable PNG image ({e})")),
    };
    if found.dimensions() != expected.dimensions() {
        let ((w, h), (ew, eh)) = (found.dimensions(), expected.dimensions());
        return State::Differs(format!("{w}x{h} pixels, expected {ew}x{eh}"));
    }
    let mut wrong = expected.enumerate_pixels().filter(|&(x, y, p)| found.get_pixel(x, y) != p);
    match wrong.next() {
        None => State::UpToDate,
        Some((x, y, _)) => {
            State::Differs(format!("{} pixel(s), first at ({x}, {y})", 1 + wrong.count()))
        }
    }
}

/// Compares a generated grid with the bytes of a PGM file.
fn compare_grid(expected: &Grid, file: &[u8]) -> State {
    let bytes = expected.to_pgm();
    if file == bytes {
        return State::UpToDate;
    }
    let header = &bytes[..bytes.len() - expected.pixels.len()];
    match file.strip_prefix(header) {
        Some(pixels) if pixels.len() == expected.pixels.len() => {
            let mut wrong = (0..pixels.len()).filter(|&i| pixels[i] != expected.pixels[i]);
            // The files differ and their headers do not, so at least one pixel does.
            let first = wrong.next().unwrap_or(0);
            let (x, y) = (first % expected.width, first / expected.width);
            State::Differs(format!("{} pixel(s), first at ({x}, {y})", 1 + wrong.count()))
        }
        _ => State::Differs(format!(
            "another header or length ({} bytes, expected {} for {}x{} pixels)",
            file.len(),
            bytes.len(),
            expected.width,
            expected.height
        )),
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use image::Rgba;

    #[test]
    fn textures_are_compared_by_pixels() {
        let dir = tempfile::tempdir().unwrap();
        let mut image = RgbaImage::from_pixel(4, 4, Rgba([9, 9, 9, 255]));
        let asset = Asset::texture("textures/t.png".into(), image.clone());
        assert_eq!(asset.state(dir.path()).unwrap(), State::Missing);
        asset.write(dir.path()).unwrap();
        assert_eq!(asset.state(dir.path()).unwrap(), State::UpToDate);
        // The same pixels saved without the alpha channel: other bytes, same image.
        let file = dir.path().join("textures/t.png");
        image::DynamicImage::ImageRgba8(image.clone()).to_rgb8().save(&file).unwrap();
        assert_eq!(asset.state(dir.path()).unwrap(), State::UpToDate);
        image.put_pixel(2, 1, Rgba([0, 0, 0, 255]));
        image.save(&file).unwrap();
        let expected = State::Differs("1 pixel(s), first at (2, 1)".into());
        assert_eq!(asset.state(dir.path()).unwrap(), expected);
        std::fs::write(&file, b"nothing").unwrap();
        assert!(matches!(asset.state(dir.path()).unwrap(), State::Differs(_)));
    }

    #[test]
    fn grid_differences_are_located() {
        let grid = Grid { width: 3, height: 2, pixels: vec![0; 6] };
        let mut file = grid.to_pgm();
        assert_eq!(compare_grid(&grid, &file), State::UpToDate);
        let last = file.len() - 1;
        file[last] = 1;
        file[last - 1] = 1;
        let expected = State::Differs("2 pixel(s), first at (1, 1)".into());
        assert_eq!(compare_grid(&grid, &file), expected);
        file.pop();
        let State::Differs(why) = compare_grid(&grid, &file) else { panic!("not reported") };
        assert!(why.starts_with("another header or length"), "{why}");
    }
}
