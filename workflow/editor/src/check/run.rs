//! Building and running the game in a background thread, from a scene and a spawn.

use std::io::{BufRead, BufReader, Read};
use std::path::{Path, PathBuf};
use std::process::{Child, Command, Stdio};
use std::sync::mpsc::{Receiver, TryRecvError, channel};
use std::sync::{Arc, Mutex};

use anyhow::{Context, Result, bail};
use tinyengine_formats::Options;

use super::Wake;

/// What is built: a project, and where its game starts.
#[derive(Debug, Clone)]
pub struct Game {
    pub project: PathBuf,
    pub options: Options,
}

/// The folder of the engine an assets folder belongs to.
pub fn root(assets: &Path) -> Result<PathBuf> {
    let found = assets.ancestors().find(|d| d.join("src/engine/e_engine.h").is_file());
    found.map(Path::to_path_buf).context("the project is not in a tinyengine folder: cannot run")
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

/// The cache variables that make CMake build a game. They are always given: what the last run
/// wanted must not stay.
fn definitions(game: &Game) -> [(&'static str, std::ffi::OsString); 3] {
    let Options { start, scenes } = &game.options;
    let start = start.as_ref().map(|s| s.to_string()).unwrap_or_default();
    let scenes = scenes.as_ref().map(|s| s.join(",")).unwrap_or_default();
    [
        ("E_GAME_PROJECT", game.project.clone().into_os_string()),
        ("E_GAME_START", start.into()),
        ("E_GAME_SCENES", scenes.into()),
    ]
}

fn build_and_run(
    game: &Game,
    args: Option<&[String]>,
    current: &Current,
    say: &(impl Fn(String) + Sync),
) -> Result<()> {
    let root = root(&game.project)?;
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
    for (name, value) in definitions(game) {
        let mut define = std::ffi::OsString::from(format!("-D{name}="));
        define.push(value);
        configure.arg(define);
    }
    step(configure, current, say)?;
    let mut make = command(Path::new("cmake"));
    make.arg("--build").arg(&build).args(["--config", "Release", "--target", "tinyengine"]);
    step(make, current, say)?;
    let name = tinyengine_formats::project::ProjectFile::read(&game.project.join("project.json"))
        .ok()
        .or_else(|| tinyengine_formats::project::ProjectFile::read(&game.project).ok())
        .and_then(|p| p.name)
        .unwrap_or_else(|| "tinyengine".into());
    let exe = format!("{name}{}", std::env::consts::EXE_SUFFIX);
    let exe =
        [build.join(&exe), build.join("Release").join(&exe)].into_iter().find(|p| p.is_file());
    let exe = exe.context("the game was not built (is raylib installed?)")?;
    let Some(args) = args else { return Ok(()) };
    let mut played = command(&exe);
    played.args(args);
    step(played, current, say)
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

    /// Builds a game, then starts it with `args`, if there are some.
    pub fn start(&mut self, game: Game, args: Option<Vec<String>>, wake: Wake) {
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
            let r = build_and_run(&game, args.as_deref(), &current, &say);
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
    fn cmake_is_told_where_the_game_starts() {
        let start: tinyengine_formats::StartAt = "test:from_room".parse().unwrap();
        let options = Options { start: Some(start), scenes: Some(vec!["a".into(), "b".into()]) };
        let of = |options| {
            definitions(&Game { project: "x/project.json".into(), options })
                .map(|d| d.1.to_string_lossy().into_owned())
        };
        assert_eq!(of(options), ["x/project.json", "test:from_room", "a,b"]);
        assert_eq!(of(Options::default()), ["x/project.json", "", ""]);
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
        let mut options = crate::doc::tests::small();
        options.start = Some("test:mine".parse().unwrap());
        let game = Game { project: dir.join("project.json"), options };
        let shot = dir.join("shot.png");
        let args = ["--frames", "60", "--screenshot"].map(String::from);
        let args = [&args[..], &[shot.display().to_string()]].concat();
        let go = |args| {
            let mut r = Runner::default();
            r.start(game.clone(), args, Arc::new(|| ()));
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
        let material = dir.join("materials/grass.material.json");
        let gone = dir.join("materials/gone.material.json");
        std::fs::rename(&material, &gone).unwrap();
        let (end, log) = go(None);
        assert!(end.is_err() && log.contains("grass"), "{log}");
        std::fs::rename(&gone, &material).unwrap();
        let (end, log) = go(Some(args));
        end.unwrap_or_else(|e| panic!("{e:#}\n{log}"));
        assert!(image::open(&shot).is_ok());
        std::fs::remove_dir_all(&dir).unwrap();
    }

    /// A project made from nothing is built as the editor does it, and played.
    #[test]
    #[ignore = "builds the game and opens a window"]
    fn a_new_project_is_built_and_played() {
        let repo = Path::new(env!("CARGO_MANIFEST_DIR")).join("../..").canonicalize().unwrap();
        let dir = repo.join("build/editor-new-project");
        let _ = std::fs::remove_dir_all(&dir);
        let project = crate::doc::files::new_project(&dir).unwrap();
        let shot = dir.join("shot.png");
        let args = ["--frames", "60", "--screenshot"].map(String::from);
        let args = [&args[..], &[shot.display().to_string()]].concat();
        let mut r = Runner::default();
        let game = Game { project, options: Options::default() };
        r.start(game, Some(args), Arc::new(|| ()));
        let mut log = Vec::new();
        loop {
            let (lines, end) = r.poll();
            log.extend(lines);
            if let Some(e) = end {
                e.unwrap_or_else(|e| panic!("{e:#}\n{}", log.join("\n")));
                break;
            }
            std::thread::sleep(std::time::Duration::from_millis(20));
        }
        assert!(image::open(&shot).is_ok());
    }
}
