//! A hash of a whole folder tree that never follows junctions or symlinks (a link counts as a marker).
//! Used by the tests and the end-to-end tool to prove Remove puts a folder back exactly.
use crate::error::{Error, Result};
use crate::{hashing, paths};
use std::collections::BTreeMap;
use std::fs;
use std::path::Path;

pub fn snapshot(root: &Path) -> Result<BTreeMap<String, String>> {
    let mut map = BTreeMap::new();
    walk(root, "", &mut map)?;
    Ok(map)
}

fn walk(dir: &Path, prefix: &str, map: &mut BTreeMap<String, String>) -> Result<()> {
    for e in fs::read_dir(dir).map_err(|e| Error::io("read folder", dir, e))? {
        let e = e.map_err(|er| Error::io("read folder", dir, er))?;
        let name = e.file_name().to_string_lossy().to_string();
        let rel = if prefix.is_empty() { name } else { format!("{}/{}", prefix, name) };
        let meta = fs::symlink_metadata(e.path()).map_err(|er| Error::io("stat", &e.path(), er))?;
        if paths::is_reparse(&meta) {
            map.insert(rel, "<link>".into());
        } else if meta.is_dir() {
            map.insert(rel.clone(), "<dir>".into());
            walk(&e.path(), &rel, map)?;
        } else {
            map.insert(rel, hashing::sha256_file(&e.path())?);
        }
    }
    Ok(())
}
