//! tinyengine asset compiler: JSON project, scenes, objects and cutscenes + PNG and PGM
//! images → `data.c` / `data.h`. The source formats are specified in `docs/formats.md`.
//!
//! Three stages, each usable on its own (the command line, in `main.rs`, chains them):
//!
//! 1. **Load** ([`source`]): [`source::Sources::load`] reads the files of a project and
//!    checks each one on its own. It depends on neither of the other stages.
//! 2. **Compile** ([`compile`]): [`compile::compile_sources`] checks the references between
//!    the files, reads the images and builds the C-independent representation of [`ir`].
//!    A project is valid when this succeeds; nothing is written.
//! 3. **Emit** ([`emit_c`]): lays the representation out as the `static const` structs of
//!    `src/engine/e_assets.h`. [`report`] gives its size and checks the project's budgets.
//!
//! The other modules are the passes of stage 2.

pub mod color;
pub mod compile;
pub mod emit_c;
pub mod ir;
pub mod report;

pub mod cutscene;
pub mod font;
mod geometry;
mod library;
mod light;
mod logic;
mod map;
mod palette;
mod prefab;
mod pvs;
mod roads;
mod texture;
mod ui;

/// The source files, in their own crate.
pub use tinyengine_formats as source;

use std::path::Path;

use anyhow::{Context, Result};

/// Writes `data.c` and `data.h` into `out_dir`, creating it if needed.
pub fn write_outputs(game: &ir::IrGame, out_dir: &Path) -> Result<()> {
    std::fs::create_dir_all(out_dir)
        .with_context(|| format!("cannot create {}", out_dir.display()))?;
    let c = emit_c::emit_data_c(game);
    let h = emit_c::emit_data_h_with(game, emit_c::data_hash(&c))?;
    for (name, text) in [("data.h", h), ("data.c", c)] {
        let p = out_dir.join(name);
        std::fs::write(&p, text).with_context(|| format!("cannot write {}", p.display()))?;
    }
    Ok(())
}
