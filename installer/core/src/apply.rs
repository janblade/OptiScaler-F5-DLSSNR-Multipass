//! Run a Plan. Steps run in order; the first failure rolls back everything done so far.
//!
//! Crash safety (write-ahead): the manifest is created before the first step (status "applying", and the create
//! fails if one already exists, which also stops a second app instance), and before every step the step is saved
//! as `pending`. Folders are recorded before they are created. A file is written to `<name>.f5part` and renamed
//! into place only when complete and hash-checked. If the process dies anywhere, the manifest says what was done
//! and what was in flight, and Remove can undo it. A manifest save failure is a step failure: it rolls back too.
use crate::error::{Error, Result};
use crate::hashing::{hash_file, hex, sha256_bytes};
use crate::log::{now_iso, AppDirs, Logger};
use crate::manifest::{write_atomic, Entry, Manifest, BACKUP_DIR, MANIFEST_NAME};
use crate::package::StagedPackage;
use crate::plan::Plan;
use crate::progress::Progress;
use crate::registry::{self, InstallRecord};
use crate::remove;
use crate::settings::store_default_ini;
use crate::{ini, paths};
use sha2::{Digest, Sha256};
use std::collections::HashMap;
use std::fs;
use std::io::{Read, Write};
use std::path::{Path, PathBuf};

/// Fault injection for tests (does nothing by default).
#[derive(Default)]
#[doc(hidden)]
pub struct Faults {
    /// The n-th (1-based) manifest save fails.
    pub fail_save_n: Option<usize>,
    /// A file write fails once this many bytes were written in one file.
    pub fail_write_at: Option<u64>,
    /// Called before each step; an Err fails that step.
    pub before_step: Option<Box<dyn FnMut(usize, &Entry) -> Result<()>>>,
    /// Called after each finished step.
    pub progress: Option<Box<dyn FnMut(&Progress)>>,
    saves: usize,
}

/// Like `apply`, reporting each finished step to `on_step`.
pub fn apply_progress(plan: &Plan, staged: &StagedPackage, app: &AppDirs, log: &Logger, on_step: impl FnMut(&Progress) + 'static) -> Result<Manifest> {
    let mut f = Faults::default();
    f.progress = Some(Box::new(on_step));
    apply_with(plan, staged, app, log, &mut f)
}

pub fn apply(plan: &Plan, staged: &StagedPackage, app: &AppDirs, log: &Logger) -> Result<Manifest> {
    apply_with(plan, staged, app, log, &mut Faults::default())
}

struct Run<'a> {
    game_dir: &'a Path,
    manifest_path: PathBuf,
    m: Manifest,
    staged: &'a StagedPackage,
    log: &'a Logger,
    faults: &'a mut Faults,
}

#[doc(hidden)]
pub fn apply_with(plan: &Plan, staged: &StagedPackage, app: &AppDirs, log: &Logger, faults: &mut Faults) -> Result<Manifest> {
    let game_dir = plan.game_dir.as_path();
    let manifest_path = game_dir.join(MANIFEST_NAME);
    for e in &plan.entries {
        e.check(&plan.proxy_name, &plan.exe)?;
    }
    let m = Manifest {
        version: 1,
        status: "applying".into(),
        app_version: env!("CARGO_PKG_VERSION").into(),
        release: plan.release.clone(),
        installed_at: now_iso(),
        exe: plan.exe.clone(),
        proxy_name: plan.proxy_name.clone(),
        game_dir: game_dir.display().to_string(),
        created_dirs: Vec::new(),
        entries: Vec::new(),
        pending: None,
        default_ini: staged.files.iter().find(|f| f.zip_path.eq_ignore_ascii_case("OptiScaler.ini")).map(|f| f.sha256.clone()),
        other_proxies: Vec::new(),
    };
    m.create(&manifest_path)?; // fails with AlreadyInstalled if a record is there
    log.line("INSTALL_START", &game_dir.display().to_string(), &format!("release={} proxy={}", plan.release, plan.proxy_name));
    let installed_at = m.installed_at.clone();
    let rec = |status: &str| InstallRecord {
        exe_path: game_dir.join(&plan.exe).display().to_string(),
        game_dir: game_dir.display().to_string(),
        manifest_path: manifest_path.display().to_string(),
        release: plan.release.clone(),
        proxy_name: plan.proxy_name.clone(),
        installed_at: installed_at.clone(),
        status: status.to_string(),
        preset: String::new(),
    };
    // The record exists from the start, so an unfinished install can be found and removed from the UI.
    // A registry problem never fails an install.
    if let Err(e) = registry::add(app, rec("applying")) {
        log.line("REGISTRY_FAILED", "installs.json", &e.to_string());
    }
    let mut run = Run { game_dir, manifest_path: manifest_path.clone(), m, staged, log, faults };
    match run.run_all(plan) {
        Ok(()) => {
            if let Err(e) = registry::add(app, rec("complete")) {
                log.line("REGISTRY_FAILED", "installs.json", &e.to_string());
            }
            // For "Reset to preset"; without it a reset needs the release folder, so a failure is only logged.
            if let Some(f) = staged.files.iter().find(|f| f.zip_path.eq_ignore_ascii_case("OptiScaler.ini")) {
                let p = staged.path_of(&f.zip_path);
                let stored = fs::read(&p).map_err(|e| Error::io("read staged ini", &p, e)).and_then(|b| store_default_ini(app, &b));
                if let Err(e) = stored {
                    log.line("DEFAULTS_FAILED", "OptiScaler.ini", &e.to_string());
                }
            }
            log.line("INSTALL_DONE", &game_dir.display().to_string(), &format!("{} steps", run.m.entries.len()));
            Ok(run.m)
        }
        Err(e) => {
            log.line("INSTALL_FAILED", &game_dir.display().to_string(), &e.to_string());
            // Undo from the in-memory state (it is newer than the file if a save failed).
            let undone = remove::check_files(game_dir, &run.m).and_then(|f| remove::undo(game_dir, &run.m, &f, &HashMap::new(), true, log, &mut |_| {}));
            match undone {
                Ok(rep) if rep.failed.is_empty() => {
                    let _ = fs::remove_file(&manifest_path);
                    if let Err(er) = registry::remove(app, &manifest_path.display().to_string()) {
                        log.line("REGISTRY_FAILED", "installs.json", &er.to_string());
                    }
                    log.line("ROLLBACK_DONE", &game_dir.display().to_string(), "");
                    Err(Error::ApplyFailed { reason: e.to_string(), rolled_back: true })
                }
                other => {
                    let why = match other {
                        Ok(rep) => rep.notes.join("; "),
                        Err(er) => er.to_string(),
                    };
                    let _ = run.m.save(&manifest_path); // best effort, so Remove sees the latest state
                    log.line("ROLLBACK_INCOMPLETE", &game_dir.display().to_string(), &format!("manifest kept; {}", why));
                    Err(Error::ApplyFailed {
                        reason: format!("{} Some changes could not be undone ({}). Use Remove for this game to finish.", e, why),
                        rolled_back: false,
                    })
                }
            }
        }
    }
}

impl<'a> Run<'a> {
    fn save(&mut self) -> Result<()> {
        self.faults.saves += 1;
        if self.faults.fail_save_n == Some(self.faults.saves) {
            return Err(Error::AccessDenied { path: self.manifest_path.display().to_string() });
        }
        self.m.save(&self.manifest_path)
    }

    fn run_all(&mut self, plan: &Plan) -> Result<()> {
        for (i, entry) in plan.entries.iter().enumerate() {
            if let Some(h) = self.faults.before_step.as_mut() {
                h(i, entry)?;
            }
            self.m.pending = Some(entry.clone());
            self.save()?; // write-ahead
            self.run_entry(entry)?;
            self.m.entries.push(entry.clone());
            self.m.pending = None;
            self.save()?;
            if let Some(p) = self.faults.progress.as_mut() {
                let tag = match entry {
                    Entry::Add { .. } => "ADD",
                    Entry::Backup { .. } => "BACKUP",
                    Entry::IniSet { .. } => "INI",
                };
                p(&Progress { done: i + 1, total: plan.entries.len(), tag: tag.into(), path: entry.path().to_string() });
            }
        }
        self.m.status = "complete".into();
        self.save()
    }

    fn run_entry(&mut self, entry: &Entry) -> Result<()> {
        let game_dir = self.game_dir;
        match entry {
            Entry::Backup { path, backup_path, sha256, crc32 } => {
                let from = paths::join(game_dir, path);
                let to = paths::join(game_dir, backup_path);
                if let Some(l) = paths::reparse_ancestor(game_dir, path) {
                    return Err(Error::Apply(format!("{} is below a link ({})", path, l)));
                }
                let (now, _, _) = hash_file(&from)?;
                if &now != sha256 {
                    return Err(Error::Apply(format!("{} changed since the change list was made; start again", path)));
                }
                // New-style backups go to OptiScaler-F5 Backup/<stamp>/<path> (same volume: a rename, never a copy).
                if backup_path.len() > BACKUP_DIR.len() && backup_path[..BACKUP_DIR.len()].eq_ignore_ascii_case(BACKUP_DIR) {
                    self.ensure_parents(backup_path)?;
                    write_backup_readme(self.game_dir, backup_path)?;
                }
                paths::rename_no_replace(&from, &to).map_err(|e| Error::io("move to backup folder", &from, e))?;
                self.log.line("BACKUP", path, &format!("-> {} crc32={} sha256={}", backup_path, crc32, sha256));
            }
            Entry::Add { path, sha256, source, .. } => {
                let target = paths::join(game_dir, path);
                self.ensure_parents(path)?;
                let part = part_path(&target);
                if fs::symlink_metadata(&part).is_ok() {
                    let _ = fs::remove_file(&part); // left by an earlier crash
                }
                let res = self.copy_to_part(&self.staged.path_of(source), &part, sha256, path);
                let res = res.and_then(|_| paths::rename_no_replace(&part, &target).map_err(|e| Error::io("put in place", &target, e)));
                if let Err(e) = res {
                    let _ = fs::remove_file(&part);
                    return Err(e);
                }
                self.log.line("ADD", path, &format!("sha256={}", sha256));
            }
            Entry::IniSet { path, section, key, value, before_sha256, after_sha256 } => {
                let target = paths::join(game_dir, path);
                let data = fs::read(&target).map_err(|e| Error::io("read ini", &target, e))?;
                if &sha256_bytes(&data) != before_sha256 {
                    return Err(Error::Apply(format!("{} is not what the change list expected", path)));
                }
                let new = ini::set_value(&data, section, key, value)?;
                if &sha256_bytes(&new) != after_sha256 {
                    return Err(Error::Apply(format!("ini edit of {} gave an unexpected result", path)));
                }
                write_atomic(&target, &new)?;
                self.log.line("INI_SET", path, &format!("[{}] {}={} sha256={}", section, key, value, after_sha256));
            }
        }
        Ok(())
    }

    fn copy_to_part(&self, src: &Path, part: &Path, want: &str, rel: &str) -> Result<()> {
        let mut inp = fs::File::open(src).map_err(|e| Error::io("open staged file", src, e))?;
        let mut out = fs::OpenOptions::new().write(true).create_new(true).open(part).map_err(|e| Error::io("create", part, e))?;
        let mut sha = Sha256::new();
        let mut buf = vec![0u8; 1 << 20];
        let mut total = 0u64;
        loop {
            let n = inp.read(&mut buf).map_err(|e| Error::io("read staged file", src, e))?;
            if n == 0 {
                break;
            }
            sha.update(&buf[..n]);
            if let Some(limit) = self.faults.fail_write_at {
                if total + n as u64 > limit {
                    let keep = (limit - total.min(limit)) as usize;
                    let _ = out.write_all(&buf[..keep]);
                    return Err(Error::Io { context: format!("write {}", rel), source: std::io::Error::new(std::io::ErrorKind::Other, "injected write failure") });
                }
            }
            out.write_all(&buf[..n]).map_err(|e| Error::io("write", part, e))?;
            total += n as u64;
        }
        out.sync_all().map_err(|e| Error::io("flush", part, e))?;
        if hex(&sha.finalize()) != want {
            return Err(Error::Apply(format!("staged file for {} does not match its hash", rel)));
        }
        Ok(())
    }

    fn ensure_parents(&mut self, rel: &str) -> Result<()> {
        let Run { game_dir, manifest_path, m, faults, .. } = self;
        ensure_parents(game_dir, m, rel, &mut |m| {
            faults.saves += 1;
            if faults.fail_save_n == Some(faults.saves) {
                return Err(Error::AccessDenied { path: manifest_path.display().to_string() });
            }
            m.save(manifest_path)
        })
    }
}

/// Create missing folders on the way to `rel` one by one. Each is written into the manifest first, so a
/// crash right after the create still knows the folder is ours.
pub(crate) fn ensure_parents(game_dir: &Path, m: &mut Manifest, rel: &str, save: &mut dyn FnMut(&Manifest) -> Result<()>) -> Result<()> {
    let parts: Vec<&str> = rel.split('/').collect();
    let mut acc = String::new();
    let mut cur = game_dir.to_path_buf();
    for part in &parts[..parts.len() - 1] {
        if !acc.is_empty() {
            acc.push('/');
        }
        acc.push_str(part);
        cur.push(part);
        match fs::symlink_metadata(&cur) {
            Ok(md) if paths::is_reparse(&md) => {
                return Err(Error::Apply(format!("{} is a junction or link; refusing to write through it", acc)))
            }
            Ok(md) if md.is_dir() => {}
            Ok(_) => return Err(Error::Apply(format!("{} is a file, not a folder", acc))),
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => {
                m.created_dirs.push(acc.clone());
                save(m)?;
                fs::create_dir(&cur).map_err(|e| Error::io("create folder", &cur, e))?;
            }
            Err(e) => return Err(Error::io("look at", &cur, e)),
        }
    }
    Ok(())
}

/// A short plain note in the stamp folder, for a player who finds it by hand.
pub(crate) fn write_backup_readme(game_dir: &Path, backup_path: &str) -> Result<()> {
    let stamp = backup_path.split('/').nth(1).unwrap_or_default();
    let readme = game_dir.join(BACKUP_DIR).join(stamp).join("README.txt");
    if fs::symlink_metadata(&readme).is_ok() {
        return Ok(());
    }
    let text = format!(
        "These are your original files from before OptiScaler-F5 Setup replaced them on {}.\r\n\r\nOptiScaler-F5 Setup > Installed games > Remove puts them back.\r\n\r\nBy hand: copy everything in this folder back over the game folder.\r\n",
        stamp.get(..10).unwrap_or(stamp)
    );
    fs::write(&readme, text).map_err(|e| Error::io("write backup note", &readme, e))
}

/// `<file>.f5part`: where a file is written before it is renamed into place.
pub(crate) fn part_path(target: &Path) -> PathBuf {
    let mut n = target.file_name().map(|n| n.to_os_string()).unwrap_or_default();
    n.push(".f5part");
    target.with_file_name(n)
}
