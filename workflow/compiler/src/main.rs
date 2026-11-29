use std::path::PathBuf;
use std::process::ExitCode;

use clap::Parser;

use tinyengine_compiler::source::project;
use tinyengine_compiler::{compile, report, write_outputs};

/// Compiles tinyengine assets (JSON project, scenes and objects, PNG textures) into data.c / data.h.
#[derive(Parser)]
#[command(version)]
struct Cli {
    /// Assets directory (holds project.json, scenes/, objects/, textures/).
    assets_dir: PathBuf,
    /// Project file in the assets directory.
    #[arg(long, default_value = project::DEFAULT_PROJECT)]
    project: String,
    /// Output directory for data.c and data.h.
    #[arg(short, long, default_value = ".")]
    out: PathBuf,
    /// Print the budget report.
    #[arg(long)]
    report: bool,
    /// Flash budget in KiB (overrides the project's budget.flash_kb).
    #[arg(long, value_name = "KIB")]
    flash_kb: Option<u32>,
    /// Maximum triangles per object (overrides the project).
    #[arg(long, value_name = "N")]
    max_tris: Option<u32>,
    /// Maximum vertices per object (overrides the project).
    #[arg(long, value_name = "N")]
    max_verts: Option<u32>,
}

fn run(cli: &Cli) -> anyhow::Result<()> {
    let c = compile::compile_project(&cli.assets_dir, &cli.project)?;
    for w in &c.warnings {
        eprintln!("warning: {w}");
    }
    let b = &c.project.budget;
    let limits = report::Limits {
        flash_bytes: cli.flash_kb.unwrap_or(b.flash_kb) as usize * 1024,
        max_tris_per_object: cli.max_tris.unwrap_or(b.max_tris_per_object),
        max_verts_per_object: cli.max_verts.unwrap_or(b.max_verts_per_object),
    };
    if cli.report {
        print!("{}", report::report(&c.game, &limits));
        for (k, sc) in c.game.scenes.iter().enumerate() {
            println!("Scene {}:", sc.name);
            if c.scenes[k].pvs {
                println!("{}", report::pvs_line(&c.pvs[k]));
            }
            if c.scenes[k].roads {
                println!("{}", report::roads_line(&sc.roads));
            }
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
