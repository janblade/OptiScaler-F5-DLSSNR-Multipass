use crate::error::{Error, Result};
use std::fs::OpenOptions;
use std::io::Write;
use std::path::{Path, PathBuf};
use std::sync::Mutex;
use std::time::{SystemTime, UNIX_EPOCH};

/// The app's own folder: %LOCALAPPDATA%/OptiScaler-F5 (or F5SETUP_DATA_DIR, used by tests and tools).
#[derive(Clone, Debug)]
pub struct AppDirs {
    pub root: PathBuf,
}

impl AppDirs {
    pub fn new(root: impl Into<PathBuf>) -> Self {
        AppDirs { root: root.into() }
    }
    pub fn from_env() -> Result<Self> {
        if let Some(d) = std::env::var_os("F5SETUP_DATA_DIR") {
            return Ok(AppDirs::new(d));
        }
        let base = std::env::var_os("LOCALAPPDATA")
            .ok_or_else(|| Error::Plan("LOCALAPPDATA is not set".into()))?;
        Ok(AppDirs::new(PathBuf::from(base).join("OptiScaler-F5")))
    }
    pub fn logs(&self) -> PathBuf {
        self.root.join("logs")
    }
    pub fn installs_json(&self) -> PathBuf {
        self.root.join("installs.json")
    }
    pub fn staging(&self) -> PathBuf {
        self.root.join("staging")
    }
    /// Release zips the player downloaded here: one per channel.
    pub fn downloads(&self) -> PathBuf {
        self.root.join("downloads")
    }
    /// Held open by the one setup that runs: None if another one has it. Windows lets go of it however that one ends.
    #[cfg(windows)]
    pub fn lock(&self) -> Option<std::fs::File> {
        use std::os::windows::fs::OpenOptionsExt;
        let _ = std::fs::create_dir_all(&self.root);
        OpenOptions::new().write(true).create(true).truncate(false).share_mode(0).open(self.root.join("running.lock")).ok()
    }
    /// Delete leftovers of earlier runs (unpacked releases of changes that were never applied).
    pub fn clear_staging(&self) {
        let _ = std::fs::remove_dir_all(self.staging());
    }
}

/// (year, month, day, hour, minute, second) in UTC.
pub fn utc_now() -> (i64, u32, u32, u32, u32, u32) {
    let secs = SystemTime::now().duration_since(UNIX_EPOCH).map(|d| d.as_secs() as i64).unwrap_or(0);
    let days = secs.div_euclid(86400);
    let rem = secs.rem_euclid(86400);
    // civil_from_days (Howard Hinnant)
    let z = days + 719468;
    let era = z.div_euclid(146097);
    let doe = z.rem_euclid(146097);
    let yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    let y = yoe + era * 400;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let d = (doy - (153 * mp + 2) / 5 + 1) as u32;
    let m = if mp < 10 { mp + 3 } else { mp - 9 } as u32;
    let y = if m <= 2 { y + 1 } else { y };
    (y, m, d, (rem / 3600) as u32, ((rem % 3600) / 60) as u32, (rem % 60) as u32)
}

/// (year, month, day, hour, minute, second) on the player's clock, for names the player sees.
#[cfg(windows)]
pub fn local_now() -> (i64, u32, u32, u32, u32, u32) {
    #[repr(C)]
    #[derive(Default)]
    struct SystemTime {
        year: u16,
        month: u16,
        day_of_week: u16,
        day: u16,
        hour: u16,
        minute: u16,
        second: u16,
        millis: u16,
    }
    extern "system" {
        fn GetLocalTime(t: *mut SystemTime);
    }
    let mut t = SystemTime::default();
    // SAFETY: `t` is a valid SYSTEMTIME-shaped struct the API fills in.
    unsafe { GetLocalTime(&mut t) };
    if t.year == 0 {
        return utc_now();
    }
    (t.year as i64, t.month as u32, t.day as u32, t.hour as u32, t.minute as u32, t.second as u32)
}

#[cfg(not(windows))]
pub fn local_now() -> (i64, u32, u32, u32, u32, u32) {
    utc_now()
}

/// `YYYY-MM-DD_HHMMSS`, the name of a backup stamp folder.
pub fn stamp_name(t: (i64, u32, u32, u32, u32, u32)) -> String {
    format!("{:04}-{:02}-{:02}_{:02}{:02}{:02}", t.0, t.1, t.2, t.3, t.4, t.5)
}

pub fn now_iso() -> String {
    let (y, mo, d, h, mi, s) = utc_now();
    format!("{:04}-{:02}-{:02}T{:02}:{:02}:{:02}Z", y, mo, d, h, mi, s)
}

/// Plain-text log, one line per action: `time ACTION path details`. Times are UTC.
pub struct Logger {
    file: Option<PathBuf>,
    lock: Mutex<()>,
}

impl Logger {
    /// One log file per app session: `<date>_<time>.log` (UTC). The app keeps one Logger and `path()` names the
    /// file "Open log" shows.
    pub fn to_app_dir(dirs: &AppDirs) -> Logger {
        let (y, m, d, h, mi, s) = utc_now();
        let path = dirs.logs().join(format!("{:04}-{:02}-{:02}_{:02}{:02}{:02}.log", y, m, d, h, mi, s));
        Logger { file: Some(path), lock: Mutex::new(()) }
    }
    /// A handle on an existing session log file (another thread of the same app).
    pub fn at(path: Option<PathBuf>) -> Logger {
        Logger { file: path, lock: Mutex::new(()) }
    }
    /// Does not write anywhere.
    pub fn null() -> Logger {
        Logger { file: None, lock: Mutex::new(()) }
    }
    pub fn path(&self) -> Option<&Path> {
        self.file.as_deref()
    }
    pub fn line(&self, action: &str, path: &str, detail: &str) {
        let Some(f) = &self.file else { return };
        let _g = self.lock.lock();
        if let Some(p) = f.parent() {
            let _ = std::fs::create_dir_all(p);
        }
        if let Ok(mut h) = OpenOptions::new().create(true).append(true).open(f) {
            let line = if detail.is_empty() {
                format!("{} {} {}\r\n", now_iso(), action, path)
            } else {
                format!("{} {} {} {}\r\n", now_iso(), action, path, detail)
            };
            let _ = h.write_all(line.as_bytes());
        }
    }
}
