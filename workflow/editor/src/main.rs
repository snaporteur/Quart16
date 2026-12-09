//! The Quart16 editor (`docs/editor.md`).
//!
//! - [`geom`]: view cameras and grids. No GPU.
//! - [`doc`]: the open project and documents: undo, saving, references. No GPU.
//! - [`check`]: checking the project with the compiler, in the background. No GPU.
//! - [`view`]: the `wgpu` renderer of the views.
//! - [`ui`]: the ImGui interface.
//! - [`gfx`]: the device and one frame of the whole interface, in a window or not.
//! - [`app`]: the window and its events.
//! - `menu_bar`: the system's menu bar, on macOS only.

mod app;
mod check;
mod doc;
mod geom;
mod gfx;
#[cfg(target_os = "macos")]
mod menu_bar;
mod settings;
mod ui;
mod view;

use std::path::PathBuf;

use anyhow::Result;
use clap::Parser;

/// The Quart16 editor.
#[derive(Parser)]
#[command(version)]
struct Cli {
    /// A project file, then files to open, one tab each (.scene.json, .object.json,
    /// .gamestate.json, .png). Without a project file, the project.json of the files' folder.
    files: Vec<PathBuf>,
    /// Draw one frame without opening a window, write it to this PNG file and quit.
    #[arg(long, value_name = "PNG")]
    screenshot: Option<PathBuf>,
}

fn main() -> Result<()> {
    let cli = Cli::parse();
    let settings = match cli.screenshot {
        Some(_) => settings::Settings::default(),
        None => settings::Settings::load(),
    };
    let mut editor = ui::Editor::new(settings);
    for f in &cli.files {
        editor.open_path(f)?;
    }
    match &cli.screenshot {
        Some(path) => gfx::screenshot(editor, [1440, 900], path),
        None => app::run(editor),
    }
}
