//! The tinyengine editor (`docs/editor.md`): the prototype of milestone M0.
//!
//! - [`geom`]: view cameras and grids. No GPU.
//! - [`doc`]: the open documents. No GPU.
//! - [`view`]: the `wgpu` renderer of the views.
//! - [`ui`]: the ImGui interface.
//! - [`gfx`]: the device and one frame of the whole interface, in a window or not.
//! - [`app`]: the window and its events.

mod app;
mod doc;
mod geom;
mod gfx;
mod ui;
mod view;

use std::path::PathBuf;

use anyhow::Result;
use clap::Parser;

/// The tinyengine editor.
#[derive(Parser)]
#[command(version)]
struct Cli {
    /// Files to open, one tab each (.scene.json, .object.json, .gamestate.json, .png).
    files: Vec<PathBuf>,
    /// Draw one frame without opening a window, write it to this PNG file and quit.
    #[arg(long, value_name = "PNG")]
    screenshot: Option<PathBuf>,
}

fn main() -> Result<()> {
    let cli = Cli::parse();
    let mut docs = doc::Documents::default();
    for f in &cli.files {
        docs.open(f)?;
    }
    let editor = ui::Editor::new(docs);
    match &cli.screenshot {
        Some(path) => gfx::screenshot(editor, [1440, 900], path),
        None => app::run(editor),
    }
}
