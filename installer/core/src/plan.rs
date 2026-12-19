//! Build the list of changes (the Plan) from a game folder and a staged package. Nothing on disk is changed here.
use crate::error::{Error, Result};
use crate::hashing::{hash_file, sha256_bytes};
use crate::log::{local_now, stamp_name};
use crate::manifest::{Entry, BACKUP_DIR, MANIFEST_NAME};
use crate::mapping::{check_proxy, map_entry, Mapped};
use crate::package::StagedPackage;
use crate::{ini, paths};
use serde::{Deserialize, Serialize};
use std::collections::HashMap;
use std::fs;
use std::path::{Path, PathBuf};

/// What to do with a file the release would write but that already exists in the game folder.
#[derive(Serialize, Deserialize, Clone, Copy, Debug, PartialEq, Eq)]
#[serde(rename_all = "snake_case")]
pub enum Choice {
    /// Move the existing file into the backup folder and install ours.
    Replace,
    /// Leave the existing file; ours is not installed and the install record never mentions it.
    Keep,
}

impl Choice {
    /// What the player gets unless they choose: replace, except the player's own OptiScaler.ini.
    pub fn default_for(path: &str) -> Choice {
        if path.eq_ignore_ascii_case("OptiScaler.ini") { Choice::Keep } else { Choice::Replace }
    }
}

/// A file the release would write that is already there, and what the plan does with it.
#[derive(Serialize, Deserialize, Clone, Debug)]
pub struct Existing {
    pub path: String,
    pub choice: Choice,
    pub sha256: String,
    /// The file the game loads OptiScaler-F5 under: keeping it means OptiScaler-F5 will not load.
    pub is_proxy: bool,
}

#[derive(Serialize, Deserialize, Clone, Debug)]
pub struct IniSetting {
    pub section: String,
    pub key: String,
    pub value: String,
}

/// A file the zip has that we will not install, and why (shown to the player).
#[derive(Serialize, Deserialize, Clone, Debug)]
pub struct Skipped {
    pub path: String,
    pub reason: String,
}

#[derive(Serialize, Deserialize, Clone, Debug)]
pub struct Plan {
    pub game_dir: PathBuf,
    /// File name of the game exe (the manifest sits beside it).
    pub exe: String,
    pub proxy_name: String,
    /// Release label for the manifest and the list, e.g. the zip's file name.
    pub release: String,
    /// Files that exist already and would be overwritten, with the choice the plan was built from.
    #[serde(default)]
    pub existing: Vec<Existing>,
    /// In run order: all Backups, then all Adds, then all IniSets.
    pub entries: Vec<Entry>,
    /// Zip files that are not part of the game install (documentation, old scripts, ...).
    pub not_installed: Vec<Skipped>,
    /// Zip files that would have been installed but cannot be: they sit below a junction or link in the game folder.
    pub left_out: Vec<Skipped>,
    /// Plain sentences to show before the player confirms (for example an unusual game folder).
    pub warnings: Vec<String>,
}

/// Refuse folders an installer must never write into and warn about odd ones. `windir` / `profile` are the
/// Windows folder and the user profile root (passed in so tests can use fixtures).
pub fn judge_game_dir(dir: &Path, windir: Option<&Path>, profile: Option<&Path>) -> Result<Vec<String>> {
    let norm = |p: &Path| strip_verbatim(p.to_path_buf()).to_string_lossy().replace('/', "\\").trim_end_matches('\\').to_lowercase();
    let d = norm(dir);
    let under = |base: &str| d == base || d.starts_with(&format!("{}\\", base));
    if let Some(w) = windir {
        let w = norm(w);
        if !w.is_empty() && under(&w) {
            return Err(Error::Refused("This folder belongs to Windows itself. OptiScaler-F5 will not be put there.".into()));
        }
    }
    let mut warnings = Vec::new();
    if let Some(p) = profile {
        let p = norm(p);
        if !p.is_empty() {
            if d == p {
                return Err(Error::Refused("This is your user folder, not a game folder. Please pick the game's own exe.".into()));
            }
            for name in ["downloads", "desktop"] {
                if under(&format!("{}\\{}", p, name)) {
                    warnings.push(format!("This game is in your {} folder. Files placed there can be cleaned up by other programs; a proper game folder is a safer place.", name));
                }
            }
        }
    }
    if d.len() <= 2 && d.ends_with(':') {
        return Err(Error::Refused("This is the root of a drive, not a game folder.".into()));
    }
    Ok(warnings)
}

impl Plan {
    /// `exe` is the full path of the game's exe; its folder is the game folder.
    pub fn build(exe: &Path, staged: &StagedPackage, proxy: &str, ini_settings: &[IniSetting], release: &str) -> Result<Plan> {
        Self::build_inner(exe, staged, proxy, ini_settings, release, &HashMap::new(), false)
    }

    /// Like `build`, with the player's choices for existing files (path -> Replace / Keep). A file without a
    /// choice gets `Choice::default_for`.
    pub fn build_with(
        exe: &Path,
        staged: &StagedPackage,
        proxy: &str,
        ini_settings: &[IniSetting],
        release: &str,
        choices: &HashMap<String, Choice>,
    ) -> Result<Plan> {
        Self::build_inner(exe, staged, proxy, ini_settings, release, choices, true)
    }

    fn build_inner(
        exe: &Path,
        staged: &StagedPackage,
        proxy: &str,
        ini_settings: &[IniSetting],
        release: &str,
        choices: &HashMap<String, Choice>,
        use_defaults: bool,
    ) -> Result<Plan> {
        let proxy = check_proxy(proxy)?;
        let exe_name = exe
            .file_name()
            .and_then(|n| n.to_str())
            .ok_or_else(|| Error::Plan("the game exe path has no file name".into()))?
            .to_string();
        if !exe_name.to_ascii_lowercase().ends_with(".exe") {
            return Err(Error::Plan("please pick the game's .exe file".into()));
        }
        let exe_meta = fs::metadata(exe).map_err(|e| Error::io("find the game exe", exe, e))?;
        if !exe_meta.is_file() {
            return Err(Error::Plan("the game exe is not a file".into()));
        }
        let game_dir = fs::canonicalize(exe.parent().ok_or_else(|| Error::Plan("exe has no folder".into()))?)
            .map_err(|e| Error::io("open the game folder", exe, e))?;
        let game_dir = strip_verbatim(game_dir);
        let windir = std::env::var_os("WINDIR").or_else(|| std::env::var_os("SystemRoot")).map(PathBuf::from);
        let profile = std::env::var_os("USERPROFILE").map(PathBuf::from);
        let warnings = judge_game_dir(&game_dir, windir.as_deref(), profile.as_deref())?;
        let manifest = game_dir.join(MANIFEST_NAME);
        if fs::symlink_metadata(&manifest).is_ok() {
            return Err(Error::AlreadyInstalled { manifest_path: manifest.display().to_string() });
        }
        // Installing the proxy needs a name that is not the game's own exe.
        if proxy.eq_ignore_ascii_case(&exe_name) {
            return Err(Error::Plan("the proxy name is the same as the game exe".into()));
        }

        let mut dests: Vec<(String, String, String, u64)> = Vec::new(); // (dest, source, sha, size)
        let mut not_installed = Vec::new();
        let mut left_out = Vec::new();
        for f in &staged.files {
            match map_entry(&f.zip_path, proxy) {
                Mapped::Install(dest) => {
                    if let Some(link) = paths::reparse_ancestor(&game_dir, &dest) {
                        left_out.push(Skipped {
                            path: dest,
                            reason: format!("\"{}\" in the game folder is a junction or link; files are not written through it", link),
                        });
                    } else {
                        dests.push((dest, f.zip_path.clone(), f.sha256.clone(), f.size));
                    }
                }
                Mapped::Skip(reason) => not_installed.push(Skipped { path: f.zip_path.clone(), reason: reason.to_string() }),
            }
        }
        for name in &staged.skipped {
            if let Mapped::Skip(reason) = map_entry(name, proxy) {
                not_installed.push(Skipped { path: name.clone(), reason: reason.to_string() });
            }
        }
        dests.sort_by(|a, b| a.0.cmp(&b.0));
        for w in dests.windows(2) {
            if w[0].0.eq_ignore_ascii_case(&w[1].0) {
                return Err(Error::Plan(format!("the release would put two files at {}", w[0].0)));
            }
        }

        let mut backups = Vec::new();
        let mut adds = Vec::new();
        let mut existing = Vec::new();
        let mut kept: Vec<&str> = Vec::new();
        let mut stamp: Option<String> = None;
        for (dest, source, sha, size) in &dests {
            let target = paths::join(&game_dir, dest);
            match fs::symlink_metadata(&target) {
                Ok(m) if m.is_file() && !paths::is_reparse(&m) => {
                    let (sha_old, crc, _) = hash_file(&target)?;
                    let choice = match choices.get(dest) {
                        Some(c) => *c,
                        None if use_defaults => Choice::default_for(dest),
                        None => Choice::Replace,
                    };
                    existing.push(Existing { path: dest.clone(), choice, sha256: sha_old.clone(), is_proxy: dest.eq_ignore_ascii_case(proxy) });
                    if choice == Choice::Keep {
                        kept.push(dest);
                        continue;
                    }
                    if stamp.is_none() {
                        stamp = Some(free_stamp(&game_dir)?);
                    }
                    let backup_path = format!("{}/{}/{}", BACKUP_DIR, stamp.as_deref().unwrap_or_default(), dest);
                    backups.push(Entry::Backup { path: dest.clone(), backup_path, crc32: crc, sha256: sha_old });
                }
                Ok(_) => {
                    return Err(Error::Plan(format!(
                        "{} exists and is a folder or link, not a file; OptiScaler-F5 will not replace it",
                        dest
                    )))
                }
                Err(e) if e.kind() == std::io::ErrorKind::NotFound => {}
                Err(e) => return Err(Error::io("look at", &target, e)),
            }
            adds.push(Entry::Add { path: dest.clone(), sha256: sha.clone(), size: *size, source: source.clone() });
        }

        // Ini edits: computed on the staged bytes so the resulting hash is known before anything runs.
        let mut ini_entries = Vec::new();
        // A kept (existing) OptiScaler.ini is the player's: nothing of ours is written to it.
        if !ini_settings.is_empty() && !kept.contains(&"OptiScaler.ini") {
            let ini_dest = "OptiScaler.ini";
            let Some((_, source, _, _)) = dests.iter().find(|d| d.0 == ini_dest) else {
                return Err(Error::Plan("ini settings were asked for but the package has no OptiScaler.ini to put them in".into()));
            };
            let mut bytes = fs::read(staged.path_of(source)).map_err(|e| Error::io("read staged ini", &staged.path_of(source), e))?;
            for s in ini_settings {
                let before = sha256_bytes(&bytes);
                bytes = ini::set_value(&bytes, &s.section, &s.key, &s.value)?;
                ini_entries.push(Entry::IniSet {
                    path: ini_dest.to_string(),
                    section: s.section.clone(),
                    key: s.key.clone(),
                    value: s.value.clone(),
                    before_sha256: before,
                    after_sha256: sha256_bytes(&bytes),
                });
            }
        }
        if !dests.iter().any(|d| d.0 == proxy) {
            return Err(Error::Plan("the release zip has no OptiScaler.dll".into()));
        }

        let mut entries = backups;
        entries.extend(adds);
        entries.extend(ini_entries);
        for e in &entries {
            e.check(proxy, &exe_name)?;
        }
        Ok(Plan {
            game_dir,
            exe: exe_name,
            proxy_name: proxy.to_string(),
            release: release.to_string(),
            existing,
            entries,
            not_installed,
            left_out,
            warnings,
        })
    }
}

/// `canonicalize` on Windows returns `\\?\C:\...`; keep paths in the form the player knows.
pub fn strip_verbatim(p: PathBuf) -> PathBuf {
    let s = p.to_string_lossy();
    if let Some(rest) = s.strip_prefix(r"\\?\") {
        if !rest.starts_with("UNC\\") {
            return PathBuf::from(rest.to_string());
        }
    }
    p
}

/// `OptiScaler-F5 Backup/<YYYY-MM-DD_HHMMSS>` (the player's local time; the log stays UTC) that does not exist
/// yet; `_2`, `_3` ... if taken. Refuses a backup folder that is a link or a file.
pub(crate) fn free_stamp(game_dir: &Path) -> Result<String> {
    free_stamp_at(game_dir, local_now())
}

fn free_stamp_at(game_dir: &Path, now: (i64, u32, u32, u32, u32, u32)) -> Result<String> {
    let root = game_dir.join(BACKUP_DIR);
    match fs::symlink_metadata(&root) {
        Ok(m) if paths::is_reparse(&m) || !m.is_dir() => {
            return Err(Error::Plan(format!("\"{}\" in the game folder is a link or a file; move it away first", BACKUP_DIR)))
        }
        Ok(_) => {}
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => {}
        Err(e) => return Err(Error::io("look at", &root, e)),
    }
    let base = stamp_name(now);
    let mut stamp = base.clone();
    for n in 2..1000 {
        if fs::symlink_metadata(root.join(&stamp)).is_err() {
            return Ok(stamp);
        }
        stamp = format!("{}_{}", base, n);
    }
    Err(Error::Plan("could not find a free backup folder name".into()))
}

#[cfg(test)]
mod stamp_tests {
    use super::*;
    #[test]
    fn stamp_uses_the_given_time_and_avoids_taken_names() {
        let t = (2026, 12, 9, 7, 5, 3);
        assert_eq!(stamp_name(t), "2026-12-09_070503");
        assert!(crate::manifest::backup_stamp_ok(&stamp_name(t)));
        let dir = tempfile::tempdir().unwrap();
        assert_eq!(free_stamp_at(dir.path(), t).unwrap(), "2026-12-09_070503");
        fs::create_dir_all(dir.path().join(BACKUP_DIR).join("2026-12-09_070503")).unwrap();
        assert_eq!(free_stamp_at(dir.path(), t).unwrap(), "2026-12-09_070503_2");
        fs::create_dir_all(dir.path().join(BACKUP_DIR).join("2026-12-09_070503_2")).unwrap();
        assert_eq!(free_stamp_at(dir.path(), t).unwrap(), "2026-12-09_070503_3");
    }
}
