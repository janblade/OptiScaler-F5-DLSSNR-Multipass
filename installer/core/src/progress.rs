//! Per-step progress, so a UI can show what is happening while a long install or remove runs.
use serde::Serialize;

/// One finished step. `done` counts from 1 up to `total`.
#[derive(Serialize, Clone, Debug, PartialEq, Eq)]
pub struct Progress {
    pub done: usize,
    pub total: usize,
    /// ADD, BACKUP, INI (install); DELETE, RESTORE, KEEP, GONE (remove).
    pub tag: String,
    pub path: String,
}
