//! What the editor remembers between two runs, in the user's configuration folder. Failing to
//! read or write it is not an error.

use std::path::{Path, PathBuf};

const MAX_RECENT: usize = 8;

/// The recent projects, the last one first.
#[derive(Default)]
pub struct Settings {
    /// None: nothing is kept (tests and screenshots).
    file: Option<PathBuf>,
    pub recent: Vec<PathBuf>,
    /// The layout of the windows, as ImGui writes it.
    pub layout: Option<String>,
}

fn folder() -> Option<PathBuf> {
    let var = |v: &str| std::env::var_os(v).map(PathBuf::from);
    if cfg!(target_os = "macos") {
        Some(var("HOME")?.join("Library/Application Support"))
    } else if cfg!(windows) {
        var("APPDATA")
    } else {
        var("XDG_CONFIG_HOME").or_else(|| Some(var("HOME")?.join(".config")))
    }
}

impl Settings {
    pub fn load() -> Self {
        let file = folder().map(|f| f.join("tinyengine-editor").join("recent.json"));
        let text = file.as_ref().and_then(|f| std::fs::read_to_string(f).ok());
        let recent = text.and_then(|t| serde_json::from_str(&t).ok()).unwrap_or_default();
        let layout = file.as_ref().map(|f| f.with_file_name("layout.ini"));
        let layout = layout.and_then(|f| std::fs::read_to_string(f).ok());
        Self { file, recent, layout }
    }

    pub fn save_layout(&self, text: &str) {
        if let Some(f) = &self.file
            && let Some(dir) = f.parent()
            && std::fs::create_dir_all(dir).is_ok()
        {
            let _ = tinyengine_formats::write::save_bytes(
                &f.with_file_name("layout.ini"),
                text.as_bytes(),
            );
        }
    }

    pub fn add_recent(&mut self, project: &Path) {
        self.recent.retain(|p| p != project);
        self.recent.insert(0, project.to_path_buf());
        self.recent.truncate(MAX_RECENT);
        if let Some(f) = &self.file
            && let Some(dir) = f.parent()
            && std::fs::create_dir_all(dir).is_ok()
        {
            let _ = tinyengine_formats::write::save(f, &self.recent);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_last_project_comes_first_and_is_kept() {
        let tmp = tempfile::tempdir().unwrap();
        let file = tmp.path().join("new/recent.json");
        let mut s = Settings { file: Some(file.clone()), ..Settings::default() };
        for p in ["a", "b", "a"] {
            s.add_recent(Path::new(p));
        }
        assert_eq!(s.recent, ["a", "b"].map(PathBuf::from));
        let back: Vec<PathBuf> =
            serde_json::from_str(&std::fs::read_to_string(file).unwrap()).unwrap();
        assert_eq!(back, s.recent);
        s.save_layout("[Docking]");
        let layout = std::fs::read_to_string(tmp.path().join("new/layout.ini")).unwrap();
        assert_eq!(layout, "[Docking]");
    }
}
