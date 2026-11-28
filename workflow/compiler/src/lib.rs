//! tinyengine asset compiler: JSON project, scenes and objects + PNG textures → `data.c` /
//! `data.h`. The source formats are specified in `docs/formats.md`.
//!
//! Two layers:
//! * the front-end (`project`, `scene`, `object`, `mesh`, `texture`, `palette`, `font`, `cutscene`, `compile`)
//!   loads and validates the assets into the C-independent IR of [`ir`];
//! * [`emit_c`] lays the IR out as the `static const` structs of `src/engine/e_assets.h`.

pub mod color;
pub mod compile;
pub mod cutscene;
pub mod emit_c;
pub mod font;
pub mod impostor;
pub mod ir;
pub mod library;
pub mod mesh;
pub mod object;
pub mod palette;
pub mod pgm;
pub mod project;
pub mod pvs;
pub mod report;
pub mod roads;
pub mod scene;
pub mod texture;

use std::path::Path;

use anyhow::{Context, Result};

/// Writes `data.c` and `data.h` into `out_dir`.
pub fn write_outputs(game: &ir::IrGame, out_dir: &Path) -> Result<()> {
    std::fs::create_dir_all(out_dir)
        .with_context(|| format!("cannot create {}", out_dir.display()))?;
    let h = emit_c::emit_data_h(game)?;
    let c = emit_c::emit_data_c(game);
    for (name, text) in [("data.h", h), ("data.c", c)] {
        let p = out_dir.join(name);
        std::fs::write(&p, text).with_context(|| format!("cannot write {}", p.display()))?;
    }
    Ok(())
}
