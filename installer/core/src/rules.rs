//! The preset and Configure rules (`installer/rules/*.json`), built into the program. Tests check every key against
//! the shipped OptiScaler.ini and every preset against its guide in `docs/`.
use serde::{Deserialize, Serialize};
use std::sync::OnceLock;

/// (section, key, value)
pub type Setting = (String, String, String);

/// A file the player has to bring. It is searched the way OptiScaler does (below the game folder, for Unreal games
/// the whole game); `missing` is what the player reads if it is not found.
#[derive(Deserialize, Serialize, Clone, Debug)]
pub struct Find {
    pub file: String,
    pub missing: String,
}

#[derive(Deserialize, Serialize, Clone, Debug)]
pub struct Preset {
    pub id: String,
    pub name: String,
    /// When to use it, in plain words.
    pub when: String,
    /// The guide that holds the same settings, if there is one.
    pub doc: Option<String>,
    /// File names that do not work for this kind of game, and the names to use instead (first free one wins).
    pub avoid_proxy: Vec<String>,
    pub proxy: Vec<String>,
    /// Each entry: at least one of these files should be in the game folder, or the player is warned.
    pub needs_files: Vec<Vec<String>>,
    #[serde(default)]
    pub finds: Vec<Find>,
    pub settings: Vec<Setting>,
}

/// A tick box on top of some presets.
#[derive(Deserialize, Serialize, Clone, Debug)]
pub struct Addon {
    pub id: String,
    pub name: String,
    pub when: String,
    pub doc: Option<String>,
    pub presets: Vec<String>,
    pub needs_files: Vec<Vec<String>>,
    pub settings: Vec<Setting>,
}

/// The player's own settings a reset keeps unless told otherwise.
#[derive(Deserialize, Serialize, Clone, Debug)]
pub struct KeepGroup {
    pub id: String,
    pub name: String,
    pub keys: Vec<(String, String)>,
}

#[derive(Deserialize, Serialize, Clone, Debug)]
pub struct Presets {
    pub presets: Vec<Preset>,
    pub addons: Vec<Addon>,
    pub keep: Vec<KeepGroup>,
}

#[derive(Deserialize, Serialize, Clone, Debug)]
pub struct ConfigSetting {
    pub section: String,
    pub key: String,
    pub name: String,
    pub help: String,
    /// (value in the ini, what the player reads)
    pub choices: Vec<(String, String)>,
}

#[derive(Deserialize, Serialize, Clone, Debug)]
pub struct ConfigGroup {
    pub name: String,
    pub settings: Vec<ConfigSetting>,
}

#[derive(Deserialize, Serialize, Clone, Debug)]
pub struct Configure {
    pub groups: Vec<ConfigGroup>,
}

pub fn presets() -> &'static Presets {
    static P: OnceLock<Presets> = OnceLock::new();
    P.get_or_init(|| serde_json::from_str(include_str!("../../rules/presets.json")).expect("presets.json"))
}

pub fn configure() -> &'static Configure {
    static C: OnceLock<Configure> = OnceLock::new();
    C.get_or_init(|| serde_json::from_str(include_str!("../../rules/configure.json")).expect("configure.json"))
}
