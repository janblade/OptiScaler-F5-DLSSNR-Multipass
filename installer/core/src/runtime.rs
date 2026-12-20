//! The Neural Rendering file, `nvngx_dlssnr.dll`. The release does not hold it; the player picks a version for their
//! card from `rules/runtimes.json` (built in: address, sizes, SHA-256) and the setup downloads it from our
//! dlssnr-runtimes page. It goes in with an install (`add_to_stage`) or into a game that is set up (`change`).
use crate::apply::{ensure_parents, part_path, write_backup_readme};
use crate::error::{Error, Result};
use crate::fetch::{self, Channel, Offer};
use crate::hashing::{hash_file, hex};
use crate::log::{AppDirs, Logger};
use crate::manifest::{Entry, Manifest, BACKUP_DIR};
use crate::package::{StagedFile, StagedPackage};
use crate::plan::free_stamp;
use crate::settings::{add_index, backup_index, faults, may_have, restore_record, step};
use crate::{mapping, paths};
use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};
use std::fs;
use std::io::{Read, Write};
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};
use std::sync::OnceLock;

pub const FILE: &str = "nvngx_dlssnr.dll";

#[derive(Deserialize, Serialize, Clone, Debug)]
pub struct Runtime {
    pub id: String,
    pub name: String,
    pub about: String,
    /// "original" (signed by NVIDIA), "modified", or "test" (modified, not tried on the card it is for).
    pub kind: String,
    /// "RTX 50", ...
    pub gpus: Vec<String>,
    pub dll_sha256: String,
    pub dll_size: u64,
    pub zip: String,
    pub zip_size: u64,
    pub zip_sha256: String,
    pub url: String,
}

#[derive(Deserialize)]
struct List {
    files: Vec<Runtime>,
}

pub fn list() -> &'static [Runtime] {
    static L: OnceLock<List> = OnceLock::new();
    &L.get_or_init(|| serde_json::from_str(include_str!("../../rules/runtimes.json")).expect("rules/runtimes.json")).files
}

pub fn by_id(id: &str) -> Result<&'static Runtime> {
    list().iter().find(|r| r.id == id).ok_or_else(|| Error::Plan(format!("unknown Neural Rendering file \"{}\"", id)))
}

/// Which list entry this hash is.
fn named(sha: &str) -> Option<&'static Runtime> {
    list().iter().find(|r| r.dll_sha256.eq_ignore_ascii_case(sha))
}

// ---------- the player's card ----------

/// 20, 30, 40 or 50 for a GeForce / RTX card name, else None.
pub fn series_of(name: &str) -> Option<u32> {
    let rest = name.to_ascii_uppercase();
    let digits: String = rest.split("GEFORCE RTX ").nth(1)?.chars().take_while(|c| c.is_ascii_digit()).collect();
    let n: u32 = digits.parse().ok()?;
    let s = n / 100;
    (digits.len() == 4 && [20, 30, 40, 50].contains(&s)).then_some(s)
}

/// The newest GeForce RTX generation in this PC.
pub fn gpu_series() -> Option<u32> {
    // The driver list also has cards that were taken out, so it is only asked when no RTX card drives a screen
    // (many laptops).
    adapters().iter().filter_map(|n| series_of(n)).max().or_else(installed_series)
}

/// Names of the display adapters that are there now.
fn adapters() -> Vec<String> {
    #[repr(C)]
    struct DisplayDevice {
        cb: u32,
        name: [u16; 32],
        text: [u16; 128],
        flags: u32,
        id: [u16; 128],
        key: [u16; 128],
    }
    #[link(name = "user32")]
    extern "system" {
        fn EnumDisplayDevicesW(device: *const u16, index: u32, out: *mut DisplayDevice, flags: u32) -> i32;
    }
    let mut names = Vec::new();
    for i in 0..64 {
        let mut d = DisplayDevice { cb: std::mem::size_of::<DisplayDevice>() as u32, name: [0; 32], text: [0; 128], flags: 0, id: [0; 128], key: [0; 128] };
        // SAFETY: `d` is the struct the call fills, with its size set.
        if unsafe { EnumDisplayDevicesW(std::ptr::null(), i, &mut d, 0) } == 0 {
            break;
        }
        names.push(String::from_utf16_lossy(&d.text).trim_end_matches('\0').to_string());
    }
    names
}

fn installed_series() -> Option<u32> {
    let windows = std::env::var_os("SystemRoot")?;
    let mut cmd = Command::new(PathBuf::from(windows).join("System32").join("reg.exe"));
    cmd.args(["query", r"HKLM\SYSTEM\CurrentControlSet\Control\Class\{4d36e968-e325-11ce-bfc1-08002be10318}", "/s", "/v", "DriverDesc"]);
    cmd.stdin(Stdio::null());
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        cmd.creation_flags(0x0800_0000);
    }
    let out = cmd.output().ok()?;
    String::from_utf8_lossy(&out.stdout).lines().filter_map(series_of).max()
}

/// The version to suggest: NVIDIA's own where it runs, else the one made for all older RTX cards.
pub fn recommended(series: Option<u32>) -> Option<&'static Runtime> {
    let card = format!("RTX {}", series?);
    list().iter().find(|r| r.kind != "test" && r.gpus.contains(&card))
}

// ---------- download ----------

fn zip_path(app: &AppDirs, r: &Runtime) -> PathBuf {
    app.downloads().join(Channel::Runtime.dir()).join(&r.zip)
}

/// Downloaded before? Only the size is looked at; the dll's hash is checked when it is unpacked.
pub fn have(app: &AppDirs, r: &Runtime) -> bool {
    fs::metadata(zip_path(app, r)).map_or(false, |m| m.is_file() && m.len() == r.zip_size)
}

pub fn download(app: &AppDirs, r: &Runtime, progress: &mut dyn FnMut(u64) -> bool) -> Result<()> {
    let offer = Offer {
        channel: Channel::Runtime,
        name: r.zip.clone(),
        date: String::new(),
        size: r.zip_size,
        sha256: r.zip_sha256.to_ascii_lowercase(),
        url: r.url.clone(),
        file: None,
    };
    fetch::download(app, &offer, progress).map(|_| ())
}

/// Unpack the dll to `to` (replaced if there) and check it.
fn unpack(app: &AppDirs, r: &Runtime, to: &Path) -> Result<()> {
    let zp = zip_path(app, r);
    let f = fs::File::open(&zp).map_err(|_| Error::Plan(format!("{} is not downloaded yet.", r.name)))?;
    let _ = fs::remove_file(to); // a leftover; create_new below never writes through a link
    let mut damaged = false;
    // A failing disk or a locked file is not a damaged download.
    let io_bad = |e: &std::io::Error| e.raw_os_error().is_none();
    let zip_bad = |e: &zip::result::ZipError| !matches!(e, zip::result::ZipError::Io(i) if i.raw_os_error().is_some());
    let res = (|| -> Result<()> {
        let mut zip = zip::ZipArchive::new(f).map_err(|e| { damaged = zip_bad(&e); Error::Zip(e.to_string()) })?;
        let mut src = zip.by_name(FILE).map_err(|e| { damaged = zip_bad(&e); Error::Zip(e.to_string()) })?;
        let mut out = fs::OpenOptions::new().write(true).create_new(true).open(to).map_err(|e| Error::io("write", to, e))?;
        let (mut sha, mut size, mut buf) = (Sha256::new(), 0u64, vec![0u8; 1 << 20]);
        loop {
            let n = src.read(&mut buf).map_err(|e| { damaged = io_bad(&e); Error::Zip(e.to_string()) })?;
            size += n as u64;
            if n == 0 || size > r.dll_size {
                break;
            }
            sha.update(&buf[..n]);
            out.write_all(&buf[..n]).map_err(|e| Error::io("write", to, e))?;
        }
        if size != r.dll_size || !hex(&sha.finalize()).eq_ignore_ascii_case(&r.dll_sha256) {
            damaged = true;
            return Err(Error::Zip("not the listed file".into()));
        }
        out.sync_all().map_err(|e| Error::io("flush", to, e))
    })();
    if res.is_err() {
        let _ = fs::remove_file(to);
    }
    if damaged {
        let _ = fs::remove_file(&zp);
        return Err(Error::Plan(format!("The downloaded file for {} is damaged and was deleted. Download it again.", r.name)));
    }
    res
}

/// Put the file among the unpacked release files, so the install treats it like any other: listed, recorded, undone.
pub fn add_to_stage(app: &AppDirs, r: &Runtime, staged: &mut StagedPackage) -> Result<()> {
    let to = staged.path_of(mapping::RUNTIME_SOURCE);
    if let Some(d) = to.parent() {
        fs::create_dir_all(d).map_err(|e| Error::io("create staging folder", d, e))?;
    }
    unpack(app, r, &to)?;
    staged.files.push(StagedFile { zip_path: mapping::RUNTIME_SOURCE.into(), sha256: r.dll_sha256.to_ascii_lowercase(), size: r.dll_size });
    Ok(())
}

// ---------- a game that is set up ----------

/// Can OptiScaler find the file for this game already?
pub fn found_for(exe: &Path) -> bool {
    exe.parent().map_or(false, |d| may_have(d, FILE) == Some(true))
}

#[derive(Serialize, Clone, Debug, PartialEq, Eq)]
pub struct Current {
    /// Beside the game's exe.
    pub present: bool,
    /// The list's id for it, if it is one of them.
    pub id: Option<String>,
    /// The setup put it there (it is not backed up when another one replaces it).
    pub ours: bool,
    /// Not beside the exe, but somewhere OptiScaler searches.
    pub elsewhere: bool,
}

pub fn current(manifest_path: &Path) -> Result<Current> {
    let dir = Manifest::game_dir_of(manifest_path)?;
    let p = dir.join(FILE);
    let present = p.is_file();
    let sha = if present { hash_file(&p)?.0 } else { String::new() };
    let m = Manifest::load(manifest_path)?;
    let ours = present && recorded(&m).as_deref() == Some(sha.as_str());
    let id = named(&sha).map(|r| r.id.clone());
    Ok(Current { present, id, ours, elsewhere: !present && may_have(&dir, FILE) == Some(true) })
}

/// The hash of the file we put there, if we did.
fn recorded(m: &Manifest) -> Option<String> {
    add_index(m, FILE).and_then(|i| match &m.entries[i] {
        Entry::Add { sha256, .. } => Some(sha256.clone()),
        _ => None,
    })
}

/// Put `r` into an installed game, in place of the one there. A file that is not ours goes to the backup folder and
/// returns at Remove. As with a rename, the record names every step first and says "changing" until all is done.
pub fn change(manifest_path: &Path, app: &AppDirs, r: &Runtime, log: &Logger) -> Result<()> {
    let mut m = Manifest::load(manifest_path)?;
    let dir = Manifest::game_dir_of(manifest_path)?;
    if m.unfinished() {
        return Err(Error::Plan("An earlier setup, change or removal of this game did not finish. Remove it first, then set the game up again.".into()));
    }
    let exe = dir.join(&m.exe);
    if paths::exe_is_running(&exe) {
        return Err(Error::GameRunning { exe: m.exe.clone() });
    }
    let target = dir.join(FILE);
    let part = part_path(&target);
    let sha = r.dll_sha256.to_ascii_lowercase();
    let now = match fs::symlink_metadata(&target) {
        Ok(md) if md.is_file() && !paths::is_reparse(&md) => Some(hash_file(&target)?),
        Ok(_) => return Err(Error::Plan(format!("{} in the game folder is a folder or link, not a file; it was left alone.", FILE))),
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => None,
        Err(e) => return Err(Error::io("look at", &target, e)),
    };
    if now.as_ref().map_or(false, |n| n.0 == sha) {
        return Ok(());
    }
    let ours = now.is_some() && now.as_ref().map(|n| &n.0) == recorded(&m).as_ref();
    // The player moved the game's own file back from the backup folder by hand: its old backup entry is void, and it
    // is backed up again below.
    let put_back = !ours
        && backup_index(&m, FILE).map_or(false, |i| matches!(&m.entries[i], Entry::Backup { sha256, backup_path, .. }
            if now.as_ref().map_or(false, |n| n.0 == *sha256) && fs::symlink_metadata(paths::join(&dir, backup_path)).is_err()));
    if now.is_some() && !ours && !put_back && backup_index(&m, FILE).is_some() {
        return Err(Error::Plan(format!("{} was changed after the setup put it there, and the game's own one is in the backup folder. Move yours out of the game folder first, then try again.", FILE)));
    }
    log.line("RUNTIME", FILE, &format!("-> {}", r.id));
    let before = m.clone();
    m.status = "changing".into();
    if !ours {
        m.entries.retain(|e| !matches!(e, Entry::Add { path, .. } if path.eq_ignore_ascii_case(FILE))); // gone or replaced by the player
    }
    if put_back {
        m.entries.retain(|e| !matches!(e, Entry::Backup { path, .. } if path.eq_ignore_ascii_case(FILE)));
    }
    let mut backup: Option<PathBuf> = None;
    let mut old_gone = false;
    let entry = Entry::Add { path: FILE.into(), sha256: sha, size: r.dll_size, source: mapping::RUNTIME_SOURCE.into() };
    let res = (|| -> Result<()> {
        if let (Some((s, crc32, _)), false) = (&now, ours) {
            let rel = format!("{}/{}/{}", BACKUP_DIR, free_stamp(&dir)?, FILE);
            ensure_parents(&dir, &mut m, &rel, &mut |m| m.save(manifest_path))?;
            let b = Entry::Backup { path: FILE.into(), backup_path: rel.clone(), crc32: crc32.clone(), sha256: s.clone() };
            step(&mut m, manifest_path, b, || {
                write_backup_readme(&dir, &rel)?;
                let to = paths::join(&dir, &rel);
                paths::rename_no_replace(&target, &to).map_err(|e| Error::io("move to backup folder", &target, e))?;
                backup = Some(to);
                Ok(())
            })?;
        }
        m.pending = Some(entry.clone());
        m.save(manifest_path)?;
        faults::point()?;
        unpack(app, r, &part)?; // everything slow or likely to fail is before the old file goes
        faults::point()?;
        if ours {
            paths::retry(|| fs::remove_file(&target)).map_err(|e| Error::io("replace", &target, e))?;
            old_gone = true;
            faults::point()?;
        }
        paths::rename_no_replace(&part, &target).map_err(|e| Error::io("put in place", &target, e))
    })();
    if let Err(e) = res {
        log.line("RUNTIME_FAILED", FILE, &e.to_string());
        let _ = fs::remove_file(&part);
        let back = backup.as_ref().map_or(true, |b| paths::rename_no_replace(b, &target).is_ok());
        if !back {
            let _ = m.save(manifest_path);
            return Err(Error::Apply(format!("{} The file that was there is in the {} folder. Use Remove for this game to put the folder right.", e, BACKUP_DIR)));
        }
        restore_record(&mut m, before);
        if old_gone {
            m.entries.retain(|e| !matches!(e, Entry::Add { path, .. } if path.eq_ignore_ascii_case(FILE)));
        }
        m.save(manifest_path)?;
        return Err(if old_gone { Error::Apply(format!("{} The old {} is already gone. Try again to put the new one in.", e, FILE)) } else { e });
    }
    faults::point()?;
    m.entries.retain(|e| !matches!(e, Entry::Add { path, .. } if path.eq_ignore_ascii_case(FILE)));
    m.entries.push(entry);
    m.pending = None;
    m.status = "complete".into();
    m.save(manifest_path)?;
    log.line("RUNTIME_DONE", FILE, &r.id);
    Ok(())
}
