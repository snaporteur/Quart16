//! Recreates, from code, the parts of the demo and test assets that are tedious to edit by
//! hand: the textures and the terrain grids of the scenes.
//!
//! - `textures.rs` draws `textures/*.png`.
//! - `maps/` lays out `scenes/<name>.scene.{ground,heights,flags,walk}.pgm` and `.traffic.bin`.
//! - `roads/` derives these last two from the streets; `--convert` does it once for a scene file
//!   of version 2.
//!
//! The scene and object JSON files, the cutscenes and the font are not generated.
//!
//! This tool is not part of the game build. It is run by hand after editing a map or a texture
//! here; `--check` tells which asset files no longer match the code (for instance because they
//! were edited with an image tool, which is allowed).

mod maps;
mod output;
mod roads;
mod terrain;
mod textures;

use std::path::{Path, PathBuf};
use std::process::ExitCode;

use anyhow::{Result, bail};
use clap::Parser;

use output::{Asset, State};

/// Writes the generated textures and terrain grids into an assets directory.
#[derive(Parser)]
#[command(version)]
struct Cli {
    /// Assets directory (receives textures/ and scenes/). It must exist.
    #[arg(required_unless_present = "convert")]
    assets_dir: Option<PathBuf>,
    /// Instead: bring scene files of version 2 to version 3, making their traffic and walk
    /// files from the materials named `road` and `sidewalk`.
    #[arg(long, num_args = 1.., conflicts_with = "assets_dir")]
    convert: Vec<PathBuf>,
    /// Write nothing: report each file that differs from the generated one, and fail if any
    /// does.
    #[arg(long)]
    check: bool,
}

/// Every file the tool is responsible for.
fn generated_assets() -> Result<Vec<Asset>> {
    let mut assets = Vec::new();
    for (name, image) in textures::all() {
        assets.push(Asset::texture(format!("textures/{name}.png"), image));
    }
    for (name, terrain, traffic) in maps::all() {
        let grids = terrain.grids();
        let path = |grid: &str| format!("scenes/{name}.scene.{grid}.pgm");
        assets.push(Asset::grid(path("ground"), grids.ground));
        assets.push(Asset::grid(path("heights"), grids.heights));
        assets.push(match grids.flags {
            Some(flags) => Asset::grid(path("flags"), flags),
            None => Asset::no_file(path("flags")),
        });
        let (streets, walk) = terrain.ways()?;
        let traffic = traffic.unwrap_or(streets);
        assets.push(match walk {
            Some(walk) => Asset::grid(path("walk"), walk),
            None => Asset::no_file(path("walk")),
        });
        let file = format!("scenes/{name}.scene.traffic.bin");
        assets.push(match traffic.nodes.is_empty() {
            true => Asset::no_file(file),
            false => Asset::bytes(file, traffic.to_bytes()),
        });
    }
    Ok(assets)
}

/// Compares `dir` with the generated files. Returns whether everything matches.
fn check(dir: &Path, assets: &[Asset]) -> Result<bool> {
    let mut differences = 0;
    for asset in assets {
        let path = &asset.path;
        match asset.state(dir)? {
            State::UpToDate => continue,
            State::Missing => println!("missing: {path}"),
            State::Differs(why) => println!("differs: {path}: {why}"),
            State::Unwanted => println!("unwanted: {path}: the generated map has no such file"),
        }
        differences += 1;
    }
    let files = assets.iter().filter(|a| a.is_file()).count();
    if differences == 0 {
        println!("{files} generated files checked, no difference");
    } else {
        println!("{differences} difference(s) with the generated files");
    }
    Ok(differences == 0)
}

/// Writes into `dir` every generated file that is missing or differs. Files that already match
/// are left untouched. Returns whether `dir` now matches: a file that should not exist is
/// reported and left for its owner to delete.
fn write(dir: &Path, assets: &[Asset]) -> Result<bool> {
    let (mut written, mut unchanged, mut unwanted) = (0, 0, 0);
    for asset in assets {
        match asset.state(dir)? {
            State::UpToDate => unchanged += usize::from(asset.is_file()),
            State::Missing | State::Differs(_) => {
                asset.write(dir)?;
                println!("wrote {}", asset.path);
                written += 1;
            }
            State::Unwanted => {
                eprintln!(
                    "warning: {}: the generated map has no such file; delete it by hand",
                    asset.path
                );
                unwanted += 1;
            }
        }
    }
    println!("{written} file(s) written, {unchanged} already up to date");
    Ok(unwanted == 0)
}

fn run(cli: &Cli) -> Result<bool> {
    for path in &cli.convert {
        roads::convert(path)?;
    }
    let Some(dir) = &cli.assets_dir else { return Ok(true) };
    if !dir.is_dir() {
        bail!("{} is not a directory", dir.display());
    }
    let assets = generated_assets()?;
    if cli.check { check(dir, &assets) } else { write(dir, &assets) }
}

/// Exit code: 0 when the directory matches the code, 1 when it does not, 2 on an error.
fn main() -> ExitCode {
    match run(&Cli::parse()) {
        Ok(true) => ExitCode::SUCCESS,
        Ok(false) => ExitCode::FAILURE,
        Err(e) => {
            eprintln!("error: {e:#}");
            ExitCode::from(2)
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::terrain::Grid;

    fn small_assets() -> Vec<Asset> {
        let grid = Grid { width: 2, height: 1, pixels: vec![3, 4] };
        vec![Asset::grid("scenes/a.pgm".into(), grid), Asset::no_file("scenes/b.pgm".into())]
    }

    #[test]
    fn check_writes_nothing_and_write_makes_it_pass() {
        let dir = tempfile::tempdir().unwrap();
        let assets = small_assets();
        assert!(!check(dir.path(), &assets).unwrap());
        assert!(!dir.path().join("scenes").exists());
        assert!(write(dir.path(), &assets).unwrap());
        assert!(check(dir.path(), &assets).unwrap());
    }

    #[test]
    fn an_unwanted_file_is_reported_and_kept() {
        let dir = tempfile::tempdir().unwrap();
        let assets = small_assets();
        write(dir.path(), &assets).unwrap();
        let unwanted = dir.path().join("scenes/b.pgm");
        std::fs::write(&unwanted, b"x").unwrap();
        assert!(!check(dir.path(), &assets).unwrap());
        assert!(!write(dir.path(), &assets).unwrap());
        assert!(unwanted.exists());
    }

    #[test]
    fn a_missing_assets_directory_is_an_error() {
        let dir = tempfile::tempdir().unwrap();
        let cli =
            Cli { assets_dir: Some(dir.path().join("nowhere")), convert: Vec::new(), check: false };
        assert!(run(&cli).is_err());
        assert!(!dir.path().join("nowhere").exists());
    }
}
