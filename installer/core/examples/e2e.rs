//! End-to-end check with a real release zip and a fixture game folder (never a real game):
//! cargo run --release -p f5setup-core --example e2e -- <release.zip> <game.exe> <data-dir>
//! Installs, prints the plan, removes, and compares the hash of every file before and after.
use f5setup_core::manifest::MANIFEST_NAME;
use f5setup_core::snapshot::snapshot;
use f5setup_core::*;
use std::collections::HashMap;
use std::path::PathBuf;

fn main() -> Result<()> {
    let a: Vec<String> = std::env::args().collect();
    if a.len() < 4 {
        eprintln!("usage: e2e <release.zip> <game.exe> <data-dir>");
        std::process::exit(2);
    }
    let (zip, exe, data) = (PathBuf::from(&a[1]), PathBuf::from(&a[2]), PathBuf::from(&a[3]));
    let app = AppDirs::new(&data);
    let log = Logger::to_app_dir(&app);
    let game = exe.parent().unwrap().to_path_buf();
    let before = snapshot(&game)?;

    let t = std::time::Instant::now();
    let pkg = Package::open(&zip)?;
    let staging = app.staging().join("e2e");
    let _ = std::fs::remove_dir_all(&staging);
    let staged = pkg.stage(&staging, |n| matches!(mapping::map_entry(n, "dxgi.dll"), mapping::Mapped::Install(_)))?;
    println!("staged {} files in {:.1}s", staged.files.len(), t.elapsed().as_secs_f32());
    let ini = vec![plan::IniSetting { section: "Menu".into(), key: "ShortcutKey".into(), value: "0x7B".into() }];
    let plan = Plan::build(&exe, &staged, "dxgi.dll", &ini, zip.file_name().unwrap().to_str().unwrap())?;
    let (mut b, mut ad, mut i) = (0, 0, 0);
    for e in &plan.entries {
        match e { Entry::Backup { .. } => b += 1, Entry::Add { .. } => ad += 1, Entry::IniSet { .. } => i += 1 }
    }
    println!("plan: {} backup, {} add, {} ini; not installed: {}; left out: {}", b, ad, i, plan.not_installed.len(), plan.left_out.len());
    let t = std::time::Instant::now();
    let m = apply(&plan, &staged, &app, &log)?;
    println!("applied {} steps in {:.1}s, status {}", m.entries.len(), t.elapsed().as_secs_f32(), m.status);
    let after_install = snapshot(&game)?;
    println!("files in game folder: {} -> {}", before.len(), after_install.len());
    // every Add must match the plan, byte for byte
    for e in &plan.entries {
        if let Entry::Add { path, sha256, .. } = e {
            let now = after_install.get(path).expect("added file missing");
            if path != "OptiScaler.ini" { assert_eq!(now, sha256, "{}", path); }
        }
    }
    let t = std::time::Instant::now();
    let rep = remove(&game.join(MANIFEST_NAME), &app, &log, &HashMap::new())?;
    println!("removed: {} deleted, {} restored, {} folders, {} notes, {:.1}s", rep.deleted.len(), rep.restored.len(), rep.dirs_removed.len(), rep.notes.len(), t.elapsed().as_secs_f32());
    let after = snapshot(&game)?;
    assert_eq!(before, after, "folder differs after remove");
    println!("OK: {} entries, hashes identical before and after", after.len());
    let _ = std::fs::remove_dir_all(&staging);
    Ok(())
}
