# OptiScaler-F5 Setup

A small Windows app that puts an OptiScaler-F5 release zip into a game folder, shows every change first, and takes
it out again exactly. Tauri 2 (Rust core + WebView2 window), GPL-3.0 like the rest of the repository.

The setup is a separate download on the release page, `OptiScaler-F5-Setup.exe`. Run alone, it downloads the release you
pick. Put into an extracted release folder, it installs that release.

## For players

Run it, press "Get the latest release", and go on with step 3. With a release zip you already have:

1. Download the release zip and extract the whole zip to a folder (right-click, Extract All).
2. Put `OptiScaler-F5-Setup.exe` into the extracted folder and run it there. Do not run it from inside the zip: Windows then copies only
   the setup to a temporary folder and the setup tells you to extract first.
3. Pick the game's .exe, read the change list, press Set up this game.

When files OptiScaler-F5 would write already exist (an older install, your own ini), step 3 lists them and lets you
choose per file: Replace (the original goes to the backup folder) or Keep (ours is not installed and Remove never
touches it). Your OptiScaler.ini is kept by default; keeping the proxy dll means OptiScaler-F5 will not load, and the
setup asks you to confirm that.

Step 1 of the setup shows which release it found ("Release: v0.1.42, the folder this setup is in"). "Where the release
comes from" can be changed to the latest release or the nightly build, which the setup downloads from our GitHub page,
or to a release zip you already have. The setup goes online only when you pick a download, and checks the
size and SHA-256 GitHub lists before it uses the file. Downloads stay in `%LOCALAPPDATA%\OptiScaler-F5\downloads`
(about 200 MB per release or Neural Rendering file); you can delete that folder any time. The setup itself is never copied into a game.

"Kind of game" in step 2 picks a preset (DirectX 12, DirectX 11 and Vulkan, each with or without an upscaler in the
game, and dxvk): the settings that game needs, the same ones the guides give. Neural Rendering needs NVIDIA's
`nvngx_dlssnr.dll`, which is not in the release. Under "Neural Rendering file" the setup suggests the version for your
card and downloads it from [dlssnr-runtimes](https://github.com/janblade/dlssnr-runtimes) when you press Download.
Configure has the same list to switch versions later.

Installed games has two more buttons per game, both with a change list first and only while the game is closed:

- **Configure...**: settings worth choosing before the game starts (frame generation, plugins, HDR, menu key, log) and
  the file name OptiScaler-F5 runs under.
- **Reset to preset...**: the release's own OptiScaler.ini plus a preset. Your menu key, LUTs and weights, language and
  theme are kept unless you untick them. An ini you changed goes to the backup folder first.

A game whose folder was deleted or moved shows "Folder is gone"; Forget this game takes it off the list.

Not here yet: scanning the game to choose these for you, and updating older installs.

## Build (one command)

Needs Rust (stable), Node 24 and the WebView2 runtime that ships with Windows 11.

```
cd installer
npm install
npm run tauri build
```

The exe is `target/release/optiscaler-f5-setup.exe` (set `CARGO_TARGET_DIR` to build somewhere else). It is a single
portable exe; no installer, no admin rights needed for folders you can write to.

## Test

```
cd installer
cargo test                     # core library: zip safety, plan, apply, remove, junctions, rollback, ini
cargo run --release -p f5setup-core --example e2e -- <release.zip> <fixture game.exe> <data dir>
```

`e2e` installs a real release zip into a fixture folder, removes it, and compares the hash of every file before and
after. Use a fixture folder, never a real game.

## How it is laid out

- `core/` crate `f5setup-core`: all logic, no UI.
  - `release` looks at the folder the setup exe is in at start (OptiScaler.dll + OptiScaler.ini = a release; a temp
    folder without them = "extract the zip first"; the pure decision is unit-tested) and reads the version from
    OptiScaler.dll.
  - `package` opens the zip, or the extracted release folder (`open_folder`: same name checks, a junction or link
    among the files to install is refused and never followed; other things in the folder are not looked at), rejects unsafe entries (`..`, absolute, drive letter, UNC, links, duplicates) before
    anything is extracted, stages the needed files with their SHA-256.
  - `fetch` asks GitHub for the latest release or the nightly and downloads the release zip with Windows' curl.exe: https
    and GitHub's hosts only (every redirect is checked), size and SHA-256 compared before the file gets its name. One zip
    per channel stays in `%LOCALAPPDATA%/OptiScaler-F5/downloads`.
  - `runtime` is the Neural Rendering file: the built-in list `rules/runtimes.json` (a copy of the one in the
    dlssnr-runtimes repo; sizes and SHA-256 are fixed here), the card's generation, and switching it in a game.
  - `mapping` is the one table that says which release file goes where (documented at the top of the file); the setup exe itself is always skipped.
  - `plan` builds the ordered change list: `Backup` (an existing file is moved, never copied, to `OptiScaler-F5 Backup/<date_time>/<same path>` at the game root, with a README.txt; older installs used `<name>.f5bak_<CRC32>` beside the file and Remove still reads that), `Add`,
    `IniSet`; each entry carries the hash it expects.
  - `apply` runs it. The manifest `OptiScaler-F5.install.json` is created first (it doubles as a lock against a second
    instance) and each step is saved as `pending` before it runs (write-ahead), folders are recorded before they are
    created, files are written to `<name>.f5part` and renamed into place when complete. A crash anywhere leaves a
    manifest Remove can use. Any failure, including a manifest save failure, rolls back; the app's `installs.json`
    gets a record before the first step, and a registry problem never fails an install.
  - `remove` undoes it from the manifest: deletes only listed files whose hash still matches (a changed file needs an
    explicit keep / delete choice; a kept file whose backup must return is renamed `<name>.f5kept`; a changed
    OptiScaler.ini is always kept as `OptiScaler.ini.f5kept` and the earlier ini comes back), puts backups back,
    removes folders it created if empty, never follows or deletes junctions and links, refuses while the game runs.
    Manifests are not trusted: only paths the install mapping can produce are accepted.
  - `rules` reads `rules/presets.json` and `rules/configure.json` (built into the exe). Tests check every key against
    the shipped OptiScaler.ini and every preset against its guide in `docs/`.
  - `settings` is Reset to preset and Configure: `preview` lists the differences, `commit` writes them if nothing
    changed since. Giving the dll another name records the new copy before the old one goes. The manifest says
    "changing" meanwhile (and "removing" once Remove has begun); after a crash there only Remove works. The tests stop
    a change at every step and remove it.
  - `ini` edits OptiScaler.ini as bytes (CRLF kept, only the value text changes).
  - `registry` is `%LOCALAPPDATA%/OptiScaler-F5/installs.json`, `log` writes `%LOCALAPPDATA%/OptiScaler-F5/logs/<date>_<time>.log`
    (one file per app session, UTC times). Set `F5SETUP_DATA_DIR` to use another folder (tests and tools do).
- `src-tauri/` the Tauri shell: wires commands to the core.
- `src/` the web UI (plain TypeScript). It only calls the commands.
