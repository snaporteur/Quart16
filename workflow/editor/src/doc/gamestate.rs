//! A main gamestate and the sub-gamestates it runs: one document, several files.

use std::path::{Path, PathBuf};

use anyhow::{Context, Result, bail};
use serde_json::{Value, json};
use tinyengine_formats::logic::{GAMESTATE_SUFFIX, Gamestate, Rule, State};
use tinyengine_formats::tree::{find, scan_all};

use super::content::assets;

/// The main gamestate first.
#[derive(Debug, Clone)]
pub struct Gamestates {
    pub files: Vec<(String, Gamestate)>,
}

/// The part of a gamestate that is shown.
#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub enum Row {
    #[default]
    General,
    /// What holds in every state.
    All,
    State(String),
}

/// What has a name in a gamestate.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum What {
    State,
    Var,
    Result,
    Flag,
}

/// The file of another gamestate. A new one goes to the same folder.
pub fn path(file: &Path, name: &str) -> PathBuf {
    let known = match name == name_of(file) {
        true => Some(file.to_path_buf()),
        false => find(&assets(file), name, GAMESTATE_SUFFIX),
    };
    known.unwrap_or_else(|| file.with_file_name(format!("{name}{GAMESTATE_SUFFIX}")))
}

pub fn name_of(file: &Path) -> String {
    let f = file.file_name().and_then(|f| f.to_str()).unwrap_or_default();
    f.trim_end_matches(GAMESTATE_SUFFIX).to_string()
}

/// The gamestates a gamestate runs.
pub fn runs(g: &Gamestate) -> impl Iterator<Item = &str> {
    g.states.0.iter().filter_map(|s| s.1.run.as_deref())
}

/// The main gamestate that leads to a file: the one nothing runs.
pub fn root(file: &Path) -> PathBuf {
    let all: Vec<(String, Gamestate)> = scan_all(&assets(file), GAMESTATE_SUFFIX)
        .unwrap_or_default()
        .into_iter()
        .filter_map(|(n, p)| Some((n, Gamestate::read(&p).ok()?)))
        .collect();
    let mut name = name_of(file);
    let mut seen = vec![name.clone()];
    while let Some((n, _)) = all.iter().find(|(_, g)| runs(g).any(|r| r == name)) {
        if seen.contains(n) {
            break;
        }
        seen.push(n.clone());
        name.clone_from(n);
    }
    path(file, &name)
}

pub fn new_state() -> State {
    serde_json::from_value(json!({})).expect("a state needs nothing")
}

pub fn new_gamestate() -> Gamestate {
    let g = json!({ "format": "tinyengine.gamestate", "version": 1, "start": "start",
                    "states": { "start": {} } });
    serde_json::from_value(g).expect("a valid gamestate")
}

impl Gamestates {
    pub fn load(file: &Path) -> Result<Self> {
        let mut all = Self { files: vec![(name_of(file), Gamestate::read(file)?)] };
        all.load_runs(file)?;
        Ok(all)
    }

    /// Adds the gamestates that are run and not there yet. One without a file is left out: it is
    /// shown as a problem.
    fn load_runs(&mut self, file: &Path) -> Result<()> {
        let mut i = 0;
        while i < self.files.len() {
            let runs: Vec<String> = runs(&self.files[i].1).map(str::to_string).collect();
            for r in runs {
                let p = path(file, &r);
                if self.get(&r).is_none() && p.is_file() {
                    self.files.push((r, Gamestate::read(&p)?));
                }
            }
            i += 1;
        }
        Ok(())
    }

    pub fn get(&self, name: &str) -> Option<&Gamestate> {
        self.files.iter().find(|f| f.0 == name).map(|f| &f.1)
    }

    pub fn get_mut(&mut self, name: &str) -> Option<&mut Gamestate> {
        self.files.iter_mut().find(|f| f.0 == name).map(|f| &mut f.1)
    }

    pub fn main(&self) -> &str {
        &self.files[0].0
    }

    /// What a gamestate runs, itself first, in the order of a tree. It ends on a loop.
    pub fn tree(&self) -> Vec<(usize, String)> {
        let mut out: Vec<(usize, String)> = Vec::new();
        let mut todo = vec![(0, self.main().to_string())];
        while let Some((depth, n)) = todo.pop() {
            if out.iter().any(|o| o.1 == n) {
                continue;
            }
            let list: Vec<_> = self.get(&n).into_iter().flat_map(runs).collect();
            todo.extend(list.into_iter().rev().map(|r| (depth + 1, r.to_string())));
            out.push((depth, n));
        }
        out
    }

    /// Those nothing runs any more.
    pub fn unattached(&self) -> Vec<String> {
        let tree = self.tree();
        let names = self.files.iter().map(|f| f.0.clone());
        names.filter(|n| tree.iter().all(|t| t.1 != *n)).collect()
    }

    /// The sub-gamestate of a state. One that is not in the document is read from its file.
    pub fn set_run(
        &mut self,
        file: &Path,
        machine: &str,
        state: &str,
        run: Option<&str>,
    ) -> Result<()> {
        let g = self.get_mut(machine).context("the gamestate is gone")?;
        let s = g.states.0.iter_mut().find(|s| s.0 == state).context("the state is gone")?;
        s.1.run = run.map(str::to_string);
        self.load_runs(file)
    }

    /// A new gamestate, run by a state.
    pub fn add_sub(&mut self, file: &Path, machine: &str, state: &str, name: &str) -> Result<()> {
        if self.get(name).is_some() || path(file, name).exists() {
            bail!("there is already a gamestate named {name:?}");
        }
        self.files.push((name.to_string(), new_gamestate()));
        self.set_run(file, machine, state, Some(name))
    }

    fn names(&self, machine: &str, what: What) -> Vec<String> {
        let Some(g) = self.get(machine) else { return Vec::new() };
        match what {
            What::State => g.states.0.iter().map(|s| s.0.clone()).collect(),
            What::Var => g.vars.0.iter().map(|v| v.0.clone()).collect(),
            What::Result => g.results.clone(),
            What::Flag => self.files.iter().flat_map(|f| f.1.flags.clone()).collect(),
        }
    }

    pub fn add(&mut self, machine: &str, what: What, name: &str) -> Result<()> {
        if self.names(machine, what).iter().any(|n| n == name) {
            bail!("{name:?} already exists");
        }
        let g = self.get_mut(machine).context("the gamestate is gone")?;
        match what {
            What::State => g.states.0.push((name.into(), new_state())),
            What::Var => g.vars.0.push((name.into(), 0)),
            What::Result => g.results.push(name.into()),
            What::Flag => g.flags.push(name.into()),
        }
        Ok(())
    }

    /// Renames something, and every use of it in the gamestates of the document.
    pub fn rename(&mut self, machine: &str, what: What, old: &str, new: &str) -> Result<()> {
        if old == new {
            return Ok(());
        }
        if self.names(machine, what).iter().any(|n| n == new) {
            bail!("{new:?} already exists");
        }
        let set = |s: &mut String| {
            if s == old {
                *s = new.to_string();
            }
        };
        let (was, is) = (format!("{machine}.{old}"), format!("{machine}.{new}"));
        for (name, g) in &mut self.files {
            let own = name == machine;
            match what {
                What::State if own => {
                    set(&mut g.start);
                    g.states.0.iter_mut().for_each(|s| set(&mut s.0));
                }
                What::Var if own => g.vars.0.iter_mut().for_each(|v| set(&mut v.0)),
                What::Result if own => g.results.iter_mut().for_each(set),
                What::Flag if own => g.flags.iter_mut().for_each(set),
                _ => {}
            }
            let keys: &[&str] = match what {
                What::State if own => &["goto"],
                What::Var if own => &["set", "add"],
                What::Result if own => &["finish"],
                What::Flag => &["set_flag", "clear_flag"],
                _ => &[],
            };
            let action = |a: &mut Value| {
                for k in keys {
                    if a.get(*k).is_some_and(|v| v == old) {
                        a[*k] = json!(new);
                    }
                }
            };
            let rule = |r: &mut Rule, run: Option<&str>| {
                r.actions.iter_mut().for_each(action);
                if what == What::Var && own {
                    r.var.iter_mut().for_each(set);
                }
                if what == What::Result && run == Some(machine) {
                    r.result.iter_mut().for_each(set);
                }
                for c in &mut r.conds {
                    match what {
                        What::Var if own => c.var.iter_mut().for_each(set),
                        What::Flag => c.flag.iter_mut().for_each(set),
                        What::Result => {
                            for s in c.once.iter_mut().chain(&mut c.never) {
                                if *s == was {
                                    s.clone_from(&is);
                                }
                            }
                        }
                        _ => {}
                    }
                }
            };
            g.on.iter_mut().for_each(|r| rule(r, None));
            for (_, s) in &mut g.states.0 {
                let State { run, enter, exit, on, .. } = s;
                enter.iter_mut().chain(exit).for_each(action);
                on.iter_mut().for_each(|r| rule(r, run.as_deref()));
            }
        }
        Ok(())
    }

    pub fn rules(&mut self, machine: &str, row: &Row) -> Option<&mut Vec<Rule>> {
        let g = self.get_mut(machine)?;
        match row {
            Row::General => None,
            Row::All => Some(&mut g.on),
            Row::State(n) => g.states.0.iter_mut().find(|s| s.0 == *n).map(|s| &mut s.1.on),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::doc::tests::assets;

    fn text(g: &Gamestates) -> String {
        g.files.iter().map(|f| tinyengine_formats::write::to_text(&f.1).unwrap()).collect()
    }

    #[test]
    fn a_main_gamestate_comes_with_those_it_runs() {
        let (_t, dir) = assets();
        let file = dir.join("gamestates/story.gamestate.json");
        let g = Gamestates::load(&file).unwrap();
        let tree: Vec<_> = g.tree().into_iter().map(|t| (t.0, t.1)).collect();
        let names = ["story", "mission_01", "mission_02"].map(String::from);
        assert_eq!(tree, [0, 1, 1].into_iter().zip(names).collect::<Vec<_>>());
        assert!(g.unattached().is_empty());
        assert_eq!(root(&path(&file, "mission_02")), file);
        assert_eq!(root(&file), file);
        // A loop does not hang.
        let mut g = g;
        g.set_run(&file, "mission_01", "fight", Some("story")).unwrap();
        assert_eq!(g.tree().len(), 3);
    }

    #[test]
    fn a_rename_is_followed_and_can_be_taken_back() {
        let (_t, dir) = assets();
        let g = Gamestates::load(&dir.join("gamestates/story.gamestate.json")).unwrap();
        for (m, what, old) in [
            ("story", What::State, "free"),
            ("mission_01", What::State, "report"),
            ("mission_01", What::Var, "kills"),
            ("mission_01", What::Result, "done"),
            ("story", What::Flag, "story_done"),
        ] {
            let mut n = g.clone();
            n.rename(m, what, old, "xyz").unwrap();
            let t = text(&n);
            let uses = text(&g).matches(&format!("\"{old}\"")).count();
            assert!(t.contains("\"xyz\"") && uses > 1, "{old}");
            if old != "done" {
                assert!(!t.contains(&format!("\"{old}\"")), "{old}: {t}");
            } else {
                assert!(t.contains("\"mission_01.xyz\"") && t.contains("\"mission_02.done\""));
            }
            assert!(n.rename(m, what, "xyz", "xyz").is_ok());
            n.rename(m, what, "xyz", old).unwrap();
            assert_eq!(text(&n), text(&g));
        }
        let mut n = g.clone();
        assert!(n.rename("story", What::State, "free", "m1").is_err());
        assert!(n.add("story", What::State, "m1").is_err());
        assert!(
            n.add_sub(&dir.join("gamestates/story.gamestate.json"), "story", "free", "story")
                .is_err()
        );
    }
}
