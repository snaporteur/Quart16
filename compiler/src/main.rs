use std::path::PathBuf;
use std::process::ExitCode;

use clap::Parser;

use tinyengine_compiler::{compile, report, write_outputs};

/// Compiles tinyengine assets (OBJ, PNG, Tiled maps) into data.c / data.h.
#[derive(Parser)]
#[command(version)]
struct Cli {
    /// Assets directory (holds game.toml, models/, textures/, maps/).
    assets_dir: PathBuf,
    /// Manifest file in the assets directory.
    #[arg(long, default_value = compile::DEFAULT_MANIFEST)]
    manifest: String,
    /// Output directory for data.c and data.h.
    #[arg(short, long, default_value = ".")]
    out: PathBuf,
    /// Print the budget report.
    #[arg(long)]
    report: bool,
    /// Flash budget in KiB (overrides game.toml [budget] flash_kb).
    #[arg(long, value_name = "KIB")]
    flash_kb: Option<u32>,
    /// Maximum triangles per prefab (overrides game.toml).
    #[arg(long, value_name = "N")]
    max_tris: Option<u32>,
    /// Maximum vertices per prefab (overrides game.toml).
    #[arg(long, value_name = "N")]
    max_verts: Option<u32>,
}

fn run(cli: &Cli) -> anyhow::Result<()> {
    let c = compile::compile_manifest(&cli.assets_dir, &cli.manifest)?;
    for w in &c.warnings {
        eprintln!("warning: {w}");
    }
    let b = &c.manifest.budget;
    let limits = report::Limits {
        flash_bytes: cli.flash_kb.unwrap_or(b.flash_kb) as usize * 1024,
        max_tris_per_prefab: cli.max_tris.unwrap_or(b.max_tris_per_prefab),
        max_verts_per_prefab: cli.max_verts.unwrap_or(b.max_verts_per_prefab),
    };
    if cli.report {
        print!("{}", report::report(&c.game, &limits));
        if c.manifest.pvs {
            println!("{}", report::pvs_line(&c.pvs));
        }
        if c.manifest.roads {
            println!("{}", report::roads_line(&c.game.roads));
        }
    }
    report::check(&c.game, &limits)?;
    write_outputs(&c.game, &cli.out)?;
    if cli.report {
        println!(
            "wrote {} and {}",
            cli.out.join("data.c").display(),
            cli.out.join("data.h").display()
        );
    }
    Ok(())
}

fn main() -> ExitCode {
    let cli = Cli::parse();
    match run(&cli) {
        Ok(()) => ExitCode::SUCCESS,
        Err(e) => {
            eprintln!("error: {e:#}");
            ExitCode::FAILURE
        }
    }
}
