//! Native Lyra EQ persistence and live config writer.
//! No HTTP server is involved; the app reads/writes the target config, state
//! JSON, room state, room-applied flag and BRIR WAV files directly.

use crate::dsp::{generate_config, EqState};
use crate::room_audio::{
    encode_float32_wav, synthesize_room_speaker_responses, Normalization, SynthOptions,
};
use crate::room_config::generate_room_brir_apo_config;
use crate::room_data::{normalize_room_value, RoomState};
use serde_json::Value;
use std::collections::HashMap;
use std::fs::{self, OpenOptions};
use std::io::Write;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};
use std::time::{Duration, Instant};

pub const BRIR_RATES: [u32; 4] = [44100, 48000, 96000, 192000];
const STUDIO_HEADER: &str = "# Lyra EQ";
const LEGACY_STUDIO_HEADER: &str = "# Equalizer APO Studio";
static TEMP_COUNTER: AtomicU64 = AtomicU64::new(1);

#[derive(Clone, Debug)]
pub struct SavedRoom {
    pub name: String,
    pub room: RoomState,
}

#[derive(Clone, Debug)]
pub struct SavedConfig {
    pub name: String,
    pub eq: EqState,
}

fn clean_saved_name(name: &str) -> String {
    let cleaned: String = name.trim().chars().filter(|c| !c.is_control()).collect();
    if cleaned.chars().count() > 64 {
        cleaned.chars().take(64).collect()
    } else {
        cleaned
    }
}

fn load_saved_configs(path: &Path) -> Vec<SavedConfig> {
    let Ok(text) = fs::read_to_string(path) else {
        return Vec::new();
    };
    let Ok(value) = serde_json::from_str::<Value>(&text) else {
        return Vec::new();
    };
    let Some(items) = value.get("configs").and_then(|v| v.as_array()) else {
        return Vec::new();
    };
    let mut configs: Vec<SavedConfig> = Vec::new();
    for item in items {
        let Some(name) = item.get("name").and_then(|v| v.as_str()) else {
            continue;
        };
        let name = clean_saved_name(name);
        if name.is_empty() {
            continue;
        }
        let Some(state_value) = item.get("eq").or_else(|| item.get("state")) else {
            continue;
        };
        let eq = EqState::normalize_from_value(state_value);
        if let Some(existing) = configs.iter_mut().find(|saved| saved.name.eq_ignore_ascii_case(&name)) {
            existing.name = name;
            existing.eq = eq;
        } else {
            configs.push(SavedConfig { name, eq });
        }
    }
    configs
}

fn load_saved_rooms(path: &Path) -> Vec<SavedRoom> {
    let Ok(text) = fs::read_to_string(path) else {
        return Vec::new();
    };
    let Ok(value) = serde_json::from_str::<Value>(&text) else {
        return Vec::new();
    };
    let Some(items) = value.get("rooms").and_then(|v| v.as_array()) else {
        return Vec::new();
    };
    let mut rooms: Vec<SavedRoom> = Vec::new();
    for item in items {
        let Some(name) = item.get("name").and_then(|v| v.as_str()) else {
            continue;
        };
        let name = clean_saved_name(name);
        if name.is_empty() {
            continue;
        }
        let Some(room_value) = item.get("room") else {
            continue;
        };
        let room = normalize_room_value(room_value);
        if let Some(existing) = rooms.iter_mut().find(|saved| saved.name.eq_ignore_ascii_case(&name)) {
            existing.name = name;
            existing.room = room;
        } else {
            rooms.push(SavedRoom { name, room });
        }
    }
    rooms
}

pub struct Studio {
    #[cfg(target_os = "linux")]
    pub audio: crate::linux::Audio,
    pub target_path: PathBuf,
    pub backup_path: PathBuf,
    pub data_dir: PathBuf,
    pub state_path: PathBuf,
    pub room_state_path: PathBuf,
    pub room_applied_path: PathBuf,
    pub saved_rooms_path: PathBuf,
    pub saved_rooms: Vec<SavedRoom>,
    pub saved_configs_path: PathBuf,
    pub saved_configs: Vec<SavedConfig>,
    pub eq: EqState,
    pub room: RoomState,
    pub room_applied: bool,
    pub original_mix_enabled: bool,
    pub original_mix_db: f64,
    pub brir_files: Vec<(u32, String)>,
    brir_room_key: Option<String>,
    pub dirty: bool,
    dirty_since: Option<Instant>,
    pub last_write: Option<String>,
    pub last_error: Option<String>,
    pub backup_exists: bool,
    pub startup_message: Option<String>,
}

fn unique_suffix() -> String {
    let count = TEMP_COUNTER.fetch_add(1, Ordering::Relaxed);
    format!("{}.{}", std::process::id(), count)
}

fn atomic_write(path: &Path, data: &[u8]) -> Result<(), String> {
    if let Some(parent) = path.parent() {
        fs::create_dir_all(parent).map_err(|e| format!("create dir {}: {}", parent.display(), e))?;
    }
    let temp = path.with_file_name(format!(
        "{}.{}.tmp",
        path.file_name().and_then(|n| n.to_str()).unwrap_or("studio"),
        unique_suffix()
    ));
    fs::write(&temp, data).map_err(|e| format!("write {}: {}", temp.display(), e))?;
    let mut renamed = false;
    for attempt in 0..6 {
        match fs::rename(&temp, path) {
            Ok(()) => {
                renamed = true;
                break;
            }
            Err(error) => {
                let retryable = matches!(
                    error.kind(),
                    std::io::ErrorKind::PermissionDenied | std::io::ErrorKind::AlreadyExists
                );
                if !retryable || attempt == 5 {
                    break;
                }
                std::thread::sleep(Duration::from_millis(20));
            }
        }
    }
    if !renamed {
        if let Err(error) = fs::write(path, data) {
            let _ = fs::remove_file(&temp);
            return Err(format!("write {}: {}", path.display(), error));
        }
        let _ = fs::remove_file(&temp);
    }
    Ok(())
}

fn write_text_atomic(path: &Path, text: &str) -> Result<(), String> {
    atomic_write(path, text.as_bytes())
}

pub fn format_local_time() -> String {
    #[cfg(target_os = "linux")]
    if let Ok(output) = std::process::Command::new("date").arg("+%F %T").output() {
        if output.status.success() {
            return String::from_utf8_lossy(&output.stdout).trim().to_owned();
        }
    }
    #[cfg(target_os = "windows")]
    {
        #[repr(C)]
        struct WinSystemTime {
            year: u16,
            month: u16,
            day_of_week: u16,
            day: u16,
            hour: u16,
            minute: u16,
            second: u16,
            milliseconds: u16,
        }
        #[link(name = "kernel32")]
        extern "system" {
            fn GetLocalTime(lp_system_time: *mut WinSystemTime);
        }
        let mut time = WinSystemTime {
            year: 0,
            month: 0,
            day_of_week: 0,
            day: 0,
            hour: 0,
            minute: 0,
            second: 0,
            milliseconds: 0,
        };
        unsafe {
            GetLocalTime(&mut time);
        }
        if time.year >= 1970 {
            return format!(
                "{:04}-{:02}-{:02} {:02}:{:02}:{:02}",
                time.year, time.month, time.day, time.hour, time.minute, time.second
            );
        }
    }
    let secs = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .map(|d| d.as_secs())
        .unwrap_or(0);
    format!("epoch+{}s", secs)
}

pub fn resolve_config_path(explicit: Option<PathBuf>) -> PathBuf {
    if let Some(path) = explicit {
        return path;
    }
    #[cfg(target_os = "windows")]
    {
        use std::os::windows::process::CommandExt;
        const CREATE_NO_WINDOW: u32 = 0x0800_0000;
        let output = std::process::Command::new("reg.exe")
            .args(["query", "HKLM\\SOFTWARE\\EqualizerAPO", "/v", "ConfigPath"])
            .creation_flags(CREATE_NO_WINDOW)
            .output();
        if let Ok(output) = output {
            if output.status.success() {
                let stdout = String::from_utf8_lossy(&output.stdout);
                for line in stdout.lines() {
                    if let Some(index) = line.find("ConfigPath") {
                        let rest = line[index + "ConfigPath".len()..].trim();
                        // REG_SZ <value> / REG_EXPAND_SZ <value>
                        let mut parts = rest.split_whitespace();
                        if let Some(kind) = parts.next() {
                            if kind.starts_with("REG_") {
                                let value = parts.collect::<Vec<_>>().join(" ");
                                if !value.is_empty() {
                                    return PathBuf::from(value).join("config.txt");
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    #[cfg(target_os = "linux")]
    return crate::linux::user_dir("XDG_CONFIG_HOME", ".config").join("config.txt");
    #[cfg(not(target_os = "linux"))]
    PathBuf::from("C:\\Program Files\\EqualizerAPO\\config\\config.txt")
}

#[cfg(target_os = "linux")]
fn default_user_data_dir() -> PathBuf {
    crate::linux::user_dir("XDG_DATA_HOME", ".local/share")
}

#[cfg(not(target_os = "linux"))]
fn default_user_data_dir() -> PathBuf {
    if let Some(local) = std::env::var_os("LOCALAPPDATA") {
        if !local.is_empty() {
            return PathBuf::from(local).join("Lyra EQ");
        }
    }
    if let Some(roaming) = std::env::var_os("APPDATA") {
        if !roaming.is_empty() {
            return PathBuf::from(roaming).join("Lyra EQ");
        }
    }
    std::env::current_dir()
        .unwrap_or_else(|_| PathBuf::from("."))
        .join("ui")
        .join("data")
}

#[cfg(not(target_os = "linux"))]
fn find_repo_data_dir() -> Option<PathBuf> {
    let mut candidates: Vec<PathBuf> = Vec::new();
    if let Ok(exe) = std::env::current_exe() {
        if let Some(parent) = exe.parent() {
            let mut dir = Some(parent);
            for _ in 0..6 {
                if let Some(current) = dir {
                    candidates.push(current.to_path_buf());
                    dir = current.parent();
                }
            }
        }
    }
    if let Ok(cwd) = std::env::current_dir() {
        let mut dir = Some(cwd.as_path());
        for _ in 0..6 {
            if let Some(current) = dir {
                candidates.push(current.to_path_buf());
                dir = current.parent();
            }
        }
    }
    for candidate in candidates {
        let data = candidate.join("ui").join("data");
        if copy_has_existing_data(&data) || candidate.join("docs").join("room-simulation.md").exists() {
            return Some(data);
        }
    }
    None
}

#[cfg(not(target_os = "linux"))]
fn copy_has_existing_data(data_dir: &Path) -> bool {
    data_dir.join("state.json").exists()
        || data_dir.join("room-state.json").exists()
        || data_dir.join("room-applied.json").exists()
}

pub struct CliOptions {
    pub config_path: Option<PathBuf>,
    pub data_dir: Option<PathBuf>,
    pub no_sync: bool,
    pub no_update: bool,
    pub help: bool,
}

pub fn parse_cli() -> CliOptions {
    let mut options = CliOptions {
        config_path: None,
        data_dir: None,
        no_sync: false,
        no_update: false,
        help: false,
    };
    let mut args = std::env::args().skip(1);
    while let Some(arg) = args.next() {
        match arg.as_str() {
            "--config" => options.config_path = args.next().map(PathBuf::from),
            "--data-dir" => options.data_dir = args.next().map(PathBuf::from),
            "--no-sync" => options.no_sync = true,
            "--no-update" => options.no_update = true,
            "--help" | "-h" => options.help = true,
            _ => {}
        }
    }
    options
}

pub fn usage() -> &'static str {
    #[cfg(target_os = "linux")]
    return "Lyra EQ (Linux)
Usage: lyra-eq [--config <file>] [--data-dir <dir>] [--no-sync]
  --config     APO export (default: $XDG_CONFIG_HOME/lyra-eq/config.txt)
  --data-dir   State and presets (default: $XDG_DATA_HOME/lyra-eq)
  --no-sync    Skip config sync on startup
Use Start PipeWire EQ, then route apps to Lyra EQ in your sound settings.";
    #[cfg(not(target_os = "linux"))]
    "Lyra EQ (native Rust)\n\nUsage: lyra-eq [--config <config.txt>] [--data-dir <dir>] [--no-sync] [--no-update]\n\n  --config     Target Equalizer APO config file (default: registry ConfigPath\\config.txt)\n  --data-dir   Directory for state.json, room-state.json, room-applied.json (default: <repo>\\ui\\data)\n  --no-sync    Do not overwrite the target config on startup\n  --no-update  Skip the automatic update check at startup\n"
}

impl Studio {
    pub fn new(config_path: Option<PathBuf>, data_dir: Option<PathBuf>, no_sync: bool) -> Result<Studio, String> {
        let target_path = resolve_config_path(config_path);
        #[cfg(not(target_os = "linux"))]
        let data_dir = data_dir.or_else(find_repo_data_dir);
        let data_dir = data_dir.unwrap_or_else(default_user_data_dir);
        fs::create_dir_all(&data_dir).map_err(|e| format!("create data dir: {}", e))?;
        let state_path = data_dir.join("state.json");
        let room_state_path = data_dir.join("room-state.json");
        let room_applied_path = data_dir.join("room-applied.json");
        let saved_rooms_path = data_dir.join("saved-rooms.json");
        let saved_rooms = load_saved_rooms(&saved_rooms_path);
        let saved_configs_path = data_dir.join("saved-configs.json");
        let saved_configs = load_saved_configs(&saved_configs_path);
        let backup_path = PathBuf::from(format!("{}.eapo-studio-backup", target_path.display()));

        let eq_existed = state_path.exists();
        let eq = if eq_existed {
            fs::read_to_string(&state_path)
                .map(|text| EqState::from_json_str(&text))
                .unwrap_or_default()
        } else {
            EqState::default()
        };
        let room = fs::read_to_string(&room_state_path)
            .map(|text| RoomState::from_json_str(&text))
            .unwrap_or_default();
        let room_applied_value = fs::read_to_string(&room_applied_path)
            .ok()
            .and_then(|text| serde_json::from_str::<Value>(&text).ok());
        let room_applied = room_applied_value
            .as_ref()
            .and_then(|value| value.get("applied").and_then(|v| v.as_bool()))
            .unwrap_or(false);
        let original_mix_enabled = room_applied_value
            .as_ref()
            .and_then(|value| value.get("originalMixEnabled").and_then(|v| v.as_bool()))
            .unwrap_or(false);
        let original_mix_db = room_applied_value
            .as_ref()
            .and_then(|value| value.get("originalMixDb").and_then(|v| v.as_f64()))
            .unwrap_or(-6.0)
            .clamp(-60.0, 6.0);
        let backup_exists = backup_path.exists();
        let mut studio = Studio {
            target_path,
            backup_path,
            data_dir,
            state_path,
            room_state_path,
            room_applied_path,
            saved_rooms_path,
            saved_rooms,
            saved_configs_path,
            saved_configs,
            eq,
            room: room.normalized(),
            room_applied,
            original_mix_enabled,
            original_mix_db,
            #[cfg(target_os = "linux")]
            audio: Default::default(),
            brir_files: Vec::new(),
            brir_room_key: None,
            dirty: false,
            dirty_since: None,
            last_write: None,
            last_error: None,
            backup_exists,
            startup_message: None,
        };
        if room_applied {
            if let Err(error) = studio.ensure_room_brirs() {
                studio.last_error = Some(error);
            }
        }
        if !no_sync && (eq_existed || room_applied) {
            if let Err(error) = studio.flush_now() {
                studio.last_error = Some(error);
            }
        } else {
            studio.dirty = false;
            studio.dirty_since = None;
        }
        Ok(studio)
    }

    pub fn room_key(&self) -> String {
        serde_json::to_string(&self.room).unwrap_or_default()
    }

    pub fn brir_filenames(&self) -> Vec<(u32, String)> {
        BRIR_RATES
            .iter()
            .map(|rate| (*rate, format!("room-brir-{}.wav", rate)))
            .collect()
    }

    pub fn original_mix_db(&self) -> Option<f64> {
        if self.original_mix_enabled {
            Some(self.original_mix_db.clamp(-60.0, 6.0))
        } else {
            None
        }
    }

    pub fn room_applied_json(&self) -> String {
        serde_json::json!({
            "applied": self.room_applied,
            "originalMixEnabled": self.original_mix_enabled,
            "originalMixDb": self.original_mix_db,
        })
        .to_string()
    }

    fn write_room_applied_file(&self) -> Result<(), String> {
        write_text_atomic(&self.room_applied_path, &self.room_applied_json())
    }

    pub fn room_snippet(&self) -> String {
        generate_room_brir_apo_config(&self.room, &self.brir_filenames(), None, self.original_mix_db()).unwrap_or_default()
    }

    pub fn room_preview_config(&self) -> String {
        let mut base = generate_config(&self.eq);
        if !self.room_applied || self.eq.bypass {
            return base;
        }
        if let Ok(block) = generate_room_brir_apo_config(&self.room, &self.brir_filenames(), None, self.original_mix_db()) {
            base.push_str("# Room simulation circuit (Room Simulator applied to Equalizer APO devices)\r\n");
            base.push_str(&block);
        }
        base
    }

    pub fn compose_config(&self) -> String {
        let base = generate_config(&self.eq);
        if !self.room_applied || self.eq.bypass {
            return base;
        }
        let key = self.room_key();
        if self.brir_room_key.as_deref() != Some(key.as_str()) {
            return base;
        }
        let files: Vec<(u32, String)> = self.brir_files.clone();
        match generate_room_brir_apo_config(&self.room, &files, None, self.original_mix_db()) {
            Ok(block) => {
                let header = "# Room simulation circuit (Room Simulator applied to Equalizer APO devices)\r\n";
                format!("{}{}{}", base, header, block)
            }
            Err(_) => base,
        }
    }

    pub fn ensure_room_brirs(&mut self) -> Result<(), String> {
        let room = self.room.normalized();
        let key = serde_json::to_string(&room).unwrap_or_default();
        if self.brir_room_key.as_deref() == Some(key.as_str()) && self.brir_files.len() == BRIR_RATES.len() {
            return Ok(());
        }
        let target_dir = self
            .target_path
            .parent()
            .map(|p| p.to_path_buf())
            .unwrap_or_else(|| PathBuf::from("."));
        fs::create_dir_all(&target_dir).map_err(|e| format!("create config dir: {}", e))?;
        let mut files: Vec<(u32, String)> = Vec::new();
        for rate in BRIR_RATES {
            let options = SynthOptions { sample_rate: rate, ..SynthOptions::default() };
            let response = synthesize_room_speaker_responses(&room, &options, Normalization::Response);
            if response.speakers.len() < 2 {
                return Err("room synthesis produced fewer than two speakers".to_string());
            }
            let channels: [&[f32]; 4] = [
                &response.speakers[0].left,
                &response.speakers[0].right,
                &response.speakers[1].left,
                &response.speakers[1].right,
            ];
            #[cfg(target_os = "linux")]
            if rate == 48000 {
                self.audio.set_room(channels);
            }
            let bytes = encode_float32_wav(&channels, rate);
            let filename = format!("room-brir-{}.wav", rate);
            let path = target_dir.join(&filename);
            atomic_write(&path, &bytes)?;
            files.push((rate, filename));
        }
        self.brir_files = files;
        self.brir_room_key = Some(key);
        Ok(())
    }

    pub fn mark_dirty(&mut self) {
        self.dirty = true;
        // Restart the debounce window on every change so continuous edits
        // (dragging a room edge/speaker or holding a DragValue) only flush
        // after the interaction has been idle.
        self.dirty_since = Some(Instant::now());
    }

    pub fn pending(&self) -> bool {
        self.dirty
    }

    pub fn poll_flush(&mut self, debounce: Duration) -> bool {
        if !self.dirty {
            return false;
        }
        if let Some(since) = self.dirty_since {
            if since.elapsed() < debounce {
                return false;
            }
        }
        self.try_flush();
        true
    }

    fn write_target_config(&mut self, config: &str) -> Result<(), String> {
        let existing = match fs::read_to_string(&self.target_path) {
            Ok(text) => Some(text),
            Err(error) if error.kind() == std::io::ErrorKind::NotFound => None,
            Err(error) => return Err(format!("read {}: {}", self.target_path.display(), error)),
        };
        if let Some(current) = existing {
            if !current.starts_with(STUDIO_HEADER) && !current.starts_with(LEGACY_STUDIO_HEADER) {
                if let (Some(parent), Some(name)) = (self.target_path.parent(), self.target_path.file_name()) {
                    let _ = fs::create_dir_all(parent);
                    let _ = name;
                }
                match OpenOptions::new().write(true).create_new(true).open(&self.backup_path) {
                    Ok(mut file) => {
                        if let Ok(original) = fs::read(&self.target_path) {
                            let _ = file.write_all(&original);
                        }
                    }
                    Err(error) if error.kind() == std::io::ErrorKind::AlreadyExists => {}
                    Err(error) => return Err(format!("backup {}: {}", self.backup_path.display(), error)),
                }
            }
        }
        write_text_atomic(&self.target_path, config)?;
        self.backup_exists = self.backup_path.exists();
        Ok(())
    }

    pub fn flush_now(&mut self) -> Result<(), String> {
        if self.room_applied && !self.eq.bypass {
            self.ensure_room_brirs()?;
        }
        let config = self.compose_config();
        self.write_target_config(&config)?;
        write_text_atomic(&self.state_path, &self.eq.to_json_pretty())?;
        write_text_atomic(&self.room_state_path, &self.room.to_json_pretty())?;
        self.write_room_applied_file()?;
        #[cfg(target_os = "linux")]
        self.audio.update(&self.eq, self.room_applied, self.original_mix_db());
        self.last_write = Some(format_local_time());
        self.last_error = None;
        self.dirty = false;
        self.dirty_since = None;
        Ok(())
    }

    /// Flush without surfacing errors (used by UI timer); errors go to last_error.
    pub fn try_flush(&mut self) {
        if let Err(error) = self.flush_now() {
            self.last_error = Some(error);
        }
    }

    pub fn set_room_applied(&mut self, apply: bool) -> Result<(), String> {
        if apply {
            // Make sure the current room can render BRIRs before persisting.
            let previous = self.brir_room_key.clone();
            match self.ensure_room_brirs() {
                Ok(()) => {}
                Err(error) => {
                    self.brir_room_key = previous;
                    return Err(error);
                }
            }
        }
        self.room_applied = apply;
        let _ = self.write_room_applied_file();
        self.mark_dirty();
        self.dirty_since = Some(Instant::now() - Duration::from_secs(3600));
        self.flush_now()
    }

    pub fn set_original_mix(&mut self, enabled: bool, db: f64) {
        let db = db.clamp(-60.0, 6.0);
        if self.original_mix_enabled != enabled || (self.original_mix_db - db).abs() > 1e-9 {
            self.original_mix_enabled = enabled;
            self.original_mix_db = db;
            self.mark_dirty();
        }
    }

    fn write_saved_rooms(&self) -> Result<(), String> {
        let rooms: Vec<Value> = self
            .saved_rooms
            .iter()
            .filter_map(|saved| {
                serde_json::to_value(&saved.room)
                    .ok()
                    .map(|room| serde_json::json!({ "name": saved.name, "room": room }))
            })
            .collect();
        let document = serde_json::json!({ "version": 1, "rooms": rooms });
        let text = serde_json::to_string_pretty(&document).map_err(|e| format!("serialize saved rooms: {}", e))?;
        write_text_atomic(&self.saved_rooms_path, &text)
    }

    pub fn save_room_named(&mut self, name: &str) -> Result<String, String> {
        let name = clean_saved_name(name);
        if name.is_empty() {
            return Err("Room name is empty.".to_string());
        }
        let room = self.room.normalized();
        if let Some(existing) = self.saved_rooms.iter_mut().find(|saved| saved.name.eq_ignore_ascii_case(&name)) {
            existing.name = name.clone();
            existing.room = room;
        } else {
            self.saved_rooms.push(SavedRoom { name: name.clone(), room });
        }
        if let Err(error) = self.write_saved_rooms() {
            return Err(format!("Could not write saved rooms: {}", error));
        }
        Ok(name)
    }

    pub fn load_saved_room(&mut self, name: &str) -> Result<RoomState, String> {
        let Some(saved) = self.saved_rooms.iter().find(|saved| saved.name.eq_ignore_ascii_case(name)).cloned() else {
            return Err(format!("Saved room \"{}\" was not found.", name));
        };
        self.room = saved.room.normalized();
        self.mark_dirty();
        Ok(self.room.clone())
    }

    pub fn delete_saved_room(&mut self, name: &str) -> Result<(), String> {
        let Some(index) = self.saved_rooms.iter().position(|saved| saved.name.eq_ignore_ascii_case(name)) else {
            return Err(format!("Saved room \"{}\" was not found.", name));
        };
        self.saved_rooms.remove(index);
        if let Err(error) = self.write_saved_rooms() {
            return Err(format!("Could not write saved rooms: {}", error));
        }
        Ok(())
    }

    fn write_saved_configs(&self) -> Result<(), String> {
        let configs: Vec<Value> = self
            .saved_configs
            .iter()
            .filter_map(|saved| {
                serde_json::to_value(&saved.eq)
                    .ok()
                    .map(|eq| serde_json::json!({ "name": saved.name, "eq": eq }))
            })
            .collect();
        let document = serde_json::json!({ "version": 1, "configs": configs });
        let text = serde_json::to_string_pretty(&document).map_err(|e| format!("serialize saved configs: {}", e))?;
        write_text_atomic(&self.saved_configs_path, &text)
    }

    pub fn save_config_named(&mut self, name: &str) -> Result<String, String> {
        let name = clean_saved_name(name);
        if name.is_empty() {
            return Err("Configuration name is empty.".to_string());
        }
        let eq = self.eq.normalized();
        if let Some(existing) = self.saved_configs.iter_mut().find(|saved| saved.name.eq_ignore_ascii_case(&name)) {
            existing.name = name.clone();
            existing.eq = eq;
        } else {
            self.saved_configs.push(SavedConfig { name: name.clone(), eq });
        }
        if let Err(error) = self.write_saved_configs() {
            return Err(format!("Could not write saved configurations: {}", error));
        }
        Ok(name)
    }

    pub fn load_saved_config(&mut self, name: &str) -> Result<EqState, String> {
        let Some(saved) = self.saved_configs.iter().find(|saved| saved.name.eq_ignore_ascii_case(name)).cloned() else {
            return Err(format!("Saved configuration \"{}\" was not found.", name));
        };
        self.eq = saved.eq.normalized();
        self.mark_dirty();
        Ok(self.eq.clone())
    }

    pub fn delete_saved_config(&mut self, name: &str) -> Result<(), String> {
        let Some(index) = self.saved_configs.iter().position(|saved| saved.name.eq_ignore_ascii_case(name)) else {
            return Err(format!("Saved configuration \"{}\" was not found.", name));
        };
        self.saved_configs.remove(index);
        if let Err(error) = self.write_saved_configs() {
            return Err(format!("Could not write saved configurations: {}", error));
        }
        Ok(())
    }

    pub fn reset_eq(&mut self) {
        self.eq = EqState::default();
        self.mark_dirty();
    }

    pub fn restore_backup(&mut self) -> Result<(), String> {
        if !self.backup_path.exists() {
            return Err("No Lyra EQ backup exists".to_string());
        }
        let original = fs::read_to_string(&self.backup_path)
            .map_err(|e| format!("read backup: {}", e))?;
        write_text_atomic(&self.target_path, &original)?;
        self.eq = EqState::default();
        self.room_applied = false;
        self.dirty = false;
        self.dirty_since = None;
        write_text_atomic(&self.state_path, &self.eq.to_json_pretty())?;
        let _ = self.write_room_applied_file();
        #[cfg(target_os = "linux")]
        self.audio.update(&self.eq, self.room_applied, self.original_mix_db());
        self.last_write = Some(format_local_time());
        self.last_error = None;
        self.backup_exists = self.backup_path.exists();
        Ok(())
    }

    pub fn save_room_state_now(&mut self) {
        let _ = write_text_atomic(&self.room_state_path, &self.room.to_json_pretty());
    }

    pub fn room_brir_path_for_download(&self) -> PathBuf {
        self.data_dir.join("room-brir-download.wav")
    }

    pub fn brir_keys(&mut self) -> HashMap<u32, String> {
        self.brir_files.iter().cloned().collect()
    }
}

// Native preview playback through winmm's PlaySoundW (no audio crates needed).
#[cfg(target_os = "windows")]
mod playback {
    use std::os::windows::ffi::OsStrExt;
    use std::path::Path;

    const SND_ASYNC: u32 = 0x0001;
    const SND_NODEFAULT: u32 = 0x0002;
    const SND_FILENAME: u32 = 0x0002_0000;

    #[link(name = "winmm")]
    extern "system" {
        fn PlaySoundW(psz_sound: *const u16, hmod: *mut core::ffi::c_void, fdw_sound: u32) -> i32;
    }

    pub fn play_file(path: &Path) -> Result<(), String> {
        use std::os::windows::ffi::OsStrExt;
        let wide: Vec<u16> = path
            .as_os_str()
            .encode_wide()
            .chain(std::iter::once(0))
            .collect();
        let ok = unsafe {
            PlaySoundW(wide.as_ptr(), std::ptr::null_mut(), SND_FILENAME | SND_ASYNC | SND_NODEFAULT)
        };
        if ok == 0 {
            Err("PlaySoundW failed".to_string())
        } else {
            Ok(())
        }
    }

    pub fn stop() {
        unsafe {
            PlaySoundW(std::ptr::null(), std::ptr::null_mut(), 0);
        }
    }
}

#[cfg(target_os = "linux")]
use crate::linux::playback;
#[cfg(not(any(target_os = "windows", target_os = "linux")))]
mod playback {
    use std::path::Path;
    pub fn play_file(_path: &Path) -> Result<(), String> {
        Err("native audio preview is Windows-only".to_string())
    }
    pub fn stop() {}
}

pub fn play_preview_wav(path: &Path, _studio: &Studio) -> Result<(), String> {
    #[cfg(target_os = "linux")]
    return playback::play_file(path, _studio.audio.output());
    #[cfg(not(target_os = "linux"))]
    playback::play_file(path)
}

pub fn stop_preview() {
    playback::stop();
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn writes_wait_for_idle_debounce_after_last_change() {
        let root = std::env::temp_dir().join(format!("eapo-studio-debounce-{}", unique_suffix()));
        let config = root.join("config.txt");
        let data = root.join("data");
        let mut studio = Studio::new(Some(config.clone()), Some(data), true).expect("studio init");
        studio.mark_dirty();
        assert!(!studio.poll_flush(Duration::from_millis(80)));
        std::thread::sleep(Duration::from_millis(35));
        studio.mark_dirty();
        assert!(!studio.poll_flush(Duration::from_millis(80)), "timer must restart on each change");
        assert!(!config.exists(), "config must not be written while editing");
        std::thread::sleep(Duration::from_millis(110));
        assert!(studio.poll_flush(Duration::from_millis(80)));
        assert!(config.exists());
        let _ = fs::remove_dir_all(&root);
    }

    #[test]
    fn original_mix_is_persisted_and_included_in_generated_circuit() {
        let root = std::env::temp_dir().join(format!("eapo-studio-mix-{}", unique_suffix()));
        let config = root.join("config.txt");
        let data = root.join("data");
        let mut studio = Studio::new(Some(config.clone()), Some(data.clone()), true).expect("studio init");
        studio.set_original_mix(true, -12.5);
        studio.flush_now().expect("flush");
        let saved: Value = serde_json::from_str(&fs::read_to_string(&studio.room_applied_path).unwrap()).unwrap();
        assert_eq!(saved.get("originalMixEnabled").and_then(|v| v.as_bool()), Some(true));
        assert!((saved.get("originalMixDb").and_then(|v| v.as_f64()).unwrap() + 12.5).abs() < 1e-6);
        let reloaded = Studio::new(Some(config), Some(data), true).expect("reload");
        assert!(reloaded.original_mix_enabled);
        assert!((reloaded.original_mix_db + 12.5).abs() < 1e-6);
        let snippet = reloaded.room_snippet();
        assert!(snippet.contains("dry L/R passed through alongside the BRIR output at -12.5 dB"));
        assert!(snippet.contains("*L") && snippet.contains("*R"));
        let _ = fs::remove_dir_all(&root);
    }

    #[test]
    fn legacy_generated_header_does_not_overwrite_original_backup() {
        let root = std::env::temp_dir().join(format!("eapo-studio-header-{}", unique_suffix()));
        let config = root.join("config.txt");
        let data = root.join("data");
        fs::create_dir_all(root.as_path()).unwrap();
        fs::write(&config, "# Equalizer APO Studio\r\nPreamp: 0 dB\r\n").unwrap();
        let mut studio = Studio::new(Some(config), Some(data), true).expect("studio init");
        studio.mark_dirty();
        studio.flush_now().expect("flush");
        assert!(!studio.backup_path.exists());
        let written = fs::read_to_string(&studio.target_path).unwrap();
        assert!(written.starts_with("# Lyra EQ\r\n"));
        let _ = fs::remove_dir_all(&root);
    }

    #[test]
    fn saved_configs_save_load_overwrite_delete_and_reload() {
        let root = std::env::temp_dir().join(format!("lyra-saved-configs-{}", unique_suffix()));
        let config = root.join("config.txt");
        let data = root.join("data");
        let mut studio = Studio::new(Some(config.clone()), Some(data.clone()), true).expect("studio init");
        assert!(studio.saved_configs.is_empty());

        studio.eq = EqState::normalize_from_value(&serde_json::json!({
            "preamp": -4.5,
            "curveMode": "clamped",
            "bands": [
                {"type": "PK", "frequency": 100.0, "gain": 3.0, "q": 1.4, "enabled": true, "channel": "L"},
                {"type": "LSC", "frequency": 80.0, "gain": 2.0, "q": 0.7, "enabled": true}
            ]
        }));
        assert_eq!(studio.save_config_named("  Headphones  ").unwrap(), "Headphones");
        studio.eq = EqState::normalize_from_value(&serde_json::json!({
            "preamp": 0.0,
            "curveMode": "biquad",
            "bands": [{"type": "PK", "frequency": 1000.0, "gain": -2.0, "q": 2.0, "enabled": true}]
        }));
        assert_eq!(studio.save_config_named("Flat-ish").unwrap(), "Flat-ish");
        assert_eq!(studio.saved_configs.len(), 2);

        let mut reloaded = Studio::new(Some(config), Some(data), true).expect("reload");
        assert_eq!(reloaded.saved_configs.len(), 2);
        let loaded = reloaded.load_saved_config("headphones").unwrap();
        assert_eq!(loaded.curve_mode, crate::dsp::CurveMode::Clamped);
        assert!((loaded.preamp + 4.5).abs() < 1e-9);
        assert_eq!(loaded.bands.len(), 2);
        assert_eq!(loaded.bands[0].channel.as_deref(), Some("L"));
        assert!(reloaded.dirty);

        reloaded.eq = EqState::normalize_from_value(&serde_json::json!({
            "preamp": -1.0,
            "curveMode": "biquad",
            "bands": [{"type": "HSC", "frequency": 8000.0, "gain": 1.5, "q": 0.7, "enabled": true}]
        }));
        reloaded.save_config_named("FLAT-ISH").unwrap();
        assert_eq!(reloaded.saved_configs.len(), 2);
        let overwritten = reloaded.saved_configs.iter().find(|saved| saved.name.eq_ignore_ascii_case("flat-ish")).unwrap();
        assert_eq!(overwritten.name, "FLAT-ISH");
        assert_eq!(overwritten.eq.bands[0].kind, "HSC");

        reloaded.delete_saved_config("headphones").unwrap();
        assert_eq!(reloaded.saved_configs.len(), 1);
        assert!(reloaded.load_saved_config("Headphones").is_err());
        let reread = Studio::new(Some(reloaded.target_path.clone()), Some(reloaded.data_dir.clone()), true).expect("reread");
        assert_eq!(reread.saved_configs.len(), 1);
        assert_eq!(reread.saved_configs[0].name, "FLAT-ISH");
        let _ = fs::remove_dir_all(&root);
    }

    #[test]
    fn saved_rooms_save_load_overwrite_delete_and_reload() {
        let root = std::env::temp_dir().join(format!("lyra-saved-rooms-{}", unique_suffix()));
        let config = root.join("config.txt");
        let data = root.join("data");
        let mut studio = Studio::new(Some(config.clone()), Some(data.clone()), true).expect("studio init");
        assert!(studio.saved_rooms.is_empty());

        studio.room.width = 7.2;
        studio.room = studio.room.normalized();
        assert_eq!(studio.save_room_named("  Studio B  ").unwrap(), "Studio B");
        studio.room.width = 4.0;
        studio.room = studio.room.normalized();
        assert_eq!(studio.save_room_named("Small").unwrap(), "Small");
        assert_eq!(studio.saved_rooms.len(), 2);

        let mut reloaded = Studio::new(Some(config), Some(data), true).expect("reload");
        assert_eq!(reloaded.saved_rooms.len(), 2);
        assert_eq!(reloaded.saved_rooms[0].name, "Studio B");
        assert!((reloaded.saved_rooms[0].room.width - 7.2).abs() < 1e-6);
        let loaded = reloaded.load_saved_room("studio b").unwrap();
        assert!((loaded.width - 7.2).abs() < 1e-6);
        assert!((reloaded.room.width - 7.2).abs() < 1e-6);
        assert!(reloaded.dirty);

        reloaded.room.width = 3.5;
        reloaded.room = reloaded.room.normalized();
        assert_eq!(reloaded.save_room_named("SMALL").unwrap(), "SMALL");
        assert_eq!(reloaded.saved_rooms.len(), 2);
        let small = reloaded.saved_rooms.iter().find(|s| s.name.eq_ignore_ascii_case("small")).unwrap();
        assert_eq!(small.name, "SMALL");
        assert!((small.room.width - 3.5).abs() < 1e-6);

        reloaded.delete_saved_room("studio b").unwrap();
        assert_eq!(reloaded.saved_rooms.len(), 1);
        assert_eq!(reloaded.saved_rooms[0].name, "SMALL");
        assert!(reloaded.load_saved_room("Studio B").is_err());
        let reread = Studio::new(Some(reloaded.target_path.clone()), Some(reloaded.data_dir.clone()), true).expect("reread");
        assert_eq!(reread.saved_rooms.len(), 1);
        assert_eq!(reread.saved_rooms[0].name, "SMALL");
        let _ = fs::remove_dir_all(&root);
    }
}
