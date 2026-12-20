//! Undo an install from its manifest. Only files listed in the manifest are deleted; junctions and links are never
//! followed or removed; a file somebody changed after we wrote it is never deleted without an explicit decision.
//!
//! What Remove does with changed files (the player's own work is never destroyed):
//! - OptiScaler.ini changed (the player saved settings in the menu): no question asked; their file is kept as
//!   `OptiScaler.ini.f5kept`, and the ini that was there before the install comes back, if there was one.
//! - Any other changed file: the player chooses Keep or Delete anyway. Keep leaves it in place; if a backup of an
//!   older file is waiting to be put back there, the kept file is renamed `<name>.f5kept` first so the backup can
//!   return and nothing is lost.
//! Files OptiScaler or the game created in our folders (logs, plugin inis) are not ours; they stay, and a folder
//! that still holds them stays too. The preview lists them so the Remove screen can say so.
use crate::error::{Error, Result};
use crate::hashing::sha256_file;
use crate::log::{AppDirs, Logger};
use crate::progress::Progress;
use crate::manifest::{Entry, Manifest};
use crate::{paths, registry};
use serde::{Deserialize, Serialize};
use std::collections::{HashMap, HashSet};
use std::fs;
use std::path::Path;

#[derive(Serialize, Deserialize, Clone, Copy, Debug, PartialEq, Eq)]
#[serde(rename_all = "snake_case")]
pub enum FileState {
    /// Still exactly what we wrote.
    Unchanged,
    /// Someone changed it after install.
    Modified,
    /// Already gone.
    Missing,
    /// Below a junction or link, or no longer a plain file: never touched.
    Blocked,
}

#[derive(Serialize, Deserialize, Clone, Debug)]
pub struct FileCheck {
    pub path: String,
    pub state: FileState,
    pub expected_sha256: String,
    pub actual_sha256: Option<String>,
}

#[derive(Serialize, Deserialize, Clone, Debug)]
pub struct BackupCheck {
    pub path: String,
    pub backup_path: String,
    pub present: bool,
}

#[derive(Serialize, Deserialize, Clone, Debug)]
pub struct RemovePreview {
    pub manifest_path: String,
    pub release: String,
    /// The install never finished (crash or a failed undo).
    pub unfinished: bool,
    /// The game exe is running; Remove refuses until it is closed.
    pub game_running: bool,
    pub files: Vec<FileCheck>,
    pub backups: Vec<BackupCheck>,
    /// Paths of `Modified` files that need a Keep / Delete choice (OptiScaler.ini never does).
    pub needs_decision: Vec<String>,
    /// Files in the folders we created that we did not put there (logs, settings); they will stay.
    pub foreign: Vec<String>,
}

#[derive(Serialize, Deserialize, Clone, Copy, Debug, PartialEq, Eq)]
#[serde(rename_all = "snake_case")]
pub enum Decision {
    Keep,
    Delete,
}

#[derive(Serialize, Deserialize, Default, Debug)]
pub struct RemoveReport {
    pub deleted: Vec<String>,
    pub restored: Vec<String>,
    /// Changed files that were kept (in place or renamed `.f5kept`).
    pub kept: Vec<String>,
    pub already_gone: Vec<String>,
    pub dirs_removed: Vec<String>,
    pub notes: Vec<String>,
    pub failed: Vec<String>,
}

fn is_ini(path: &str) -> bool {
    path.eq_ignore_ascii_case("OptiScaler.ini")
}

pub(crate) fn check_files(game_dir: &Path, m: &Manifest) -> Result<Vec<FileCheck>> {
    let mut out = Vec::new();
    for (path, expected, alt) in m.expected_hashes() {
        let full = paths::join(game_dir, &path);
        let blocked = paths::reparse_ancestor(game_dir, &path).is_some();
        let (state, actual) = if blocked {
            (FileState::Blocked, None)
        } else {
            match fs::symlink_metadata(&full) {
                Err(e) if e.kind() == std::io::ErrorKind::NotFound => (FileState::Missing, None),
                Err(e) => return Err(Error::io("look at", &full, e)),
                Ok(md) if paths::is_reparse(&md) || !md.is_file() => (FileState::Blocked, None),
                Ok(_) => {
                    let h = sha256_file(&full)?;
                    let same = h == expected || alt.as_deref() == Some(h.as_str());
                    // The file we find is the player's own original, put back by an earlier Remove that did not
                    // finish: it is not ours to delete, and nothing is left to do for it.
                    // It may be byte for byte the same as ours: then the missing backup file tells them apart.
                    let backup_of = |gone_only: bool| {
                        m.entries.iter().any(|e| {
                            matches!(e, Entry::Backup { path: p, sha256, backup_path, .. } if *p == path && *sha256 == h
                                && !(gone_only && fs::symlink_metadata(paths::join(game_dir, backup_path)).is_ok()))
                        })
                    };
                    let st = if backup_of(true) {
                        FileState::Missing
                    } else if same {
                        FileState::Unchanged
                    } else if backup_of(false) {
                        FileState::Missing
                    } else {
                        FileState::Modified
                    };
                    (st, Some(h))
                }
            }
        };
        out.push(FileCheck { path, state, expected_sha256: expected, actual_sha256: actual });
    }
    Ok(out)
}

fn decision_for(path: &str, decisions: &HashMap<String, Decision>) -> Option<Decision> {
    decisions.get(path).copied().or(if is_ini(path) { Some(Decision::Keep) } else { None })
}

/// Files in the folders we created that are not ours.
fn foreign_files(game_dir: &Path, m: &Manifest) -> Vec<String> {
    let ours: HashSet<String> = m
        .expected_hashes()
        .into_iter()
        .map(|(p, _, _)| p.to_ascii_lowercase())
        .chain(m.entries.iter().filter_map(|e| match e {
            Entry::Backup { backup_path, .. } => Some(backup_path.to_ascii_lowercase()),
            _ => None,
        }))
        .chain(m.created_dirs.iter().filter(|d| d.to_ascii_lowercase().starts_with("optiscaler-f5 backup/") && d.matches('/').count() == 1).map(|d| format!("{}/readme.txt", d.to_ascii_lowercase())))
        .collect();
    let mut out = Vec::new();
    for d in &m.created_dirs {
        // top-most created folders only; walking them covers the rest
        if d.contains('/') {
            continue;
        }
        walk_foreign(game_dir, d, &ours, &mut out);
    }
    out.sort();
    out.truncate(200);
    out
}

fn walk_foreign(game_dir: &Path, rel: &str, ours: &HashSet<String>, out: &mut Vec<String>) {
    let dir = paths::join(game_dir, rel);
    let Ok(rd) = fs::read_dir(&dir) else { return };
    for e in rd.flatten() {
        let name = e.file_name().to_string_lossy().to_string();
        let child = format!("{}/{}", rel, name);
        let Ok(md) = fs::symlink_metadata(e.path()) else { continue };
        if paths::is_reparse(&md) {
            out.push(format!("{} (junction or link)", child));
        } else if md.is_dir() {
            walk_foreign(game_dir, &child, ours, out);
        } else if !ours.contains(&child.to_ascii_lowercase()) {
            out.push(child);
        }
    }
}

pub fn remove_preview(manifest_path: &Path) -> Result<RemovePreview> {
    let m = Manifest::load(manifest_path)?;
    let game_dir = Manifest::game_dir_of(manifest_path)?;
    let files = check_files(&game_dir, &m)?;
    let needs_decision = files
        .iter()
        .filter(|f| f.state == FileState::Modified && !is_ini(&f.path))
        .map(|f| f.path.clone())
        .collect();
    let backups = m
        .entries
        .iter()
        .filter_map(|e| match e {
            Entry::Backup { path, backup_path, .. } => Some(BackupCheck {
                path: path.clone(),
                backup_path: backup_path.clone(),
                present: fs::symlink_metadata(paths::join(&game_dir, backup_path)).map(|m| m.is_file()).unwrap_or(false),
            }),
            _ => None,
        })
        .collect();
    Ok(RemovePreview {
        manifest_path: manifest_path.display().to_string(),
        release: m.release.clone(),
        unfinished: m.unfinished(),
        game_running: paths::exe_is_running(&game_dir.join(&m.exe)),
        files,
        backups,
        needs_decision,
        foreign: foreign_files(&game_dir, &m),
    })
}

/// Remove an install. Fails with `NeedsDecision` (before changing anything) if a file we wrote was changed
/// since and `decisions` has no entry for it, and with `GameRunning` while the game exe runs.
pub fn remove(manifest_path: &Path, app: &AppDirs, log: &Logger, decisions: &HashMap<String, Decision>) -> Result<RemoveReport> {
    remove_progress(manifest_path, app, log, decisions, &mut |_| {})
}

/// Like `remove`, reporting each file and backup as it is handled.
pub fn remove_progress(manifest_path: &Path, app: &AppDirs, log: &Logger, decisions: &HashMap<String, Decision>, progress: &mut dyn FnMut(&Progress)) -> Result<RemoveReport> {
    let mut m = Manifest::load(manifest_path)?;
    let game_dir = Manifest::game_dir_of(manifest_path)?;
    if paths::exe_is_running(&game_dir.join(&m.exe)) {
        log.line("REMOVE_REFUSED", &game_dir.display().to_string(), "game is running");
        return Err(Error::GameRunning { exe: m.exe.clone() });
    }
    log.line("REMOVE_START", &game_dir.display().to_string(), "");
    let files = check_files(&game_dir, &m)?;
    let missing: Vec<String> = files
        .iter()
        .filter(|f| f.state == FileState::Modified && decision_for(&f.path, decisions).is_none())
        .map(|f| f.path.clone())
        .collect();
    if !missing.is_empty() {
        return Err(Error::NeedsDecision(missing));
    }
    // From here on the folder is neither installed nor clean: nothing but Remove may act on it.
    m.status = "removing".into();
    m.save(manifest_path)?;
    let rep = undo(&game_dir, &m, &files, decisions, false, log, progress)?;
    if rep.failed.is_empty() {
        drop_temp_files(&game_dir);
        fs::remove_file(manifest_path).map_err(|e| Error::io("delete manifest", manifest_path, e))?;
        if let Err(e) = registry::remove(app, &manifest_path.display().to_string()) {
            log.line("REGISTRY_FAILED", "installs.json", &e.to_string());
        }
        log.line("REMOVE_DONE", &game_dir.display().to_string(), &format!("deleted={} restored={} kept={}", rep.deleted.len(), rep.restored.len(), rep.kept.len()));
    } else {
        log.line("REMOVE_INCOMPLETE", &game_dir.display().to_string(), "manifest kept");
    }
    Ok(rep)
}

/// Half-written copies of the ini or the record that a crash left behind (see `write_atomic`).
fn drop_temp_files(game_dir: &Path) {
    let Ok(rd) = fs::read_dir(game_dir) else { return };
    for e in rd.flatten() {
        let name = e.file_name().to_string_lossy().to_string();
        let ours = ["OptiScaler.tmp-f5setup-", "OptiScaler-F5.install.tmp-f5setup-"].iter().any(|p| name.starts_with(p));
        if ours && fs::symlink_metadata(e.path()).map_or(false, |m| m.is_file() && !paths::is_reparse(&m)) {
            let _ = fs::remove_file(e.path());
        }
    }
}

/// The note we put in a backup stamp folder goes first, but only if it is all that is left in that folder.
fn drop_backup_readme(full: &Path, rel: &str) {
    let lower = rel.to_ascii_lowercase();
    let is_stamp_dir = lower.strip_prefix("optiscaler-f5 backup/").map_or(false, |r| !r.is_empty() && !r.contains('/'));
    if !is_stamp_dir {
        return;
    }
    let Ok(rd) = fs::read_dir(full) else { return };
    let names: Vec<_> = rd.flatten().map(|e| e.file_name().to_string_lossy().to_string()).collect();
    let note = full.join("README.txt");
    if names.len() == 1 && names[0] == "README.txt" && fs::symlink_metadata(&note).map(|m| m.is_file() && !paths::is_reparse(&m)).unwrap_or(false) {
        let _ = fs::remove_file(&note);
    }
}

/// `<name>.f5kept`, or `.f5kept2`, `.f5kept3` ... if that exists.
fn kept_name(full: &Path) -> std::path::PathBuf {
    let base = full.file_name().map(|n| n.to_string_lossy().to_string()).unwrap_or_default();
    for i in 1.. {
        let suffix = if i == 1 { ".f5kept".to_string() } else { format!(".f5kept{}", i) };
        let cand = full.with_file_name(format!("{}{}", base, suffix));
        if fs::symlink_metadata(&cand).is_err() {
            return cand;
        }
    }
    unreachable!()
}

/// Shared by Remove and the rollback in apply. `force` is the rollback: changed files are deleted (we just wrote
/// them) and anything that cannot be undone counts as a failure, not a note.
pub(crate) fn undo(game_dir: &Path, m: &Manifest, files: &[FileCheck], decisions: &HashMap<String, Decision>, force: bool, log: &Logger, progress: &mut dyn FnMut(&Progress)) -> Result<RemoveReport> {
    let backup_paths: HashSet<String> = m
        .entries
        .iter()
        .chain(m.pending.iter())
        .filter_map(|e| match e {
            Entry::Backup { path, .. } => Some(path.to_ascii_lowercase()),
            _ => None,
        })
        .collect();
    let mut rep = RemoveReport::default();
    let total = files.len() + m.pending.iter().chain(m.entries.iter()).filter(|e| matches!(e, Entry::Backup { .. })).count();
    let mut done = 0usize;
    let mut tick = |tag: &str, path: &str| {
        done += 1;
        progress(&Progress { done, total, tag: tag.into(), path: path.to_string() });
    };
    let fail = |rep: &mut RemoveReport, what: &str, note: String| {
        rep.notes.push(note);
        if force {
            rep.failed.push(what.to_string());
        }
    };
    for f in files.iter().rev() {
        let full = paths::join(game_dir, &f.path);
        let before = (rep.deleted.len(), rep.kept.len());
        match f.state {
            FileState::Missing => {
                rep.already_gone.push(f.path.clone());
                log.line("GONE", &f.path, "was already missing");
            }
            FileState::Blocked => {
                rep.kept.push(f.path.clone());
                rep.notes.push(format!("{} is behind a junction or link and was left alone", f.path));
                log.line("KEEP", &f.path, "blocked: junction or link");
            }
            FileState::Modified if !force && decision_for(&f.path, decisions) == Some(Decision::Keep) => {
                let move_aside = is_ini(&f.path) || backup_paths.contains(&f.path.to_ascii_lowercase());
                if move_aside {
                    let kept = kept_name(&full);
                    match paths::rename_no_replace(&full, &kept) {
                        Ok(()) => {
                            let kn = kept.file_name().unwrap().to_string_lossy().to_string();
                            rep.kept.push(f.path.clone());
                            rep.notes.push(format!("{} was changed after install; your version was kept as {}", f.path, kn));
                            log.line("KEEP", &f.path, &format!("changed since install, kept as {}", kn));
                        }
                        Err(e) => {
                            rep.failed.push(f.path.clone());
                            rep.notes.push(format!("could not keep {}: {}", f.path, e));
                            log.line("FAILED", &f.path, &format!("keep: {}", e));
                        }
                    }
                } else {
                    rep.kept.push(f.path.clone());
                    rep.notes.push(format!("{} was changed after install and was left in place", f.path));
                    log.line("KEEP", &f.path, "changed since install, left in place");
                }
            }
            FileState::Unchanged | FileState::Modified => match paths::retry(|| fs::remove_file(&full)) {
                Ok(()) => {
                    rep.deleted.push(f.path.clone());
                    log.line("DELETE", &f.path, &format!("sha256={}", f.actual_sha256.clone().unwrap_or_default()));
                }
                Err(e) => {
                    rep.failed.push(f.path.clone());
                    rep.notes.push(format!("could not delete {}: {}", f.path, e));
                    log.line("FAILED", &f.path, &format!("delete: {}", e));
                }
            },
        }
        let tag = if rep.deleted.len() > before.0 {
            "DELETE"
        } else if rep.kept.len() > before.1 {
            "KEEP"
        } else if f.state == FileState::Missing {
            "GONE"
        } else {
            "FAILED"
        };
        tick(tag, &f.path);
    }
    // A file that was being written when the process died: drop the part file, and the target only if it is
    // exactly what we meant to write.
    if let Some(Entry::Add { path, sha256, .. }) = &m.pending {
        if paths::reparse_ancestor(game_dir, path).is_none() {
            let full = paths::join(game_dir, path);
            let part = crate::apply::part_path(&full);
            if fs::symlink_metadata(&part).map(|md| md.is_file() && !paths::is_reparse(&md)).unwrap_or(false) {
                let _ = fs::remove_file(&part);
                log.line("DELETE", &format!("{}.f5part", path), "unfinished file");
            }
            if let Ok(md) = fs::symlink_metadata(&full) {
                if md.is_file() && !paths::is_reparse(&md) && sha256_file(&full).map(|h| &h == sha256).unwrap_or(false) {
                    match fs::remove_file(&full) {
                        Ok(()) => {
                            rep.deleted.push(path.clone());
                            log.line("DELETE", path, "unfinished step");
                        }
                        Err(e) => {
                            rep.failed.push(path.clone());
                            rep.notes.push(format!("could not delete {}: {}", path, e));
                        }
                    }
                } else if is_ini(path) && md.is_file() && !paths::is_reparse(&md) && paths::rename_no_replace(&full, &kept_name(&full)).is_ok() {
                    // the game saved its settings after an interrupted change: theirs is kept, the original returns
                    rep.kept.push(path.clone());
                    rep.notes.push(format!("{} was changed after install; your version was kept beside it as .f5kept", path));
                } else {
                    rep.notes.push(format!("{} is not the file OptiScaler-F5 was writing and was left alone", path));
                }
            }
        }
    }
    // Backups back in place, last first. A backup whose rename was only started (pending) is put back if it landed.
    let steps: Vec<(&Entry, bool)> = m.pending.iter().map(|e| (e, true)).chain(m.entries.iter().rev().map(|e| (e, false))).collect();
    for (e, pending) in steps {
        let Entry::Backup { path, backup_path, .. } = e else { continue };
        tick("RESTORE", path);
        let from = paths::join(game_dir, backup_path);
        let to = paths::join(game_dir, path);
        if paths::reparse_ancestor(game_dir, path).is_some() || paths::reparse_ancestor(game_dir, backup_path).is_some() {
            fail(&mut rep, path, format!("{} was not put back: its folder is a junction or link", path));
            continue;
        }
        let from_is_file = fs::symlink_metadata(&from).map(|md| md.is_file()).unwrap_or(false);
        let to_exists = fs::symlink_metadata(&to).is_ok();
        match (from_is_file, to_exists) {
            (false, true) => {} // already back in place (an earlier Remove, or the rename never happened)
            (false, false) => {
                if !pending {
                    log.line("MISSING", backup_path, "backup not found");
                    fail(&mut rep, path, format!("the backup {} is missing, so {} could not be put back", backup_path, path));
                }
            }
            (true, true) => {
                log.line("KEEP", backup_path, "target still exists");
                fail(&mut rep, path, format!("{} could not be put back because {} is still there; the backup stays as {}", path, path, backup_path));
            }
            (true, false) => match paths::rename_no_replace(&from, &to) {
                Ok(()) => {
                    rep.restored.push(path.clone());
                    log.line("RESTORE", path, &format!("<- {}", backup_path));
                }
                Err(er) => {
                    rep.failed.push(backup_path.clone());
                    rep.notes.push(format!("could not put back {}: {}", path, er));
                    log.line("FAILED", backup_path, &format!("restore: {}", er));
                }
            },
        }
    }
    // Folders we created: only if empty and not a link. Never recursive.
    for d in m.created_dirs.iter().rev() {
        let full = paths::join(game_dir, d);
        if paths::reparse_ancestor(game_dir, d).is_some() {
            fail(&mut rep, d, format!("folder {} is behind a junction or link and was left alone", d));
            continue;
        }
        if !paths::path_is_reparse(&full) {
            drop_backup_readme(&full, d);
        }
        match fs::symlink_metadata(&full) {
            Err(_) => {}
            Ok(md) if paths::is_reparse(&md) => {
                fail(&mut rep, d, format!("folder {} is now a junction or link and was left alone", d));
            }
            Ok(md) if md.is_dir() => match fs::remove_dir(&full) {
                Ok(()) => {
                    rep.dirs_removed.push(d.clone());
                    log.line("RMDIR", d, "");
                }
                Err(_) => {
                    log.line("KEEP", d, "folder not empty");
                    fail(&mut rep, d, format!("folder {} was left because it still contains files that are not ours", d));
                }
            },
            Ok(_) => {}
        }
    }
    Ok(rep)
}
