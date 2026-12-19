//! Download a release from our GitHub page. Only runs when the player asks for it: first `look_up` (what is there:
//! name, date, size, SHA-256), then `download` (the file, checked against that size and hash before it gets its name).
//!
//! The transfer is done by the curl.exe that is part of Windows. Redirects are not left to curl: every address is
//! checked here first (https, GitHub's own hosts).
use crate::error::{Error, Result};
use crate::hashing::hash_file;
use crate::log::AppDirs;
use crate::paths;
use serde::{Deserialize, Serialize};
use std::fs;
use std::io::Read;
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};
use std::time::Duration;

const REPO: &str = "janblade/OptiScaler-F5-DLSSNR-Multipass";
/// A release is about 200 MB.
const MAX_ZIP: u64 = 1 << 30;
const MAX_ANSWER: u64 = 4 << 20;
const MAX_REDIRECTS: usize = 5;

#[derive(Deserialize, Serialize, Clone, Copy, Debug, PartialEq, Eq)]
#[serde(rename_all = "snake_case")]
pub enum Channel {
    Latest,
    Nightly,
    /// The Neural Rendering files: fixed versions from a built-in list, never looked up.
    #[serde(skip_deserializing)]
    Runtime,
}

impl Channel {
    pub(crate) fn dir(self) -> &'static str {
        match self {
            Channel::Latest => "latest",
            Channel::Nightly => "nightly",
            Channel::Runtime => "runtimes",
        }
    }
    fn api(self) -> Result<String> {
        match self {
            Channel::Latest => Ok(format!("https://api.github.com/repos/{}/releases/latest", REPO)),
            Channel::Nightly => Ok(format!("https://api.github.com/repos/{}/releases/tags/nightly", REPO)),
            Channel::Runtime => Err(Error::Plan("these files are not looked up".into())),
        }
    }
}

/// A release zip that can be downloaded.
#[derive(Serialize, Clone, Debug, PartialEq, Eq)]
pub struct Offer {
    pub channel: Channel,
    pub name: String,
    /// "2026-12-18"
    pub date: String,
    pub size: u64,
    pub sha256: String,
    pub url: String,
    /// Where it is on this PC, if it was downloaded before and is still whole.
    pub file: Option<String>,
}

#[derive(Deserialize)]
struct ApiRelease {
    #[serde(default)]
    published_at: Option<String>,
    assets: Vec<ApiAsset>,
}

#[derive(Deserialize)]
struct ApiAsset {
    name: String,
    size: u64,
    #[serde(default)]
    digest: Option<String>,
    browser_download_url: String,
}

/// Find the release zip in GitHub's answer. The optional packs and the setup beside it are never taken.
pub fn read_offer(channel: Channel, json: &[u8]) -> Result<Offer> {
    let bad = |why: &str| Error::Plan(format!("The release on GitHub cannot be used: {}.", why));
    let r: ApiRelease = serde_json::from_slice(json).map_err(|_| bad("its description could not be read"))?;
    let mut zips = r.assets.into_iter().filter(|a| {
        let l = a.name.to_ascii_lowercase();
        l.ends_with(".zip") && !l.starts_with("optional") && l.contains("optiscaler") && !l.contains("setup")
    });
    let a = match (zips.next(), zips.next()) {
        (Some(a), None) => a,
        (None, _) => return Err(bad("it has no release zip. It may be in the middle of being published; try again in a few minutes")),
        _ => return Err(bad("it has more than one release zip")),
    };
    let name = paths::check_file_name(&a.name)?;
    let sha256 = a.digest.as_deref().and_then(|d| d.strip_prefix("sha256:")).unwrap_or_default().to_ascii_lowercase();
    if sha256.len() != 64 || !sha256.bytes().all(|b| b.is_ascii_hexdigit()) {
        return Err(bad("it has no SHA-256 to check the download with"));
    }
    if a.size == 0 || a.size > MAX_ZIP {
        return Err(bad("the size of its zip makes no sense"));
    }
    if !a.browser_download_url.starts_with(&format!("https://github.com/{}/releases/download/", REPO)) {
        return Err(bad("its zip is not on our GitHub page"));
    }
    let date = r.published_at.unwrap_or_default().chars().take(10).collect();
    Ok(Offer { channel, name, date, size: a.size, sha256, url: a.browser_download_url, file: None })
}

/// Ask GitHub what is there now. `progress` returns false to stop.
pub fn look_up(app: &AppDirs, channel: Channel, progress: &mut dyn FnMut(u64) -> bool) -> Result<Offer> {
    let api = channel.api()?;
    let dir = app.downloads().join(channel.dir());
    fs::create_dir_all(&dir).map_err(|e| Error::io("create download folder", &dir, e))?;
    let answer = dir.join("release.json.part");
    let res = get(&api, &answer, MAX_ANSWER, github, progress)
        .and_then(|_| fs::read(&answer).map_err(|e| Error::io("read", &answer, e)));
    let _ = fs::remove_file(&answer);
    let mut offer = read_offer(channel, &res?)?;
    let have = dir.join(&offer.name);
    if is_whole(&have, &offer) {
        offer.file = Some(have.display().to_string());
    }
    Ok(offer)
}

/// Fetch the offered zip. `progress` gets the bytes so far and returns false to stop.
pub fn download(app: &AppDirs, offer: &Offer, progress: &mut dyn FnMut(u64) -> bool) -> Result<PathBuf> {
    download_from(app, offer, github, progress)
}

#[doc(hidden)] // tests use a local server
pub fn download_from(app: &AppDirs, offer: &Offer, allowed: fn(&str) -> bool, progress: &mut dyn FnMut(u64) -> bool) -> Result<PathBuf> {
    let dir = app.downloads().join(offer.channel.dir());
    fs::create_dir_all(&dir).map_err(|e| Error::io("create download folder", &dir, e))?;
    let to = dir.join(paths::check_file_name(&offer.name)?);
    if is_whole(&to, offer) {
        return Ok(to);
    }
    // A download of a setup that was killed may still be writing: never share a name with it. Finished leftovers go.
    for e in fs::read_dir(&dir).into_iter().flatten().flatten() {
        if e.file_name().to_string_lossy().ends_with(".part") {
            let _ = fs::remove_file(e.path());
        }
    }
    let part = dir.join(format!("download-{}.part", std::process::id()));
    let res = get(&offer.url, &part, offer.size, allowed, progress).and_then(|_| {
        if !is_whole(&part, offer) {
            return Err(Error::Plan("The download is damaged: it is not the file GitHub lists. Try again.".into()));
        }
        let _ = fs::remove_file(&to);
        paths::retry(|| fs::rename(&part, &to)).map_err(|e| Error::io("save the download", &to, e))
    });
    if res.is_err() {
        let _ = fs::remove_file(&part);
    }
    res?;
    if offer.channel == Channel::Runtime {
        return Ok(to); // players go back and forth between these
    }
    // One zip per channel is kept; the one before it goes.
    for e in fs::read_dir(&dir).into_iter().flatten().flatten() {
        let old = e.file_name().to_string_lossy().to_ascii_lowercase().ends_with(".zip") && e.path() != to;
        if old && e.file_type().map_or(false, |t| t.is_file()) {
            let _ = fs::remove_file(e.path());
        }
    }
    Ok(to)
}

fn is_whole(p: &Path, offer: &Offer) -> bool {
    fs::symlink_metadata(p).map_or(false, |m| m.is_file() && m.len() == offer.size) && hash_file(p).map_or(false, |h| h.0 == offer.sha256)
}

/// https, and a host GitHub serves releases from.
pub fn github(url: &str) -> bool {
    let Some(rest) = url.strip_prefix("https://") else { return false };
    let host = rest.split(['/', '?', '#']).next().unwrap_or_default();
    let plain = host.bytes().all(|b| b.is_ascii_lowercase() || b.is_ascii_digit() || b == b'.' || b == b'-');
    plain && (host == "github.com" || host == "api.github.com" || host.ends_with(".githubusercontent.com"))
}

fn get(url: &str, to: &Path, max: u64, allowed: fn(&str) -> bool, progress: &mut dyn FnMut(u64) -> bool) -> Result<()> {
    let mut url = url.to_string();
    for _ in 0..=MAX_REDIRECTS {
        if !allowed(&url) {
            return Err(Error::Plan(format!("The download was sent to an address that is not GitHub's, so it was stopped: {}", url.chars().take(120).collect::<String>())));
        }
        let (code, next) = one_request(&url, to, max, progress)?;
        match code {
            200 => return Ok(()),
            301 | 302 | 303 | 307 | 308 if !next.is_empty() => url = next,
            403 | 429 => return Err(Error::Plan("GitHub answers too many requests from this network right now. Try again in an hour, or download the zip in a browser and choose it here.".into())),
            404 => return Err(Error::Plan("This release is not on GitHub any more. It may just have been replaced by a newer one; check again.".into())),
            _ => return Err(Error::Plan(format!("GitHub answered with error {}. Try again later, or download the zip in a browser and choose it here.", code))),
        }
    }
    Err(Error::Plan("The download address leads in circles.".into()))
}

/// One request without following redirects: the status and where it points to.
fn one_request(url: &str, to: &Path, max: u64, progress: &mut dyn FnMut(u64) -> bool) -> Result<(u32, String)> {
    let _ = fs::remove_file(to);
    let windows = std::env::var_os("SystemRoot").ok_or_else(|| Error::Plan("The Windows folder was not found.".into()))?;
    let mut cmd = Command::new(PathBuf::from(windows).join("System32").join("curl.exe"));
    // -q first: no settings from a .curlrc; -g: the address is taken as it is
    cmd.args(["-q", "-g", "-s", "--connect-timeout", "20", "--speed-limit", "1000", "--speed-time", "30", "-A", "OptiScaler-F5-Setup"])
        .args(["--max-filesize", &max.to_string(), "-w", "%{http_code} %{redirect_url}", "-o"])
        .arg(to)
        .args(["--url", url])
        .stdin(Stdio::null())
        .stdout(Stdio::piped())
        .stderr(Stdio::null());
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        cmd.creation_flags(0x0800_0000); // no console window
    }
    let mut child = cmd
        .spawn()
        .map_err(|_| Error::Plan("Windows' own download tool (curl.exe) is not on this PC. Download the zip in a browser and choose it here.".into()))?;
    let status = loop {
        match child.try_wait() {
            Ok(Some(s)) => break s,
            Ok(None) => {}
            Err(e) => return Err(Error::io("wait for the download", to, e)),
        }
        let len = fs::metadata(to).map_or(0, |m| m.len());
        let too_large = len > max;
        if too_large || !progress(len) {
            let _ = child.kill();
            let _ = child.wait();
            let _ = fs::remove_file(to);
            return Err(if too_large { Error::Plan("The download is larger than GitHub lists, so it was stopped.".into()) } else { Error::Cancelled });
        }
        std::thread::sleep(Duration::from_millis(100));
    };
    let mut out = String::new();
    if let Some(mut s) = child.stdout.take() {
        let _ = s.read_to_string(&mut out);
    }
    if !status.success() {
        let _ = fs::remove_file(to);
        return Err(Error::Plan(match status.code() {
            Some(5 | 6 | 7) => "GitHub could not be reached. Check the internet connection and try again.".into(),
            Some(23) => "The download could not be saved. Is there enough free space on the drive?".into(),
            Some(28) => "The download stopped moving and was ended. Try again.".into(),
            Some(35 | 51 | 58 | 60) => "The secure connection to GitHub failed. Check the date and time of this PC, and any program that inspects web traffic.".into(),
            Some(63) => "The download is larger than GitHub lists, so it was stopped.".into(),
            c => format!("The download failed (curl error {}). Try again, or download the zip in a browser and choose it here.", c.unwrap_or(-1)),
        }));
    }
    let (code, next) = out.split_once(' ').unwrap_or((out.as_str(), ""));
    Ok((code.trim().parse().unwrap_or(0), next.trim().to_string()))
}
