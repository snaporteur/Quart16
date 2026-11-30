//! Building and running the game in a background thread, from a scene and a spawn.

use std::io::{BufRead, BufReader, Read};
use std::path::{Path, PathBuf};
use std::process::{Child, Command, Stdio};
use std::sync::mpsc::{Receiver, TryRecvError, channel};
use std::sync::{Arc, Mutex};

use anyhow::{Context, Result, bail};
use serde_json::json;
use tinyengine_formats::file::scan;
use tinyengine_formats::project::{Project, ProjectFile};
use tinyengine_formats::scene::SCENE_SUFFIX;
use tinyengine_formats::write;

use super::Wake;

/// The project file written for a run, next to the open one. Hidden: it is not an asset.
const RUN_PROJECT: &str = ".run.project.json";

/// The folder of the engine an assets folder belongs to.
fn root(assets: &Path) -> Result<PathBuf> {
    let found = assets.ancestors().find(|d| d.join("src/engine/e_engine.h").is_file());
    found.map(Path::to_path_buf).context("the project is not in a tinyengine folder: cannot run")
}

/// Writes the project that starts in `scene`, at `spawn`.
pub fn write_project(project: &Path, scene: &str, spawn: &str) -> Result<PathBuf> {
    // Every scene: a door of this one may lead to a scene the project does not compile.
    Project::load(project)?;
    let dir = project.parent().unwrap_or(Path::new(".")).join("scenes");
    let scenes: Vec<String> = scan(&dir, SCENE_SUFFIX)?.into_iter().map(|s| s.0).collect();
    let v = json!({
        "format": "tinyengine.project", "version": 1,
        "extends": project.file_name().context("no project")?.to_string_lossy(),
        "scenes": scenes,
        "start": { "scene": scene, "spawn": spawn } });
    let file: ProjectFile = serde_json::from_value(v)?;
    let path = project.with_file_name(RUN_PROJECT);
    // An unchanged file keeps its date, and the data compiled from it.
    if std::fs::read_to_string(&path).ok() != Some(write::to_text(&file)?) {
        write::save(&path, &file)?;
    }
    Ok(path)
}

enum Line {
    Text(String),
    End(Result<()>),
}

/// The process of the step in progress, to stop it.
type Current = Arc<Mutex<Option<Child>>>;

/// Runs a command and sends what it prints.
fn step(mut c: Command, current: &Current, say: &(impl Fn(String) + Sync)) -> Result<()> {
    let name = c.get_program().to_string_lossy().into_owned();
    c.stdin(Stdio::null()).stdout(Stdio::piped()).stderr(Stdio::piped());
    let mut child = c.spawn().with_context(|| format!("cannot start {name}"))?;
    let (out, err) = (child.stdout.take(), child.stderr.take());
    if let Ok(mut slot) = current.lock() {
        *slot = Some(child);
    }
    let read = |r: Option<Box<dyn Read + Send>>| {
        for l in r.into_iter().flat_map(|r| BufReader::new(r).lines().map_while(Result::ok)) {
            say(l);
        }
    };
    std::thread::scope(|s| {
        s.spawn(|| read(out.map(|o| Box::new(o) as Box<dyn Read + Send>)));
        read(err.map(|e| Box::new(e) as Box<dyn Read + Send>));
    });
    let child = current.lock().ok().and_then(|mut c| c.take());
    let status = child.context("stopped")?.wait()?;
    if !status.success() {
        bail!("{name} failed ({status})");
    }
    Ok(())
}

/// Where the programs a desktop application may not have in its PATH are.
fn path() -> std::ffi::OsString {
    let mut dirs: Vec<PathBuf> =
        std::env::var_os("PATH").iter().flat_map(std::env::split_paths).collect();
    for d in ["/opt/homebrew/bin", "/usr/local/bin"] {
        if !dirs.iter().any(|x| x == Path::new(d)) {
            dirs.push(d.into());
        }
    }
    std::env::join_paths(dirs).unwrap_or_default()
}

fn build_and_run(
    project: &Path,
    args: Option<&[String]>,
    current: &Current,
    say: &(impl Fn(String) + Sync),
) -> Result<()> {
    let root = root(project)?;
    let build = root.join("build").join("editor");
    let command = |program: &Path| {
        let mut c = Command::new(program);
        c.current_dir(&root).env("PATH", path());
        c
    };
    let mut configure = command(Path::new("cmake"));
    configure.arg("-S").arg(&root).arg("-B").arg(&build).args([
        "-DCMAKE_BUILD_TYPE=Release",
        "-DE_TARGET=desktop",
        "-DE_BUILD_TESTS=OFF",
    ]);
    let mut define = std::ffi::OsString::from("-DE_GAME_PROJECT=");
    define.push(project);
    configure.arg(define);
    step(configure, current, say)?;
    // CMake does not watch hidden files.
    let date = |p: &Path| p.metadata().and_then(|m| m.modified()).ok();
    let data = build.join("generated/game/data.c");
    if date(&data).is_some_and(|d| date(project).is_some_and(|p| p > d)) {
        std::fs::remove_file(&data)?;
    }
    let mut make = command(Path::new("cmake"));
    make.arg("--build").arg(&build).args(["--config", "Release", "--target", "tinyengine"]);
    step(make, current, say)?;
    let exe = format!("tinyengine{}", std::env::consts::EXE_SUFFIX);
    let exe =
        [build.join(&exe), build.join("Release").join(&exe)].into_iter().find(|p| p.is_file());
    let exe = exe.context("the game was not built (is raylib installed?)")?;
    let Some(args) = args else { return Ok(()) };
    let mut game = command(&exe);
    game.args(args);
    step(game, current, say)
}

#[derive(Default)]
pub struct Runner {
    running: Option<Receiver<Line>>,
    current: Current,
}

impl Runner {
    pub fn running(&self) -> bool {
        self.running.is_some()
    }

    /// Builds the game of a project file, then starts it with `args`, if there are some.
    pub fn start(&mut self, project: PathBuf, args: Option<Vec<String>>, wake: Wake) {
        let (tx, rx) = channel();
        self.running = Some(rx);
        self.current = Current::default();
        let current = self.current.clone();
        std::thread::spawn(move || {
            let send = |l| {
                let _ = tx.send(l);
                wake();
            };
            let lock = Mutex::new(&send);
            let say = |text| {
                if let Ok(send) = lock.lock() {
                    send(Line::Text(text));
                }
            };
            let r = build_and_run(&project, args.as_deref(), &current, &say);
            send(Line::End(r));
        });
    }

    /// Ends the build or the game.
    pub fn stop(&mut self) {
        if let Ok(mut c) = self.current.lock()
            && let Some(c) = c.as_mut()
        {
            let _ = c.kill();
        }
    }

    /// The lines printed since the last call, and how the run ended if it did.
    pub fn poll(&mut self) -> (Vec<String>, Option<Result<()>>) {
        let mut lines = Vec::new();
        let Some(rx) = &self.running else { return (lines, None) };
        let end = loop {
            match rx.try_recv() {
                Ok(Line::Text(t)) => lines.push(t),
                Ok(Line::End(r)) => break Some(r),
                Err(TryRecvError::Empty) => break None,
                Err(TryRecvError::Disconnected) => break Some(Ok(())),
            }
        };
        if end.is_some() {
            self.running = None;
        }
        (lines, end)
    }
}

impl Drop for Runner {
    fn drop(&mut self) {
        self.stop();
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::doc::tests::assets;

    #[test]
    fn the_run_project_starts_where_it_is_told_and_compiles() {
        let (_t, dir) = assets();
        let p = write_project(&dir.join("project.json"), "test", "from_room").unwrap();
        let m = Project::load(&p).unwrap();
        assert_eq!((m.start.scene.as_str(), m.start.spawn.as_str()), ("test", "from_room"));
        assert!(m.start.cutscene.is_none());
        assert_eq!(
            m.scenes,
            Some(["bends", "city", "test", "test_room"].map(String::from).to_vec())
        );
        tinyengine_compiler::compile::compile_project(&dir, RUN_PROJECT).unwrap();
    }

    #[test]
    fn a_step_sends_its_output_and_its_failure() {
        let lines = Mutex::new(Vec::new());
        let say = |l| lines.lock().unwrap().push(l);
        let mut ok = Command::new("cargo");
        ok.arg("--version");
        step(ok, &Current::default(), &say).unwrap();
        assert!(lines.lock().unwrap()[0].starts_with("cargo"));
        let mut bad = Command::new("cargo");
        bad.arg("no-such-command-at-all");
        assert!(step(bad, &Current::default(), &say).is_err());
        assert!(step(Command::new("/no/such/program"), &Current::default(), &say).is_err());
    }

    /// Builds the real game from an edited copy of the assets and plays it. Needs a display, and
    /// the tools of the desktop build: `cargo test -p tinyengine-editor -- --ignored`.
    #[test]
    #[ignore = "builds the game and opens a window"]
    fn an_edited_map_is_built_and_played() {
        use crate::doc::content::Content;
        use crate::doc::{Documents, map};

        let (_t, copy) = assets();
        let repo = Path::new(env!("CARGO_MANIFEST_DIR")).join("../..").canonicalize().unwrap();
        let dir = repo.join("build/editor-test-assets");
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(repo.join("build")).unwrap();
        assert!(Command::new("cp").arg("-R").arg(&copy).arg(&dir).status().unwrap().success());
        let mut docs = Documents::default();
        let id = docs.open(&dir.join("scenes/test.scene.json"), true).unwrap();
        let d = docs.get_mut(id).unwrap();
        d.history.edit(|c| {
            let Content::Scene(s) = c else { panic!() };
            let p = map::position(s, &map::Key::Spawn("start".into()));
            map::add_spawn(s, "mine".into(), p);
            let ahead = p + glam::Vec3::new(0.0, 0.0, 8.0);
            map::add(s, None, map::new_instance("tower_001".into(), "block_tall", ahead));
            s.file.spawns.get_mut("mine").unwrap().yaw = 180.0;
        });
        d.save().unwrap();
        let project = write_project(&dir.join("test.project.json"), "test", "mine").unwrap();
        let shot = dir.join("shot.png");
        let args = ["--frames", "60", "--screenshot"].map(String::from);
        let args = [&args[..], &[shot.display().to_string()]].concat();
        let go = |args| {
            let mut r = Runner::default();
            r.start(project.clone(), args, Arc::new(|| ()));
            let mut log = Vec::new();
            loop {
                let (lines, end) = r.poll();
                log.extend(lines);
                if let Some(e) = end {
                    return (e, log.join("\n"));
                }
                std::thread::sleep(std::time::Duration::from_millis(20));
            }
        };
        // Building alone starts nothing, and says what does not compile.
        let (end, log) = go(None);
        end.unwrap_or_else(|e| panic!("{e:#}\n{log}"));
        assert!(!shot.exists());
        let material = dir.join("project.json");
        let good = std::fs::read_to_string(&material).unwrap();
        std::fs::write(&material, good.replacen("\"grass\"", "\"gone\"", 1)).unwrap();
        let (end, log) = go(None);
        assert!(end.is_err() && log.contains("grass"), "{log}");
        std::fs::write(&material, good).unwrap();
        let (end, log) = go(Some(args));
        end.unwrap_or_else(|e| panic!("{e:#}\n{log}"));
        assert!(image::open(&shot).is_ok());
        std::fs::remove_dir_all(&dir).unwrap();
    }
}
