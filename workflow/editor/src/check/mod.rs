//! Checking the project on the disk with the asset compiler, in a background thread.

pub mod run;

use std::path::{Path, PathBuf};
use std::sync::Arc;
use std::sync::mpsc::{Receiver, TryRecvError, channel};
use std::time::Instant;

use tinyengine_compiler::{compile, report};

/// Called from another thread to have a frame drawn.
pub type Wake = Arc<dyn Fn() + Send + Sync>;

#[derive(Debug, Clone, PartialEq)]
pub struct Problem {
    pub error: bool,
    pub text: String,
    /// The file it is about, when the text names one.
    pub file: Option<PathBuf>,
    /// The cell of the scene it names.
    pub cell: Option<[usize; 2]>,
}

impl Problem {
    /// As it is shown and copied.
    pub fn line(&self) -> String {
        format!("{}: {}", if self.error { "error" } else { "warning" }, self.text)
    }
}

/// The last cell a message names: `cell (x, z)`, or the first of `cells (x, z)-(x, z)`.
fn cell(text: &str) -> Option<[usize; 2]> {
    let at = ["cell (", "cells ("].iter().filter_map(|k| Some(text.rfind(k)? + k.len())).max()?;
    let (x, rest) = text[at..].split_once(", ")?;
    let (z, _) = rest.split_once(')')?;
    Some([x.parse().ok()?, z.parse().ok()?])
}

/// The result of a check.
pub struct Report {
    pub problems: Vec<Problem>,
    /// Lines for the console.
    pub log: String,
}

/// The file a message of the compiler is about: the one whose path or name it quotes first.
fn locate(text: &str, files: &[PathBuf]) -> Option<PathBuf> {
    let quoted = |f: &PathBuf| {
        let path = f.display().to_string();
        let file = f.file_name()?.to_str()?;
        let (name, kind) = file.strip_suffix(".json")?.split_once('.')?;
        let mut all = vec![path, format!("{kind} {name:?}"), format!("{kind} {name}:")];
        if kind == "scene" {
            // Its blocks are part of it.
            all.extend([format!("maps/{name}/"), format!("\"{name}_block_")]);
        }
        all.iter().filter_map(|s| text.find(s.as_str())).min()
    };
    let found = files.iter().filter_map(|f| Some((quoted(f)?, f)));
    found.min_by_key(|m| m.0).map(|m| m.1.clone())
}

/// Compiles the project without writing anything.
fn check(dir: &Path, project: &str, files: &[PathBuf]) -> Report {
    let start = Instant::now();
    // The compiler stops at its first error; a failed assertion of its own is one too.
    let result = std::panic::catch_unwind(|| {
        let c = compile::compile_project(dir, project)?;
        let limits = report::Limits::from(&c.project.budget);
        let budget = report::check(&c.game, &limits).err();
        anyhow::Ok((c.warnings.clone(), budget, report::report(&c.game, &limits)))
    })
    .unwrap_or_else(|_| Err(anyhow::anyhow!("the compiler failed unexpectedly")));
    let problem = |error, text: String| {
        let file = locate(&text, files);
        let cell = cell(&text);
        Problem { error, text, file, cell }
    };
    let (problems, details) = match result {
        Err(e) => (vec![problem(true, format!("{e:#}"))], String::new()),
        Ok((warnings, budget, text)) => {
            let errors = budget.into_iter().map(|e| problem(true, format!("{e:#}")));
            let all = errors.chain(warnings.into_iter().map(|w| problem(false, w))).collect();
            (all, text)
        }
    };
    let ms = start.elapsed().as_millis();
    let errors = problems.iter().filter(|p| p.error).count();
    let warnings = problems.len() - errors;
    let log = format!(
        "Checked {project} in {ms} ms: {errors} error(s), {warnings} warning(s)\n{details}"
    );
    Report { problems, log }
}

#[derive(Default)]
pub struct Checker {
    running: Option<Receiver<Report>>,
    /// Something changed during the check: start again when it ends.
    again: bool,
}

impl Checker {
    /// Checks a project; `files` are the ones its messages may be about.
    pub fn start(&mut self, project: &Path, files: Vec<PathBuf>, wake: Wake) {
        if self.running.is_some() {
            self.again = true;
            return;
        }
        let (tx, rx) = channel();
        self.running = Some(rx);
        let dir = project.parent().unwrap_or(Path::new(".")).to_path_buf();
        let name = project.file_name().unwrap_or_default().to_string_lossy().into_owned();
        std::thread::spawn(move || {
            let _ = tx.send(check(&dir, &name, &files));
            wake();
        });
    }

    pub fn running(&self) -> bool {
        self.running.is_some()
    }

    /// The report of a check that just ended, and whether another one is wanted.
    pub fn poll(&mut self) -> Option<(Report, bool)> {
        match self.running.as_ref()?.try_recv() {
            Err(TryRecvError::Empty) => None,
            Err(TryRecvError::Disconnected) => {
                self.running = None;
                None
            }
            Ok(r) => {
                self.running = None;
                Some((r, std::mem::take(&mut self.again)))
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::doc::tests::assets;

    #[test]
    fn a_valid_project_has_no_error_and_a_broken_one_names_its_file() {
        let (_t, dir) = assets();
        let file = dir.join("objects/car.object.json");
        let files = vec![dir.join("objects/door.object.json"), file.clone()];
        let r = check(&dir, "test.project.json", &files);
        assert!(r.problems.iter().all(|p| !p.error), "{:?}", r.problems);
        let text = std::fs::read_to_string(&file).unwrap();
        std::fs::write(&file, text.replace("car_body", "nothing")).unwrap();
        let r = check(&dir, "test.project.json", &files);
        assert_eq!(r.problems.len(), 1);
        assert!(r.problems[0].error && r.problems[0].text.contains("nothing"));
        assert_eq!(r.problems[0].file, Some(file));
    }

    #[test]
    fn a_message_names_a_cell() {
        let text = "scene city: roads: the road segment at cells (64, 48)-(67, 51) ends against \
                    cell (64, 52), which is not part of one junction";
        assert_eq!(cell(text), Some([64, 52]));
        assert_eq!(cell("cells (2, 0)-(11, 3) is not"), Some([2, 0]));
        assert_eq!(cell("no place"), None);
        let files = [PathBuf::from("a/city.scene.json"), PathBuf::from("a/car.object.json")];
        assert_eq!(locate(text, &files), Some(files[0].clone()));
    }

    #[test]
    fn a_change_during_a_check_asks_for_another() {
        let (_t, dir) = assets();
        let mut c = Checker::default();
        let wake: Wake = Arc::new(|| ());
        let project = dir.join("test.project.json");
        c.start(&project, Vec::new(), wake.clone());
        c.start(&project, Vec::new(), wake);
        let (_, again) = loop {
            match c.poll() {
                Some(r) => break r,
                None => std::thread::sleep(std::time::Duration::from_millis(5)),
            }
        };
        assert!(again && !c.running());
    }
}
