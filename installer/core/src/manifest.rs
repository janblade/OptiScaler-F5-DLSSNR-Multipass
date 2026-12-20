//! What was done to a game folder. Written beside the exe as OptiScaler-F5.install.json.
use crate::error::{Error, Result};
use crate::{mapping, paths};
use serde::{Deserialize, Serialize};
use std::collections::HashMap;
use std::io::Write;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};

pub const MANIFEST_NAME: &str = "OptiScaler-F5.install.json";

/// Where replaced files go: `<game folder>/OptiScaler-F5 Backup/<YYYY-MM-DD_HHMMSS>/<same relative path>`. It sits at
/// the game root, not inside OptiScaler/, so deleting OptiScaler/ by hand does not lose the originals.
pub const BACKUP_DIR: &str = "OptiScaler-F5 Backup";

/// `YYYY-MM-DD_HHMMSS`, optionally followed by `_2`, `_3` ... when that folder name was taken.
pub fn backup_stamp_ok(s: &str) -> bool {
    let b = s.as_bytes();
    if b.len() < 17 || !(b[4] == b'-' && b[7] == b'-' && b[10] == b'_') {
        return false;
    }
    let digits = |r: std::ops::Range<usize>| b[r].iter().all(|c| c.is_ascii_digit());
    if !(digits(0..4) && digits(5..7) && digits(8..10) && digits(11..17)) {
        return false;
    }
    b.len() == 17 || (b[17] == b'_' && b.len() <= 21 && b.len() > 18 && digits(18..b.len()))
}

/// New-style backup path for `path` ("OptiScaler-F5 Backup/<stamp>/<path>")?
fn new_backup_ok(backup: &str, path: &str) -> bool {
    let Some(rest) = backup.get(..BACKUP_DIR.len() + 1).filter(|h| h[..BACKUP_DIR.len()].eq_ignore_ascii_case(BACKUP_DIR) && h.ends_with('/')).map(|_| &backup[BACKUP_DIR.len() + 1..]) else {
        return false;
    };
    match rest.split_once('/') {
        Some((stamp, tail)) => backup_stamp_ok(stamp) && tail.eq_ignore_ascii_case(path),
        None => false,
    }
}

/// One step of a plan, and (once done) one line of the manifest. Paths are relative to the game folder, `/` style.
#[derive(Serialize, Deserialize, Clone, Debug, PartialEq, Eq)]
#[serde(tag = "kind", rename_all = "snake_case")]
pub enum Entry {
    /// Put a file from the release zip in place. `source` is its path inside the zip.
    Add { path: String, sha256: String, size: u64, source: String },
    /// Move an existing file into the backup folder (older installs renamed it to `<name>.f5bak_<CRC32>` beside it;
    /// both forms are read). `sha256` / `crc32` are the file as found.
    Backup { path: String, backup_path: String, crc32: String, sha256: String },
    /// Set one ini value in a file we added. Hashes are of the whole file before and after.
    IniSet { path: String, section: String, key: String, value: String, before_sha256: String, after_sha256: String },
}

impl Entry {
    pub fn path(&self) -> &str {
        match self {
            Entry::Add { path, .. } | Entry::Backup { path, .. } | Entry::IniSet { path, .. } => path,
        }
    }

    /// Validate the entry (plans and manifests are not trusted): only paths the mapping could have produced,
    /// never the game exe or the manifest itself, backups named exactly `<path>.f5bak_<8 hex>`.
    pub fn check(&self, proxy: &str, exe: &str) -> Result<()> {
        let p = paths::check_rel(self.path())?;
        let bad = |why: &str| Error::BadPath { path: p.clone(), reason: why.to_string() };
        if !mapping::is_install_path(&p, proxy) {
            return Err(bad("not a place OptiScaler-F5 installs files"));
        }
        if p.eq_ignore_ascii_case(exe) || p.eq_ignore_ascii_case(MANIFEST_NAME) {
            return Err(bad("the game exe and the install record are never touched"));
        }
        match self {
            Entry::IniSet { .. } if !p.eq_ignore_ascii_case("OptiScaler.ini") => Err(bad("ini edits only apply to OptiScaler.ini")),
            Entry::Backup { backup_path, .. } => {
                let b = paths::check_rel(backup_path)?;
                let prefix = format!("{}.f5bak_", p);
                let crc = b.get(prefix.len()..).unwrap_or("");
                let ok = b.len() == prefix.len() + 8
                    && b[..prefix.len()].eq_ignore_ascii_case(&prefix)
                    && crc.chars().all(|c| c.is_ascii_digit() || ('A'..='F').contains(&c));
                if ok || new_backup_ok(&b, &p) { Ok(()) } else { Err(bad("backup path is not in the OptiScaler-F5 Backup folder")) }
            }
            _ => Ok(()),
        }
    }
}

#[derive(Serialize, Deserialize, Clone, Debug)]
pub struct Manifest {
    pub version: u32,
    /// "applying" while the install runs, then "complete"; "changing" while the dll gets another name, "removing"
    /// once Remove has begun. A crash leaves one of these, and then only Remove works on the folder.
    pub status: String,
    pub app_version: String,
    pub release: String,
    pub installed_at: String,
    pub exe: String,
    pub proxy_name: String,
    pub game_dir: String,
    /// Folders we created, in creation order (parents first). Recorded before the folder is created.
    pub created_dirs: Vec<String>,
    /// Steps finished, in order.
    pub entries: Vec<Entry>,
    /// The step that was started but not finished (write-ahead: saved before the step runs).
    #[serde(default)]
    pub pending: Option<Entry>,
    /// SHA-256 of the release's own OptiScaler.ini; a copy is in the app folder for "Reset to preset".
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub default_ini: Option<String>,
    /// Further file names entries may use: OptiScaler is being given another name, or the original under an earlier
    /// name could not be put back yet (see `settings`).
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub other_proxies: Vec<String>,
}

impl Manifest {
    pub fn load(path: &Path) -> Result<Manifest> {
        let name_ok = path.file_name().and_then(|n| n.to_str()).map_or(false, |n| n.eq_ignore_ascii_case(MANIFEST_NAME));
        if !name_ok {
            return Err(Error::Plan("that is not an OptiScaler-F5 install file".into()));
        }
        let data = std::fs::read(path).map_err(|e| Error::io("read manifest", path, e))?;
        let m: Manifest = serde_json::from_slice(&data)
            .map_err(|e| Error::Data { path: path.display().to_string(), reason: e.to_string() })?;
        if m.version != 1 {
            return Err(Error::Data { path: path.display().to_string(), reason: format!("unknown version {}", m.version) });
        }
        m.check()?;
        Ok(m)
    }

    /// Nothing is trusted on load, and nothing is saved that could not be loaded again.
    fn check(&self) -> Result<()> {
        paths::check_file_name(&self.exe)?;
        mapping::check_proxy(&self.proxy_name)?;
        for o in &self.other_proxies {
            mapping::check_proxy(o)?;
        }
        for e in self.entries.iter().chain(self.pending.iter()) {
            let other = self.other_proxies.iter().find(|o| e.path().eq_ignore_ascii_case(o));
            e.check(other.unwrap_or(&self.proxy_name), &self.exe)?;
        }
        for d in &self.created_dirs {
            let d = paths::check_rel(d)?;
            if !d.to_ascii_lowercase().split('/').next().map_or(false, |f| f == "optiscaler" || f == "optiscaler-f5 backup") {
                return Err(Error::BadPath { path: d, reason: "not a folder OptiScaler-F5 creates".into() });
            }
        }
        Ok(())
    }

    /// Not finished: an install, a change or a Remove stopped half-way.
    pub fn unfinished(&self) -> bool {
        self.status != "complete" || self.pending.is_some()
    }

    /// Write the manifest for the first time. Fails if one exists (this is also the lock against a second
    /// instance of the app installing into the same folder at the same time).
    pub fn create(&self, path: &Path) -> Result<()> {
        let json = serde_json::to_vec_pretty(self).map_err(|e| Error::Apply(e.to_string()))?;
        let mut f = match std::fs::OpenOptions::new().write(true).create_new(true).open(path) {
            Ok(f) => f,
            Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => {
                return Err(Error::AlreadyInstalled { manifest_path: path.display().to_string() })
            }
            Err(e) => return Err(Error::io("create install record", path, e)),
        };
        f.write_all(&json).and_then(|_| f.sync_all()).map_err(|e| Error::io("write install record", path, e))
    }

    pub fn save(&self, path: &Path) -> Result<()> {
        self.check()?;
        let json = serde_json::to_vec_pretty(self).map_err(|e| Error::Apply(e.to_string()))?;
        write_atomic(path, &json)
    }

    /// For each file we wrote: the hash it should have now (the last Add / IniSet that touched it) and, for an
    /// ini edit that was started but not finished, the hash it has if the edit did land.
    pub fn expected_hashes(&self) -> Vec<(String, String, Option<String>)> {
        let mut order: Vec<String> = Vec::new();
        let mut map: HashMap<String, (String, Option<String>)> = HashMap::new();
        for e in &self.entries {
            match e {
                Entry::Add { path, sha256, .. } => {
                    if !map.contains_key(path) {
                        order.push(path.clone());
                    }
                    map.insert(path.clone(), (sha256.clone(), None));
                }
                Entry::IniSet { path, after_sha256, .. } => {
                    map.insert(path.clone(), (after_sha256.clone(), None));
                }
                Entry::Backup { .. } => {}
            }
        }
        // One of our files was being replaced by another of ours: either may be there.
        if let Some(Entry::Add { path, sha256, .. }) = &self.pending {
            if let Some(v) = map.get_mut(path) {
                v.1 = Some(sha256.clone());
            }
        }
        if let Some(Entry::IniSet { path, after_sha256, .. }) = &self.pending {
            if let Some(v) = map.get_mut(path) {
                v.1 = Some(after_sha256.clone());
            }
        }
        order.into_iter().map(|p| { let (h, alt) = map[&p].clone(); (p, h, alt) }).collect()
    }

    pub fn game_dir_of(manifest_path: &Path) -> Result<PathBuf> {
        manifest_path
            .parent()
            .map(|p| p.to_path_buf())
            .ok_or_else(|| Error::Plan("manifest has no folder".into()))
    }
}

static TMP_COUNTER: AtomicU64 = AtomicU64::new(0);

/// Write via a uniquely named temp file in the same folder (flushed to disk), then rename over the target.
pub fn write_atomic(path: &Path, data: &[u8]) -> Result<()> {
    let n = TMP_COUNTER.fetch_add(1, Ordering::Relaxed);
    let tmp = path.with_extension(format!("tmp-f5setup-{}-{}", std::process::id(), n));
    let res = (|| -> std::io::Result<()> {
        let mut f = std::fs::File::create(&tmp)?;
        f.write_all(data)?;
        f.sync_all()?;
        drop(f);
        paths::retry(|| std::fs::rename(&tmp, path))
    })();
    if let Err(e) = res {
        let _ = std::fs::remove_file(&tmp);
        return Err(Error::io("write", path, e));
    }
    Ok(())
}
