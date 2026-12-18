//! Native Lyra EQ persistence and live config writer.
//! No HTTP server is involved; the app reads/writes the target config, state
//! JSON, room state, room-applied flag and compact room-parameter snapshot
//! directly.

use crate::dsp::{
    generate_config, generate_config_header, generate_config_without_curve, generate_curve_config,
    EqState,
};
use crate::head_tracking::HeadTrackingConfig;
use crate::headphone_eq::{correction_eq_state, HeadphoneCorrection};
use crate::room_config::generate_room_brir_apo_config;
use crate::room_data::{normalize_room_value, RoomState};
use crate::room_shared::RoomParamsPublisher;
use serde_json::Value;
use std::fs::{self, OpenOptions};
use std::io::Write;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};
use std::time::{Duration, Instant};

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
    pub room_preamp_db: f64,
    pub room_bypass_eq: bool,
    pub head_tracking: HeadTrackingConfig,
    head_tracking_path: PathBuf,
    pub headphone_correction: Option<HeadphoneCorrection>,
    headphone_correction_path: PathBuf,
    room_params_publisher: RoomParamsPublisher,
    published_room_key: Option<String>,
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
    PathBuf::from("C:\\Program Files\\EqualizerAPO\\config\\config.txt")
}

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
    "Lyra EQ (native Rust)\n\nUsage: lyra-eq [--config <config.txt>] [--data-dir <dir>] [--no-sync] [--no-update]\n\n  --config     Target Equalizer APO config file (default: registry ConfigPath\\config.txt)\n  --data-dir   Directory for state.json, room-state.json, room-applied.json (default: <repo>\\ui\\data)\n  --no-sync    Do not overwrite the target config on startup\n  --no-update  Skip the automatic update check at startup\n"
}

impl Studio {
    pub fn new(config_path: Option<PathBuf>, data_dir: Option<PathBuf>, no_sync: bool) -> Result<Studio, String> {
        let target_path = resolve_config_path(config_path);
        let data_dir = data_dir
            .or_else(find_repo_data_dir)
            .unwrap_or_else(default_user_data_dir);
        fs::create_dir_all(&data_dir).map_err(|e| format!("create data dir: {}", e))?;
        let state_path = data_dir.join("state.json");
        let room_state_path = data_dir.join("room-state.json");
        let head_tracking_path = data_dir.join("head-tracking.json");
        let head_tracking = fs::read_to_string(&head_tracking_path)
            .ok()
            .and_then(|text| serde_json::from_str::<HeadTrackingConfig>(&text).ok())
            .unwrap_or_default()
            .normalized();
        let headphone_correction_path = data_dir.join("headphone-correction.json");
        let headphone_correction = fs::read_to_string(&headphone_correction_path)
            .ok()
            .and_then(|text| serde_json::from_str::<Option<HeadphoneCorrection>>(&text).ok())
            .flatten();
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
        let room_preamp_db = room_applied_value
            .as_ref()
            .and_then(|value| value.get("roomPreampDb").and_then(|v| v.as_f64()))
            .unwrap_or(0.0)
            .clamp(-60.0, 0.0);
        let room_bypass_eq = room_applied_value
            .as_ref()
            .and_then(|value| value.get("bypassEq").and_then(|v| v.as_bool()))
            .unwrap_or(false);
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
            room_preamp_db,
            room_bypass_eq,
            head_tracking,
            head_tracking_path,
            headphone_correction,
            headphone_correction_path,
            room_params_publisher: RoomParamsPublisher::new(),
            published_room_key: None,
            dirty: false,
            dirty_since: None,
            last_write: None,
            last_error: None,
            backup_exists,
            startup_message: None,
        };
        if let Err(error) = studio.publish_room_params() {
            studio.last_error = Some(error);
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

    pub fn publish_room_params(&mut self) -> Result<(), String> {
        let room = self.room.normalized();
        let key = format!(
            "{}|{:.4}",
            serde_json::to_string(&room).unwrap_or_default(),
            self.room_preamp_db
        );
        if self.published_room_key.as_deref() == Some(key.as_str()) {
            return Ok(());
        }
        self.room_params_publisher
            .publish_room(&room, self.room_preamp_db)?;
        self.published_room_key = Some(key);
        Ok(())
    }

    pub fn live_room_enabled(&self) -> bool {
        self.published_room_key.is_some()
    }

    pub fn enable_live_room(&mut self) -> Result<(), String> {
        self.publish_room_params()
    }

    pub fn config_for_copy(&mut self) -> Result<String, String> {
        self.publish_room_params()?;
        Ok(self.compose_config())
    }

    pub fn poll_live_room(&mut self, _now: Instant) -> bool {
        if let Err(error) = self.publish_room_params() {
            self.last_error = Some(error);
        }
        false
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
            "roomPreampDb": self.room_preamp_db,
            "bypassEq": self.room_bypass_eq,
        })
        .to_string()
    }

    fn write_room_applied_file(&self) -> Result<(), String> {
        write_text_atomic(&self.room_applied_path, &self.room_applied_json())
    }

    pub fn room_snippet(&self) -> String {
        generate_room_brir_apo_config(self.original_mix_db())
    }

    fn append_headphone_correction(&self, base: &mut String) {
        if self.eq.bypass {
            return;
        }
        let Some(correction) = &self.headphone_correction else {
            return;
        };
        let name = correction.name.replace(['\r', '\n'], " ");
        let source = correction.source.replace(['\r', '\n'], " ");
        base.push_str(&format!(
            "# Headphone correction: {} ({})\r\n",
            name, source
        ));
        if !correction.target.is_empty() {
            let target = correction.target.replace(['\r', '\n'], " ");
            base.push_str(&format!("# Headphone target: {}\r\n", target));
        }
        base.push_str(&generate_curve_config(&correction_eq_state(correction)));
    }

    pub fn room_preview_config(&self) -> String {
        if self.room_applied && self.room_bypass_eq && !self.eq.bypass {
            let mut base = if let Some(db) = self.original_mix_db() {
                let mut config = generate_config_header();
                config.push_str(
                    "# Room Simulator EQ bypass is ON: room simulation uses un-EQed input; original-channel mix uses the main EQ curve.\r\n",
                );
                config.push_str("Copy: LROOM=L RROOM=R\r\n");
                config.push_str("Channel: LROOM RROOM\r\n");
                let block = generate_room_brir_apo_config(None);
                config.push_str(
                    "# Room simulation circuit (Room Simulator applied to Equalizer APO devices)\r\n",
                );
                config.push_str(&block);
                config.push_str("Channel: L R\r\n");
                config.push_str("# Main EQ curve applied to original/dry channels only.\r\n");
                config.push_str(&generate_curve_config(&self.eq));
                let gain = 10.0f64.powf(db.clamp(-60.0, 6.0) / 20.0);
                config.push_str(&format!(
                    "# Original-channel mix: EQ-processed dry L/R mixed at {:+.1} dB\r\n",
                    db
                ));
                config.push_str(&format!(
                    "Copy: L=LROOM+{:.6}*L R=RROOM+{:.6}*R\r\n",
                    gain, gain
                ));
                config.push_str("Channel: L R\r\n");
                config
            } else {
                let mut config = generate_config_without_curve(&self.eq);
                let block = generate_room_brir_apo_config(None);
                config.push_str(
                    "# Room simulation circuit (Room Simulator applied to Equalizer APO devices)\r\n",
                );
                config.push_str(&block);
                config.push_str("Channel: L R\r\n");
                config
            };
            self.append_headphone_correction(&mut base);
            return base;
        }
        let mut base = generate_config(&self.eq);
        if self.room_applied && !self.eq.bypass {
            let block = generate_room_brir_apo_config(self.original_mix_db());
            base.push_str("# Room simulation circuit (Room Simulator applied to Equalizer APO devices)\r\n");
            base.push_str(&block);
        }
        self.append_headphone_correction(&mut base);
        base
    }

    pub fn compose_config(&self) -> String {
        self.room_preview_config()
    }

    pub fn set_headphone_correction(&mut self, correction: Option<HeadphoneCorrection>) {
        if self.headphone_correction != correction {
            self.headphone_correction = correction;
            self.mark_dirty();
        }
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
        let _ = self.flush_now();
        true
    }

    fn write_target_config(&mut self, config: &str) -> Result<(), String> {
        self.publish_room_params()?;
        let existing = match fs::read_to_string(&self.target_path) {
            Ok(text) => Some(text),
            Err(error) if error.kind() == std::io::ErrorKind::NotFound => None,
            Err(error) => return Err(format!("read {}: {}", self.target_path.display(), error)),
        };
        if let Some(current) = existing {
            let has_studio_header =
                current.starts_with(STUDIO_HEADER) || current.starts_with(LEGACY_STUDIO_HEADER);
            if has_studio_header && current == config {
                self.backup_exists = self.backup_path.exists();
                return Ok(());
            }
            if !has_studio_header {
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
        let config = self.compose_config();
        self.write_target_config(&config)?;
        write_text_atomic(&self.state_path, &self.eq.to_json_pretty())?;
        write_text_atomic(&self.room_state_path, &self.room.to_json_pretty())?;
        self.write_room_applied_file()?;
        let head_tracking_json = serde_json::to_string_pretty(&self.head_tracking.normalized())
            .unwrap_or_else(|_| "{}".to_string());
        write_text_atomic(&self.head_tracking_path, &head_tracking_json)?;
        let correction_json = serde_json::to_string_pretty(&self.headphone_correction)
            .unwrap_or_else(|_| "null".to_string());
        write_text_atomic(&self.headphone_correction_path, &correction_json)?;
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
            // Publish the latest room snapshot before enabling the filter.
            self.publish_room_params()?;
        }
        self.room_applied = apply;
        let _ = self.write_room_applied_file();
        self.mark_dirty();
        self.dirty_since = Some(Instant::now() - Duration::from_secs(3600));
        let _ = self.flush_now();
        Ok(())
    }

    pub fn set_original_mix(&mut self, enabled: bool, db: f64) {
        let db = db.clamp(-60.0, 6.0);
        if self.original_mix_enabled != enabled || (self.original_mix_db - db).abs() > 1e-9 {
            self.original_mix_enabled = enabled;
            self.original_mix_db = db;
            self.mark_dirty();
        }
    }

    pub fn set_room_preamp(&mut self, db: f64) {
        let db = if db.is_finite() { db.clamp(-60.0, 0.0) } else { 0.0 };
        if (self.room_preamp_db - db).abs() > 1e-9 {
            self.room_preamp_db = db;
            self.mark_dirty();
        }
    }

    pub fn set_room_bypass_eq(&mut self, bypass: bool) {
        if self.room_bypass_eq != bypass {
            self.room_bypass_eq = bypass;
            let _ = self.write_room_applied_file();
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
        self.room_bypass_eq = false;
        self.dirty = false;
        self.dirty_since = None;
        write_text_atomic(&self.state_path, &self.eq.to_json_pretty())?;
        let _ = self.write_room_applied_file();
        self.last_write = Some(format_local_time());
        self.last_error = None;
        self.backup_exists = self.backup_path.exists();
        Ok(())
    }

    pub fn save_room_state_now(&mut self) {
        let _ = write_text_atomic(&self.room_state_path, &self.room.to_json_pretty());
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

#[cfg(not(target_os = "windows"))]
mod playback {
    use std::path::Path;
    pub fn play_file(_path: &Path) -> Result<(), String> {
        Err("native audio preview is Windows-only".to_string())
    }
    pub fn stop() {}
}

pub fn play_preview_wav(path: &Path) -> Result<(), String> {
    playback::play_file(path)
}

pub fn stop_preview() {
    playback::stop();
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::room_data::{absorption_at_frequency, BAND_CENTERS_HZ};
    use std::ffi::OsString;

    fn lock_shared_tests() -> std::sync::MutexGuard<'static, ()> {
        crate::room_shared::SHARED_TEST_LOCK
            .lock()
            .unwrap_or_else(|poisoned| poisoned.into_inner())
    }

    struct SharedPublicGuard {
        previous: Option<OsString>,
        root: PathBuf,
    }

    impl SharedPublicGuard {
        fn new(tag: &str) -> Self {
            let root = std::env::temp_dir().join(format!(
                "lyra-studio-public-{}-{}-{}",
                tag,
                std::process::id(),
                unique_suffix()
            ));
            fs::create_dir_all(&root).expect("create temp PUBLIC");
            let previous = std::env::var_os("PUBLIC");
            std::env::set_var("PUBLIC", &root);
            Self { previous, root }
        }
    }

    impl Drop for SharedPublicGuard {
        fn drop(&mut self) {
            match self.previous.take() {
                Some(value) => std::env::set_var("PUBLIC", value),
                None => std::env::remove_var("PUBLIC"),
            }
            let _ = fs::remove_dir_all(&self.root);
        }
    }

    fn expected_absorption(material: &str) -> [f32; 7] {
        std::array::from_fn(|index| {
            absorption_at_frequency(material, BAND_CENTERS_HZ[index]) as f32
        })
    }

    #[test]
    fn writes_wait_for_idle_debounce_after_last_change() {
        let _lock = lock_shared_tests();
        let _public = SharedPublicGuard::new("debounce");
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
        let _lock = lock_shared_tests();
        let _public = SharedPublicGuard::new("mix");
        let root = std::env::temp_dir().join(format!("eapo-studio-mix-{}", unique_suffix()));
        let config = root.join("config.txt");
        let data = root.join("data");
        let mut studio = Studio::new(Some(config.clone()), Some(data.clone()), true).expect("studio init");
        studio.set_original_mix(true, -12.5);
        studio.set_room_preamp(-9.5);
        studio.flush_now().expect("flush");
        let saved: Value = serde_json::from_str(&fs::read_to_string(&studio.room_applied_path).unwrap()).unwrap();
        assert_eq!(saved.get("originalMixEnabled").and_then(|v| v.as_bool()), Some(true));
        assert!((saved.get("originalMixDb").and_then(|v| v.as_f64()).unwrap() + 12.5).abs() < 1e-6);
        assert!((saved.get("roomPreampDb").and_then(|v| v.as_f64()).unwrap() + 9.5).abs() < 1e-6);
        let reloaded = Studio::new(Some(config), Some(data), true).expect("reload");
        assert!(reloaded.original_mix_enabled);
        assert!((reloaded.original_mix_db + 12.5).abs() < 1e-6);
        assert!((reloaded.room_preamp_db + 9.5).abs() < 1e-6);
        let snippet = reloaded.room_snippet();
        assert!(snippet.contains("dry L/R passed through alongside the room simulation at -12.5 dB"));
        assert!(snippet.contains("DynamicConvolution: LyraEQRoom -12.5\r\n"));
        assert!(!snippet.contains("Copy:"));
        assert!(!snippet.contains("Channel:"));
        let _ = fs::remove_dir_all(&root);
    }

    #[test]
    fn speaker_target_correction_persists_and_emits_target_comment() {
        let _lock = lock_shared_tests();
        let _public = SharedPublicGuard::new("speaker-target");
        let root = std::env::temp_dir().join(format!("lyra-studio-speaker-{}", unique_suffix()));
        let config = root.join("config.txt");
        let data = root.join("data");
        let mut studio = Studio::new(Some(config.clone()), Some(data.clone()), true).expect("studio init");
        let correction = HeadphoneCorrection {
            id: "test/over-ear/Test Headphone".to_string(),
            name: "Test Headphone → Test Speaker".to_string(),
            source: "Test + ASR · room speaker match".to_string(),
            preamp_db: -2.0,
            bands: vec![crate::dsp::Band::new("PK", 1000.0, -1.5, 4.3)],
            kind: "speaker".to_string(),
            target: "Test Speaker — ASR (asr)".to_string(),
            target_id: "Test Speaker|asr".to_string(),
            room_signature: "0123456789abcdef".to_string(),
            woofer: None,
        };
        studio.set_headphone_correction(Some(correction));
        studio.flush_now().expect("flush");
        let reloaded = Studio::new(Some(config), Some(data), true).expect("reload");
        let active = reloaded.headphone_correction.as_ref().expect("active correction");
        assert_eq!(active.kind, "speaker");
        assert_eq!(active.target_id, "Test Speaker|asr");
        assert_eq!(active.room_signature, "0123456789abcdef");
        let output = reloaded.compose_config();
        assert!(output.contains("# Headphone target: Test Speaker — ASR (asr)\r\n"));
        assert!(output.contains("Filter 1: ON PK Fc 1000 Hz Gain -1.5 dB Q 4.3"));
        let _ = fs::remove_dir_all(&root);
    }

    #[test]
    fn room_bypass_eq_omits_main_curve_but_keeps_room_and_correction() {
        let _lock = lock_shared_tests();
        let _public = SharedPublicGuard::new("room-bypass-eq");
        let root = std::env::temp_dir().join(format!("lyra-studio-bypass-{}", unique_suffix()));
        let config = root.join("config.txt");
        let data = root.join("data");
        let mut studio = Studio::new(Some(config.clone()), Some(data.clone()), true).expect("studio init");
        studio.eq = EqState::normalize_from_value(&serde_json::json!({
            "preamp": -2.0,
            "curveMode": "biquad",
            "bands": [{"type": "PK", "frequency": 777.0, "gain": 3.0, "q": 1.5, "enabled": true}]
        }));
        studio.set_headphone_correction(Some(HeadphoneCorrection {
            id: "test".to_string(),
            name: "Test".to_string(),
            source: "Test".to_string(),
            preamp_db: -1.0,
            bands: vec![crate::dsp::Band::new("PK", 1234.0, -2.0, 1.0)],
            kind: "autoeq".to_string(),
            target: String::new(),
            target_id: String::new(),
            room_signature: String::new(),
            woofer: None,
        }));
        studio.set_room_applied(true).expect("apply room");
        let normal = studio.compose_config();
        assert!(normal.contains("Fc 777 Hz"));
        assert!(normal.contains("DynamicConvolution: LyraEQRoom"));
        assert!(normal.contains("Fc 1234 Hz"));

        studio.set_room_bypass_eq(true);
        let bypassed = studio.compose_config();
        assert!(bypassed.contains("# Room Simulator EQ bypass is ON: main EQ curve omitted"));
        assert!(!bypassed.contains("Fc 777 Hz"));
        assert!(!bypassed.contains("Preamp: -2"));
        assert!(bypassed.contains("DynamicConvolution: LyraEQRoom"));
        assert!(bypassed.contains("# Headphone correction: Test (Test)"));
        assert!(bypassed.contains("Fc 1234 Hz"));
        studio.flush_now().expect("flush bypassed");
        let saved: Value = serde_json::from_str(&fs::read_to_string(&studio.room_applied_path).unwrap()).unwrap();
        assert_eq!(saved.get("bypassEq").and_then(Value::as_bool), Some(true));
        let reloaded = Studio::new(Some(config), Some(data), true).expect("reload");
        assert_eq!(reloaded.room_bypass_eq, true);
        studio.set_room_bypass_eq(false);
        let restored = studio.compose_config();
        assert!(restored.contains("Fc 777 Hz"));
        assert!(!restored.contains("# Room Simulator EQ bypass is ON"));
        let _ = fs::remove_dir_all(&root);
    }

    #[test]
    fn room_bypass_eq_applies_eq_to_original_mix_channels() {
        let _lock = lock_shared_tests();
        let _public = SharedPublicGuard::new("room-bypass-eq-mix");
        let root = std::env::temp_dir().join(format!("lyra-studio-bypass-mix-{}", unique_suffix()));
        let config = root.join("config.txt");
        let data = root.join("data");
        let mut studio = Studio::new(Some(config.clone()), Some(data.clone()), true).expect("studio init");
        studio.eq = EqState::normalize_from_value(&serde_json::json!({
            "preamp": -2.0,
            "curveMode": "biquad",
            "bands": [{"type": "PK", "frequency": 777.0, "gain": 3.0, "q": 1.5, "enabled": true}]
        }));
        studio.set_headphone_correction(Some(HeadphoneCorrection {
            id: "test".to_string(),
            name: "Test".to_string(),
            source: "Test".to_string(),
            preamp_db: -1.0,
            bands: vec![crate::dsp::Band::new("PK", 1234.0, -2.0, 1.0)],
            kind: "autoeq".to_string(),
            target: String::new(),
            target_id: String::new(),
            room_signature: String::new(),
            woofer: None,
        }));
        studio.set_room_applied(true).expect("apply room");
        studio.set_original_mix(true, -6.0);
        studio.set_room_bypass_eq(true);
        let cfg = studio.compose_config();
        assert!(cfg.contains("Copy: LROOM=L RROOM=R"));
        assert!(cfg.contains("Channel: LROOM RROOM"));
        assert!(cfg.contains("DynamicConvolution: LyraEQRoom"));
        assert!(!cfg.contains("DynamicConvolution: LyraEQRoom -6.0"));
        assert!(cfg.contains("0.501187"));
        assert!(cfg.contains("# Original-channel mix: EQ-processed dry L/R mixed at -6.0 dB"));
        let copy_room = cfg.find("Copy: LROOM=L RROOM=R").unwrap();
        let room_filter = cfg.find("DynamicConvolution: LyraEQRoom").unwrap();
        let select_dry = cfg.find("Channel: L R").unwrap();
        let eq_band = cfg.find("Fc 777 Hz").unwrap();
        let mix_copy = cfg.find("Copy: L=LROOM+").unwrap();
        let correction = cfg.find("# Headphone correction: Test (Test)").unwrap();
        let correction_band = cfg.find("Fc 1234 Hz").unwrap();
        assert!(copy_room < room_filter, "room copy must precede room filter");
        assert!(room_filter < select_dry, "room filter must finish before dry selection");
        assert!(select_dry < eq_band, "main EQ must only follow dry selection");
        assert!(eq_band < mix_copy, "dry EQ must precede the final mix");
        assert!(mix_copy < correction, "headphone correction must follow the final mix");
        assert!(correction < correction_band);
        let _ = fs::remove_dir_all(&root);
    }

    #[test]
    fn legacy_generated_header_does_not_overwrite_original_backup() {
        let _lock = lock_shared_tests();
        let _public = SharedPublicGuard::new("header");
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
        let _lock = lock_shared_tests();
        let _public = SharedPublicGuard::new("saved-configs");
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
        let _lock = lock_shared_tests();
        let _public = SharedPublicGuard::new("saved-rooms");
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

    #[test]
    fn live_room_publishes_updated_room_params_without_config_rewrites() {
        let _lock = lock_shared_tests();
        let _public = SharedPublicGuard::new("live-room");
        let root = std::env::temp_dir().join(format!("lyra-live-room-{}", unique_suffix()));
        let config = root.join("config.txt");
        let data = root.join("data");
        let mut studio = Studio::new(Some(config.clone()), Some(data.clone()), true).expect("studio init");
        studio.room = studio.room.with_dimensions_reset_sources(2.2, 2.0, 2.0);
        studio.room.reflection_order = 0;
        studio.room.max_reflection_time_ms = 20.0;
        studio.room = studio.room.normalized();
        studio.set_room_applied(true).expect("enable room applied");
        let initial_config = fs::read_to_string(&config).expect("config written");
        assert!(
            initial_config.contains("DynamicConvolution: LyraEQRoom"),
            "config should include static dynamic convolution: {}",
            initial_config
        );
        assert!(
            !initial_config.contains("room-brir-"),
            "config should not reference BRIR files: {}",
            initial_config
        );
        assert!(
            !initial_config.contains(".wav"),
            "config should not reference WAV files: {}",
            initial_config
        );

        let initial_room = studio.room.normalized();
        let close = |actual: f32, expected: f64| (actual - expected as f32).abs() < 1e-4;
        let initial = crate::room_shared::read_published_room().expect("initial shared params");
        assert!(close(initial.width, initial_room.width));
        assert!(close(initial.depth, initial_room.depth));
        assert!(close(initial.height, initial_room.height));
        assert!(close(initial.listener_facing_deg, initial_room.listener.facing_deg));
        assert!(close(initial.speaker0_x, initial_room.speakers[0].x));
        assert!(close(initial.speaker0_y, initial_room.speakers[0].y));
        assert!(close(initial.speaker0_z, initial_room.speakers[0].z));
        assert!(close(initial.speaker1_x, initial_room.speakers[1].x));
        assert!(close(initial.speaker1_y, initial_room.speakers[1].y));
        assert_eq!(initial.left_wall_absorption, expected_absorption(&initial_room.wall_material));
        assert_eq!(initial.right_wall_absorption, expected_absorption(&initial_room.wall_material));
        assert_eq!(initial.front_wall_absorption, expected_absorption(&initial_room.wall_material));
        assert_eq!(initial.back_wall_absorption, expected_absorption(&initial_room.wall_material));
        assert_eq!(initial.floor_absorption, expected_absorption(&initial_room.floor_material));
        assert_eq!(
            initial.ceiling_absorption,
            expected_absorption(&initial_room.ceiling_material)
        );

        // Any config rewrite during live polling must be observable.
        let sentinel_config = format!("{}# live-sentinel\r\n", initial_config);
        fs::write(&config, &sentinel_config).expect("write sentinel config");
        studio.enable_live_room().expect("enable live room");
        studio.enable_live_room().expect("enable live room idempotent");
        assert!(studio.live_room_enabled());
        let after_enable = crate::room_shared::read_published_room().expect("shared params after enable");
        assert_eq!(after_enable.sequence, initial.sequence, "enable must be idempotent");

        let mut changed = studio.room.clone();
        changed.width = 3.4;
        changed.depth = 2.8;
        changed.height = 2.5;
        changed.listener.x = 1.1;
        changed.listener.y = 1.2;
        changed.listener.facing_deg = 41.0;
        changed.speakers[0].x = 0.7;
        changed.speakers[0].y = 0.9;
        changed.speakers[0].z = 1.4;
        changed.speakers[0].gain_db = -3.0;
        changed.speakers[0].polarity = -1;
        changed.speakers[1].x = 2.6;
        changed.speakers[1].y = 1.3;
        changed.speakers[1].z = 1.5;
        changed.speakers[1].gain_db = 2.0;
        changed.wall_material = "acousticPanel".to_string();
        changed = changed.normalized();
        studio.room = changed.clone();

        let busy = studio.poll_live_room(Instant::now());
        assert!(!busy, "poll_live_room must return without worker work");
        assert!(studio.last_error.is_none(), "live room error: {:?}", studio.last_error);
        let updated = crate::room_shared::read_published_room().expect("updated shared params");
        assert!(close(updated.width, changed.width));
        assert!(close(updated.depth, changed.depth));
        assert!(close(updated.height, changed.height));
        assert!(close(updated.listener_x, changed.listener.x));
        assert!(close(updated.listener_y, changed.listener.y));
        assert!(close(updated.listener_facing_deg, changed.listener.facing_deg));
        assert!(close(updated.speaker0_x, changed.speakers[0].x));
        assert!(close(updated.speaker0_y, changed.speakers[0].y));
        assert!(close(updated.speaker0_z, changed.speakers[0].z));
        assert!(close(updated.speaker0_gain_db, changed.speakers[0].gain_db));
        assert_eq!(updated.speaker0_polarity, -1);
        assert_eq!(updated.left_wall_absorption, expected_absorption("acousticPanel"));
        assert_eq!(updated.right_wall_absorption, expected_absorption("acousticPanel"));
        assert_eq!(updated.front_wall_absorption, expected_absorption("acousticPanel"));
        assert_eq!(updated.back_wall_absorption, expected_absorption("acousticPanel"));
        assert_eq!(updated.floor_absorption, expected_absorption(&changed.floor_material));
        assert_eq!(
            updated.ceiling_absorption,
            expected_absorption(&changed.ceiling_material)
        );
        assert_ne!(updated.left_wall_absorption, initial.left_wall_absorption);
        assert_eq!(updated.sequence, initial.sequence + 2);

        let written = fs::read_to_string(&config).expect("config readable");
        assert_eq!(
            written, sentinel_config,
            "config must not be rewritten during live room updates"
        );
        let target_dir = config.parent().expect("config parent");
        for rate in [44100u32, 48000, 96000, 192000] {
            let path = target_dir.join(format!("room-brir-{}.wav", rate));
            assert!(
                !path.exists(),
                "live BRIR should not be written to config dir: {}",
                path.display()
            );
        }
        assert!(
            !data.join("room-live-stage").exists(),
            "no live stage directory should be created"
        );
        drop(studio);
        let _ = fs::remove_dir_all(&root);
    }
}
