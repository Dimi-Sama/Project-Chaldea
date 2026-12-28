//! Line-preserving INI / key=value editing.
//!
//! `launcher-qt.ini` and `launcher.cfg` are shared with the game's in-game settings menu
//! (`src/runtime/overlay/settings_store.h`). Only the keys that are set here change; comments, unknown keys and other
//! sections stay as they are. Section "" is the part before the first header (launcher.cfg has no sections).
use std::{fs, io, path::Path};

#[derive(Clone, Debug, Default, PartialEq)]
pub struct Ini {
    lines: Vec<String>,
}

fn header(line: &str) -> Option<&str> {
    let rest = line.trim_start().strip_prefix('[')?;
    rest.split_once(']').map(|(name, _)| name)
}

fn value<'a>(line: &'a str, key: &str) -> Option<&'a str> {
    let line = line.trim_start();
    if line.starts_with([';', '#', '[']) {
        return None;
    }
    let (name, value) = line.split_once('=')?;
    (name.trim_end() == key).then(|| value.trim_start())
}

impl Ini {
    pub fn parse(text: &str) -> Self {
        let text = text.strip_prefix('\u{feff}').unwrap_or(text);
        Self { lines: text.lines().map(str::to_owned).collect() }
    }

    /// A missing file is an empty document; any other failure is reported, so a save never replaces an unread file.
    pub fn read(path: &Path) -> io::Result<Self> {
        match fs::read_to_string(path) {
            Ok(text) => Ok(Self::parse(&text)),
            Err(e) if e.kind() == io::ErrorKind::NotFound => Ok(Self::default()),
            Err(e) => Err(e),
        }
    }

    /// (index of the key's line, index after the last non-blank line of the section, section exists)
    fn find(&self, section: &str, key: &str) -> (Option<usize>, usize, bool) {
        let (mut inside, mut seen, mut end, mut found) = (section.is_empty(), section.is_empty(), 0, None);
        for (i, line) in self.lines.iter().enumerate() {
            if let Some(name) = header(line) {
                inside = !section.is_empty() && name == section;
                if inside {
                    seen = true;
                    end = i + 1;
                }
                continue;
            }
            if !inside {
                continue;
            }
            if !line.trim().is_empty() {
                end = i + 1;
            }
            if found.is_none() && value(line, key).is_some() {
                found = Some(i);
            }
        }
        (found, end, seen)
    }

    pub fn get(&self, section: &str, key: &str) -> Option<&str> {
        self.find(section, key).0.and_then(|i| value(&self.lines[i], key))
    }

    pub fn set(&mut self, section: &str, key: &str, new: &str) {
        let line = format!("{key}={new}");
        match self.find(section, key) {
            (Some(i), ..) => self.lines[i] = line,
            (None, end, true) => self.lines.insert(end, line),
            (None, ..) => {
                if self.lines.last().is_some_and(|l| !l.trim().is_empty()) {
                    self.lines.push(String::new());
                }
                self.lines.push(format!("[{section}]"));
                self.lines.push(line);
            }
        }
    }

    pub fn text(&self) -> String {
        self.lines.iter().flat_map(|l| [l.as_str(), "\n"]).collect()
    }

    pub fn write(&self, path: &Path) -> io::Result<()> {
        replace_file(path, self.text().as_bytes())
    }
}

/// Whole-file replacement: a temporary file beside the target, flushed, then renamed over it.
pub fn replace_file(path: &Path, bytes: &[u8]) -> io::Result<()> {
    use io::Write;
    if let Some(dir) = path.parent() {
        fs::create_dir_all(dir)?;
    }
    let mut tmp = path.as_os_str().to_owned();
    tmp.push(".launcher-tmp");
    let tmp = std::path::PathBuf::from(tmp);
    let result = (|| {
        let mut f = fs::File::create(&tmp)?;
        f.write_all(bytes)?;
        f.sync_all()?;
        drop(f);
        fs::rename(&tmp, path)
    })();
    if result.is_err() {
        let _ = fs::remove_file(&tmp);
    }
    result
}
