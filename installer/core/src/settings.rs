//! Change an installed game: "Reset to preset" and "Configure". Both build the new OptiScaler.ini in memory, show the
//! difference (`preview`), and only then write it (`commit`). Either can also change the name OptiScaler runs under.
//!
//! What happens to the player's ini:
//! - Ours (the setup installed it): if the player changed it, a copy goes to `OptiScaler-F5 Backup/<stamp>/`, then it
//!   is rewritten. The record takes the new hash when nothing of the player's is left in the file; after a Configure
//!   on an ini they changed it does not, so Remove still keeps their version.
//! - The player's own (kept at install, not in the record): it is moved to the backup folder as a recorded `Backup`
//!   and the new file is recorded as an `Add`, so Remove puts the original back.
use crate::apply::{ensure_parents, part_path, write_backup_readme};
use crate::error::{Error, Result};
use crate::hashing::{hash_file, sha256_bytes};
use crate::log::{AppDirs, Logger};
use crate::manifest::{write_atomic, Entry, Manifest, BACKUP_DIR};
use crate::plan::{free_stamp, IniSetting};
use crate::rules::{self, Preset, Setting};
use crate::{ini, mapping, paths, registry, release};
use serde::{Deserialize, Serialize};
use std::fs;
use std::path::{Path, PathBuf};

const INI: &str = "OptiScaler.ini";

/// What the player asked for.
#[derive(Serialize, Deserialize, Clone, Debug)]
#[serde(tag = "kind", rename_all = "snake_case")]
pub enum Request {
    /// The release's own ini plus a preset. `keep` lists the keep-groups whose values survive.
    Preset { preset: String, addons: Vec<String>, keep: Vec<String> },
    /// Single settings from configure.json, and the file name.
    Configure { values: Vec<IniSetting>, proxy: String },
}

/// One key that will differ. None = the key is not in that file.
#[derive(Serialize, Deserialize, Clone, Debug, PartialEq, Eq)]
pub struct Change {
    pub section: String,
    pub key: String,
    pub from: Option<String>,
    pub to: Option<String>,
}

#[derive(Serialize, Deserialize, Clone, Debug)]
pub struct Preview {
    pub changes: Vec<Change>,
    pub proxy_from: String,
    pub proxy_to: String,
    /// Somebody else's file already has the new name: it goes to the backup folder.
    pub proxy_replaces: bool,
    /// An original that the install moved away comes back under the old name.
    pub proxy_restores: bool,
    /// The ini is copied or moved to the backup folder first.
    pub backs_up_ini: bool,
    pub warnings: Vec<String>,
    pub game_running: bool,
    /// Identifies exactly what was shown; `commit` refuses if anything changed since.
    pub token: String,
}

struct Work {
    m: Manifest,
    game_dir: PathBuf,
    current: Option<Vec<u8>>,
    target: Vec<u8>,
    ini_ours: bool,
    /// The new ini is the setup's own work: the record takes its hash.
    record_ini: bool,
    preview: Preview,
}

/// Test hook: stop at the n-th step, as an error or (a panic no code of ours catches) as a dying process.
#[doc(hidden)]
pub mod faults {
    use crate::error::{Error, Result};
    use std::cell::Cell;
    thread_local! { static AT: Cell<(usize, bool)> = const { Cell::new((0, false)) }; }
    pub fn arm(n: usize, crash: bool) {
        AT.with(|a| a.set((n, crash)));
    }
    /// True if the armed fault was not reached.
    pub fn disarm() -> bool {
        AT.with(|a| a.replace((0, false)).0 > 0)
    }
    pub(crate) fn point() -> Result<()> {
        let (n, crash) = AT.with(|a| a.get());
        if n == 0 {
            return Ok(());
        }
        AT.with(|a| a.set((n - 1, crash)));
        match (n, crash) {
            (1, true) => panic!("test: process died"),
            (1, false) => Err(Error::Apply("test: step failed".into())),
            _ => Ok(()),
        }
    }
}

/// Settings of a preset with its add-ons.
pub fn preset_settings(preset: &str, addons: &[String]) -> Result<Vec<IniSetting>> {
    let (p, adds) = find(preset, addons)?;
    let all = p.settings.iter().chain(adds.iter().flat_map(|a| a.settings.iter()));
    Ok(all.map(|(s, k, v): &Setting| IniSetting { section: s.clone(), key: k.clone(), value: v.clone() }).collect())
}

fn find(preset: &str, addons: &[String]) -> Result<(&'static Preset, Vec<&'static rules::Addon>)> {
    let r = rules::presets();
    let p = r.presets.iter().find(|p| p.id == preset).ok_or_else(|| Error::Plan(format!("there is no preset \"{}\"", preset)))?;
    let mut out = Vec::new();
    for id in addons {
        let a = r
            .addons
            .iter()
            .find(|a| &a.id == id && a.presets.contains(&p.id))
            .ok_or_else(|| Error::Plan(format!("\"{}\" does not go with the preset {}", id, p.name)))?;
        out.push(a);
    }
    Ok((p, out))
}

/// Plain warnings for a preset in this folder under this file name (shown at install and at a reset).
/// `returns` is a file that is not there yet but will be (an original a rename puts back); `ours` are names that
/// hold OptiScaler itself, which is never the file a preset needs.
fn warnings_for(game_dir: &Path, preset: &str, addons: &[String], proxy: &str, ours: &[&str], returns: Option<&str>) -> Result<Vec<String>> {
    let (p, adds) = find(preset, addons)?;
    let mut w = Vec::new();
    if p.avoid_proxy.iter().any(|n| n.eq_ignore_ascii_case(proxy)) {
        w.push(format!("{} does not work for this kind of game ({}). Use {}.", proxy, p.name, p.proxy.join(" or ")));
    }
    for need in p.needs_files.iter().chain(adds.iter().flat_map(|a| a.needs_files.iter())) {
        let there = |n: &String| {
            returns.map_or(false, |r| r.eq_ignore_ascii_case(n)) || (!ours.iter().any(|o| o.eq_ignore_ascii_case(n)) && game_dir.join(n).is_file())
        };
        if !need.iter().any(there) {
            w.push(format!("{} is not in the game folder. This preset needs it.", need.join(" or ")));
        }
    }
    w.extend(p.finds.iter().filter(|f| may_have(game_dir, &f.file) == Some(false)).map(|f| f.missing.clone()));
    Ok(w)
}

/// Could OptiScaler find this file? It searches all folders below the exe's, and for Unreal games from the game's
/// root. Links and our backup folder are not searched. None = the tree is too large to search to the end.
pub(crate) fn may_have(game_dir: &Path, file: &str) -> Option<bool> {
    let unreal = game_dir.file_name().and_then(|n| n.to_str()).map_or(false, |n| n.eq_ignore_ascii_case("Win64") || n.eq_ignore_ascii_case("WinGDK"));
    let root = if unreal { game_dir.ancestors().nth(3).filter(|p| p.parent().is_some()) } else { None };
    let mut dirs = std::collections::VecDeque::from([root.unwrap_or(game_dir).to_path_buf()]);
    let mut seen = 0;
    while let Some(d) = dirs.pop_front() {
        for e in fs::read_dir(&d).into_iter().flatten().flatten() {
            seen += 1;
            if seen > 50_000 {
                return None;
            }
            let Ok(t) = e.file_type() else { continue };
            if t.is_dir() {
                if !e.file_name().eq_ignore_ascii_case(BACKUP_DIR) {
                    dirs.push_back(e.path());
                }
            } else if e.file_name().to_string_lossy().eq_ignore_ascii_case(file) {
                return Some(true);
            }
        }
    }
    Some(false)
}

/// Warnings for a preset chosen at install, before anything of ours is in the folder. `brings`: files this install
/// adds itself, so they are not missing.
pub fn install_warnings(game_dir: &Path, preset: &str, addons: &[String], proxy: &str, brings: &[&str]) -> Result<Vec<String>> {
    let mut w = warnings_for(game_dir, preset, addons, proxy, &[], None)?;
    let (p, _) = find(preset, addons)?;
    w.retain(|t| !p.finds.iter().any(|f| f.missing == *t && brings.iter().any(|b| b.eq_ignore_ascii_case(&f.file))));
    Ok(w)
}

/// Keep a copy of the release's own OptiScaler.ini in the app folder, so a reset works without the release.
pub(crate) fn store_default_ini(app: &AppDirs, bytes: &[u8]) -> Result<()> {
    let dir = app.root.join("defaults");
    fs::create_dir_all(&dir).map_err(|e| Error::io("create app folder", &dir, e))?;
    write_atomic(&dir.join(format!("{}.ini", sha256_bytes(bytes))), bytes)
}

/// The release's ini for this install: the stored copy, else the release the setup is in (with a warning).
fn default_ini(app: &AppDirs, m: &Manifest, beside: Option<&Path>) -> Result<(Vec<u8>, Option<String>)> {
    if let Some(sha) = m.default_ini.as_deref().filter(|s| s.len() == 64 && s.bytes().all(|b| b.is_ascii_hexdigit())) {
        if let Ok(b) = fs::read(app.root.join("defaults").join(format!("{}.ini", sha))) {
            if sha256_bytes(&b) == sha {
                return Ok((b, None));
            }
        }
    }
    if let Some(b) = beside.and_then(|d| fs::read(d.join(INI)).ok()) {
        let warn = format!("No default settings were saved when this game was set up ({}), so the ones from the release this setup is in are used.", m.release);
        return Ok((b, Some(warn)));
    }
    Err(Error::Plan("The release's default settings are not on this PC. Start the setup from an extracted release folder and try again.".into()))
}

/// The folder of the release the running setup is in, if it is in one.
pub fn release_beside() -> Option<PathBuf> {
    let d = release::detect();
    (d.kind == release::Kind::Release).then(|| release::release_dir(&d))
}

fn diff(from: &[u8], to: &[u8]) -> Vec<Change> {
    let (a, b) = (ini::entries(from), ini::entries(to));
    let same = |x: &Setting, y: &Setting| x.0.eq_ignore_ascii_case(&y.0) && x.1.eq_ignore_ascii_case(&y.1);
    let mut out = Vec::new();
    for e in &b {
        let old = a.iter().find(|o| same(o, e)).map(|o| o.2.clone());
        if old.as_deref() != Some(e.2.as_str()) {
            out.push(Change { section: e.0.clone(), key: e.1.clone(), from: old, to: Some(e.2.clone()) });
        }
    }
    for e in a.iter().filter(|e| !b.iter().any(|n| same(n, e))) {
        out.push(Change { section: e.0.clone(), key: e.1.clone(), from: Some(e.2.clone()), to: None });
    }
    out
}

/// None if missing; refuses a link or folder.
fn plain_file(path: &Path) -> Result<bool> {
    match fs::symlink_metadata(path) {
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => Ok(false),
        Err(e) => Err(Error::io("look at", path, e)),
        Ok(md) if paths::is_reparse(&md) || !md.is_file() => Err(Error::Plan(format!("{} is a link or a folder; it is left alone", path.display()))),
        Ok(_) => Ok(true),
    }
}

fn read_plain(path: &Path) -> Result<Option<Vec<u8>>> {
    if !plain_file(path)? {
        return Ok(None);
    }
    fs::read(path).map(Some).map_err(|e| Error::io("read", path, e))
}

pub(crate) fn add_index(m: &Manifest, path: &str) -> Option<usize> {
    m.entries.iter().position(|e| matches!(e, Entry::Add { path: p, .. } if p.eq_ignore_ascii_case(path)))
}

/// The latest backup of `path`: what was there right before our file.
pub(crate) fn backup_index(m: &Manifest, path: &str) -> Option<usize> {
    m.entries.iter().rposition(|e| matches!(e, Entry::Backup { path: p, .. } if p.eq_ignore_ascii_case(path)))
}

fn work(manifest_path: &Path, app: &AppDirs, beside: Option<&Path>, req: &Request) -> Result<Work> {
    let m = Manifest::load(manifest_path)?;
    let game_dir = Manifest::game_dir_of(manifest_path)?;
    if m.unfinished() {
        return Err(Error::Plan("An earlier setup, change or removal of this game did not finish. Remove it first, then set the game up again.".into()));
    }
    let current = read_plain(&game_dir.join(INI))?;
    let cur = current.as_deref().unwrap_or_default();
    let mut warnings = Vec::new();
    let mut proxy_to = m.proxy_name.clone();
    let target = match req {
        Request::Preset { preset, addons, keep } => {
            let (p, _) = find(preset, addons)?;
            let (mut t, warn) = default_ini(app, &m, beside)?;
            warnings.extend(warn);
            for s in preset_settings(preset, addons)? {
                t = ini::set_value(&t, &s.section, &s.key, &s.value)?;
            }
            for id in keep {
                let g = rules::presets().keep.iter().find(|g| &g.id == id).ok_or_else(|| Error::Plan(format!("unknown setting group \"{}\"", id)))?;
                for (s, k) in &g.keys {
                    if let Some(v) = ini::get_value(cur, s, k) {
                        if v.contains('\u{FFFD}') {
                            warnings.push(format!("[{}] {} has letters the setup cannot read, so it goes back to its default. Set it again in the game's menu.", s, k));
                            continue;
                        }
                        if ini::get_value(&t, s, k).as_deref() != Some(v.as_str()) {
                            t = ini::set_value(&t, s, k, &v)?;
                        }
                    }
                }
            }
            if p.avoid_proxy.iter().any(|n| n.eq_ignore_ascii_case(&m.proxy_name)) {
                let free = p.proxy.iter().find(|n| fs::symlink_metadata(game_dir.join(n)).is_err());
                if let Some(n) = free.or(p.proxy.first()) {
                    proxy_to = mapping::check_proxy(n)?.to_string();
                }
            }
            t
        }
        Request::Configure { values, proxy } => {
            proxy_to = mapping::check_proxy(proxy)?.to_string();
            // No ini yet: start from the release's own, so the file keeps its comments.
            let mut t = match &current {
                Some(c) => c.clone(),
                None => {
                    let (b, warn) = default_ini(app, &m, beside)?;
                    warnings.extend(warn);
                    b
                }
            };
            for v in values {
                if ini::get_value(&t, &v.section, &v.key).as_deref() == Some(v.value.as_str()) {
                    continue;
                }
                let rule = rules::configure().groups.iter().flat_map(|g| g.settings.iter()).find(|s| s.section == v.section && s.key == v.key);
                if !rule.map_or(false, |r| r.choices.iter().any(|c| c.0 == v.value)) {
                    return Err(Error::Plan(format!("[{}] {} = {} is not one of the choices", v.section, v.key, v.value)));
                }
                t = ini::set_value(&t, &v.section, &v.key, &v.value)?;
            }
            t
        }
    };
    let moves = !proxy_to.eq_ignore_ascii_case(&m.proxy_name);
    if moves {
        if proxy_to.eq_ignore_ascii_case(&m.exe) {
            return Err(Error::Plan("the file name is the same as the game exe".into()));
        }
        if add_index(&m, &m.proxy_name).is_none() {
            return Err(Error::Plan(format!(
                "{} in the game folder was there before and was kept, so OptiScaler-F5 does not run under it and cannot be renamed. Remove the setup and set the game up again.",
                m.proxy_name
            )));
        }
        if !plain_file(&game_dir.join(&m.proxy_name))? {
            return Err(Error::Plan(format!("{} is missing from the game folder. Remove the setup and set the game up again.", m.proxy_name)));
        }
    }
    let proxy_replaces = moves && plain_file(&game_dir.join(&proxy_to))?;
    let original = backup_index(&m, &m.proxy_name).filter(|_| moves).and_then(|i| match &m.entries[i] {
        Entry::Backup { backup_path, .. } => Some(backup_path.clone()),
        _ => None,
    });
    let proxy_restores = match &original {
        Some(b) => plain_file(&paths::join(&game_dir, b))?,
        None => false,
    };
    if let (Some(b), false) = (&original, proxy_restores) {
        warnings.push(format!("The {} the game had before OptiScaler-F5 cannot come back: {} is gone.", m.proxy_name, b));
    }
    if let Request::Preset { preset, addons, .. } = req {
        let returns = proxy_restores.then_some(m.proxy_name.as_str());
        warnings.extend(warnings_for(&game_dir, preset, addons, &proxy_to, &[&m.proxy_name, &proxy_to], returns)?);
    }
    let ini_ours = add_index(&m, INI).is_some();
    let changes = diff(cur, &target);
    let ini_changes = current.as_deref() != Some(target.as_slice());
    if ini_changes && fs::metadata(game_dir.join(INI)).map_or(false, |m| m.permissions().readonly()) {
        return Err(Error::Plan("OptiScaler.ini is marked read-only. Open its Properties in Windows Explorer, clear Read-only, and try again.".into()));
    }
    // An ini that is still exactly what the setup wrote holds nothing of the player's.
    let untouched = current.as_ref().map_or(true, |c| {
        let h = sha256_bytes(c);
        m.default_ini.as_deref() == Some(h.as_str()) || m.expected_hashes().iter().any(|(p, e, _)| p == INI && *e == h)
    });
    let backs_up_ini = ini_changes && current.is_some() && (!ini_ours || !untouched);
    let record_ini = ini_ours && (untouched || matches!(req, Request::Preset { .. }));
    let token = sha256_bytes(
        format!("{}|{}|{}|{}|{}|{}", current.is_some(), sha256_bytes(cur), sha256_bytes(&target), m.proxy_name, proxy_to, proxy_replaces).as_bytes(),
    );
    let preview = Preview {
        changes,
        proxy_from: m.proxy_name.clone(),
        proxy_to,
        proxy_replaces,
        proxy_restores,
        backs_up_ini,
        warnings,
        game_running: paths::exe_is_running(&game_dir.join(&m.exe)),
        token,
    };
    Ok(Work { m, game_dir, current, target, ini_ours, record_ini, preview })
}

/// What `req` would change. Nothing on disk is touched. `beside` is the release folder the setup is in, if any.
pub fn preview(manifest_path: &Path, app: &AppDirs, beside: Option<&Path>, req: &Request) -> Result<Preview> {
    Ok(work(manifest_path, app, beside, req)?.preview)
}

/// The file name and the values of the Configure settings in this game's ini now ("" = not in the file), in the
/// order of configure.json.
pub fn current_values(manifest_path: &Path) -> Result<(String, Vec<IniSetting>)> {
    let m = Manifest::load(manifest_path)?;
    let data = read_plain(&Manifest::game_dir_of(manifest_path)?.join(INI))?.unwrap_or_default();
    let vals = rules::configure().groups.iter().flat_map(|g| g.settings.iter()).map(|s| IniSetting {
        section: s.section.clone(),
        key: s.key.clone(),
        value: ini::get_value(&data, &s.section, &s.key).unwrap_or_default(),
    });
    Ok((m.proxy_name.clone(), vals.collect()))
}

/// Do what `preview` showed. `token` is the preview's; anything that changed since then is refused.
pub fn commit(manifest_path: &Path, app: &AppDirs, beside: Option<&Path>, req: &Request, token: &str, log: &Logger) -> Result<Preview> {
    let mut w = work(manifest_path, app, beside, req)?;
    if w.preview.game_running {
        log.line("SETTINGS_REFUSED", &w.game_dir.display().to_string(), "game is running");
        return Err(Error::GameRunning { exe: w.m.exe.clone() });
    }
    if w.preview.token != token {
        return Err(Error::Plan("The game's files changed while you were looking at the list. Please check the changes again.".into()));
    }
    log.line(
        "SETTINGS_START",
        &w.game_dir.display().to_string(),
        &format!("{} settings, {} -> {}", w.preview.changes.len(), w.preview.proxy_from, w.preview.proxy_to),
    );
    let moved = !w.preview.proxy_to.eq_ignore_ascii_case(&w.preview.proxy_from);
    if moved {
        let note = rename_proxy(&mut w, manifest_path, log)?;
        w.preview.warnings.extend(note);
        let path = manifest_path.display().to_string();
        let rec = registry::list(app).ok().and_then(|l| l.into_iter().find(|r| registry::same_place(&r.manifest_path, &path)));
        if let Some(mut r) = rec {
            r.proxy_name = w.m.proxy_name.clone();
            if let Err(e) = registry::add(app, r) {
                log.line("REGISTRY_FAILED", "installs.json", &e.to_string());
            }
        }
    }
    if w.current.as_deref() != Some(w.target.as_slice()) {
        if let Err(e) = write_ini(&mut w, manifest_path, log) {
            log.line("SETTINGS_FAILED", INI, &e.to_string());
            if moved {
                return Err(Error::Apply(format!("OptiScaler-F5 now runs under {}, but its settings were not changed: {}", w.m.proxy_name, e)));
            }
            return Err(e);
        }
    }
    if let Request::Preset { preset, .. } = req {
        if let Err(e) = registry::set_preset(app, &manifest_path.display().to_string(), preset) {
            log.line("REGISTRY_FAILED", "installs.json", &e.to_string());
        }
    }
    log.line("SETTINGS_DONE", &w.game_dir.display().to_string(), "");
    Ok(w.preview)
}

/// Back to the record from before a failed change, except for folders created meanwhile (still ours to remove).
pub(crate) fn restore_record(m: &mut Manifest, before: Manifest) {
    let dirs = std::mem::take(&mut m.created_dirs);
    *m = before;
    m.created_dirs = dirs;
}

fn write_ini(w: &mut Work, manifest_path: &Path, log: &Logger) -> Result<()> {
    let target = w.game_dir.join(INI);
    let sha = sha256_bytes(&w.target);
    let backup = if w.preview.backs_up_ini {
        let rel = format!("{}/{}/{}", BACKUP_DIR, free_stamp(&w.game_dir)?, INI);
        ensure_parents(&w.game_dir, &mut w.m, &rel, &mut |m| m.save(manifest_path))?;
        Some(rel)
    } else {
        None
    };
    if w.ini_ours {
        if let (Some(rel), Some(cur)) = (&backup, &w.current) {
            write_atomic(&paths::join(&w.game_dir, rel), cur)?;
            log.line("COPY", INI, &format!("-> {}", rel));
        }
        if !w.record_ini {
            write_atomic(&target, &w.target)?;
        } else {
            // Announced first: whichever of the two versions a crash leaves, Remove knows it as ours.
            let before = w.m.clone();
            w.m.pending = Some(Entry::IniSet {
                path: INI.into(),
                section: String::new(),
                key: String::new(),
                value: String::new(),
                before_sha256: w.current.as_deref().map(sha256_bytes).unwrap_or_default(),
                after_sha256: sha.clone(),
            });
            w.m.save(manifest_path)?;
            if let Err(e) = faults::point().and_then(|_| write_atomic(&target, &w.target)) {
                restore_record(&mut w.m, before);
                let _ = w.m.save(manifest_path);
                return Err(e);
            }
            faults::point()?;
            w.m.entries.retain(|e| !matches!(e, Entry::IniSet { .. }));
            for e in &mut w.m.entries {
                if let Entry::Add { path, sha256, size, .. } = e {
                    if path.eq_ignore_ascii_case(INI) {
                        *sha256 = sha.clone();
                        *size = w.target.len() as u64;
                    }
                }
            }
            w.m.pending = None;
            w.m.save(manifest_path)?;
        }
        log.line("INI_WRITE", INI, &format!("sha256={}", sha));
        return Ok(());
    }
    // The player's own ini: recorded steps, so Remove brings it back.
    let before = w.m.clone();
    let mut moved_to: Option<PathBuf> = None;
    let res = (|| -> Result<()> {
        if let Some(rel) = &backup {
            let (old_sha, crc32, _) = hash_file(&target)?;
            let entry = Entry::Backup { path: INI.into(), backup_path: rel.clone(), crc32, sha256: old_sha };
            step(&mut w.m, manifest_path, entry, || {
                write_backup_readme(&w.game_dir, rel)?;
                let to = paths::join(&w.game_dir, rel);
                paths::rename_no_replace(&target, &to).map_err(|e| Error::io("move to backup folder", &target, e))?;
                moved_to = Some(to);
                Ok(())
            })?;
            log.line("BACKUP", INI, &format!("-> {}", rel));
        }
        let entry = Entry::Add { path: INI.into(), sha256: sha.clone(), size: w.target.len() as u64, source: INI.into() };
        step(&mut w.m, manifest_path, entry, || write_atomic(&target, &w.target))
    })();
    let Err(e) = res else {
        log.line("ADD", INI, &format!("sha256={}", sha));
        return Ok(());
    };
    // Put everything back as it was before this change.
    if fs::read(&target).map_or(false, |d| d == w.target) {
        let _ = fs::remove_file(&target);
    }
    if moved_to.as_ref().map_or(true, |b| paths::rename_no_replace(b, &target).is_ok()) {
        restore_record(&mut w.m, before);
        let _ = w.m.save(manifest_path);
        return Err(e);
    }
    Err(Error::Apply(format!("{} Your own OptiScaler.ini is in {}.", e, backup.unwrap_or_default())))
}

/// Write-ahead: save the step as pending, run it, record it.
pub(crate) fn step(m: &mut Manifest, manifest_path: &Path, e: Entry, run: impl FnOnce() -> Result<()>) -> Result<()> {
    m.pending = Some(e.clone());
    m.save(manifest_path)?;
    faults::point()?;
    run()?;
    faults::point()?;
    m.entries.push(e);
    m.pending = None;
    m.save(manifest_path)?;
    faults::point()
}

/// Give our dll its new name. Every moment in between is a state Remove understands: the copy under the new name is
/// recorded before the old one goes, and the record says "changing" until all is done. Returns a note if the original
/// under the old name could not be put back.
fn rename_proxy(w: &mut Work, manifest_path: &Path, log: &Logger) -> Result<Option<String>> {
    let (old, new) = (w.preview.proxy_from.clone(), w.preview.proxy_to.clone());
    let (replaces, restores) = (w.preview.proxy_replaces, w.preview.proxy_restores);
    let game_dir = w.game_dir.clone();
    let (from, to) = (game_dir.join(&old), game_dir.join(&new));
    let m = &mut w.m;
    let before = m.clone();
    let Some(Entry::Add { sha256, size, source, .. }) = add_index(m, &old).map(|i| m.entries[i].clone()) else {
        return Err(Error::Plan(format!("{} is not a file this setup installed", old)));
    };
    m.status = "changing".into();
    m.other_proxies.push(new.clone());
    let mut backup: Option<(PathBuf, String)> = None;
    let mut added = false;
    let res = (|| -> Result<()> {
        if replaces {
            let (sha, crc32, _) = hash_file(&to)?;
            let rel = format!("{}/{}/{}", BACKUP_DIR, free_stamp(&game_dir)?, new);
            ensure_parents(&game_dir, m, &rel, &mut |m| m.save(manifest_path))?;
            let entry = Entry::Backup { path: new.clone(), backup_path: rel.clone(), crc32, sha256: sha };
            step(m, manifest_path, entry, || {
                write_backup_readme(&game_dir, &rel)?;
                let b = paths::join(&game_dir, &rel);
                paths::rename_no_replace(&to, &b).map_err(|e| Error::io("move to backup folder", &to, e))?;
                backup = Some((b, rel.clone()));
                Ok(())
            })?;
            log.line("BACKUP", &new, &format!("-> {}", rel));
        }
        // The recorded hash moves along: a dll the player swapped in still counts as changed at Remove.
        let entry = Entry::Add { path: new.clone(), sha256, size, source };
        step(m, manifest_path, entry, || {
            copy_checked(&from, &to)?;
            added = true;
            Ok(())
        })?;
        paths::retry(|| fs::remove_file(&from)).map_err(|e| Error::io("remove the old name", &from, e))
    })();
    if let Err(e) = res {
        log.line("RENAME_FAILED", &old, &e.to_string());
        let gone = !added || paths::retry(|| fs::remove_file(&to)).is_ok();
        if gone && backup.as_ref().map_or(true, |(b, _)| paths::rename_no_replace(b, &to).is_ok()) {
            restore_record(m, before);
            let _ = m.save(manifest_path);
            return Err(e);
        }
        let _ = m.save(manifest_path);
        let mut left = format!("{} This could not be undone completely.", e);
        if !gone {
            left += &format!(" OptiScaler-F5 is now in the folder as both {} and {}.", old, new);
        }
        if let Some((_, rel)) = &backup {
            left += &format!(" The {} that was there is in {}.", new, rel);
        }
        return Err(Error::Apply(left + " Use Remove for this game to put the folder right."));
    }
    faults::point()?;
    if let Some(i) = add_index(m, &old) {
        m.entries.remove(i);
    }
    m.proxy_name = new.clone();
    m.other_proxies.push(old.clone());
    let unsaved = |e: Error| Error::Apply(format!("OptiScaler-F5 now runs under {}, but the install record could not be saved: {} Use Remove for this game, then set it up again.", new, e));
    m.save(manifest_path).map_err(unsaved)?;
    log.line("RENAME", &old, &format!("-> {}", new));
    faults::point()?;
    // The original the install had moved away gets its name back.
    let mut note = None;
    if let Some(i) = backup_index(m, &old) {
        let Entry::Backup { backup_path, .. } = m.entries[i].clone() else { unreachable!() };
        match if restores { paths::rename_no_replace(&paths::join(&game_dir, &backup_path), &from) } else { Ok(()) } {
            Ok(()) => {
                m.entries.remove(i);
                log.line(if restores { "RESTORE" } else { "MISSING" }, &old, &format!("<- {}", backup_path));
            }
            Err(e) => {
                log.line("FAILED", &backup_path, &format!("restore: {}", e));
                note = Some(format!("The original {} could not be put back now. It is still in {}, and Remove puts it back.", old, backup_path));
            }
        }
    }
    faults::point()?;
    // Names no entry uses any more are forgotten.
    let used: Vec<String> = m.entries.iter().map(|e| e.path().to_ascii_lowercase()).collect();
    let now = m.proxy_name.clone();
    m.other_proxies.retain(|n| !n.eq_ignore_ascii_case(&now) && used.contains(&n.to_ascii_lowercase()));
    m.other_proxies.dedup();
    m.status = "complete".into();
    m.save(manifest_path).map_err(unsaved)?;
    Ok(note)
}

/// Copy through a part file, flushed and compared before it gets its name.
fn copy_checked(from: &Path, to: &Path) -> Result<()> {
    let part = part_path(to);
    let _ = fs::remove_file(&part);
    let res = (|| -> Result<()> {
        fs::copy(from, &part).map_err(|e| Error::io("copy to the new name", to, e))?;
        // a read-only original makes a read-only copy, which cannot be opened to flush it; that is only a lost flush
        if let Ok(f) = fs::OpenOptions::new().write(true).open(&part) {
            f.sync_all().map_err(|e| Error::io("flush", &part, e))?;
        }
        if hash_file(from)?.0 != hash_file(&part)?.0 {
            return Err(Error::Apply(format!("the copy of {} is not the same as the original", from.display())));
        }
        paths::rename_no_replace(&part, to).map_err(|e| Error::io("copy to the new name", to, e))
    })();
    if res.is_err() {
        let _ = fs::remove_file(&part);
    }
    res
}
