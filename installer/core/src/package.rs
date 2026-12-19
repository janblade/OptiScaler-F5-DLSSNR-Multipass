//! Open a release zip, refuse unsafe entries before extracting anything, stage the files we need.
use crate::error::{Error, Result};
use crate::hashing::hex;
use crate::paths;
use sha2::{Digest, Sha256};
use std::collections::HashSet;
use std::fs;
use std::io::{Read, Write};
use std::path::{Path, PathBuf};

/// Upper bound for one zip's unpacked size; a real release is about 0.4 GB.
const MAX_TOTAL: u64 = 6 << 30;

#[derive(Debug, Clone)]
pub struct PackageEntry {
    /// Normalised name (`/` separators, no trailing slash).
    pub name: String,
    pub size: u64,
    pub is_dir: bool,
    index: usize,
}

#[derive(Debug)]
pub struct Package {
    /// The zip file; for a release folder this is the folder itself.
    pub zip_path: PathBuf,
    /// Set when the release is an extracted folder instead of a zip (the setup ships inside the zip).
    pub folder: Option<PathBuf>,
    pub entries: Vec<PackageEntry>,
}

/// Deepest folder nesting accepted in a release folder (a real release is 4 deep).
const MAX_DEPTH: usize = 24;

#[derive(Debug, Clone)]
pub struct StagedFile {
    pub zip_path: String,
    pub sha256: String,
    pub size: u64,
}

#[derive(Debug)]
pub struct StagedPackage {
    pub root: PathBuf,
    pub files: Vec<StagedFile>,
    /// Zip files that were not extracted because the caller did not want them.
    pub skipped: Vec<String>,
}

impl StagedPackage {
    pub fn path_of(&self, zip_path: &str) -> PathBuf {
        paths::join(&self.root, zip_path)
    }
    pub fn find(&self, zip_path: &str) -> Option<&StagedFile> {
        self.files.iter().find(|f| f.zip_path == zip_path)
    }
}

fn unsafe_entry(name: &str, reason: &str) -> Error {
    Error::UnsafeEntry { name: name.to_string(), reason: reason.to_string() }
}

/// Names at the top of an extracted release.
fn belongs_to_release(name: &str) -> bool {
    let l = name.to_ascii_lowercase();
    ["optiscaler", "licenses", "docs", "redist", "optiscaler.dll", "optiscaler.ini", "nvngx.dll_dlssnr.dll", "license", "sha256sums.txt"].contains(&l.as_str())
        || [".md", ".bat", ".sh", ".ps1"].iter().any(|e| l.ends_with(e))
        || l.starts_with("!! extract")
        || crate::mapping::is_setup_exe(name)
}

impl Package {
    /// Read the zip's directory and check every entry. Any unsafe entry rejects the whole zip.
    pub fn open(zip_path: &Path) -> Result<Package> {
        let f = fs::File::open(zip_path).map_err(|e| Error::io("open release zip", zip_path, e))?;
        let mut zip = zip::ZipArchive::new(f).map_err(|e| Error::Zip(e.to_string()))?;
        let mut entries = Vec::new();
        let mut seen = HashSet::new();
        let mut total = 0u64;
        for i in 0..zip.len() {
            let file = zip.by_index_raw(i).map_err(|e| Error::Zip(e.to_string()))?;
            let raw = file.name().to_string();
            let is_dir = file.is_dir() || raw.ends_with('/') || raw.ends_with('\\');
            if file.is_symlink() {
                return Err(unsafe_entry(&raw, "link"));
            }
            if let Some(mode) = file.unix_mode() {
                // 0o120000 = symlink, 0o140000 socket, 0o010000 fifo, 0o060000 / 0o020000 devices
                let t = mode & 0o170000;
                if t != 0 && t != 0o100000 && t != 0o040000 {
                    return Err(unsafe_entry(&raw, "not a plain file or folder"));
                }
            }
            if file.encrypted() {
                return Err(unsafe_entry(&raw, "encrypted"));
            }
            let trimmed = raw.trim_end_matches(|c| c == '/' || c == '\\');
            let name = paths::check_rel(trimmed).map_err(|e| match e {
                Error::BadPath { reason, .. } => unsafe_entry(&raw, &reason),
                o => o,
            })?;
            if !seen.insert(name.to_ascii_lowercase()) {
                return Err(unsafe_entry(&raw, "same name twice"));
            }
            total = total.saturating_add(file.size());
            if total > MAX_TOTAL {
                return Err(unsafe_entry(&raw, "unpacked size is unreasonably large"));
            }
            entries.push(PackageEntry { name, size: file.size(), is_dir, index: i });
        }
        // A file and a folder with the same path would make extraction ambiguous.
        for e in entries.iter().filter(|e| !e.is_dir) {
            let prefix = format!("{}/", e.name.to_ascii_lowercase());
            if seen.iter().any(|n| n.starts_with(&prefix)) {
                return Err(unsafe_entry(&e.name, "is both a file and a folder"));
            }
        }
        Ok(Package { zip_path: zip_path.to_path_buf(), folder: None, entries })
    }

    /// Read an extracted release folder with the same checks as a zip: every name goes through `check_rel`, and a
    /// junction, symlink or other reparse point among the files to install is refused (never followed, never walked
    /// into). Only what a release holds is looked at; anything else beside the setup is somebody else's.
    pub fn open_folder(dir: &Path) -> Result<Package> {
        let mut entries = Vec::new();
        let mut total = 0u64;
        let mut stack: Vec<(PathBuf, String, usize)> = vec![(dir.to_path_buf(), String::new(), 0)];
        while let Some((cur, prefix, depth)) = stack.pop() {
            if depth > MAX_DEPTH {
                return Err(unsafe_entry(&prefix, "folders nested unreasonably deep"));
            }
            let rd = fs::read_dir(&cur).map_err(|e| Error::io("read release folder", &cur, e))?;
            for item in rd {
                let item = item.map_err(|e| Error::io("read release folder", &cur, e))?;
                let os_name = item.file_name();
                if prefix.is_empty() && !belongs_to_release(&os_name.to_string_lossy()) {
                    continue;
                }
                let installable = {
                    let first = prefix.split('/').next().unwrap_or_default().to_ascii_lowercase();
                    first != "docs" && first != "redist"
                };
                let raw = match os_name.to_str() {
                    Some(n) => format!("{}{}", prefix, n),
                    None => return Err(unsafe_entry(&os_name.to_string_lossy(), "name is not valid text")),
                };
                let name = paths::check_rel(&raw).map_err(|e| match e {
                    Error::BadPath { reason, .. } => unsafe_entry(&raw, &reason),
                    o => o,
                })?;
                let meta = fs::symlink_metadata(item.path()).map_err(|e| Error::io("read release folder", &item.path(), e))?;
                if paths::is_reparse(&meta) {
                    if !installable {
                        continue;
                    }
                    return Err(unsafe_entry(&raw, "junction or link"));
                }
                if meta.is_dir() {
                    entries.push(PackageEntry { name: name.clone(), size: 0, is_dir: true, index: 0 });
                    stack.push((item.path(), format!("{}/", name), depth + 1));
                } else if meta.is_file() {
                    if installable {
                        total = total.saturating_add(meta.len());
                    }
                    if total > MAX_TOTAL {
                        return Err(unsafe_entry(&raw, "unpacked size is unreasonably large"));
                    }
                    entries.push(PackageEntry { name, size: meta.len(), is_dir: false, index: 0 });
                } else {
                    return Err(unsafe_entry(&raw, "not a plain file or folder"));
                }
            }
        }
        entries.sort_by(|a, b| a.name.cmp(&b.name));
        Ok(Package { zip_path: dir.to_path_buf(), folder: Some(dir.to_path_buf()), entries })
    }

    /// Extract the files for which `want(name)` is true into `staging_dir` (must not exist yet), hashing as it goes.
    pub fn stage(&self, staging_dir: &Path, want: impl Fn(&str) -> bool) -> Result<StagedPackage> {
        if staging_dir.exists() {
            return Err(Error::Plan(format!("staging folder {} already exists", staging_dir.display())));
        }
        let r = self.stage_inner(staging_dir, want);
        if r.is_err() {
            let _ = fs::remove_dir_all(staging_dir); // never leave a half-unpacked release behind
        }
        r
    }

    fn stage_inner(&self, staging_dir: &Path, want: impl Fn(&str) -> bool) -> Result<StagedPackage> {
        fs::create_dir_all(staging_dir).map_err(|e| Error::io("create staging folder", staging_dir, e))?;
        let mut zip = match self.folder {
            Some(_) => None,
            None => {
                let f = fs::File::open(&self.zip_path).map_err(|e| Error::io("open release zip", &self.zip_path, e))?;
                Some(zip::ZipArchive::new(f).map_err(|e| Error::Zip(e.to_string()))?)
            }
        };
        let mut files = Vec::new();
        let skipped: Vec<String> = self.entries.iter().filter(|e| !e.is_dir && !want(&e.name)).map(|e| e.name.clone()).collect();
        let mut buf = vec![0u8; 1 << 20];
        for e in self.entries.iter().filter(|e| !e.is_dir && want(&e.name)) {
            let mut src: Box<dyn Read + '_> = match (&self.folder, zip.as_mut()) {
                (Some(root), _) => {
                    let from = paths::join(root, &e.name);
                    // A link swapped in after the folder was read is still refused.
                    if paths::path_is_reparse(&from) || paths::reparse_ancestor(root, &e.name).is_some() {
                        return Err(unsafe_entry(&e.name, "junction or link"));
                    }
                    Box::new(fs::File::open(&from).map_err(|er| Error::io("read release file", &from, er))?)
                }
                (None, Some(z)) => Box::new(z.by_index(e.index).map_err(|e| Error::Zip(e.to_string()))?),
                (None, None) => return Err(Error::Zip("no release source".into())),
            };
            let dest = paths::join(staging_dir, &e.name);
            if let Some(p) = dest.parent() {
                fs::create_dir_all(p).map_err(|e| Error::io("create staging folder", p, e))?;
            }
            let mut out = fs::File::create(&dest).map_err(|e| Error::io("write staged file", &dest, e))?;
            let mut sha = Sha256::new();
            let mut size = 0u64;
            loop {
                let n = src.read(&mut buf).map_err(|er| Error::Zip(format!("{}: {}", e.name, er)))?;
                if n == 0 {
                    break;
                }
                size += n as u64;
                if size > e.size {
                    return Err(unsafe_entry(&e.name, "unpacks larger than its header says"));
                }
                sha.update(&buf[..n]);
                out.write_all(&buf[..n]).map_err(|er| Error::io("write staged file", &dest, er))?;
            }
            if size != e.size {
                return Err(Error::Zip(format!("{} is shorter than its header says", e.name)));
            }
            files.push(StagedFile { zip_path: e.name.clone(), sha256: hex(&sha.finalize()), size });
        }
        Ok(StagedPackage { root: staging_dir.to_path_buf(), files, skipped })
    }
}
