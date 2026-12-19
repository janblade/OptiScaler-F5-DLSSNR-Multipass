//! Path safety (every path from a zip, a manifest or the UI goes through here before it touches the disk).
use crate::error::{Error, Result};
use std::fs;
use std::path::{Path, PathBuf};

const RESERVED: [&str; 30] = [
    "con", "prn", "aux", "nul", "conin$", "conout$", "com1", "com2", "com3", "com4", "com5", "com6", "com7", "com8",
    "com9", "com\u{b9}", "com\u{b2}", "com\u{b3}", "lpt1", "lpt2", "lpt3", "lpt4", "lpt5", "lpt6", "lpt7", "lpt8",
    "lpt9", "lpt\u{b9}", "lpt\u{b2}", "lpt\u{b3}",
];

fn bad(path: &str, reason: &str) -> Error {
    Error::BadPath { path: path.to_string(), reason: reason.to_string() }
}

/// Check a relative path (either slash style) and return it with `/` separators.
/// Rejects: empty, absolute, drive letters / colons, UNC, `..`, `.`, empty parts, control characters,
/// Windows-invalid characters, trailing dot or space, device names.
pub fn check_rel(path: &str) -> Result<String> {
    if path.is_empty() {
        return Err(bad(path, "empty path"));
    }
    if path.starts_with('/') || path.starts_with('\\') {
        return Err(bad(path, "absolute or network path"));
    }
    let mut parts = Vec::new();
    for part in path.split(|c| c == '/' || c == '\\') {
        if part.is_empty() {
            return Err(bad(path, "empty path part"));
        }
        if part == ".." || part == "." {
            return Err(bad(path, "contains . or .."));
        }
        if part.contains(':') {
            return Err(bad(path, "drive letter or stream name"));
        }
        if part.chars().any(|c| (c as u32) < 32 || "<>\"|?*".contains(c)) {
            return Err(bad(path, "characters Windows does not allow"));
        }
        if part.ends_with('.') || part.ends_with(' ') {
            return Err(bad(path, "name ends with a dot or space"));
        }
        let stem = part.split('.').next().unwrap_or("").trim_end_matches(' ').to_lowercase();
        if RESERVED.contains(&stem.as_str()) {
            return Err(bad(path, "reserved device name"));
        }
        parts.push(part);
    }
    Ok(parts.join("/"))
}

/// A bare file name (no folders), for things like the proxy name.
pub fn check_file_name(name: &str) -> Result<String> {
    let n = check_rel(name)?;
    if n.contains('/') {
        return Err(bad(name, "must be a plain file name"));
    }
    Ok(n)
}

pub fn join(root: &Path, rel: &str) -> PathBuf {
    let mut p = root.to_path_buf();
    for part in rel.split('/') {
        p.push(part);
    }
    p
}

pub fn is_reparse(meta: &fs::Metadata) -> bool {
    #[cfg(windows)]
    {
        use std::os::windows::fs::MetadataExt;
        meta.file_attributes() & 0x400 != 0
    }
    #[cfg(not(windows))]
    {
        meta.file_type().is_symlink()
    }
}

/// True if `p` itself is a junction or symlink (never follows it).
pub fn path_is_reparse(p: &Path) -> bool {
    fs::symlink_metadata(p).map(|m| is_reparse(&m)).unwrap_or(false)
}

/// First existing folder on the way to `rel` (below `root`) that is a junction or symlink, if any.
/// The last component is not checked here (a file or folder at the target itself is judged by the caller).
pub fn reparse_ancestor(root: &Path, rel: &str) -> Option<String> {
    let parts: Vec<&str> = rel.split('/').collect();
    let mut cur = root.to_path_buf();
    let mut acc = String::new();
    for part in &parts[..parts.len().saturating_sub(1)] {
        cur.push(part);
        if !acc.is_empty() {
            acc.push('/');
        }
        acc.push_str(part);
        match fs::symlink_metadata(&cur) {
            Ok(m) if is_reparse(&m) => return Some(acc),
            Ok(_) => {}
            Err(_) => return None, // does not exist yet, nothing below it can be a link
        }
    }
    None
}

/// Windows can refuse a rename or delete for a moment while a virus scanner or the search indexer has the file
/// open. Retry a few times before reporting the error.
pub fn retry<T>(mut f: impl FnMut() -> std::io::Result<T>) -> std::io::Result<T> {
    let mut tries = 0;
    loop {
        match f() {
            Err(e) if tries < 8 && (e.kind() == std::io::ErrorKind::PermissionDenied || matches!(e.raw_os_error(), Some(32) | Some(33))) => {
                tries += 1;
                std::thread::sleep(std::time::Duration::from_millis(50 * tries));
            }
            r => return r,
        }
    }
}

/// Rename without replacing an existing target (Windows `rename` would replace it silently).
/// A hard link is atomic and fails if the target exists; where links are not available, check and rename.
pub fn rename_no_replace(from: &Path, to: &Path) -> std::io::Result<()> {
    match retry(|| fs::hard_link(from, to)) {
        Ok(()) => {
            if let Err(e) = retry(|| fs::remove_file(from)) {
                let _ = fs::remove_file(to);
                return Err(e);
            }
            Ok(())
        }
        Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => Err(e),
        Err(_) => {
            if fs::symlink_metadata(to).is_ok() {
                return Err(std::io::Error::from(std::io::ErrorKind::AlreadyExists));
            }
            retry(|| fs::rename(from, to))
        }
    }
}

/// True if the exe cannot be opened for writing because a process is running it (Windows sharing violation).
pub fn exe_is_running(exe: &Path) -> bool {
    match fs::OpenOptions::new().write(true).open(exe) {
        Ok(_) => false,
        Err(e) => e.raw_os_error() == Some(32),
    }
}
