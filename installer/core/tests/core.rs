//! Core tests on fixture folders. No Tauri, no game: temp folders and small crafted zips.
use f5setup_core::manifest::{Manifest, MANIFEST_NAME};
use f5setup_core::plan::IniSetting;
use f5setup_core::snapshot::snapshot;
use f5setup_core::*;
use std::collections::HashMap;
use std::fs;
use std::io::Write;
use std::path::{Path, PathBuf};

const INI: &[u8] = b"; OptiScaler\r\n[Upscalers]\r\nDx12Upscaler=auto\r\nDx11Upscaler=auto\r\n\r\n[Menu]\r\nShortcutKey=0x2D\r\n";

fn release_zip(path: &Path) {
    let f = fs::File::create(path).unwrap();
    let mut z = zip::ZipWriter::new(f);
    let o = zip::write::SimpleFileOptions::default();
    let files: Vec<(&str, Vec<u8>)> = vec![
        ("OptiScaler.dll", b"MZ-new-optiscaler".to_vec()),
        ("OptiScaler.ini", INI.to_vec()),
        ("OptiScaler/amd_fidelityfx_loader_dx12.dll", b"loader".to_vec()),
        ("OptiScaler/plugins/f5low.dll", b"f5low".to_vec()),
        ("OptiScaler/LUTs/identity.cube", b"lut".to_vec()),
        ("nvngx.dll_dlssnr.dll", b"fwd".to_vec()),
        ("Licenses/third_party.txt", b"licence text".to_vec()),
        ("LICENSE", b"GPL".to_vec()),
        ("README.md", b"readme".to_vec()),
        ("docs/guide.md", b"doc".to_vec()),
        ("setup_windows.bat", b"@echo off".to_vec()),
        ("!! EXTRACT ALL FILES TO GAME FOLDER !!", Vec::new()),
    ];
    z.add_directory("OptiScaler/nr_kernels/", o).unwrap();
    for (n, d) in files {
        z.start_file(n, o).unwrap();
        z.write_all(&d).unwrap();
    }
    z.finish().unwrap();
}

struct Fx {
    _tmp: tempfile::TempDir,
    zip: PathBuf,
    game: PathBuf,
    exe: PathBuf,
    app: AppDirs,
    staging: PathBuf,
}

fn fixture() -> Fx {
    let tmp = tempfile::tempdir().unwrap();
    let zip = tmp.path().join("release.zip");
    release_zip(&zip);
    let game = tmp.path().join("game");
    fs::create_dir_all(game.join("data")).unwrap();
    let exe = game.join("Game.exe");
    fs::write(&exe, b"exe").unwrap();
    fs::write(game.join("dxgi.dll"), b"old dxgi from another tool").unwrap();
    fs::write(game.join("OptiScaler.ini"), b"[Menu]\r\nShortcutKey=0x24\r\n").unwrap();
    fs::write(game.join("data").join("pak.bin"), b"pak").unwrap();
    let app = AppDirs::new(tmp.path().join("appdata"));
    let staging = tmp.path().join("staging");
    Fx { _tmp: tmp, zip, game, exe, app, staging }
}

fn stage(fx: &Fx, proxy: &str) -> StagedPackage {
    let _ = fs::remove_dir_all(&fx.staging);
    let pkg = Package::open(&fx.zip).unwrap();
    pkg.stage(&fx.staging, |n| matches!(mapping::map_entry(n, proxy), mapping::Mapped::Install(_))).unwrap()
}

fn settings() -> Vec<IniSetting> {
    vec![
        IniSetting { section: "Upscalers".into(), key: "Dx12Upscaler".into(), value: "xess".into() },
        IniSetting { section: "Menu".into(), key: "ShortcutKey".into(), value: "0x7B".into() },
    ]
}

fn mklink_junction(link: &Path, target: &Path) {
    let st = std::process::Command::new("cmd")
        .args(["/C", "mklink", "/J"])
        .arg(link.to_string_lossy().replace('/', "\\"))
        .arg(target.to_string_lossy().replace('/', "\\"))
        .output()
        .unwrap();
    assert!(st.status.success(), "mklink failed: {}", String::from_utf8_lossy(&st.stdout));
}

fn install(fx: &Fx, log: &Logger) -> (Plan, Manifest) {
    let st = stage(fx, "dxgi.dll");
    let plan = Plan::build(&fx.exe, &st, "dxgi.dll", &settings(), "test-release").unwrap();
    let m = apply(&plan, &st, &fx.app, log).unwrap();
    (plan, m)
}

// ---------- package ----------

#[test]
fn unsafe_zip_entries_are_rejected_before_extraction() {
    let tmp = tempfile::tempdir().unwrap();
    let cases: Vec<(&str, &str)> = vec![
        ("dotdot", "OptiScaler/../../evil.dll"),
        ("backslash dotdot", "..\\evil.dll"),
        ("absolute", "/windows/evil.dll"),
        ("absolute backslash", "\\windows\\evil.dll"),
        ("drive", "C:/evil.dll"),
        ("drive relative", "C:evil.dll"),
        ("unc", "//server/share/evil.dll"),
        ("unc backslash", "\\\\server\\share\\evil.dll"),
        ("stream", "OptiScaler/a.dll:hidden"),
        ("device", "OptiScaler/NUL.txt"),
        ("trailing dot", "OptiScaler/a.dll."),
    ];
    for (label, name) in cases {
        let p = tmp.path().join(format!("{}.zip", label.replace(' ', "_")));
        let mut z = zip::ZipWriter::new(fs::File::create(&p).unwrap());
        let o = zip::write::SimpleFileOptions::default();
        z.start_file("OptiScaler.dll", o).unwrap();
        z.write_all(b"x").unwrap();
        z.start_file(name, o).unwrap();
        z.write_all(b"x").unwrap();
        z.finish().unwrap();
        let err = Package::open(&p).unwrap_err();
        assert!(matches!(err, Error::UnsafeEntry { .. }), "{}: {:?}", label, err);
    }
}

#[test]
fn symlink_entry_and_duplicates_are_rejected() {
    let tmp = tempfile::tempdir().unwrap();
    let p = tmp.path().join("link.zip");
    let mut z = zip::ZipWriter::new(fs::File::create(&p).unwrap());
    let o = zip::write::SimpleFileOptions::default();
    z.add_symlink("OptiScaler/link.dll", "C:/Windows/System32/kernel32.dll", o).unwrap();
    z.finish().unwrap();
    assert!(matches!(Package::open(&p).unwrap_err(), Error::UnsafeEntry { .. }));

    let p = tmp.path().join("dup.zip");
    let mut z = zip::ZipWriter::new(fs::File::create(&p).unwrap());
    z.start_file("A.dll", o).unwrap();
    z.start_file("a.DLL", o).unwrap();
    z.finish().unwrap();
    assert!(matches!(Package::open(&p).unwrap_err(), Error::UnsafeEntry { .. }));
}

#[test]
fn staging_writes_only_what_is_asked_and_hashes_it() {
    let fx = fixture();
    let st = stage(&fx, "winmm.dll");
    let names: Vec<_> = st.files.iter().map(|f| f.zip_path.as_str()).collect();
    assert!(names.contains(&"OptiScaler.dll") && names.contains(&"nvngx.dll_dlssnr.dll"));
    assert!(!names.iter().any(|n| n.ends_with(".md") || n.ends_with(".bat") || n.starts_with("docs")));
    let f = st.find("OptiScaler.dll").unwrap();
    assert_eq!(f.sha256, hashing::sha256_file(&st.path_of("OptiScaler.dll")).unwrap());
}

// ---------- plan ----------

#[test]
fn plan_lists_backups_adds_and_ini_with_expected_hashes() {
    let fx = fixture();
    let st = stage(&fx, "dxgi.dll");
    let plan = Plan::build(&fx.exe, &st, "dxgi.dll", &settings(), "r").unwrap();
    let kinds: Vec<_> = plan.entries.iter().map(|e| match e { Entry::Backup { .. } => 'B', Entry::Add { .. } => 'A', Entry::IniSet { .. } => 'I' }).collect();
    assert_eq!(kinds.iter().collect::<String>(), "BBAAAAAAAAII"); // dxgi.dll + ini backed up, 8 adds, 2 ini keys
    // the proxy is the zip's OptiScaler.dll under the chosen name
    assert!(plan.entries.iter().any(|e| matches!(e, Entry::Add { path, source, .. } if path == "dxgi.dll" && source == "OptiScaler.dll")));
    // the old file goes to OptiScaler-F5 Backup/<stamp>/<same path>; the hash stays in the entry
    let crc = format!("{:08X}", crc32fast::hash(b"old dxgi from another tool"));
    assert!(plan.entries.iter().any(|e| matches!(e, Entry::Backup { path, backup_path, crc32, .. }
        if path == "dxgi.dll" && *crc32 == crc && backup_path.starts_with("OptiScaler-F5 Backup/") && backup_path.ends_with("/dxgi.dll"))));
    // nothing changed on disk by planning
    assert_eq!(fs::read(fx.game.join("dxgi.dll")).unwrap(), b"old dxgi from another tool");
    assert!(!fx.game.join("OptiScaler").exists());
}

#[test]
fn plan_refuses_bad_proxy_name_and_second_install() {
    let fx = fixture();
    let st = stage(&fx, "dxgi.dll");
    assert!(Plan::build(&fx.exe, &st, "..\\evil.dll", &[], "r").is_err());
    assert!(Plan::build(&fx.exe, &st, "kernel32.dll", &[], "r").is_err());
    let log = Logger::null();
    let (_p, _m) = install(&fx, &log);
    let st = stage(&fx, "dxgi.dll");
    assert!(Plan::build(&fx.exe, &st, "dxgi.dll", &[], "r").is_err());
}

// ---------- round trip ----------

#[test]
fn install_then_remove_restores_every_hash() {
    let fx = fixture();
    let before = snapshot(&fx.game).unwrap();
    let log = Logger::to_app_dir(&fx.app);
    let (_plan, m) = install(&fx, &log);
    assert_eq!(m.status, "complete");

    // after install
    let g = &fx.game;
    assert_eq!(fs::read(g.join("dxgi.dll")).unwrap(), b"MZ-new-optiscaler");
    assert!(g.join("OptiScaler/plugins/f5low.dll").is_file());
    assert!(g.join("nvngx.dll_dlssnr.dll").is_file());
    assert!(!g.join("README.md").exists() && !g.join("docs").exists() && !g.join("setup_windows.bat").exists());
    let bpath = m.entries.iter().find_map(|e| match e { Entry::Backup { path, backup_path, .. } if path == "dxgi.dll" => Some(backup_path.clone()), _ => None }).unwrap();
    assert_eq!(fs::read(g.join(&bpath)).unwrap(), b"old dxgi from another tool");
    let stamp_dir = g.join(&bpath).parent().unwrap().to_path_buf();
    let note = fs::read_to_string(stamp_dir.join("README.txt")).unwrap();
    assert!(note.contains("original files") && note.contains("Remove puts them back"), "{}", note);
    // ini: CRLF kept, only the two values changed
    let ini = fs::read(g.join("OptiScaler.ini")).unwrap();
    assert_eq!(String::from_utf8_lossy(&ini), "; OptiScaler\r\n[Upscalers]\r\nDx12Upscaler=xess\r\nDx11Upscaler=auto\r\n\r\n[Menu]\r\nShortcutKey=0x7B\r\n");
    assert_eq!(ini.iter().filter(|&&c| c == b'\r').count(), ini.iter().filter(|&&c| c == b'\n').count());
    // manifest and registry
    let mp = g.join(MANIFEST_NAME);
    assert!(mp.is_file());
    assert_eq!(registry::list(&fx.app).unwrap().len(), 1);
    // every plan entry once in the log
    let text = fs::read_to_string(log.path().unwrap()).unwrap();
    for e in &m.entries {
        let tag = match e { Entry::Add { .. } => "ADD", Entry::Backup { .. } => "BACKUP", Entry::IniSet { .. } => "INI_SET" };
        let hits = text.lines().filter(|l| l.contains(&format!(" {} {} ", tag, e.path())) || l.ends_with(&format!(" {} {}", tag, e.path()))).count();
        let expect = m.entries.iter().filter(|x| x.path() == e.path() && std::mem::discriminant(*x) == std::mem::discriminant(e)).count();
        assert_eq!(hits, expect, "{} {}", tag, e.path());
    }

    // remove
    let prev = remove_preview(&mp).unwrap();
    assert!(prev.needs_decision.is_empty());
    let rep = remove(&mp, &fx.app, &log, &HashMap::new()).unwrap();
    assert!(rep.failed.is_empty(), "{:?}", rep);
    assert_eq!(snapshot(&fx.game).unwrap(), before);
    assert!(registry::list(&fx.app).unwrap().is_empty());
}

#[test]
fn clean_folder_round_trip_removes_created_folders() {
    let fx = fixture();
    fs::remove_file(fx.game.join("dxgi.dll")).unwrap();
    fs::remove_file(fx.game.join("OptiScaler.ini")).unwrap();
    let before = snapshot(&fx.game).unwrap();
    let log = Logger::null();
    let (_p, m) = install(&fx, &log);
    assert!(m.created_dirs.iter().any(|d| d == "OptiScaler/plugins"));
    remove(&fx.game.join(MANIFEST_NAME), &fx.app, &log, &HashMap::new()).unwrap();
    assert_eq!(snapshot(&fx.game).unwrap(), before);
}

// ---------- changed file on remove ----------

#[test]
fn changed_file_is_not_deleted_without_a_decision() {
    let fx = fixture();
    let log = Logger::null();
    install(&fx, &log);
    let mp = fx.game.join(MANIFEST_NAME);
    fs::write(fx.game.join("OptiScaler/plugins/f5low.dll"), b"someone else's build").unwrap();

    let prev = remove_preview(&mp).unwrap();
    assert_eq!(prev.needs_decision, vec!["OptiScaler/plugins/f5low.dll".to_string()]);

    let snap = snapshot(&fx.game).unwrap();
    let err = remove(&mp, &fx.app, &log, &HashMap::new()).unwrap_err();
    assert!(matches!(&err, Error::NeedsDecision(v) if v == &vec!["OptiScaler/plugins/f5low.dll".to_string()]));
    assert_eq!(snapshot(&fx.game).unwrap(), snap, "nothing may change before the player decides");

    // Keep: the file stays, everything else goes
    let mut d = HashMap::new();
    d.insert("OptiScaler/plugins/f5low.dll".to_string(), Decision::Keep);
    let rep = remove(&mp, &fx.app, &log, &d).unwrap();
    assert_eq!(rep.kept, vec!["OptiScaler/plugins/f5low.dll".to_string()]);
    assert_eq!(fs::read(fx.game.join("OptiScaler/plugins/f5low.dll")).unwrap(), b"someone else's build");
    assert!(!fx.game.join("OptiScaler/amd_fidelityfx_loader_dx12.dll").exists());
    assert!(fx.game.join("OptiScaler/plugins").is_dir(), "folder with a kept file stays");
    assert!(rep.notes.iter().any(|n| n.contains("left in place")));
    assert!(!mp.exists());
}

#[test]
fn changed_file_can_be_deleted_by_explicit_choice() {
    let fx = fixture();
    let before = snapshot(&fx.game).unwrap();
    let log = Logger::null();
    install(&fx, &log);
    let mp = fx.game.join(MANIFEST_NAME);
    fs::write(fx.game.join("dxgi.dll"), b"patched by user").unwrap();
    let mut d = HashMap::new();
    d.insert("dxgi.dll".to_string(), Decision::Delete);
    remove(&mp, &fx.app, &log, &d).unwrap();
    assert_eq!(snapshot(&fx.game).unwrap(), before);
}

#[test]
fn modified_ini_counts_as_changed() {
    let fx = fixture();
    let log = Logger::null();
    install(&fx, &log);
    // the player saves their own settings from the menu
    let p = fx.game.join("OptiScaler.ini");
    let mut b = fs::read(&p).unwrap();
    b.extend_from_slice(b"X=1\r\n");
    fs::write(&p, b).unwrap();
    let mp = fx.game.join(MANIFEST_NAME);
    let prev = remove_preview(&mp).unwrap();
    assert!(prev.needs_decision.is_empty(), "the ini never asks");
    assert!(prev.files.iter().any(|f| f.path == "OptiScaler.ini" && f.state == remove::FileState::Modified));
}

// ---------- junctions ----------

#[test]
fn junction_in_game_folder_is_not_written_through_nor_followed() {
    let fx = fixture();
    let shared = fx.game.parent().unwrap().join("shared_luts");
    fs::create_dir_all(&shared).unwrap();
    fs::write(shared.join("mine.cube"), b"central lut").unwrap();
    fs::create_dir_all(fx.game.join("OptiScaler")).unwrap();
    mklink_junction(&fx.game.join("OptiScaler").join("LUTs"), &shared);
    let before = snapshot(&fx.game).unwrap();
    let shared_before = snapshot(&shared).unwrap();

    let log = Logger::null();
    let (plan, m) = install(&fx, &log);
    assert!(plan.left_out.iter().any(|s| s.path == "OptiScaler/LUTs/identity.cube"));
    assert!(!m.entries.iter().any(|e| e.path().starts_with("OptiScaler/LUTs")));
    assert_eq!(snapshot(&shared).unwrap(), shared_before, "files were written through the junction");

    remove(&fx.game.join(MANIFEST_NAME), &fx.app, &log, &HashMap::new()).unwrap();
    assert_eq!(snapshot(&fx.game).unwrap(), before);
    assert_eq!(snapshot(&shared).unwrap(), shared_before);
}

#[test]
fn junction_added_later_inside_our_folder_is_left_alone() {
    let fx = fixture();
    let log = Logger::null();
    let (_p, _m) = install(&fx, &log);
    let shared = fx.game.parent().unwrap().join("shared_other");
    fs::create_dir_all(&shared).unwrap();
    fs::write(shared.join("keep.me"), b"precious").unwrap();
    // our folder OptiScaler/plugins now has a junction the player made
    mklink_junction(&fx.game.join("OptiScaler/plugins/extra"), &shared);
    let shared_before = snapshot(&shared).unwrap();

    let rep = remove(&fx.game.join(MANIFEST_NAME), &fx.app, &log, &HashMap::new()).unwrap();
    assert!(rep.failed.is_empty());
    assert_eq!(snapshot(&shared).unwrap(), shared_before, "remove followed the junction");
    assert!(fx.game.join("OptiScaler/plugins/extra").exists(), "the junction itself must stay");
    assert!(rep.notes.iter().any(|n| n.contains("OptiScaler/plugins")));
    assert!(!fx.game.join("OptiScaler/plugins/f5low.dll").exists());
}

// ---------- rollback ----------

#[test]
fn failure_in_the_middle_rolls_everything_back() {
    let fx = fixture();
    let before = snapshot(&fx.game).unwrap();
    let st = stage(&fx, "dxgi.dll");
    let plan = Plan::build(&fx.exe, &st, "dxgi.dll", &settings(), "r").unwrap();
    let n = plan.entries.len();
    for fail_at in [1usize, 4, n - 1] {
        let log = Logger::null();
        let mut f = apply::Faults::default();
        f.before_step = Some(Box::new(move |i: usize, _e: &Entry| -> Result<()> {
            if i == fail_at { Err(Error::Apply("injected failure".into())) } else { Ok(()) }
        }));
        let err = apply::apply_with(&plan, &st, &fx.app, &log, &mut f).unwrap_err();
        assert!(err.to_string().contains("injected"), "{}", err);
        assert_eq!(err.code(), "rolled_back");
        assert_eq!(snapshot(&fx.game).unwrap(), before, "fail_at={}", fail_at);
        assert!(registry::list(&fx.app).unwrap().is_empty());
    }
}

#[test]
fn real_failure_target_is_a_folder_rolls_back() {
    let fx = fixture();
    let before = snapshot(&fx.game).unwrap();
    let st = stage(&fx, "dxgi.dll");
    let plan = Plan::build(&fx.exe, &st, "dxgi.dll", &[], "r").unwrap();
    // After planning, something appears where one of our files goes.
    fs::create_dir_all(fx.game.join("nvngx.dll_dlssnr.dll")).unwrap();
    let mut b = before.clone();
    b.insert("nvngx.dll_dlssnr.dll".into(), "<dir>".into());
    assert!(apply(&plan, &st, &fx.app, &Logger::null()).is_err());
    assert_eq!(snapshot(&fx.game).unwrap(), b);
}

#[test]
fn file_changed_between_plan_and_apply_is_refused() {
    let fx = fixture();
    let st = stage(&fx, "dxgi.dll");
    let plan = Plan::build(&fx.exe, &st, "dxgi.dll", &[], "r").unwrap();
    fs::write(fx.game.join("dxgi.dll"), b"changed after the list was shown").unwrap();
    let snap = snapshot(&fx.game).unwrap();
    assert!(apply(&plan, &st, &fx.app, &Logger::null()).is_err());
    assert_eq!(snapshot(&fx.game).unwrap(), snap);
}

#[test]
fn manifest_is_untrusted() {
    let fx = fixture();
    let log = Logger::null();
    install(&fx, &log);
    let mp = fx.game.join(MANIFEST_NAME);
    let mut v: serde_json::Value = serde_json::from_slice(&fs::read(&mp).unwrap()).unwrap();
    v["entries"][2]["path"] = serde_json::Value::String("..\\..\\outside.txt".into());
    fs::write(&mp, serde_json::to_vec(&v).unwrap()).unwrap();
    assert!(matches!(remove_preview(&mp), Err(Error::BadPath { .. })));
}

#[test]
fn partial_manifest_from_a_crash_can_be_removed() {
    // Simulate a crash: run the first steps, then stop without rolling back (copy the half-done state).
    let fx = fixture();
    let before = snapshot(&fx.game).unwrap();
    let st = stage(&fx, "dxgi.dll");
    let plan = Plan::build(&fx.exe, &st, "dxgi.dll", &settings(), "r").unwrap();
    // A plan cut short after 4 steps and then "crashed": apply the short plan's steps, leave status applying.
    let mut short = plan.clone();
    short.entries.truncate(4);
    let mut m = apply(&short, &st, &fx.app, &Logger::null()).unwrap();
    m.status = "applying".into();
    let mp = fx.game.join(MANIFEST_NAME);
    m.save(&mp).unwrap();
    registry::remove(&fx.app, &mp.display().to_string()).unwrap();
    remove(&mp, &fx.app, &Logger::null(), &HashMap::new()).unwrap();
    assert_eq!(snapshot(&fx.game).unwrap(), before);
}

// =====================================================================================================
// Review fixes
// =====================================================================================================

fn plan_for(fx: &Fx, ini: &[IniSetting]) -> (Plan, StagedPackage) {
    let st = stage(fx, "dxgi.dll");
    let plan = Plan::build(&fx.exe, &st, "dxgi.dll", ini, "r").unwrap();
    (plan, st)
}

fn rewrite_manifest(path: &Path, f: impl FnOnce(&mut serde_json::Value)) {
    let mut v: serde_json::Value = serde_json::from_slice(&fs::read(path).unwrap()).unwrap();
    f(&mut v);
    fs::write(path, serde_json::to_vec(&v).unwrap()).unwrap();
}

// ---- B1: a manifest save failure rolls back like any step failure; folders are recorded before they are made

#[test]
fn b1_manifest_save_failure_at_every_point_rolls_back() {
    let fx = fixture();
    let before = snapshot(&fx.game).unwrap();
    let (plan, st) = plan_for(&fx, &settings());
    let mut n = 1;
    loop {
        let mut f = apply::Faults::default();
        f.fail_save_n = Some(n);
        match apply::apply_with(&plan, &st, &fx.app, &Logger::null(), &mut f) {
            Err(e) => {
                assert_eq!(e.code(), "rolled_back", "save #{}: {}", n, e);
                assert_eq!(snapshot(&fx.game).unwrap(), before, "save #{} left changes", n);
                assert!(registry::list(&fx.app).unwrap().is_empty(), "save #{}", n);
            }
            Ok(_) => {
                // fewer saves than n: the install went through; undo it and stop
                remove(&fx.game.join(MANIFEST_NAME), &fx.app, &Logger::null(), &HashMap::new()).unwrap();
                assert_eq!(snapshot(&fx.game).unwrap(), before);
                break;
            }
        }
        n += 1;
        assert!(n < 200);
    }
    assert!(n > 20, "expected many save points, got {}", n);
    // and a fresh install is possible afterwards
    let (plan, st) = plan_for(&fx, &[]);
    apply(&plan, &st, &fx.app, &Logger::null()).unwrap();
}

// ---- B2: unfinished installs are listed and removable; a broken installs.json never fails an install

#[test]
fn b2_record_exists_from_the_first_step_and_unfinished_install_can_be_removed_from_it() {
    let fx = fixture();
    let before = snapshot(&fx.game).unwrap();
    let (plan, st) = plan_for(&fx, &settings());
    // simulate a crash after 5 steps: apply a cut plan, then reopen the manifest as "applying"
    let mut cut = plan.clone();
    cut.entries.truncate(5);
    let app = fx.app.clone();
    let mut f = apply::Faults::default();
    f.before_step = Some(Box::new(move |i, _| {
        if i == 2 {
            let l = registry::list(&app).unwrap();
            assert_eq!(l.len(), 1, "record must exist before the steps run");
            assert_eq!(l[0].status, "applying");
        }
        Ok(())
    }));
    let mut m = apply::apply_with(&cut, &st, &fx.app, &Logger::null(), &mut f).unwrap();
    m.status = "applying".into();
    m.save(&fx.game.join(MANIFEST_NAME)).unwrap();
    // pretend the final registry update never happened
    let mut rec = registry::list(&fx.app).unwrap().remove(0);
    rec.status = "applying".into();
    registry::add(&fx.app, rec.clone()).unwrap();

    // a new plan is refused with the typed error that names the manifest ...
    let st2 = stage(&fx, "dxgi.dll");
    match Plan::build(&fx.exe, &st2, "dxgi.dll", &[], "r") {
        Err(Error::AlreadyInstalled { manifest_path }) => assert!(manifest_path.ends_with(MANIFEST_NAME)),
        other => panic!("{:?}", other.err()),
    }
    // ... and Remove works from the registry record
    let prev = remove_preview(Path::new(&rec.manifest_path)).unwrap();
    assert!(prev.unfinished);
    remove(Path::new(&rec.manifest_path), &fx.app, &Logger::null(), &HashMap::new()).unwrap();
    assert_eq!(snapshot(&fx.game).unwrap(), before);
    assert!(registry::list(&fx.app).unwrap().is_empty());
}

#[test]
fn b2_broken_installs_json_never_fails_apply_or_list() {
    let fx = fixture();
    fs::create_dir_all(&fx.app.root).unwrap();
    fs::write(fx.app.installs_json(), b"{not json").unwrap();
    let (plan, st) = plan_for(&fx, &[]);
    let m = apply(&plan, &st, &fx.app, &Logger::null()).expect("apply must succeed");
    assert_eq!(m.status, "complete");
    let l = registry::list(&fx.app).unwrap();
    assert_eq!(l.len(), 1);
    assert_eq!(l[0].status, "complete");
    let bad = fs::read_dir(&fx.app.root).unwrap().flatten().any(|e| e.file_name().to_string_lossy().starts_with("installs.json.bad_"));
    assert!(bad, "the broken file is kept aside");
}

#[test]
fn b2_registry_that_cannot_be_written_does_not_fail_apply() {
    let fx = fixture();
    // a folder where installs.json should be: reading and writing it both fail
    fs::create_dir_all(fx.app.installs_json()).unwrap();
    let (plan, st) = plan_for(&fx, &[]);
    assert!(apply(&plan, &st, &fx.app, &Logger::null()).is_ok());
}

#[test]
fn typed_error_codes() {
    let fx = fixture();
    let (plan, st) = plan_for(&fx, &[]);
    let mut f = apply::Faults::default();
    f.before_step = Some(Box::new(|i, _| if i == 3 { Err(Error::Apply("x".into())) } else { Ok(()) }));
    assert_eq!(apply::apply_with(&plan, &st, &fx.app, &Logger::null(), &mut f).unwrap_err().code(), "rolled_back");
    assert_eq!(Error::NeedsDecision(vec![]).code(), "needs_decision");
}

// ---- B3: partial files, and a rollback that cannot finish says so

#[test]
fn b3_write_failure_mid_file_leaves_no_partial_file_and_restores_the_proxy() {
    let fx = fixture();
    let before = snapshot(&fx.game).unwrap();
    let (plan, st) = plan_for(&fx, &[]);
    let mut f = apply::Faults::default();
    f.fail_write_at = Some(10); // the 17-byte dxgi.dll and the ini fail half way
    let err = apply::apply_with(&plan, &st, &fx.app, &Logger::null(), &mut f).unwrap_err();
    assert_eq!(err.code(), "rolled_back");
    assert_eq!(snapshot(&fx.game).unwrap(), before, "no .f5part, no truncated dxgi.dll, old dxgi.dll back");
    assert_eq!(fs::read(fx.game.join("dxgi.dll")).unwrap(), b"old dxgi from another tool");
}

#[test]
fn b3_rollback_that_cannot_put_a_backup_back_is_reported_and_keeps_the_record() {
    let fx = fixture();
    let (plan, st) = plan_for(&fx, &[]);
    let game = fx.game.clone();
    let mut f = apply::Faults::default();
    // At the third step (after both backups) someone drops a file where the ini was, then a step fails.
    f.before_step = Some(Box::new(move |i, _| {
        if i == 2 {
            fs::write(game.join("OptiScaler.ini"), b"appeared meanwhile").unwrap();
            return Err(Error::Apply("injected".into()));
        }
        Ok(())
    }));
    let err = apply::apply_with(&plan, &st, &fx.app, &Logger::null(), &mut f).unwrap_err();
    assert_eq!(err.code(), "rollback_incomplete", "{}", err);
    assert!(fx.game.join(MANIFEST_NAME).is_file(), "manifest stays so Remove can finish");
    assert_eq!(registry::list(&fx.app).unwrap().len(), 1);
}

// ---- S1: write-ahead; Remove handles the step that was in flight

fn crash_fixture(fx: &Fx, steps_done: usize) -> (Plan, StagedPackage, PathBuf) {
    let (plan, st) = plan_for(fx, &settings());
    let mut cut = plan.clone();
    cut.entries.truncate(steps_done);
    let mut m = apply(&cut, &st, &fx.app, &Logger::null()).unwrap();
    m.status = "applying".into();
    m.pending = Some(plan.entries[steps_done].clone());
    let mp = fx.game.join(MANIFEST_NAME);
    m.save(&mp).unwrap();
    (plan, st, mp)
}

#[test]
fn s1_pending_add_with_part_file_and_with_landed_file_is_cleaned() {
    for landed in [false, true] {
        let fx = fixture();
        let before = snapshot(&fx.game).unwrap();
        let (plan, st, mp) = crash_fixture(&fx, 2); // both backups done, the first Add is in flight
        let Entry::Add { path, source, .. } = &plan.entries[2] else { panic!() };
        if landed {
            fs::copy(st.path_of(source), fx.game.join(path)).unwrap();
        } else {
            fs::write(fx.game.join(format!("{}.f5part", path)), b"half a file").unwrap();
        }
        remove(&mp, &fx.app, &Logger::null(), &HashMap::new()).unwrap();
        assert_eq!(snapshot(&fx.game).unwrap(), before, "landed={}", landed);
    }
}

#[test]
fn s1_pending_add_with_foreign_file_at_the_target_is_not_deleted() {
    let steps = {
        let fx = fixture();
        crash_fixture(&fx, 2).0.entries
    };
    let mut seen = (false, false);
    for (i, e) in steps.iter().enumerate() {
        let Entry::Add { path, .. } = e else { continue };
        let is_ini = path == "OptiScaler.ini";
        if if is_ini { std::mem::replace(&mut seen.0, true) } else { std::mem::replace(&mut seen.1, true) } {
            continue;
        }
        let fx = fixture();
        let (_plan, _st, mp) = crash_fixture(&fx, i);
        let full = fx.game.join(path);
        fs::create_dir_all(full.parent().unwrap()).unwrap();
        fs::write(&full, b"not what we were writing").unwrap();
        let rep = remove(&mp, &fx.app, &Logger::null(), &HashMap::new()).unwrap();
        // an ini gets out of the way of the original, like any ini the player changed
        let kept = if is_ini { fx.game.join("OptiScaler.ini.f5kept") } else { full.clone() };
        assert_eq!(fs::read(kept).unwrap(), b"not what we were writing", "{}", path);
        if is_ini {
            assert_ne!(fs::read(&full).unwrap(), b"not what we were writing");
        }
        assert!(rep.notes.iter().any(|n| n.contains(if is_ini { ".f5kept" } else { "left alone" })), "{}: {:?}", path, rep.notes);
    }
    assert_eq!(seen, (true, true));
}

#[test]
fn s1_pending_backup_whose_rename_landed_is_put_back() {
    let fx = fixture();
    let before = snapshot(&fx.game).unwrap();
    let (plan, _st, mp) = crash_fixture(&fx, 0);
    let Entry::Backup { path, backup_path, .. } = &plan.entries[0] else { panic!() };
    fs::create_dir_all(fx.game.join(backup_path).parent().unwrap()).unwrap();
    fs::rename(fx.game.join(path), fx.game.join(backup_path)).unwrap();
    // the crashed install had recorded these folders before creating them
    rewrite_manifest(&mp, |v| {
        let stamp_dir = backup_path.rsplit_once('/').unwrap().0.to_string();
        v["created_dirs"] = serde_json::json!(["OptiScaler-F5 Backup", stamp_dir]);
    });
    remove(&mp, &fx.app, &Logger::null(), &HashMap::new()).unwrap();
    assert_eq!(snapshot(&fx.game).unwrap(), before);
}

#[test]
fn s1_pending_backup_whose_rename_never_happened_is_a_quiet_no_op() {
    let fx = fixture();
    let before = snapshot(&fx.game).unwrap();
    let (_plan, _st, mp) = crash_fixture(&fx, 0);
    let rep = remove(&mp, &fx.app, &Logger::null(), &HashMap::new()).unwrap();
    assert!(rep.failed.is_empty() && rep.notes.is_empty(), "{:?}", rep);
    assert_eq!(snapshot(&fx.game).unwrap(), before);
}

#[test]
fn s1_pending_ini_edit_that_landed_is_not_reported_as_changed() {
    let fx = fixture();
    let before = snapshot(&fx.game).unwrap();
    let (plan, _st, mp) = crash_fixture(&fx, 10); // 2 backups + 8 adds done, first ini edit in flight
    let Entry::IniSet { section, key, value, .. } = &plan.entries[10] else { panic!() };
    let p = fx.game.join("OptiScaler.ini");
    let edited = ini::set_value(&fs::read(&p).unwrap(), section, key, value).unwrap();
    fs::write(&p, edited).unwrap();
    assert!(remove_preview(&mp).unwrap().needs_decision.is_empty());
    let rep = remove(&mp, &fx.app, &Logger::null(), &HashMap::new()).unwrap();
    assert!(rep.kept.is_empty(), "{:?}", rep);
    assert_eq!(snapshot(&fx.game).unwrap(), before);
}

// ---- S2 / S3: the manifest is not trusted

#[test]
fn s2_forged_manifest_cannot_name_files_outside_what_we_install() {
    let fx = fixture();
    install(&fx, &Logger::null());
    let mp = fx.game.join(MANIFEST_NAME);
    let good = fs::read(&mp).unwrap();
    let h = hashing::sha256_file(&fx.exe).unwrap();
    let forged: Vec<serde_json::Value> = vec![
        serde_json::json!({"kind":"add","path":"Game.exe","sha256":h,"size":3,"source":"OptiScaler.dll"}),
        serde_json::json!({"kind":"add","path":"data/pak.bin","sha256":h,"size":3,"source":"x"}),
        serde_json::json!({"kind":"add","path":MANIFEST_NAME,"sha256":h,"size":3,"source":"x"}),
        serde_json::json!({"kind":"ini_set","path":"data/pak.bin","section":"a","key":"b","value":"c","before_sha256":h,"after_sha256":h}),
        serde_json::json!({"kind":"backup","path":"dxgi.dll","backup_path":"data/pak.bin","crc32":"00000000","sha256":h}),
        serde_json::json!({"kind":"backup","path":"data/pak.bin","backup_path":"data/pak.bin.f5bak_00000000","crc32":"00000000","sha256":h}),
    ];
    for e in forged {
        fs::write(&mp, &good).unwrap();
        rewrite_manifest(&mp, |v| v["entries"].as_array_mut().unwrap().push(e.clone()));
        assert!(matches!(remove_preview(&mp), Err(Error::BadPath { .. })), "{}", e);
        assert!(remove(&mp, &fx.app, &Logger::null(), &HashMap::new()).is_err());
        assert!(fx.exe.exists() && fx.game.join("data/pak.bin").exists());
    }
    fs::write(&mp, &good).unwrap();
    rewrite_manifest(&mp, |v| v["created_dirs"].as_array_mut().unwrap().push("data".into()));
    assert!(matches!(remove_preview(&mp), Err(Error::BadPath { .. })));
}

#[test]
fn s3_only_the_manifest_file_name_is_accepted() {
    let fx = fixture();
    install(&fx, &Logger::null());
    let other = fx.game.join("data").join("any.json");
    fs::copy(fx.game.join(MANIFEST_NAME), &other).unwrap();
    assert!(remove_preview(&other).is_err());
    assert!(remove(&other, &fx.app, &Logger::null(), &HashMap::new()).is_err());
    assert!(Manifest::load(&other).is_err());
}

// ---- S4: staging

#[test]
fn s4_failed_staging_leaves_no_folder_and_never_deletes_a_foreign_one() {
    let fx = fixture();
    // corrupt the stored bytes of one file so its CRC check fails while unpacking
    let bad = fx.zip.with_file_name("corrupt.zip");
    let mut z = zip::ZipWriter::new(fs::File::create(&bad).unwrap());
    let o = zip::write::SimpleFileOptions::default().compression_method(zip::CompressionMethod::Stored);
    z.start_file("OptiScaler.dll", o).unwrap();
    z.write_all(b"MZ-new-optiscaler").unwrap();
    z.finish().unwrap();
    let mut b = fs::read(&bad).unwrap();
    let pos = b.windows(17).position(|w| w == b"MZ-new-optiscaler").unwrap();
    b[pos] ^= 0xFF;
    fs::write(&bad, &b).unwrap();
    let pkg = Package::open(&bad).unwrap();
    let dir = fx.staging.with_extension("bad");
    assert!(pkg.stage(&dir, |_| true).is_err());
    assert!(!dir.exists(), "half-unpacked staging folder must be removed");
    // an existing folder is refused and left alone
    let keep = fx.staging.with_extension("keep");
    fs::create_dir_all(&keep).unwrap();
    fs::write(keep.join("x"), b"x").unwrap();
    assert!(Package::open(&fx.zip).unwrap().stage(&keep, |_| true).is_err());
    assert!(keep.join("x").exists());
}

#[test]
fn s4_staging_root_can_be_emptied() {
    let fx = fixture();
    fs::create_dir_all(fx.app.staging().join("s1")).unwrap();
    fs::write(fx.app.staging().join("s1").join("f"), b"x").unwrap();
    fx.app.clear_staging();
    assert!(!fx.app.staging().join("s1").exists());
}

// ---- S5: Remove keeps the player's work

#[test]
fn s5_saved_ini_is_kept_as_f5kept_and_the_earlier_ini_comes_back() {
    let fx = fixture();
    let before = snapshot(&fx.game).unwrap();
    install(&fx, &Logger::null());
    let p = fx.game.join("OptiScaler.ini");
    fs::write(&p, b"[Menu]\r\nScale=1.7\r\n").unwrap(); // the player saved settings from the menu
    let rep = remove(&fx.game.join(MANIFEST_NAME), &fx.app, &Logger::null(), &HashMap::new()).unwrap();
    assert!(rep.failed.is_empty(), "{:?}", rep);
    assert_eq!(fs::read(fx.game.join("OptiScaler.ini.f5kept")).unwrap(), b"[Menu]\r\nScale=1.7\r\n");
    assert_eq!(fs::read(&p).unwrap(), b"[Menu]\r\nShortcutKey=0x24\r\n", "their earlier ini is back");
    // everything else is exactly as before
    let mut after = snapshot(&fx.game).unwrap();
    after.remove("OptiScaler.ini.f5kept");
    assert_eq!(after, before);
}

#[test]
fn s5_kept_proxy_is_moved_aside_so_the_backup_can_return() {
    let fx = fixture();
    install(&fx, &Logger::null());
    fs::write(fx.game.join("dxgi.dll"), b"patched by user").unwrap();
    let mut d = HashMap::new();
    d.insert("dxgi.dll".to_string(), Decision::Keep);
    let rep = remove(&fx.game.join(MANIFEST_NAME), &fx.app, &Logger::null(), &d).unwrap();
    assert!(rep.failed.is_empty(), "{:?}", rep);
    assert_eq!(fs::read(fx.game.join("dxgi.dll.f5kept")).unwrap(), b"patched by user");
    assert_eq!(fs::read(fx.game.join("dxgi.dll")).unwrap(), b"old dxgi from another tool");
    assert!(!fx.game.join(MANIFEST_NAME).exists());
}

#[test]
fn s5_preview_lists_files_that_are_not_ours_in_our_folders() {
    let fx = fixture();
    install(&fx, &Logger::null());
    fs::write(fx.game.join("OptiScaler/OptiScaler.log"), b"log").unwrap();
    fs::write(fx.game.join("OptiScaler/plugins/f5low.ini"), b"ini").unwrap();
    let prev = remove_preview(&fx.game.join(MANIFEST_NAME)).unwrap();
    assert_eq!(prev.foreign, vec!["OptiScaler/OptiScaler.log".to_string(), "OptiScaler/plugins/f5low.ini".to_string()]);
    let rep = remove(&fx.game.join(MANIFEST_NAME), &fx.app, &Logger::null(), &HashMap::new()).unwrap();
    assert!(rep.failed.is_empty());
    assert!(fx.game.join("OptiScaler/OptiScaler.log").exists(), "not ours, stays");
    assert!(rep.notes.iter().any(|n| n.contains("OptiScaler/plugins") || n.contains("OptiScaler ")));
}

#[test]
fn second_remove_after_a_partial_one_does_not_report_a_missing_backup() {
    let fx = fixture();
    let before = snapshot(&fx.game).unwrap();
    install(&fx, &Logger::null());
    let mp = fx.game.join(MANIFEST_NAME);
    let manifest = fs::read(&mp).unwrap();
    remove(&mp, &fx.app, &Logger::null(), &HashMap::new()).unwrap();
    // as if deleting the manifest had failed the first time: everything else is already undone
    fs::write(&mp, manifest).unwrap();
    let again = remove(&mp, &fx.app, &Logger::null(), &HashMap::new()).unwrap();
    assert!(again.failed.is_empty() && !again.notes.iter().any(|n| n.contains("missing")), "{:?}", again.notes);
    assert_eq!(snapshot(&fx.game).unwrap(), before);
}

// ---- S6: unsuitable game folders

#[test]
fn s6_game_folder_judgement() {
    let win = Path::new("C:\\Windows");
    let prof = Path::new("C:\\Users\\Jan");
    for bad in ["C:\\Windows", "C:\\Windows\\System32", "c:\\windows\\system32\\drivers", "C:\\Users\\Jan", "C:\\"] {
        assert!(matches!(plan::judge_game_dir(Path::new(bad), Some(win), Some(prof)), Err(Error::Refused(_))), "{}", bad);
    }
    for ok in ["C:\\Program Files\\Game", "C:\\Users\\Jan\\Games\\X", "D:\\Games\\Y", "C:\\WindowsGames\\Z"] {
        assert!(plan::judge_game_dir(Path::new(ok), Some(win), Some(prof)).unwrap().is_empty(), "{}", ok);
    }
    for warn in ["C:\\Users\\Jan\\Downloads\\Game", "C:\\Users\\Jan\\Desktop"] {
        assert_eq!(plan::judge_game_dir(Path::new(warn), Some(win), Some(prof)).unwrap().len(), 1, "{}", warn);
    }
}

// ---- S7 + nits

#[test]
fn s7_concurrent_atomic_writes_do_not_collide() {
    let tmp = tempfile::tempdir().unwrap();
    let p = tmp.path().join("x.json");
    let hs: Vec<_> = (0..8)
        .map(|i| {
            let p = p.clone();
            std::thread::spawn(move || {
                for _ in 0..50 {
                    manifest::write_atomic(&p, format!("{{\"w\":{}}}", i).as_bytes()).unwrap();
                }
            })
        })
        .collect();
    for h in hs { h.join().unwrap(); }
    assert!(fs::read_dir(tmp.path()).unwrap().count() == 1, "no temp files left");
}

#[test]
fn nit_rename_never_replaces() {
    let tmp = tempfile::tempdir().unwrap();
    let (a, b) = (tmp.path().join("a"), tmp.path().join("b"));
    fs::write(&a, b"A").unwrap();
    fs::write(&b, b"B").unwrap();
    assert!(paths::rename_no_replace(&a, &b).is_err());
    assert_eq!((fs::read(&a).unwrap(), fs::read(&b).unwrap()), (b"A".to_vec(), b"B".to_vec()));
    fs::remove_file(&b).unwrap();
    paths::rename_no_replace(&a, &b).unwrap();
    assert!(!a.exists() && b.exists());
}

#[test]
fn nit_more_reserved_names() {
    for n in ["CONIN$", "conout$", "OptiScaler/COM\u{b9}.txt", "LPT\u{b2}", "lpt\u{b3}.dll", "NUL .txt", "x/COM1"] {
        assert!(paths::check_rel(n).is_err(), "{}", n);
    }
    assert!(paths::check_rel("OptiScaler/console.dll").is_ok());
}

#[test]
fn nit_second_apply_on_the_same_folder_is_locked_out() {
    let fx = fixture();
    let (plan, st) = plan_for(&fx, &[]);
    apply(&plan, &st, &fx.app, &Logger::null()).unwrap();
    let snap = snapshot(&fx.game).unwrap();
    // a second app instance with the same (older) plan
    assert!(matches!(apply(&plan, &st, &fx.app, &Logger::null()), Err(Error::AlreadyInstalled { .. })));
    assert_eq!(snapshot(&fx.game).unwrap(), snap);
}

#[test]
fn nit_remove_is_refused_while_the_game_runs() {
    let fx = fixture();
    install(&fx, &Logger::null());
    // make the fixture exe a real program that keeps running for a while
    let ping = Path::new("C:\\Windows\\System32\\PING.EXE");
    fs::remove_file(&fx.exe).unwrap();
    fs::copy(ping, &fx.exe).unwrap();
    let mut child = std::process::Command::new(&fx.exe).args(["-n", "30", "127.0.0.1"]).stdout(std::process::Stdio::null()).spawn().unwrap();
    std::thread::sleep(std::time::Duration::from_millis(500));
    let mp = fx.game.join(MANIFEST_NAME);
    assert!(remove_preview(&mp).unwrap().game_running);
    let err = remove(&mp, &fx.app, &Logger::null(), &HashMap::new()).unwrap_err();
    assert_eq!(err.code(), "game_running");
    assert!(mp.exists() && fx.game.join("dxgi.dll").exists(), "nothing changed");
    child.kill().unwrap();
    child.wait().unwrap();
    assert!(!remove_preview(&mp).unwrap().game_running);
    remove(&mp, &fx.app, &Logger::null(), &HashMap::new()).unwrap();
}

#[test]
fn licences_go_into_our_own_folder() {
    let fx = fixture();
    let (plan, _st) = plan_for(&fx, &[]);
    let paths_: Vec<&str> = plan.entries.iter().map(|e| e.path()).collect();
    assert!(paths_.contains(&"OptiScaler/Licenses/third_party.txt") && paths_.contains(&"OptiScaler/Licenses/LICENSE"));
    assert!(!paths_.iter().any(|p| p.starts_with("Licenses/")));
}

#[test]
fn logger_names_one_file_per_session() {
    let fx = fixture();
    let log = Logger::to_app_dir(&fx.app);
    log.line("X", "y", "");
    let name = log.path().unwrap().file_name().unwrap().to_string_lossy().to_string();
    assert!(name.len() == "2026-12-09_131500.log".len() && name.ends_with(".log") && name.contains('_'), "{}", name);
}

// ---- progress callbacks (install and remove)

#[test]
fn progress_reports_every_step_once_in_order_for_install_and_remove() {
    let fx = fixture();
    let (plan, st) = plan_for(&fx, &settings());
    let seen = std::rc::Rc::new(std::cell::RefCell::new(Vec::<Progress>::new()));
    let s2 = seen.clone();
    // Faults holds a non-Send box, so the callback may share an Rc on this thread
    let m = apply::apply_progress(&plan, &st, &fx.app, &Logger::null(), move |p| s2.borrow_mut().push(p.clone())).unwrap();
    let v = seen.borrow().clone();
    assert_eq!(v.len(), plan.entries.len());
    for (i, p) in v.iter().enumerate() {
        assert_eq!((p.done, p.total), (i + 1, plan.entries.len()));
        assert_eq!(p.path, m.entries[i].path());
    }
    assert!(v.iter().any(|p| p.tag == "BACKUP") && v.iter().any(|p| p.tag == "ADD") && v.iter().any(|p| p.tag == "INI"));

    let mut r = Vec::<Progress>::new();
    remove_progress(&fx.game.join(MANIFEST_NAME), &fx.app, &Logger::null(), &HashMap::new(), &mut |p| r.push(p.clone())).unwrap();
    assert!(!r.is_empty());
    assert_eq!(r.last().unwrap().done, r.last().unwrap().total, "bar ends full");
    assert!(r.iter().enumerate().all(|(i, p)| p.done == i + 1));
    assert!(r.iter().any(|p| p.tag == "RESTORE") && r.iter().any(|p| p.tag == "DELETE"));
}

// ---------- release folder (the setup ships inside the zip) ----------

fn extracted(fx: &Fx) -> PathBuf {
    let dir = fx._tmp.path().join("release-folder");
    zip::ZipArchive::new(fs::File::open(&fx.zip).unwrap()).unwrap().extract(&dir).unwrap();
    dir
}

fn plan_json(fx: &Fx, pkg: &Package, name: &str) -> (String, StagedPackage) {
    let st = pkg.stage(&fx._tmp.path().join(name), |n| matches!(mapping::map_entry(n, "dxgi.dll"), mapping::Mapped::Install(_))).unwrap();
    let plan = Plan::build(&fx.exe, &st, "dxgi.dll", &settings(), "test-release").unwrap();
    // the zip lists files in its own order, a folder alphabetically: compare the skipped list sorted
    let mut v = serde_json::to_value(&plan).unwrap();
    v["not_installed"].as_array_mut().unwrap().sort_by_key(|x| x["path"].as_str().unwrap().to_string());
    // the backup folder is named after the second the plan was made in: two plans may straddle one
    let mut s = v.to_string();
    for (i, _) in v.to_string().match_indices("OptiScaler-F5 Backup/") {
        let at = i + "OptiScaler-F5 Backup/".len();
        s.replace_range(at..at + "2026-01-01_000000".len(), "2026-01-01_000000");
    }
    (s, st)
}

#[test]
fn folder_source_gives_the_same_plan_as_the_zip() {
    let fx = fixture();
    let dir = extracted(&fx);
    let (zip_plan, zst) = plan_json(&fx, &Package::open(&fx.zip).unwrap(), "st_zip");
    let (dir_plan, fst) = plan_json(&fx, &Package::open_folder(&dir).unwrap(), "st_dir");
    assert_eq!(zip_plan, dir_plan);
    let mut a: Vec<_> = zst.files.iter().map(|f| (f.zip_path.clone(), f.sha256.clone(), f.size)).collect();
    let mut b: Vec<_> = fst.files.iter().map(|f| (f.zip_path.clone(), f.sha256.clone(), f.size)).collect();
    a.sort();
    b.sort();
    assert_eq!(a, b);
    // and the staged copy installs and removes like any other
    let log = Logger::null();
    let plan = Plan::build(&fx.exe, &fst, "dxgi.dll", &settings(), "test-release").unwrap();
    let m = apply(&plan, &fst, &fx.app, &log).unwrap();
    assert!(fx.game.join("OptiScaler/plugins/f5low.dll").is_file());
    assert!(!fx.game.join("README.md").exists());
    let _ = m;
    // the release folder itself is untouched
    assert!(dir.join("OptiScaler.dll").is_file());
}

#[test]
fn setup_exe_in_the_release_is_listed_as_not_installed() {
    let fx = fixture();
    let dir = extracted(&fx);
    fs::write(dir.join("OptiScaler-F5 Setup.exe"), b"MZ setup").unwrap();
    fs::write(dir.join("optiscaler-f5-setup (1).EXE"), b"MZ setup copy").unwrap();
    let (json, st) = plan_json(&fx, &Package::open_folder(&dir).unwrap(), "st_exe");
    assert!(st.files.iter().all(|f| !f.zip_path.to_ascii_lowercase().contains("setup")));
    assert!(json.contains("OptiScaler-F5 Setup.exe") && json.contains("this setup program"), "{}", json);
    assert!(!json.contains("\"add\",\"path\":\"OptiScaler-F5 Setup.exe\""));
}

#[test]
fn junction_inside_the_release_folder_is_refused() {
    let fx = fixture();
    let dir = extracted(&fx);
    let outside = fx._tmp.path().join("outside");
    fs::create_dir_all(&outside).unwrap();
    fs::write(outside.join("secret.dll"), b"s").unwrap();
    let link = dir.join("OptiScaler").join("linked");
    let ok = std::process::Command::new("cmd")
        .args(["/C", "mklink", "/J"])
        .arg(link.to_string_lossy().replace('/', "\\"))
        .arg(outside.to_string_lossy().replace('/', "\\"))
        .output()
        .map(|o| o.status.success())
        .unwrap_or(false);
    if !ok {
        eprintln!("skipped: could not create a junction here");
        return;
    }
    let err = Package::open_folder(&dir).unwrap_err();
    assert!(matches!(err, Error::UnsafeEntry { .. }), "{:?}", err);
    assert!(outside.join("secret.dll").is_file());
}

#[test]
fn folder_with_a_bad_name_is_refused() {
    let fx = fixture();
    let dir = extracted(&fx);
    // a name Windows allows through the \?\ prefix but check_rel refuses (trailing dot)
    let bad = format!(r"\\?\{}",dir.join("OptiScaler").join("evil.dll.").display().to_string().replace('/', "\\"));
    if fs::write(&bad, b"x").is_err() {
        eprintln!("skipped: could not create the odd name");
        return;
    }
    assert!(matches!(Package::open_folder(&dir).unwrap_err(), Error::UnsafeEntry { .. }));
}

#[test]
fn release_folder_detection() {
    let fx = fixture();
    let dir = extracted(&fx);
    let d = release::detect_in(&dir, None);
    assert_eq!(d.kind, release::Kind::Release);
    fs::remove_file(dir.join("OptiScaler.ini")).unwrap();
    assert_eq!(release::detect_in(&dir, None).kind, release::Kind::NoRelease);
    assert_eq!(release::detect_in(&dir, Some(fx._tmp.path())).kind, release::Kind::NoRelease); // temp alone is not enough
}

// ---------- backup folder + choices for existing files ----------

/// The fixture game folder with an older OptiScaler-F5 style set of files already in it.
fn fx_with_existing(fx: &Fx) {
    fs::create_dir_all(fx.game.join("OptiScaler/plugins")).unwrap();
    fs::write(fx.game.join("OptiScaler/plugins/f5low.dll"), b"older f5low").unwrap();
    fs::write(fx.game.join("nvngx.dll_dlssnr.dll"), b"older forwarder").unwrap();
}

fn choices(pairs: &[(&str, Choice)]) -> HashMap<String, Choice> {
    pairs.iter().map(|(p, c)| (p.to_string(), *c)).collect()
}

fn build_with(fx: &Fx, st: &StagedPackage, c: &HashMap<String, Choice>) -> Plan {
    Plan::build_with(&fx.exe, st, "dxgi.dll", &settings(), "r", c).unwrap()
}

#[test]
fn backups_go_to_the_backup_folder_at_the_game_root_keeping_subpaths() {
    let fx = fixture();
    fx_with_existing(&fx);
    let st = stage(&fx, "dxgi.dll");
    let plan = build_with(&fx, &st, &choices(&[("OptiScaler.ini", Choice::Replace)]));
    let log = Logger::null();
    let m = apply(&plan, &st, &fx.app, &log).unwrap();
    let b = fx.game.join("OptiScaler-F5 Backup");
    let stamp = fs::read_dir(&b).unwrap().next().unwrap().unwrap().path();
    assert!(manifest::backup_stamp_ok(&stamp.file_name().unwrap().to_string_lossy()));
    assert_eq!(fs::read(stamp.join("OptiScaler/plugins/f5low.dll")).unwrap(), b"older f5low");
    assert_eq!(fs::read(stamp.join("dxgi.dll")).unwrap(), b"old dxgi from another tool");
    assert_eq!(fs::read(stamp.join("nvngx.dll_dlssnr.dll")).unwrap(), b"older forwarder");
    assert!(stamp.join("README.txt").is_file());
    assert_eq!(m.entries.iter().filter(|e| matches!(e, Entry::Backup { .. })).count(), 4);
    // no old-style files beside the originals
    assert!(fs::read_dir(&fx.game).unwrap().flatten().all(|e| !e.file_name().to_string_lossy().contains("f5bak")));
}

#[test]
fn keep_all_leaves_existing_files_untouched_and_out_of_the_manifest() {
    let fx = fixture();
    fx_with_existing(&fx);
    let before = snapshot(&fx.game).unwrap();
    let st = stage(&fx, "dxgi.dll");
    let keep: Vec<(&str, Choice)> = ["dxgi.dll", "OptiScaler.ini", "nvngx.dll_dlssnr.dll", "OptiScaler/plugins/f5low.dll"].iter().map(|p| (*p, Choice::Keep)).collect();
    let plan = build_with(&fx, &st, &choices(&keep));
    assert_eq!(plan.existing.len(), 4);
    assert!(plan.existing.iter().all(|e| e.choice == Choice::Keep));
    assert!(plan.existing.iter().any(|e| e.is_proxy && e.path == "dxgi.dll"));
    assert!(!plan.entries.iter().any(|e| matches!(e, Entry::Backup { .. })));
    let m = apply(&plan, &st, &fx.app, &Logger::null()).unwrap();
    for (p, _) in &keep {
        assert!(!m.entries.iter().any(|e| e.path() == *p), "{} in manifest", p);
    }
    for p in ["dxgi.dll", "OptiScaler.ini", "nvngx.dll_dlssnr.dll", "OptiScaler/plugins/f5low.dll"] {
        assert_eq!(snapshot(&fx.game).unwrap()[p], before[p], "{} changed", p);
    }
    assert!(!fx.game.join("OptiScaler-F5 Backup").exists());
    // the other files of the release were still installed, and Remove brings everything back
    assert!(fx.game.join("OptiScaler/LUTs/identity.cube").is_file());
    let rep = remove(&fx.game.join(MANIFEST_NAME), &fx.app, &Logger::null(), &HashMap::new()).unwrap();
    assert!(rep.failed.is_empty(), "{:?}", rep);
    assert_eq!(snapshot(&fx.game).unwrap(), before);
}

#[test]
fn defaults_keep_an_existing_ini_and_replace_the_rest() {
    let fx = fixture();
    fx_with_existing(&fx);
    let st = stage(&fx, "dxgi.dll");
    let plan = build_with(&fx, &st, &HashMap::new());
    for e in &plan.existing {
        let want = if e.path == "OptiScaler.ini" { Choice::Keep } else { Choice::Replace };
        assert_eq!(e.choice, want, "{}", e.path);
    }
    // keeping the ini means the asked-for ini settings are not written either
    assert!(!plan.entries.iter().any(|e| matches!(e, Entry::IniSet { .. })));
}

#[test]
fn mixed_choices_round_trip_and_keep_the_players_ini_bytes() {
    let fx = fixture();
    fx_with_existing(&fx);
    let before = snapshot(&fx.game).unwrap();
    let st = stage(&fx, "dxgi.dll");
    let plan = build_with(&fx, &st, &choices(&[("nvngx.dll_dlssnr.dll", Choice::Keep)]));
    let m = apply(&plan, &st, &fx.app, &Logger::null()).unwrap();
    assert_eq!(fs::read(fx.game.join("OptiScaler.ini")).unwrap(), b"[Menu]\r\nShortcutKey=0x24\r\n");
    assert_eq!(fs::read(fx.game.join("nvngx.dll_dlssnr.dll")).unwrap(), b"older forwarder");
    assert_eq!(fs::read(fx.game.join("dxgi.dll")).unwrap(), b"MZ-new-optiscaler");
    assert_eq!(fs::read(fx.game.join("OptiScaler/plugins/f5low.dll")).unwrap(), b"f5low");
    assert!(m.entries.iter().all(|e| e.path() != "OptiScaler.ini" && e.path() != "nvngx.dll_dlssnr.dll"));
    let prev = remove_preview(&fx.game.join(MANIFEST_NAME)).unwrap();
    assert!(prev.foreign.is_empty(), "{:?}", prev.foreign);
    let rep = remove(&fx.game.join(MANIFEST_NAME), &fx.app, &Logger::null(), &HashMap::new()).unwrap();
    assert!(rep.failed.is_empty(), "{:?}", rep);
    assert_eq!(snapshot(&fx.game).unwrap(), before);
}

#[test]
fn old_style_f5bak_manifest_can_still_be_removed() {
    let fx = fixture();
    let g = &fx.game;
    let before_game = snapshot(g).unwrap();
    // an install made by the earlier version: backup beside the file, `.f5bak_<CRC32>`
    let old = b"old dxgi from another tool";
    let crc = format!("{:08X}", crc32fast::hash(old));
    fs::rename(g.join("dxgi.dll"), g.join(format!("dxgi.dll.f5bak_{}", crc))).unwrap();
    fs::write(g.join("dxgi.dll"), b"MZ-new-optiscaler").unwrap();
    let sha = |b: &[u8]| hashing::sha256_bytes(b);
    let manifest = serde_json::json!({
        "version": 1, "status": "complete", "app_version": "0.1.0", "release": "v0", "installed_at": "2026-12-01T00:00:00Z",
        "exe": "Game.exe", "proxy_name": "dxgi.dll", "game_dir": g.display().to_string(), "created_dirs": [],
        "entries": [
            {"kind":"backup","path":"dxgi.dll","backup_path":format!("dxgi.dll.f5bak_{}", crc),"crc32":crc,"sha256":sha(old)},
            {"kind":"add","path":"dxgi.dll","sha256":sha(b"MZ-new-optiscaler"),"size":17,"source":"OptiScaler.dll"}
        ]
    });
    let mp = g.join(MANIFEST_NAME);
    fs::write(&mp, serde_json::to_vec(&manifest).unwrap()).unwrap();
    let rep = remove(&mp, &fx.app, &Logger::null(), &HashMap::new()).unwrap();
    assert!(rep.failed.is_empty(), "{:?}", rep);
    assert_eq!(snapshot(g).unwrap(), before_game);
}

#[test]
fn rollback_after_moves_into_the_backup_folder_restores_everything() {
    let fx = fixture();
    fx_with_existing(&fx);
    let before = snapshot(&fx.game).unwrap();
    let st = stage(&fx, "dxgi.dll");
    let plan = build_with(&fx, &st, &choices(&[("OptiScaler.ini", Choice::Replace)]));
    let n = plan.entries.len();
    for fail_at in 0..n {
        let mut f = apply::Faults::default();
        f.before_step = Some(Box::new(move |i: usize, _e: &Entry| -> Result<()> {
            if i == fail_at { Err(Error::Apply("injected failure".into())) } else { Ok(()) }
        }));
        let err = apply::apply_with(&plan, &st, &fx.app, &Logger::null(), &mut f).unwrap_err();
        assert_eq!(err.code(), "rolled_back", "fail_at={} {}", fail_at, err);
        assert_eq!(snapshot(&fx.game).unwrap(), before, "fail_at={}", fail_at);
    }
}

#[test]
fn a_backup_folder_that_is_a_link_is_refused() {
    let fx = fixture();
    let outside = fx._tmp.path().join("elsewhere");
    fs::create_dir_all(&outside).unwrap();
    mklink_junction(&fx.game.join("OptiScaler-F5 Backup"), &outside);
    let st = stage(&fx, "dxgi.dll");
    let err = Plan::build(&fx.exe, &st, "dxgi.dll", &settings(), "r").unwrap_err();
    assert!(matches!(err, Error::Plan(_)), "{:?}", err);
}
