//! The Neural Rendering file: the list, which version suits which card, install with a game, switching later.
use f5setup_core::runtime::{self, Runtime, FILE};
use f5setup_core::snapshot::snapshot;
use f5setup_core::*;
use std::collections::HashMap;
use std::fs;
use std::io::Write;
use std::path::PathBuf;

fn zip_of(files: &[(&str, &[u8])]) -> Vec<u8> {
    let mut z = zip::ZipWriter::new(std::io::Cursor::new(Vec::new()));
    for (n, d) in files {
        z.start_file(*n, zip::write::SimpleFileOptions::default()).unwrap();
        z.write_all(d).unwrap();
    }
    z.finish().unwrap().into_inner()
}

struct Fx {
    _tmp: tempfile::TempDir,
    game: PathBuf,
    app: AppDirs,
    manifest: PathBuf,
    clean: std::collections::BTreeMap<String, String>,
}

/// A made-up version whose zip is already in the download folder.
fn fake(app: &AppDirs, id: &str, dll: &[u8]) -> Runtime {
    let z = zip_of(&[(FILE, dll)]);
    let dir = app.downloads().join("runtimes");
    fs::create_dir_all(&dir).unwrap();
    fs::write(dir.join(format!("{}.zip", id)), &z).unwrap();
    Runtime {
        id: id.into(),
        name: id.into(),
        about: String::new(),
        kind: "modified".into(),
        gpus: vec![],
        dll_sha256: hashing::sha256_bytes(dll).to_uppercase(),
        dll_size: dll.len() as u64,
        zip: format!("{}.zip", id),
        zip_size: z.len() as u64,
        zip_sha256: hashing::sha256_bytes(&z),
        url: String::new(),
    }
}

/// A game, set up, with or without its own file and with or without one of ours from the install.
fn game(own: Option<&[u8]>, with: Option<&[u8]>) -> Fx {
    let tmp = tempfile::tempdir().unwrap();
    let g = tmp.path().join("game");
    fs::create_dir_all(&g).unwrap();
    fs::write(g.join("Game.exe"), b"exe").unwrap();
    if let Some(d) = own {
        fs::write(g.join(FILE), d).unwrap();
    }
    let clean = snapshot(&g).unwrap();
    let app = AppDirs::new(tmp.path().join("app"));
    let zip = tmp.path().join("r.zip");
    fs::write(&zip, zip_of(&[("OptiScaler.dll", b"MZ"), ("OptiScaler.ini", b"[Menu]\r\n"), ("OptiScaler/a.dll", b"a")])).unwrap();
    let mut st = Package::open(&zip).unwrap().stage(&tmp.path().join("st"), |_| true).unwrap();
    if let Some(d) = with {
        runtime::add_to_stage(&app, &fake(&app, "first", d), &mut st).unwrap();
    }
    let plan = Plan::build(&g.join("Game.exe"), &st, "dxgi.dll", &[], "v").unwrap();
    apply(&plan, &st, &app, &Logger::null()).unwrap();
    Fx { manifest: g.join(MANIFEST_NAME), _tmp: tmp, game: g, app, clean }
}

fn take_out(fx: &Fx, what: &str) {
    let r = remove(&fx.manifest, &fx.app, &Logger::null(), &HashMap::new()).unwrap_or_else(|e| panic!("{}: {}", what, e));
    assert!(r.failed.is_empty(), "{}: {:?}", what, r);
    assert_eq!(snapshot(&fx.game).unwrap(), fx.clean, "{}: {:?}", what, r.notes);
}

#[test]
fn the_list_is_sound_and_every_card_gets_a_version() {
    let l = runtime::list();
    assert_eq!(l.len(), 8);
    for r in l {
        assert!(r.dll_sha256.len() == 64 && r.zip_sha256.len() == 64 && r.dll_size > 200 << 20 && r.zip_size > 100 << 20, "{}", r.id);
        assert!(fetch::github(&r.url) && r.url.starts_with("https://github.com/janblade/dlssnr-runtimes/releases/download/") && r.url.ends_with(&r.zip), "{}", r.url);
        assert!(r.gpus.iter().all(|g| ["RTX 20", "RTX 30", "RTX 40", "RTX 50"].contains(&g.as_str())) && !r.gpus.is_empty());
    }
    let pick = |s| runtime::recommended(s).map(|r| r.id.as_str());
    assert_eq!(pick(Some(50)), Some("310.9.16-nvidia"));
    for s in [20, 30, 40] {
        assert_eq!(pick(Some(s)), Some("310.9.16-shortfuse"));
    }
    assert_eq!(pick(None), None);
    // the two in the guide are the two in the list
    let guide = fs::read_to_string(PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("../../INSTALL-DLSSNR.md")).unwrap();
    for id in ["310.9.16-nvidia", "310.9.16-shortfuse"] {
        assert!(guide.contains(&runtime::by_id(id).unwrap().dll_sha256), "{}", id);
    }
}

#[test]
fn card_names() {
    for (n, s) in [("DriverDesc REG_SZ NVIDIA GeForce RTX 5070 Ti", Some(50)), ("NVIDIA GeForce RTX 3060 Laptop GPU", Some(30)), ("NVIDIA GeForce RTX 2080 SUPER", Some(20)), ("NVIDIA GeForce RTX 4090", Some(40)), ("NVIDIA GeForce GTX 1080", None), ("AMD Radeon RX 9070 XT", None), ("NVIDIA RTX 6000 Ada Generation", None), ("Intel(R) Arc(TM) B580", None)] {
        assert_eq!(runtime::series_of(n), s, "{}", n);
    }
}

#[test]
fn it_goes_in_with_the_install_and_out_with_remove() {
    for own in [None, Some(&b"the game's own"[..])] {
        let fx = game(own, Some(b"first dll"));
        assert_eq!(fs::read(fx.game.join(FILE)).unwrap(), b"first dll");
        take_out(&fx, "install");
    }
}

#[test]
fn switching_stopped_at_any_step_can_always_be_removed() {
    let mut stops = 0;
    for (own, with) in [(None, None), (Some(&b"own"[..]), None), (None, Some(&b"first"[..])), (Some(&b"own"[..]), Some(&b"first"[..]))] {
        for crash in [true, false] {
            for n in 1.. {
                let fx = game(own, with);
                let r = fake(&fx.app, "second", b"second dll");
                settings::faults::arm(n, crash);
                let res = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| runtime::change(&fx.manifest, &fx.app, &r, &Logger::null())));
                let what = format!("own {} with {} stop {} crash {}", own.is_some(), with.is_some(), n, crash);
                if settings::faults::disarm() {
                    res.unwrap().unwrap();
                    assert_eq!(fs::read(fx.game.join(FILE)).unwrap(), b"second dll", "{}", what);
                    assert!(!Manifest::load(&fx.manifest).unwrap().unfinished());
                    // and on to a third, and the same again
                    let t = fake(&fx.app, "third", b"third dll");
                    runtime::change(&fx.manifest, &fx.app, &t, &Logger::null()).unwrap();
                    runtime::change(&fx.manifest, &fx.app, &t, &Logger::null()).unwrap();
                    take_out(&fx, &what);
                    break;
                }
                stops += 1;
                if !crash {
                    // an error (not a crash) puts things back, or leaves the new file with a record Remove can finish
                    let e = res.unwrap().unwrap_err().to_string();
                    let now = fs::read(fx.game.join(FILE)).ok();
                    if Manifest::load(&fx.manifest).unwrap().unfinished() {
                        assert_eq!(now.as_deref(), Some(&b"second dll"[..]), "{}", what);
                    } else if !e.contains("already gone") {
                        assert_eq!(now.as_deref(), with.or(own), "{}: {}", what, e);
                    }
                }
                take_out(&fx, &what);
            }
        }
    }
    assert!(stops >= 24, "{}", stops);
}

#[test]
fn a_damaged_download_changes_nothing_and_is_thrown_away() {
    let fx = game(None, Some(b"first"));
    let before = snapshot(&fx.game).unwrap();
    let mut r = fake(&fx.app, "bad", b"not the file");
    r.dll_sha256 = "0".repeat(64);
    let e = runtime::change(&fx.manifest, &fx.app, &r, &Logger::null()).unwrap_err();
    assert!(e.to_string().contains("damaged"), "{}", e);
    assert!(!runtime::have(&fx.app, &r));
    assert_eq!(snapshot(&fx.game).unwrap(), before); // the record included
    take_out(&fx, "after a damaged download");
}

#[test]
fn a_file_the_player_swapped_in_is_backed_up_not_lost() {
    let fx = game(None, Some(b"first"));
    fs::write(fx.game.join(FILE), b"the player's pick").unwrap();
    let r = fake(&fx.app, "second", b"second dll");
    runtime::change(&fx.manifest, &fx.app, &r, &Logger::null()).unwrap();
    remove(&fx.manifest, &fx.app, &Logger::null(), &HashMap::new()).unwrap();
    assert_eq!(fs::read(fx.game.join(FILE)).unwrap(), b"the player's pick");
}

#[test]
fn a_swapped_in_file_survives_a_stop_at_any_step() {
    for crash in [true, false] {
        for n in 1.. {
            let fx = game(None, Some(b"first"));
            fs::write(fx.game.join(FILE), b"the player's pick").unwrap();
            let want = hashing::sha256_bytes(b"the player's pick");
            let r = fake(&fx.app, "second", b"second dll");
            settings::faults::arm(n, crash);
            let _ = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| runtime::change(&fx.manifest, &fx.app, &r, &Logger::null())));
            let done = settings::faults::disarm();
            assert!(snapshot(&fx.game).unwrap().values().any(|v| v.contains(&want)), "stop {} crash {}", n, crash);
            if done {
                break;
            }
        }
    }
}

#[test]
fn the_original_moved_back_by_hand_is_backed_up_again() {
    let fx = game(Some(b"own"), Some(b"first"));
    let m = Manifest::load(&fx.manifest).unwrap();
    let b = m.entries.iter().find_map(|e| match e { Entry::Backup { backup_path, .. } => Some(backup_path.clone()), _ => None }).unwrap();
    fs::remove_file(fx.game.join(FILE)).unwrap();
    fs::rename(fx.game.join(b), fx.game.join(FILE)).unwrap();
    let c = runtime::current(&fx.manifest).unwrap();
    assert!(c.present && !c.ours);
    let r = fake(&fx.app, "second", b"second dll");
    runtime::change(&fx.manifest, &fx.app, &r, &Logger::null()).unwrap();
    assert!(runtime::current(&fx.manifest).unwrap().ours);
    remove(&fx.manifest, &fx.app, &Logger::null(), &HashMap::new()).unwrap();
    assert_eq!(fs::read(fx.game.join(FILE)).unwrap(), b"own");
}

#[test]
fn a_copy_in_the_backup_folder_is_not_found_and_only_one_setup_runs() {
    let tmp = tempfile::tempdir().unwrap();
    let exe = tmp.path().join("Game.exe");
    fs::create_dir_all(tmp.path().join("OptiScaler-F5 Backup/x")).unwrap();
    fs::write(tmp.path().join("OptiScaler-F5 Backup/x").join(FILE), b"x").unwrap();
    assert!(!runtime::found_for(&exe));
    fs::create_dir_all(tmp.path().join("bin")).unwrap();
    fs::write(tmp.path().join("bin").join(FILE), b"x").unwrap();
    assert!(runtime::found_for(&exe));
    let app = AppDirs::new(tmp.path().join("app"));
    let one = app.lock();
    assert!(one.is_some() && app.lock().is_none());
    drop(one);
    assert!(app.lock().is_some());
}

#[test]
fn a_game_leaves_the_list_however_its_path_is_written() {
    let fx = game(None, None);
    assert_eq!(registry::list(&fx.app).unwrap().len(), 1);
    let other = fx.game.join("..").join("GAME").join(MANIFEST_NAME);
    remove(&other, &fx.app, &Logger::null(), &HashMap::new()).unwrap();
    assert!(registry::list(&fx.app).unwrap().is_empty());
}
