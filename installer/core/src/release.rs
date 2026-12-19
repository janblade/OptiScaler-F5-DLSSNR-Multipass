//! The setup ships inside the release zip and installs the release it came in. At start it looks at the folder the
//! exe is in: a release there (OptiScaler.dll and OptiScaler.ini) is the source; otherwise the player is told what
//! to do (the common mistake is running the exe from inside the zip in Explorer, which copies only the exe to a
//! temp folder).
use crate::plan::strip_verbatim;
use serde::Serialize;
use std::path::{Path, PathBuf};

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize)]
#[serde(rename_all = "snake_case")]
pub enum Kind {
    /// The folder holds a release: install from it.
    Release,
    /// Run from a temp folder without release files: the zip was not extracted.
    ExtractFirst,
    /// Not a release folder and not temp.
    NoRelease,
}

/// Pure decision (tested): `temp_dir` is the Windows temp folder if known.
pub fn classify(exe_dir: &Path, temp_dir: Option<&Path>, has_release_files: bool) -> Kind {
    if has_release_files {
        return Kind::Release;
    }
    match temp_dir {
        Some(t) if in_zip_copy(exe_dir, t) => Kind::ExtractFirst,
        _ => Kind::NoRelease,
    }
}

fn norm(p: &Path) -> String {
    strip_verbatim(p.to_path_buf()).to_string_lossy().replace('/', "\\").trim_end_matches('\\').to_lowercase()
}

/// True if, below the temp folder, a path component looks like the copy Explorer makes when a program is started
/// from inside a zip: `Temp<digits>_<zip name>.zip`. 7-Zip / WinRAR temp names are left out on purpose (not sure
/// enough of them); those players get the generic screen.
fn in_zip_copy(dir: &Path, temp: &Path) -> bool {
    let (d, t) = (norm(dir), norm(temp));
    if t.is_empty() {
        return false;
    }
    let Some(rest) = d.strip_prefix(&format!("{}\\", t)) else { return false };
    rest.split('\\').any(|c| {
        c.strip_prefix("temp").and_then(|r| r.split_once('_')).map_or(false, |(digits, tail)| {
            !digits.is_empty() && digits.bytes().all(|b| b.is_ascii_digit()) && tail.len() > 4 && tail.ends_with(".zip")
        })
    })
}

#[derive(Debug, Clone, Serialize)]
pub struct Detected {
    pub kind: Kind,
    /// The folder the setup exe is in.
    pub dir: String,
    /// "v0.1.42" from OptiScaler.dll's version resource, else the folder name.
    pub version: String,
}

/// Look at the folder of the running exe.
pub fn detect() -> Detected {
    let exe_dir = std::env::current_exe()
        .ok()
        .and_then(|e| std::fs::canonicalize(e).ok())
        .and_then(|e| e.parent().map(|p| strip_verbatim(p.to_path_buf())))
        .unwrap_or_default();
    detect_in(&exe_dir, std::env::temp_dir().canonicalize().ok().as_deref())
}

pub fn detect_in(exe_dir: &Path, temp_dir: Option<&Path>) -> Detected {
    let has = ["OptiScaler.dll", "OptiScaler.ini"].iter().all(|n| exe_dir.join(n).is_file());
    let kind = classify(exe_dir, temp_dir, has);
    let version = if kind == Kind::Release { version_of(&exe_dir.join("OptiScaler.dll")).unwrap_or_else(|| folder_name(exe_dir)) } else { String::new() };
    Detected { kind, dir: exe_dir.display().to_string(), version }
}

fn folder_name(dir: &Path) -> String {
    dir.file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_default()
}

/// The release was unzipped into the game's own folder: the setup cannot tell its files from the game's there.
pub fn refuse_game_folder(release_dir: &Path, exe: &Path) -> crate::Result<()> {
    let canon = |p: &Path| std::fs::canonicalize(p).ok().map(|p| norm(&p));
    let game = exe.parent().and_then(canon);
    if game.is_some() && game == canon(release_dir) {
        return Err(crate::Error::Plan(
            "The release was extracted into the game's folder. Extract it to a folder of its own (not the game's) and start the setup from there.".into(),
        ));
    }
    Ok(())
}

pub fn release_dir(d: &Detected) -> PathBuf {
    PathBuf::from(&d.dir)
}

/// "v0.1.42" from the file version (0.1.42.1) of a dll; None if it has none.
#[cfg(windows)]
pub fn version_of(dll: &Path) -> Option<String> {
    use std::os::windows::ffi::OsStrExt;
    use std::ffi::c_void;
    #[link(name = "version")]
    extern "system" {
        fn GetFileVersionInfoSizeW(file: *const u16, handle: *mut u32) -> u32;
        fn GetFileVersionInfoW(file: *const u16, handle: u32, len: u32, data: *mut c_void) -> i32;
        fn VerQueryValueW(block: *const c_void, sub: *const u16, out: *mut *mut c_void, len: *mut u32) -> i32;
    }
    let wide: Vec<u16> = dll.as_os_str().encode_wide().chain(Some(0)).collect();
    let root: Vec<u16> = "\\".encode_utf16().chain(Some(0)).collect();
    // SAFETY: the buffer is as large as the API asked for and outlives the query; VS_FIXEDFILEINFO is read only
    // after the API reported at least its size, and via an unaligned read.
    unsafe {
        let size = GetFileVersionInfoSizeW(wide.as_ptr(), std::ptr::null_mut());
        if size == 0 || size > (1 << 20) {
            return None;
        }
        let mut buf = vec![0u8; size as usize];
        if GetFileVersionInfoW(wide.as_ptr(), 0, size, buf.as_mut_ptr() as *mut c_void) == 0 {
            return None;
        }
        let mut p: *mut c_void = std::ptr::null_mut();
        let mut len = 0u32;
        if VerQueryValueW(buf.as_ptr() as *const c_void, root.as_ptr(), &mut p, &mut len) == 0 || p.is_null() || len < 16 {
            return None;
        }
        // VS_FIXEDFILEINFO: dwSignature, dwStrucVersion, dwFileVersionMS, dwFileVersionLS, ...
        let words = std::ptr::read_unaligned(p as *const [u32; 4]);
        if words[0] != 0xFEEF04BD {
            return None;
        }
        let (ms, ls) = (words[2], words[3]);
        if ms == 0 && ls == 0 {
            return None;
        }
        Some(format!("v{}.{}.{}", ms >> 16, ms & 0xFFFF, ls >> 16))
    }
}

#[cfg(not(windows))]
pub fn version_of(_dll: &Path) -> Option<String> {
    None
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn decision() {
        let t = Path::new(r"C:\Users\p\AppData\Local\Temp");
        let zipview = Path::new(r"C:\Users\p\AppData\Local\Temp\Temp1_v0.1.42-Optiscaler-F5.zip\v0.1.42");
        let docs = Path::new(r"D:\Downloads\v0.1.42");
        assert_eq!(classify(docs, Some(t), true), Kind::Release);
        assert_eq!(classify(zipview, Some(t), false), Kind::ExtractFirst);
        assert_eq!(classify(Path::new(r"c:\users\P\appdata\local\temp\TEMP12_x.ZIP"), Some(t), false), Kind::ExtractFirst);
        assert_eq!(classify(docs, Some(t), false), Kind::NoRelease);
        // plain folders under temp are not the zip view
        assert_eq!(classify(Path::new(r"C:\Users\p\AppData\Local\Temp\x"), Some(t), false), Kind::NoRelease);
        assert_eq!(classify(Path::new(r"C:\Users\p\AppData\Local\Temp\Temp_x.zip"), Some(t), false), Kind::NoRelease);
        assert_eq!(classify(Path::new(r"C:\Users\p\AppData\Local\Temp\Tempx1_a.zip"), Some(t), false), Kind::NoRelease);
        assert_eq!(classify(Path::new(r"C:\Users\p\AppData\Local\Temporary"), Some(t), false), Kind::NoRelease);
        assert_eq!(classify(zipview, None, false), Kind::NoRelease);
        // a Temp1_x.zip folder outside the temp folder is not the zip view
        assert_eq!(classify(Path::new(r"D:\Temp1_x.zip"), Some(t), false), Kind::NoRelease);
        // this PC: TEMP=H:\Temp
        let h = Path::new(r"H:\Temp");
        assert_eq!(classify(Path::new(r"H:\Temp\f5setup-try\only-exe"), Some(h), false), Kind::NoRelease);
        assert_eq!(classify(Path::new(r"H:\Temp\Temp1_x.zip"), Some(h), false), Kind::ExtractFirst);
        assert_eq!(classify(Path::new(r"H:\Temp\Temp3_v0.1.42-Optiscaler-F5.zip\v0.1.42"), Some(h), false), Kind::ExtractFirst);
        // release files beside it win even in a zip copy
        assert_eq!(classify(zipview, Some(t), true), Kind::Release);
    }
    #[test]
    fn version_of_a_real_dll() {
        #[cfg(windows)]
        {
            let k = Path::new(r"C:\Windows\System32\kernel32.dll");
            let v = version_of(k).expect("kernel32 has a version");
            assert!(v.starts_with('v') && v.matches('.').count() == 2, "{}", v);
        }
    }
}
