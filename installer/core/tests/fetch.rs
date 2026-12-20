//! Downloads: which zip is taken from GitHub's answer, and what happens when the transfer is not what was promised.
//! A small server on this PC stands in for GitHub; nothing here goes online.
#![cfg(windows)]
use f5setup_core::fetch::{self, Channel, Offer};
use f5setup_core::hashing::sha256_bytes;
use f5setup_core::{AppDirs, Error};
use std::io::{Read, Write};
use std::net::TcpListener;

fn answer(assets: &str) -> Vec<u8> {
    format!(r#"{{"published_at":"2026-12-18T04:22:19Z","assets":[{}]}}"#, assets).into_bytes()
}

fn asset(name: &str, digest: &str, url: &str) -> String {
    format!(r#"{{"name":"{}","size":100,"digest":{},"browser_download_url":"{}"}}"#, name, digest, url)
}

const URL: &str = "https://github.com/janblade/OptiScaler-F5-DLSSNR-Multipass/releases/download/v1/x.zip";

#[test]
fn the_release_zip_is_found_between_the_optional_files() {
    let sha = format!("\"sha256:{}\"", "ab".repeat(32));
    let extras = [asset("Optional-Model-Weights.zip", &sha, URL), asset("Optional-OptiScaler-thing.zip", &sha, URL), asset("OptiScaler-Troubleshooting.md", &sha, URL), asset("OptiScaler-F5-Setup.exe", &sha, URL), asset("OptiScaler-F5-Setup.zip", &sha, URL)];
    for name in ["v0.1.42-Optiscaler-F5.zip", "OptiScaler-DLSSNR-F5-v0.1.42-nightly-20261218.zip"] {
        let o = fetch::read_offer(Channel::Latest, &answer(&format!("{},{}", extras.join(","), asset(name, &sha, URL)))).unwrap();
        assert_eq!((o.name.as_str(), o.date.as_str(), o.size, o.sha256), (name, "2026-12-18", 100, "ab".repeat(32)));
    }
    let good = asset("OptiScaler.zip", &sha, URL);
    for bad in [
        answer(&extras.join(",")),                                                                       // no release zip
        answer(&format!("{},{}", good, asset("OptiScaler2.zip", &sha, URL))),                            // two
        answer(&asset("OptiScaler.zip", "null", URL)),                                                   // no hash
        answer(&asset("OptiScaler.zip", "\"sha256:zz\"", URL)),                                          // odd hash
        answer(&asset("OptiScaler.zip", &sha, "https://github.com/else/where/releases/download/a.zip")), // not ours
        answer(&asset("../OptiScaler.zip", &sha, URL)),                                                  // a path
        b"<html>".to_vec(),
    ] {
        assert!(fetch::read_offer(Channel::Nightly, &bad).is_err(), "{}", String::from_utf8_lossy(&bad));
    }
}

#[test]
fn only_github_addresses_over_https_are_allowed() {
    for ok in ["https://github.com/a", "https://api.github.com/repos", "https://release-assets.githubusercontent.com/x?y=1"] {
        assert!(fetch::github(ok), "{}", ok);
    }
    for bad in ["http://github.com/a", "https://github.com.evil.com/a", "https://evil.com/github.com", "https://github.com@evil.com/", "https://evilgithubusercontent.com/", "https://github.com:81/", "https://evil.com\\.githubusercontent.com/", "file:///C:/x", "-o"] {
        assert!(!fetch::github(bad), "{}", bad);
    }
}

/// Serves `/file` (the body), `/hop` (redirect to /file), `/out` (redirect to another host), `/loop`, `/slow`.
fn serve(body: Vec<u8>) -> String {
    let l = TcpListener::bind("127.0.0.1:0").unwrap();
    let base = format!("http://127.0.0.1:{}", l.local_addr().unwrap().port());
    let b = base.clone();
    std::thread::spawn(move || {
        for s in l.incoming() {
            let Ok(mut s) = s else { continue };
            let (body, b) = (body.clone(), b.clone());
            std::thread::spawn(move || {
                let mut buf = [0u8; 4096];
                let n = s.read(&mut buf).unwrap_or(0);
                let req = String::from_utf8_lossy(&buf[..n]).to_string();
                let path = req.split(' ').nth(1).unwrap_or("").to_string();
                let to = |u: String| format!("HTTP/1.1 302 Found\r\nLocation: {}\r\nContent-Length: 0\r\nConnection: close\r\n\r\n", u);
                let head = format!("HTTP/1.1 200 OK\r\nContent-Length: {}\r\nConnection: close\r\n\r\n", body.len());
                let _ = match path.as_str() {
                    "/file" => s.write_all(head.as_bytes()).and_then(|_| s.write_all(&body)),
                    // no length given: the limit has to hold anyway
                    "/endless" => s.write_all(b"HTTP/1.1 200 OK\r\nConnection: close\r\n\r\n").and_then(|_| loop {
                        s.write_all(&[7u8; 65536])?;
                    }),
                    "/slow" => s.write_all(head.as_bytes()).and_then(|_| s.write_all(&body[..body.len() / 2])).map(|_| std::thread::sleep(std::time::Duration::from_secs(20))),
                    "/hop" => s.write_all(to(format!("{}/file", b)).as_bytes()),
                    "/out" => s.write_all(to("http://example.invalid/file".into()).as_bytes()),
                    "/loop" => s.write_all(to(format!("{}/loop", b)).as_bytes()),
                    _ => s.write_all(b"HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"),
                };
            });
        }
    });
    base
}

fn here(url: &str) -> bool {
    url.starts_with("http://127.0.0.1:")
}

#[test]
fn a_download_is_kept_only_if_it_is_the_promised_file() {
    let tmp = tempfile::tempdir().unwrap();
    let app = AppDirs::new(tmp.path());
    let body = vec![5u8; 300_000];
    let base = serve(body.clone());
    let offer = |path: &str, name: &str| Offer {
        channel: Channel::Nightly,
        name: name.into(),
        date: String::new(),
        size: body.len() as u64,
        sha256: sha256_bytes(&body),
        url: format!("{}{}", base, path),
        file: None,
    };
    let files = || {
        let mut v: Vec<String> = std::fs::read_dir(app.downloads().join("nightly")).unwrap().flatten().map(|e| e.file_name().to_string_lossy().into_owned()).collect();
        v.sort();
        v
    };
    let run = |o: &Offer| fetch::download_from(&app, o, here, &mut |_| true);

    // through a redirect, as on GitHub
    let p = run(&offer("/hop", "a.zip")).unwrap();
    assert_eq!(std::fs::read(&p).unwrap(), body);
    // a second time nothing is fetched
    run(&offer("/missing", "a.zip")).unwrap();

    let mut wrong = offer("/file", "b.zip");
    wrong.sha256 = "0".repeat(64);
    assert!(run(&wrong).unwrap_err().to_string().contains("damaged"));
    let mut short = offer("/file", "b.zip");
    short.size = 1000;
    assert!(run(&short).unwrap_err().to_string().contains("larger"));
    assert!(run(&offer("/endless", "b.zip")).unwrap_err().to_string().contains("larger"));
    assert!(run(&offer("/out", "b.zip")).unwrap_err().to_string().contains("not GitHub's"));
    assert!(run(&offer("/loop", "b.zip")).unwrap_err().to_string().contains("circles"));
    assert!(run(&offer("/missing", "b.zip")).unwrap_err().to_string().contains("not on GitHub any more"));
    let stop = fetch::download_from(&app, &offer("/slow", "b.zip"), here, &mut |n| n == 0).unwrap_err();
    assert!(matches!(stop, Error::Cancelled), "{:?}", stop);
    // every failure left the good one alone and nothing else behind
    assert_eq!(files(), ["a.zip"]);
    // a newer one takes its place
    run(&offer("/file", "b.zip")).unwrap();
    assert_eq!(files(), ["b.zip"]);
}
