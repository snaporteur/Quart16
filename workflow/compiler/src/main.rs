//! The command line of the asset compiler: compiles a project, prints the warnings and the
//! report, checks the budgets and writes `data.c` / `data.h`.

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
    // The command line overrides the project's budgets.
    let mut budget = c.project.budget.clone();
    budget.flash_kb = cli.flash_kb.unwrap_or(budget.flash_kb);
    budget.max_tris_per_object = cli.max_tris.unwrap_or(budget.max_tris_per_object);
    budget.max_verts_per_object = cli.max_verts.unwrap_or(budget.max_verts_per_object);
    let limits = report::Limits::from(&budget);
    if cli.report {
        print!("{}", report::full_report(&c, &limits));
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
