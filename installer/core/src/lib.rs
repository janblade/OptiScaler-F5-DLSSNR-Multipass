//! OptiScaler-F5 Setup core: everything the installer does, with no UI code.
//!
//! The flow is `package` (open and check a release zip, stage it) -> `plan` (what will change, shown to the
//! player first) -> `apply` (do it, write the manifest, roll back on failure) -> `remove` (undo it from the
//! manifest). `mapping` says which zip files go where, `ini` edits OptiScaler.ini as bytes, `paths` keeps every
//! path inside the game folder, `registry` and `log` are the app's own files in %LOCALAPPDATA%/OptiScaler-F5.

pub mod apply;
pub mod error;
pub mod fetch;
pub mod hashing;
pub mod ini;
pub mod log;
pub mod manifest;
pub mod mapping;
pub mod package;
pub mod paths;
pub mod plan;
pub mod progress;
pub mod registry;
pub mod release;
pub mod remove;
pub mod rules;
pub mod runtime;
pub mod settings;
pub mod snapshot;

pub use apply::{apply, apply_progress};
pub use error::{Error, Result};
pub use log::{AppDirs, Logger};
pub use manifest::{Entry, Manifest, MANIFEST_NAME};
pub use package::{Package, StagedPackage};
pub use plan::{Choice, Existing, IniSetting, Plan};
pub use progress::Progress;
pub use remove::{remove, remove_preview, remove_progress, Decision, RemovePreview, RemoveReport};
