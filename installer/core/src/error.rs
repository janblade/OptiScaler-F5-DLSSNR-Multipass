use std::path::Path;

pub type Result<T> = std::result::Result<T, Error>;

#[derive(Debug, thiserror::Error)]
pub enum Error {
    #[error("{context}: {source}")]
    Io { context: String, source: std::io::Error },
    #[error("Windows did not let OptiScaler-F5 Setup change {path}. The folder may need administrator rights.")]
    AccessDenied { path: String },
    #[error("The release zip is not safe to unpack: \"{name}\" ({reason}). Nothing was extracted.")]
    UnsafeEntry { name: String, reason: String },
    #[error("Not a usable release zip: {0}")]
    Zip(String),
    #[error("Unsafe path \"{path}\": {reason}")]
    BadPath { path: String, reason: String },
    #[error("{0}")]
    Plan(String),
    #[error("{0}")]
    Apply(String),
    #[error("These files were changed after they were installed and need a decision: {}", .0.join(", "))]
    NeedsDecision(Vec<String>),
    #[error("Bad data file {path}: {reason}")]
    Data { path: String, reason: String },
    /// A step failed. `rolled_back` tells whether everything done so far was undone (nothing left changed).
    #[error("{reason}")]
    ApplyFailed { reason: String, rolled_back: bool },
    #[error("OptiScaler-F5 is already set up (or a setup was left unfinished) in this folder.")]
    AlreadyInstalled { manifest_path: String },
    #[error("{0}")]
    Refused(String),
    #[error("Cancelled.")]
    Cancelled,
    #[error("The game looks like it is running ({exe}). Close the game first, then try again.")]
    GameRunning { exe: String },
}

impl Error {
    /// Short stable code for the UI (it must not parse messages).
    pub fn code(&self) -> &'static str {
        match self {
            Error::ApplyFailed { rolled_back: true, .. } => "rolled_back",
            Error::ApplyFailed { rolled_back: false, .. } => "rollback_incomplete",
            Error::AlreadyInstalled { .. } => "already_installed",
            Error::NeedsDecision(_) => "needs_decision",
            Error::AccessDenied { .. } => "access_denied",
            Error::UnsafeEntry { .. } => "unsafe_zip",
            Error::GameRunning { .. } => "game_running",
            Error::Cancelled => "cancelled",
            Error::Refused(_) => "refused",
            _ => "error",
        }
    }

    /// Wrap an io error; "access denied" becomes its own plain message.
    pub fn io(context: &str, path: &Path, e: std::io::Error) -> Error {
        if e.kind() == std::io::ErrorKind::PermissionDenied {
            Error::AccessDenied { path: path.display().to_string() }
        } else {
            Error::Io { context: format!("{} ({})", context, path.display()), source: e }
        }
    }
}
