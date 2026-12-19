//! %LOCALAPPDATA%/OptiScaler-F5/installs.json: one record per game folder we installed into (or started to).
use crate::error::{Error, Result};
use crate::log::{now_iso, AppDirs};
use crate::manifest::write_atomic;
use serde::{Deserialize, Serialize};

#[derive(Serialize, Deserialize, Clone, Debug)]
pub struct InstallRecord {
    pub exe_path: String,
    pub game_dir: String,
    pub manifest_path: String,
    pub release: String,
    pub proxy_name: String,
    pub installed_at: String,
    /// "applying" for an unfinished install (still removable), "complete" otherwise.
    #[serde(default)]
    pub status: String,
    /// Id of the preset chosen last ("" = unknown), so a reset starts on it.
    #[serde(default)]
    pub preset: String,
}

#[derive(Serialize, Deserialize, Default)]
struct File {
    installs: Vec<InstallRecord>,
}

/// A broken installs.json is moved aside (installs.json.bad_<time>) and replaced by an empty list, so one bad
/// file can never block installing or removing.
fn load(dirs: &AppDirs) -> Result<File> {
    let p = dirs.installs_json();
    match std::fs::read(&p) {
        Ok(d) => match serde_json::from_slice(&d) {
            Ok(f) => Ok(f),
            Err(_) => {
                let stamp = now_iso().replace(':', "");
                let bad = p.with_file_name(format!("installs.json.bad_{}", stamp));
                let _ = std::fs::rename(&p, bad);
                Ok(File::default())
            }
        },
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => Ok(File::default()),
        Err(e) => Err(Error::io("read", &p, e)),
    }
}

fn save(dirs: &AppDirs, f: &File) -> Result<()> {
    std::fs::create_dir_all(&dirs.root).map_err(|e| Error::io("create app folder", &dirs.root, e))?;
    write_atomic(&dirs.installs_json(), &serde_json::to_vec_pretty(f).map_err(|e| Error::Apply(e.to_string()))?)
}

pub fn list(dirs: &AppDirs) -> Result<Vec<InstallRecord>> {
    Ok(load(dirs)?.installs)
}

/// The same record file, however its path is written (short 8.3 names, "..", letter case)?
pub(crate) fn same_place(a: &str, b: &str) -> bool {
    let full = |p: &str| {
        let p = std::path::Path::new(p);
        let dir = p.parent().and_then(|d| std::fs::canonicalize(d).ok());
        dir.and_then(|d| p.file_name().map(|n| d.join(n))).map(|p| p.to_string_lossy().to_lowercase())
    };
    a.eq_ignore_ascii_case(b) || matches!((full(a), full(b)), (Some(x), Some(y)) if x == y)
}

pub fn add(dirs: &AppDirs, rec: InstallRecord) -> Result<()> {
    let mut f = load(dirs)?;
    f.installs.retain(|r| !same_place(&r.manifest_path, &rec.manifest_path));
    f.installs.push(rec);
    save(dirs, &f)
}

/// What the game folder says now: "complete", "unfinished", "unreadable" (record damaged) or "gone" (no record there).
pub fn state(r: &InstallRecord) -> &'static str {
    let p = std::path::Path::new(&r.manifest_path);
    match std::fs::symlink_metadata(p) {
        Err(e) if matches!(e.kind(), std::io::ErrorKind::NotFound | std::io::ErrorKind::NotADirectory) => "gone",
        Err(_) => "unreadable",
        Ok(_) => match crate::Manifest::load(p) {
            Ok(m) if m.unfinished() => "unfinished",
            Ok(_) => "complete",
            Err(_) => "unreadable",
        },
    }
}

/// Take a game off the list whose folder or record is gone. Nothing on disk but the list changes.
pub fn forget(dirs: &AppDirs, manifest_path: &str) -> Result<()> {
    let f = load(dirs)?;
    if f.installs.iter().any(|r| same_place(&r.manifest_path, manifest_path) && state(r) != "gone") {
        return Err(Error::Plan("OptiScaler-F5 is still in that folder. Use Remove.".into()));
    }
    remove(dirs, manifest_path)
}

pub fn set_preset(dirs: &AppDirs, manifest_path: &str, preset: &str) -> Result<()> {
    let mut f = load(dirs)?;
    for r in f.installs.iter_mut().filter(|r| same_place(&r.manifest_path, manifest_path)) {
        r.preset = preset.to_string();
    }
    save(dirs, &f)
}

pub fn remove(dirs: &AppDirs, manifest_path: &str) -> Result<()> {
    let mut f = load(dirs)?;
    f.installs.retain(|r| !same_place(&r.manifest_path, manifest_path));
    save(dirs, &f)
}
