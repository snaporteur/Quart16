//! Checking the project on the disk with the asset compiler, in a background thread.

pub mod run;

use std::path::{Path, PathBuf};
use std::sync::Arc;
use std::sync::mpsc::{Receiver, TryRecvError, channel};
use std::time::Instant;

use tinyengine_compiler::{compile, report};
use tinyengine_formats::project::{PROJECT_FILE, Project};
use tinyengine_formats::scene::{SCENE_SUFFIX, SceneFile};
use tinyengine_formats::tree::scan_all;
use tinyengine_formats::{Options, Place, StartAt, errors};

/// Called from another thread to have a frame drawn.
pub type Wake = Arc<dyn Fn() + Send + Sync>;

#[derive(Debug, Clone, PartialEq)]
pub struct Problem {
    pub error: bool,
    pub text: String,
    /// The file it is about, when the text names one.
    pub file: Option<PathBuf>,
    /// The entity of the scene it names.
    pub entity: Option<String>,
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
    /// The size of the game, empty when it does not compile.
    pub size: String,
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

/// The entity a message names: the one of the scene, not those it targets, which come after.
fn entity(text: &str) -> Option<String> {
    let found = ["entity \"", "instance \""].iter().filter_map(|k| Some((text.find(k)?, k.len())));
    let (at, len) = found.min()?;
    let (id, _) = text[at + len..].split_once('"')?;
    Some(id.to_string())
}

/// The games to compile so that every scene is checked: the project's, then, when it leaves some
/// out, all of them together, and each one that starts gamestates of its own.
fn games(dir: &Path) -> Vec<Options> {
    let mut out = vec![Options::default()];
    let Ok(p) = Project::load(&dir.join(PROJECT_FILE)) else { return out };
    let Ok(files) = scan_all(dir, SCENE_SUFFIX) else { return out };
    let all: Vec<String> = files.iter().map(|f| f.0.clone()).collect();
    if p.scenes.as_ref().is_some_and(|s| all.iter().any(|n| !s.contains(n))) {
        out.push(Options { start: None, scenes: Some(all.clone()) });
    }
    for (name, path) in files {
        let own = SceneFile::read(&path).is_ok_and(|s| !s.start.gamestates.is_empty());
        if own && name != p.start {
            let start = Some(StartAt { scene: name, place: Place::Default });
            out.push(Options { start, scenes: Some(all.clone()) });
        }
    }
    out
}

/// Compiles the project without writing anything.
fn check(dir: &Path, files: &[PathBuf]) -> Report {
    let start = Instant::now();
    let problem = |error, text: String| {
        let file = locate(&text, files);
        let (cell, entity) = (cell(&text), entity(&text));
        Problem { error, text, file, entity, cell }
    };
    let (mut problems, mut details): (Vec<Problem>, String) = Default::default();
    for (k, options) in games(dir).iter().enumerate() {
        let (found, text) = check_game(dir, options);
        // The size and the warnings are those of the game.
        for (error, text) in found.into_iter().filter(|f| k == 0 || f.0) {
            if problems.iter().all(|p| p.text != text) {
                problems.push(problem(error, text));
            }
        }
        if k == 0 {
            details = text;
        }
    }
    let ms = start.elapsed().as_millis();
    let errors = problems.iter().filter(|p| p.error).count();
    let warnings = problems.len() - errors;
    let log = format!(
        "Checked the project in {ms} ms: {errors} error(s), {warnings} warning(s)\n{details}"
    );
    Report { problems, size: details, log }
}

/// The errors and the warnings of a game, and its size.
fn check_game(dir: &Path, options: &Options) -> (Vec<(bool, String)>, String) {
    // A failed assertion of the compiler is an error too.
    let result = std::panic::catch_unwind(|| {
        let c = compile::compile_with(dir, options)?;
        let limits = report::Limits::from(&c.project.budget);
        let budget = report::check(&c.game, &limits).err();
        anyhow::Ok((c.warnings.clone(), budget, report::report(&c.game, &limits)))
    })
    .unwrap_or_else(|_| Err(anyhow::anyhow!("the compiler failed unexpectedly")));
    match result {
        Err(e) => (errors::list(&e).into_iter().map(|t| (true, t)).collect(), String::new()),
        Ok((warnings, budget, text)) => {
            let errors = budget.into_iter().map(|e| (true, format!("{e:#}")));
            (errors.chain(warnings.into_iter().map(|w| (false, w))).collect(), text)
        }
    }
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
        std::thread::spawn(move || {
            let _ = tx.send(check(&dir, &files));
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
        let r = check(&dir, &files);
        assert!(r.problems.iter().all(|p| !p.error), "{:?}", r.problems);
        let text = std::fs::read_to_string(&file).unwrap();
        std::fs::write(&file, text.replace("car_body", "nothing")).unwrap();
        let r = check(&dir, &files);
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
        let project = dir.join("project.json");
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
