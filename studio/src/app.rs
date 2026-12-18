//! Native Rust/egui Lyra EQ application: no HTTP server, no HTML/CSS/JS.
//! The app directly renders the EQ graph/table, controls and Room Simulator.

use crate::peak_meter_ui;
use crate::room_ui::RoomUi;
use crate::ui_theme::*;
use lyra_eq_backend::audio_devices::{
    apply_device_updates_elevated, enumerate_devices, AudioDevice, DeviceUpdate,
};
use lyra_eq_backend::dsp::{
    effective_q, format_frequency, generate_config, generate_curve_config, import_eq_curve,
    preset_bands, response_curve, Band, CurveMode, QMode, FILTER_TYPES, MAX_FREQUENCY, MAX_GAIN,
    MAX_Q, MIN_FREQUENCY, MIN_Q,
};
use lyra_eq_backend::peak_meter::PeakMeter;
use lyra_eq_backend::studio::Studio;
use eframe::egui;
use egui::{
    Align, Align2, Color32, CornerRadius, FontId, Layout, Margin, Mesh, Pos2, Rect, RichText,
    Sense, Shape, Stroke, StrokeKind, Vec2,
};
use std::time::{Duration, Instant};

const GRAPH_TICKS: [f64; 14] = [1.0, 2.0, 5.0, 10.0, 20.0, 50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0, 20000.0];
const UNDO_LIMIT: usize = 100;
const UNDO_COALESCE_MS: u64 = 600;

fn theme_preference_path(data_dir: &std::path::Path) -> std::path::PathBuf {
    data_dir.join("ui-theme.json")
}

fn saved_config_label(saved: &lyra_eq_backend::studio::SavedConfig) -> String {
    let max_chars = 20usize;
    let name = if saved.name.chars().count() > max_chars {
        format!("{}…", saved.name.chars().take(max_chars).collect::<String>())
    } else {
        saved.name.clone()
    };
    let mode = match saved.eq.curve_mode {
        CurveMode::Biquad => "PEQ",
        CurveMode::Clamped => "GEQ",
    };
    format!("{} · {} · {}", name, saved.eq.bands.len(), mode)
}

fn load_theme_preference(data_dir: &std::path::Path) -> ThemeId {
    let theme_id = std::fs::read_to_string(theme_preference_path(data_dir))
        .ok()
        .and_then(|text| serde_json::from_str::<serde_json::Value>(&text).ok())
        .and_then(|value| value.get("theme").and_then(|v| v.as_str()).and_then(ThemeId::from_id));
    theme_id.unwrap_or(ThemeId::Crimson)
}

fn save_theme_preference(data_dir: &std::path::Path, theme: ThemeId) {
    let content = serde_json::json!({ "theme": theme.id() }).to_string();
    let _ = std::fs::write(theme_preference_path(data_dir), content);
}

fn read_eq_import_text(path: &std::path::Path) -> Result<String, String> {
    let mut seen = std::collections::HashSet::new();
    expand_eq_includes(path, 0, &mut seen)
}

fn expand_eq_includes(
    path: &std::path::Path,
    depth: usize,
    seen: &mut std::collections::HashSet<std::path::PathBuf>,
) -> Result<String, String> {
    if depth > 8 {
        return Ok(String::new());
    }
    let key = std::fs::canonicalize(path).unwrap_or_else(|_| path.to_path_buf());
    if !seen.insert(key) {
        return Ok(String::new());
    }
    let text = std::fs::read_to_string(path).map_err(|error| format!("{}: {}", path.display(), error))?;
    let looks_peace = text.lines().any(|line| {
        let trimmed = line.trim();
        trimmed.len() >= 2 && trimmed.starts_with('[') && trimmed.ends_with(']')
    });
    if looks_peace {
        return Ok(text);
    }
    let mut combined = text.clone();
    for raw_line in text.lines() {
        let line = raw_line.trim();
        if line.is_empty() || line.starts_with('#') || line.starts_with(';') {
            continue;
        }
        let Some((command, params)) = line.split_once(':') else {
            continue;
        };
        if !command.trim().eq_ignore_ascii_case("include") {
            continue;
        }
        let include_name = params.trim().trim_matches('"').trim();
        if include_name.is_empty() {
            continue;
        }
        let include_path = path
            .parent()
            .unwrap_or_else(|| std::path::Path::new("."))
            .join(include_name);
        if include_path.is_file() {
            if let Ok(included) = expand_eq_includes(&include_path, depth + 1, seen) {
                combined.push_str("\r\n");
                combined.push_str(&included);
            }
        }
    }
    Ok(combined)
}

#[derive(Clone)]
struct EqSnapshot {
    bands: Vec<Band>,
    preamp: f64,
    bypass: bool,
    curve_mode: CurveMode,
    q_mode: QMode,
    selected: Option<String>,
}

struct DragUndo {
    snapshot: EqSnapshot,
    recorded: bool,
}

struct GraphDrag {
    band_id: String,
    grab_offset: Vec2,
}

#[derive(Clone, Copy, PartialEq, Eq)]
pub enum Tab {
    Equalizer,
    Room,
}

#[derive(Clone, Copy)]
enum ConfirmAction {
    Reset,
    RestoreBackup,
}

#[derive(Clone)]
pub struct Notice {
    pub text: String,
    pub error: bool,
}

#[derive(Clone)]
struct DeviceChoice {
    device: AudioDevice,
    selected: bool,
}

pub struct StudioApp {
    pub studio: Studio,
    pub tab: Tab,
    pub theme: ThemeId,
    room_ui: RoomUi,
    selected_band: Option<String>,
    preset_choice: usize,
    notice: Option<Notice>,
    confirm: Option<ConfirmAction>,
    undo_stack: Vec<EqSnapshot>,
    undo_coalesce_key: Option<String>,
    undo_coalesce_until: Instant,
    drag_undo: Option<DragUndo>,
    graph_drag: Option<GraphDrag>,
    curve_cache_key: String,
    curve_cache: Vec<f64>,
    graph_metrics: Option<GraphMetrics>,
    scroll_band_into_view: Option<String>,
    saved_config_name: String,
    saved_config_selected: Option<String>,
    curve_paste_open: bool,
    curve_paste_text: String,
    update_receiver: Option<std::sync::mpsc::Receiver<lyra_eq_backend::update::UpdateEvent>>,
    manual_update_check: bool,
    pending_update: Option<(String, std::path::PathBuf)>,
    device_manager_open: bool,
    device_choices: Vec<DeviceChoice>,
    device_notice: Option<(String, bool)>,
    peak_meter: PeakMeter,
}

#[derive(Clone, Copy)]
struct GraphMetrics {
    left: f64,
    right: f64,
    top: f64,
    bottom: f64,
}

const SAFE_BAND_FREQUENCIES: [f64; 18] = [
    1000.0, 2000.0, 500.0, 4000.0, 250.0, 8000.0, 125.0, 63.0, 16000.0, 3000.0, 6000.0,
    100.0, 300.0, 30.0, 12500.0, 50.0, 10000.0, 20.0,
];

fn next_safe_band_frequency(bands: &[Band]) -> f64 {
    let occupied: Vec<f64> = bands
        .iter()
        .map(|band| band.frequency)
        .filter(|frequency| frequency.is_finite())
        .collect();
    if occupied.is_empty() {
        return 1000.0;
    }
    let separation = |candidate: f64| -> f64 {
        occupied
            .iter()
            .map(|frequency| (candidate / *frequency).max(*frequency / candidate))
            .fold(f64::INFINITY, f64::min)
    };
    for candidate in SAFE_BAND_FREQUENCIES {
        if separation(candidate) >= 1.12 {
            return candidate;
        }
    }
    SAFE_BAND_FREQUENCIES
        .iter()
        .copied()
        .max_by(|left, right| separation(*left).total_cmp(&separation(*right)))
        .unwrap_or(1000.0)
}

fn append_band(bands: &mut Vec<Band>, frequency: Option<f64>, gain: Option<f64>) -> String {
    let band_frequency = frequency.unwrap_or_else(|| next_safe_band_frequency(bands));
    let mut band = Band::new("PK", band_frequency, gain.unwrap_or(0.0), 1.0);
    band.id = lyra_eq_backend::dsp::generate_id();
    let id = band.id.clone();
    bands.push(band);
    id
}

fn filter_type_label(kind: &str) -> &'static str {
    match kind {
        "PK" => "PK - Peaking filter",
        "LSC" => "LSC - Low-shelf filter",
        "HSC" => "HSC - High-shelf filter",
        "LPQ" => "LPQ - Low-pass filter (Q)",
        "HPQ" => "HPQ - High-pass filter (Q)",
        "BP" => "BP - Band-pass filter",
        "NO" => "NO - Notch filter",
        "AP" => "AP - All-pass filter",
        _ => "PK - Peaking filter",
    }
}

impl StudioApp {
    pub fn new(mut studio: Studio, auto_update: bool) -> Self {
        let initial_tab = match std::env::var("EQAPO_STUDIO_TAB") {
            Ok(value) if value.eq_ignore_ascii_case("room") => Tab::Room,
            _ => Tab::Equalizer,
        };
        let theme = load_theme_preference(&studio.data_dir);
        set_theme(theme);
        let update_receiver = if auto_update && lyra_eq_backend::update::should_check_on_start() {
            Some(lyra_eq_backend::update::spawn_check(
                env!("CARGO_PKG_VERSION"),
                lyra_eq_backend::update::UpdateChannel::Release,
            ))
        } else {
            None
        };
        let peak_meter = PeakMeter::start();
        if let Err(error) = studio.enable_live_room() {
            studio.last_error = Some(error);
        }
        let room_ui = RoomUi::new(&studio.data_dir);
        let mut app = StudioApp {
            studio,
            tab: initial_tab,
            theme,
            room_ui,
            selected_band: None,
            preset_choice: 1,
            notice: None,
            confirm: None,
            undo_stack: Vec::new(),
            undo_coalesce_key: None,
            undo_coalesce_until: Instant::now(),
            drag_undo: None,
            graph_drag: None,
            curve_cache_key: String::new(),
            curve_cache: Vec::new(),
            graph_metrics: None,
            scroll_band_into_view: None,
            saved_config_name: String::new(),
            saved_config_selected: None,
            curve_paste_open: false,
            curve_paste_text: String::new(),
            update_receiver,
            manual_update_check: false,
            pending_update: None,
            device_manager_open: false,
            device_choices: Vec::new(),
            device_notice: None,
            peak_meter,
        };
        app.ensure_curve();
        app
    }

    fn start_update_check(&mut self, ctx: &egui::Context, channel: lyra_eq_backend::update::UpdateChannel) {
        self.update_receiver = Some(lyra_eq_backend::update::spawn_check(env!("CARGO_PKG_VERSION"), channel));
        self.manual_update_check = true;
        self.notify(
            format!("Checking for {} updates...", channel.label()),
            false,
        );
        ctx.request_repaint();
    }

    fn poll_update(&mut self, ctx: &egui::Context) {
        let mut ready: Option<(String, std::path::PathBuf)> = None;
        let mut up_to_date: Option<lyra_eq_backend::update::UpdateChannel> = None;
        let mut failed: Option<(lyra_eq_backend::update::UpdateChannel, String)> = None;
        let mut disconnected = false;
        if let Some(receiver) = &self.update_receiver {
            loop {
                match receiver.try_recv() {
                    Ok(lyra_eq_backend::update::UpdateEvent::Ready { version, installer }) => {
                        ready = Some((version, installer));
                        break;
                    }
                    Ok(lyra_eq_backend::update::UpdateEvent::UpToDate { channel }) => {
                        up_to_date = Some(channel);
                    }
                    Ok(lyra_eq_backend::update::UpdateEvent::Failed { channel, error }) => {
                        failed = Some((channel, error));
                    }
                    Err(std::sync::mpsc::TryRecvError::Empty) => break,
                    Err(std::sync::mpsc::TryRecvError::Disconnected) => {
                        disconnected = true;
                        break;
                    }
                }
            }
        }
        let manual = self.manual_update_check;
        let finished = ready.is_some()
            || up_to_date.is_some()
            || failed.is_some()
            || disconnected;
        if finished {
            self.update_receiver = None;
            self.manual_update_check = false;
        }
        if let Some((version, installer)) = ready {
            self.pending_update = Some((version, installer));
        } else if let Some(channel) = up_to_date {
            if manual {
                self.notify(
                    format!("No {} update available — you are up to date.", channel.label()),
                    false,
                );
            }
        } else if let Some((channel, error)) = failed {
            if manual {
                self.notify(
                    format!("Could not check for {} updates: {}", channel.label(), error),
                    true,
                );
            }
        } else if disconnected {
            if manual {
                self.notify("Update check failed unexpectedly.", true);
            }
        } else if self.update_receiver.is_some() {
            ctx.request_repaint_after(Duration::from_millis(500));
        }
    }

    fn ui_update_dialog(&mut self, ctx: &egui::Context) {
        let Some((version, installer)) = self.pending_update.clone() else {
            return;
        };
        let mut decision: Option<bool> = None;
        egui::Window::new("LyraEQ Update")
            .collapsible(false)
            .resizable(false)
            .anchor(Align2::CENTER_CENTER, Vec2::ZERO)
            .frame(
                egui::Frame::new()
                    .fill(surface_raised())
                    .stroke(Stroke::new(1.0, border_strong()))
                    .corner_radius(12)
                    .inner_margin(Margin::same(18)),
            )
            .show(ctx, |ui| {
                ui.set_min_width(430.0);
                ui.label(heading_text("Update available", 15.0, text_header()));
                ui.add_space(8.0);
                ui.label(body_text(
                    "A new version was detected. Would you like to update now?",
                    12.5,
                    text_soft(),
                ));
                if !version.trim().is_empty() {
                    ui.add_space(6.0);
                    ui.label(body_text(
                        format!("Latest version: {}", version),
                        11.0,
                        text_faint(),
                    ));
                }
                ui.add_space(14.0);
                ui.horizontal(|ui| {
                    if styled_button(ui, "Update now", ButtonKind::Primary, false).clicked() {
                        decision = Some(true);
                    }
                    if styled_button(ui, "Not now", ButtonKind::Normal, false).clicked() {
                        decision = Some(false);
                    }
                });
            });
        match decision {
            Some(true) => {
                self.pending_update = None;
                if self.studio.pending() {
                    let _ = self.studio.flush_now();
                }
                match lyra_eq_backend::update::launch_installer(&installer) {
                    Ok(()) => {
                        ctx.send_viewport_cmd(egui::ViewportCommand::Close);
                    }
                    Err(error) => {
                        self.notify(
                            format!(
                                "Update {} downloaded, but the installer could not start: {}",
                                version, error
                            ),
                            true,
                        );
                    }
                }
            }
            Some(false) => {
                self.pending_update = None;
            }
            None => {}
        }
    }

    fn notify(&mut self, text: impl Into<String>, error: bool) {
        self.notice = Some(Notice { text: text.into(), error });
    }

    fn snapshot_eq(&self) -> EqSnapshot {
        EqSnapshot {
            bands: self.studio.eq.bands.clone(),
            preamp: self.studio.eq.preamp,
            bypass: self.studio.eq.bypass,
            curve_mode: self.studio.eq.curve_mode,
            q_mode: self.studio.eq.q_mode,
            selected: self.selected_band.clone(),
        }
    }

    fn push_undo_snapshot(&mut self, snapshot: EqSnapshot) {
        self.undo_stack.push(snapshot);
        if self.undo_stack.len() > UNDO_LIMIT {
            self.undo_stack.remove(0);
        }
    }

    fn reset_undo_coalescing(&mut self) {
        self.undo_coalesce_key = None;
    }

    fn record_undo(&mut self, key: Option<&str>) {
        if let Some(drag) = self.drag_undo.as_mut() {
            if !drag.recorded {
                let snapshot = drag.snapshot.clone();
                drag.recorded = true;
                self.push_undo_snapshot(snapshot);
                self.reset_undo_coalescing();
            }
            return;
        }
        let now = Instant::now();
        if let Some(key) = key {
            let same = self.undo_coalesce_key.as_deref() == Some(key);
            let within = now < self.undo_coalesce_until;
            if same && within {
                self.undo_coalesce_until = now + Duration::from_millis(UNDO_COALESCE_MS);
                return;
            }
        }
        let snapshot = self.snapshot_eq();
        self.push_undo_snapshot(snapshot);
        if let Some(key) = key {
            self.undo_coalesce_key = Some(key.to_string());
            self.undo_coalesce_until = now + Duration::from_millis(UNDO_COALESCE_MS);
        } else {
            self.reset_undo_coalescing();
        }
    }

    fn begin_drag_undo(&mut self) {
        let snapshot = self.snapshot_eq();
        self.drag_undo = Some(DragUndo { snapshot, recorded: false });
        self.reset_undo_coalescing();
    }

    fn end_drag_undo(&mut self) {
        self.drag_undo = None;
    }

    fn undo_last_change(&mut self) -> bool {
        let Some(snapshot) = self.undo_stack.pop() else {
            return false;
        };
        self.reset_undo_coalescing();
        self.studio.eq.bands = snapshot.bands;
        self.studio.eq.preamp = snapshot.preamp;
        self.studio.eq.bypass = snapshot.bypass;
        self.studio.eq.curve_mode = snapshot.curve_mode;
        self.studio.eq.q_mode = snapshot.q_mode;
        self.studio.eq = self.studio.eq.normalized();
        self.selected_band = match snapshot.selected {
            Some(id) if self.studio.eq.bands.iter().any(|band| band.id == id) => Some(id),
            _ => None,
        };
        self.studio.mark_dirty();
        true
    }

    fn ensure_curve(&mut self) {
        let key = serde_json::to_string(&self.studio.eq).unwrap_or_default();
        if key != self.curve_cache_key || self.curve_cache.is_empty() {
            self.curve_cache = response_curve(&self.studio.eq, 48000.0, 600);
            self.curve_cache_key = key;
        }
    }

    fn add_band(&mut self, frequency: Option<f64>, gain: Option<f64>) {
        if self.graph_drag.is_some() {
            return;
        }
        self.record_undo(None);
        let id = append_band(&mut self.studio.eq.bands, frequency, gain);
        self.selected_band = Some(id);
        self.studio.eq = self.studio.eq.normalized();
        self.studio.mark_dirty();
        self.ensure_curve();
    }

    fn delete_selected_band(&mut self) {
        let Some(id) = self.selected_band.clone() else {
            return;
        };
        let Some(index) = self.studio.eq.bands.iter().position(|b| b.id == id) else {
            return;
        };
        self.record_undo(None);
        self.studio.eq.bands.remove(index);
        self.selected_band = self
            .studio
            .eq
            .bands
            .get(index)
            .or_else(|| if index > 0 { self.studio.eq.bands.get(index - 1) } else { None })
            .map(|b| b.id.clone());
        self.studio.eq = self.studio.eq.normalized();
        self.studio.mark_dirty();
        self.ensure_curve();
    }

    fn apply_band_edit(&mut self, index: usize, edited: Band, coalesce_key: Option<String>) {
        if index >= self.studio.eq.bands.len() {
            return;
        }
        if self.studio.eq.bands[index] == edited {
            return;
        }
        self.record_undo(coalesce_key.as_deref());
        self.studio.eq.bands[index] = edited;
        self.studio.eq = self.studio.eq.normalized();
        self.studio.mark_dirty();
        self.ensure_curve();
    }

    fn apply_preset(&mut self, name: &str) {
        self.record_undo(None);
        self.studio.eq.bands = preset_bands(name);
        self.studio.eq.preamp = 0.0;
        self.selected_band = None;
        self.studio.eq = self.studio.eq.normalized();
        self.studio.mark_dirty();
        self.ensure_curve();
    }

    fn reset_eq(&mut self) {
        self.record_undo(None);
        self.studio.reset_eq();
        self.selected_band = None;
        self.ensure_curve();
    }

    fn flatten_eq(&mut self) {
        let already_flat = self.studio.eq.bands.iter().all(|band| band.gain.abs() < 1e-9)
            && self.studio.eq.preamp.abs() < 1e-9;
        if already_flat {
            return;
        }
        self.record_undo(None);
        for band in &mut self.studio.eq.bands {
            band.gain = 0.0;
        }
        self.studio.eq.preamp = 0.0;
        self.studio.eq = self.studio.eq.normalized();
        self.studio.mark_dirty();
        self.ensure_curve();
    }

    fn export_curve(&mut self) {
        let Some(path) = rfd::FileDialog::new()
            .add_filter("Equalizer APO config", &["txt"])
            .set_file_name("lyra-eq-curve.txt")
            .save_file()
        else {
            return;
        };
        let mut state = self.studio.eq.clone();
        state.bypass = false;
        let text = generate_curve_config(&state);
        if let Err(error) = std::fs::write(&path, text) {
            self.notify(format!("Could not export curve: {}", error), true);
        }
    }

    fn import_curve(&mut self) {
        let Some(path) = rfd::FileDialog::new()
            .add_filter("Equalizer APO / Peace preset", &["txt", "peace", "apo"])
            .add_filter("All files", &["*"])
            .pick_file()
        else {
            return;
        };
        let text = match read_eq_import_text(&path) {
            Ok(text) => text,
            Err(error) => {
                self.notify(format!("Could not read curve file: {}", error), true);
                return;
            }
        };
        let source = path.file_name().and_then(|name| name.to_str()).unwrap_or("curve file").to_string();
        self.apply_curve_import(&text, &source);
    }

    fn apply_curve_import(&mut self, text: &str, source: &str) -> bool {
        match import_eq_curve(text) {
            Ok(result) => {
                let previous = self.snapshot_eq();
                self.push_undo_snapshot(previous);
                let range = self.studio.eq.range;
                self.studio.eq.preamp = result.state.preamp;
                self.studio.eq.bands = result.state.bands;
                self.studio.eq.curve_mode = result.state.curve_mode;
                self.studio.eq.bypass = false;
                self.studio.eq.range = range;
                self.studio.eq = self.studio.eq.normalized();
                self.selected_band = None;
                self.studio.mark_dirty();
                self.ensure_curve();
                let count = self.studio.eq.bands.len();
                let mode_label = match self.studio.eq.curve_mode {
                    CurveMode::Biquad => "PEQ",
                    CurveMode::Clamped => "GEQ",
                };
                let mut message = format!(
                    "Imported {} {} from {} (preamp {:.1} dB, {}).",
                    count,
                    if count == 1 { "filter point" } else { "filter points" },
                    source,
                    self.studio.eq.preamp,
                    mode_label
                );
                if result.ignored_lines > 0 {
                    message.push_str(&format!(" {} other config lines ignored.", result.ignored_lines));
                }
                self.notify(message, false);
                true
            }
            Err(error) => {
                self.notify(format!("Could not import EQ curve: {}", error), true);
                false
            }
        }
    }

    fn ui_curve_paste_window(&mut self, ctx: &egui::Context) {
        if !self.curve_paste_open {
            return;
        }
        let mut open = self.curve_paste_open;
        let mut do_import = false;
        let mut do_clear = false;
        let mut do_cancel = false;
        egui::Window::new("Import curve from pasted text")
            .open(&mut open)
            .collapsible(false)
            .resizable(true)
            .default_width(660.0)
            .show(ctx, |ui| {
                ui.set_min_width(620.0);
                ui.label(body_text(
                    "Paste Equalizer APO config lines (Preamp, Filter, GraphicEQ, Include content) or the contents of a Peace .peace preset. Ctrl+V pastes from the clipboard.",
                    11.5,
                    text_soft(),
                ));
                ui.add_space(6.0);
                ui.add(
                    egui::TextEdit::multiline(&mut self.curve_paste_text)
                        .desired_rows(16)
                        .desired_width(f32::INFINITY)
                        .hint_text(placeholder_text("Preamp: -6\nFilter 1: ON PK Fc 100 Hz Gain 3 dB Q 1.41\nFilter 2: ON LSC Fc 80 Hz Gain 4 dB Q 0.7\nChannel: L\nFilter 3: ON PK Fc 1000 Hz Gain -2 dB Q 2\nGraphicEQ: 20 0; 100 3; 1000 -2; 20000 0\n\nor\n\n[General]\nPreAmp=-4\n[Frequencies]\nFrequency1=100\n...")),
                );
                ui.add_space(8.0);
                ui.horizontal(|ui| {
                    if styled_button(ui, "Import pasted curve", ButtonKind::Primary, false).clicked() {
                        do_import = true;
                    }
                    if styled_button(ui, "Clear text", ButtonKind::Normal, false).clicked() {
                        do_clear = true;
                    }
                    if styled_button(ui, "Cancel", ButtonKind::Normal, false).clicked() {
                        do_cancel = true;
                    }
                });
            });
        if do_clear {
            self.curve_paste_text.clear();
        }
        if do_cancel {
            open = false;
        }
        if do_import {
            if self.curve_paste_text.trim().is_empty() {
                self.notify("Paste Equalizer APO or Peace curve text before importing.", true);
            } else {
                let text = self.curve_paste_text.clone();
                if self.apply_curve_import(&text, "pasted text") {
                    open = false;
                    self.curve_paste_text.clear();
                }
            }
        }
        self.curve_paste_open = open;
    }

    fn copy_config(&mut self, ctx: &egui::Context) {
        let text = if self.studio.room_applied {
            match self.studio.config_for_copy() {
                Ok(config) => config,
                Err(error) => {
                    self.notify(error, true);
                    return;
                }
            }
        } else {
            generate_config(&self.studio.eq)
        };
        ctx.copy_text(text);
        self.notify("Generated configuration copied to the clipboard.", false);
    }

    fn request_reset(&mut self) {
        self.confirm = Some(ConfirmAction::Reset);
    }

    fn refresh_device_choices(&mut self) {
        self.device_choices = enumerate_devices()
            .into_iter()
            .filter(|device| device.is_active())
            .map(|device| {
                let selected = device.installed;
                DeviceChoice { device, selected }
            })
            .collect();
    }

    fn open_device_manager(&mut self) {
        self.device_manager_open = true;
        self.device_notice = None;
        self.refresh_device_choices();
    }

    fn ui_device_manager(&mut self, ctx: &egui::Context) {
        if !self.device_manager_open {
            return;
        }
        let mut open = self.device_manager_open;
        let mut refresh_requested = false;
        let mut apply_requested = false;
        egui::Window::new("Device Management")
            .open(&mut open)
            .collapsible(false)
            .resizable(true)
            .default_width(620.0)
            .show(ctx, |ui| {
                ui.set_min_width(560.0);
                ui.label(heading_text("Audio device processing", 15.0, text_header()));
                ui.label(body_text(
                    "Select the active playback and capture devices that should run Lyra EQ / Equalizer APO processing. Changes require administrator privileges and are applied immediately; restart playback if a device does not refresh right away.",
                    11.5,
                    text_soft(),
                ));
                ui.add_space(6.0);
                if let Some((text, error)) = self.device_notice.clone() {
                    ui.label(body_text(text, 11.5, if error { error_text() } else { info_text() }));
                    ui.add_space(4.0);
                }
                let changed = self
                    .device_choices
                    .iter()
                    .filter(|choice| choice.selected != choice.device.installed)
                    .count();
                let apply_label = if changed > 0 {
                    format!("Apply changes ({})", changed)
                } else {
                    "Apply changes".to_string()
                };
                ui.horizontal(|ui| {
                    if styled_button(ui, "Refresh", ButtonKind::Normal, false).clicked() {
                        refresh_requested = true;
                    }
                    ui.add_enabled_ui(changed > 0, |ui| {
                        if styled_button(ui, &apply_label, ButtonKind::Primary, false).clicked() {
                            apply_requested = true;
                        }
                    });
                    ui.label(body_text(
                        format!("{} active device(s)", self.device_choices.len()),
                        10.5,
                        text_faint(),
                    ));
                });
                ui.separator();
                if self.device_choices.is_empty() {
                    ui.label(body_text(
                        "No active playback or capture devices were found.",
                        12.0,
                        text_soft(),
                    ));
                    return;
                }
                for input in [false, true] {
                    let label = if input { "Capture devices" } else { "Playback devices" };
                    let has_devices = self.device_choices.iter().any(|choice| choice.device.input == input);
                    if !has_devices {
                        continue;
                    }
                    ui.label(heading_text(label, 12.5, text_header()));
                    ui.add_space(2.0);
                    for choice in self.device_choices.iter_mut().filter(|choice| choice.device.input == input) {
                        ui.horizontal(|ui| {
                            ui.checkbox(&mut choice.selected, "");
                            ui.vertical(|ui| {
                                ui.label(body_text(choice.device.name.clone(), 12.0, text()));
                                ui.label(body_text(
                                    format!(
                                        "{} · {}",
                                        choice.device.kind_label(),
                                        if choice.selected != choice.device.installed {
                                            if choice.selected {
                                                "Enable on apply"
                                            } else {
                                                "Disable on apply"
                                            }
                                        } else if choice.device.installed {
                                            "Processing enabled"
                                        } else {
                                            "Processing disabled"
                                        }
                                    ),
                                    10.5,
                                    text_faint(),
                                ));
                            });
                        });
                    }
                    ui.add_space(8.0);
                }
            });
        self.device_manager_open = open;
        if refresh_requested {
            self.refresh_device_choices();
            self.device_notice = None;
        }
        if apply_requested {
            let updates: Vec<DeviceUpdate> = self
                .device_choices
                .iter()
                .filter(|choice| choice.selected != choice.device.installed)
                .map(|choice| DeviceUpdate {
                    id: choice.device.id.clone(),
                    input: choice.device.input,
                    enabled: choice.selected,
                })
                .collect();
            if updates.is_empty() {
                self.device_notice = Some(("No device changes to apply.".to_string(), false));
            } else {
                match apply_device_updates_elevated(&updates) {
                    Ok(()) => {
                        self.device_notice = Some((
                            format!(
                                "Updated {} audio device{}.",
                                updates.len(),
                                if updates.len() == 1 { "" } else { "s" }
                            ),
                            false,
                        ));
                    }
                    Err(error) => {
                        self.device_notice = Some((error, true));
                    }
                }
                self.refresh_device_choices();
            }
        }
    }

    fn request_restore(&mut self) {
        if self.studio.backup_exists {
            self.confirm = Some(ConfirmAction::RestoreBackup);
        }
    }

    fn perform_confirm(&mut self) {
        let Some(action) = self.confirm.take() else {
            return;
        };
        match action {
            ConfirmAction::Reset => {
                self.reset_eq();
            }
            ConfirmAction::RestoreBackup => {
                self.record_undo(None);
                match self.studio.restore_backup() {
                    Ok(()) => {
                        self.selected_band = None;
                        self.ensure_curve();
                    }
                    Err(error) => self.notify(error, true),
                }
            }
        }
    }

    fn handle_shortcuts(&mut self, ctx: &egui::Context) {
        let wants_keyboard = ctx.wants_keyboard_input();
        let ctrl_z = ctx.input(|input| {
            input.modifiers.ctrl && !input.modifiers.alt && !input.modifiers.shift && input.key_pressed(egui::Key::Z)
        });
        if ctrl_z && !wants_keyboard {
            if self.undo_last_change() {
                ctx.input_mut(|i| i.consume_key(egui::Modifiers::CTRL, egui::Key::Z));
            }
        }
        let delete = ctx.input(|input| input.key_pressed(egui::Key::Delete));
        if delete && !wants_keyboard && self.selected_band.is_some() {
            self.delete_selected_band();
            ctx.input_mut(|i| i.consume_key(egui::Modifiers::NONE, egui::Key::Delete));
        }
    }

    fn status_text(&self) -> (String, Color32) {
        if let Some(error) = &self.studio.last_error {
            (format!("Save failed: {}", error), danger())
        } else if self.studio.dirty {
            ("Writing...".to_string(), warning())
        } else {
            ("Up to date".to_string(), success())
        }
    }
}

impl eframe::App for StudioApp {
    fn clear_color(&self, _visuals: &egui::Visuals) -> [f32; 4] {
        [
            bg().r() as f32 / 255.0,
            bg().g() as f32 / 255.0,
            bg().b() as f32 / 255.0,
            1.0,
        ]
    }

    fn update(&mut self, ctx: &egui::Context, _frame: &mut eframe::Frame) {
        apply_dark_titlebar();
        crate::ui_theme::sync_window_icon(ctx);
        self.poll_update(ctx);
        let head_tracking_active = self.room_ui.poll_head_tracking(&mut self.studio);
        let live_busy = self.studio.poll_live_room(Instant::now());
        // Room BRIR updates are background-driven while editing; the 350 ms
        // debounce here applies only to state persistence off-drag.
        if !self.room_ui.is_dragging() && self.graph_drag.is_none() {
            self.studio.poll_flush(Duration::from_millis(350));
        }
        if self.studio.dirty {
            ctx.request_repaint_after(Duration::from_millis(80));
        }
        if live_busy || head_tracking_active {
            ctx.request_repaint_after(Duration::from_millis(16));
        }
        self.handle_shortcuts(ctx);

        self.ui_menu_bar(ctx);
        self.ui_header(ctx);
        self.ui_connection_strip(ctx);
        self.ui_notice(ctx);
        self.ui_confirm_dialog(ctx);
        self.ui_update_dialog(ctx);

        match self.tab {
            Tab::Equalizer => {
                let window_width = ctx.screen_rect().width();
                let sidebar_width = (window_width * 0.22).clamp(280.0, 360.0);
                egui::SidePanel::right("eq_sidebar")
                    .resizable(true)
                    .default_width(sidebar_width)
                    .min_width(280.0)
                    .max_width(420.0)
                    .frame(egui::Frame::new().fill(bg()).inner_margin(Margin::symmetric(16, 0)))
                    .show(ctx, |ui| {
                        egui::ScrollArea::vertical()
                            .auto_shrink([false, false])
                            .id_salt("eq_sidebar_scroll")
                            .show(ui, |ui| {
                                ui.add_space(16.0);
                                self.ui_eq_sidebar(ui);
                                ui.add_space(20.0);
                            });
                    });
                egui::CentralPanel::default()
                    .frame(egui::Frame::new().fill(bg()).inner_margin(Margin::symmetric(16, 16)))
                    .show(ctx, |ui| self.ui_eq_main(ui));
            }
            Tab::Room => {
                let StudioApp { studio, room_ui, .. } = self;
                let window_width = ctx.screen_rect().width();
                let setup_width = (window_width * 0.54).clamp(600.0, 1050.0);
                let setup_max = (window_width - 380.0).max(setup_width).min(1150.0);
                egui::SidePanel::left("room_setup_panel")
                    .resizable(true)
                    .default_width(setup_width)
                    .min_width(520.0)
                    .max_width(setup_max)
                    .frame(egui::Frame::new().fill(bg()).inner_margin(Margin::symmetric(16, 16)))
                    .show(ctx, |ui| room_ui.ui_setup(ui, studio));
                egui::CentralPanel::default()
                    .frame(egui::Frame::new().fill(bg()).inner_margin(Margin::symmetric(16, 16)))
                    .show(ctx, |ui| room_ui.ui_analysis(ui, studio));
            }
        }
        self.ui_curve_paste_window(ctx);
        self.ui_device_manager(ctx);
    }

    fn on_exit(&mut self, _gl: Option<&eframe::glow::Context>) {
        self.room_ui.shutdown_head_tracking();
        self.peak_meter.shutdown();
        let _ = self.studio.flush_now();
    }
}

impl StudioApp {
    fn ui_menu_bar(&mut self, ctx: &egui::Context) {
        let mut do_reset = false;
        let mut do_restore = false;
        let mut do_import_curve = false;
        let mut do_export_curve = false;
        let mut do_paste = false;
        let mut do_copy_config = false;
        let mut do_check_release_updates = false;
        let mut do_check_beta_updates = false;
        let mut do_open_devices = false;
        egui::TopBottomPanel::top("studio_menu_bar")
            .frame(
                egui::Frame::new()
                    .fill(surface_soft())
                    .stroke(Stroke::new(1.0, border()))
                    .inner_margin(Margin::symmetric(10, 2)),
            )
            .show(ctx, |ui| {
                egui::menu::bar(ui, |ui| {
                    ui.menu_button("Import/Export", |ui| {
                        if ui.button("Import Equalizer APO / Peace curve file").clicked() {
                            do_import_curve = true;
                            ui.close_menu();
                        }
                        if ui.button("Export Equalizer APO curve (.txt)").clicked() {
                            do_export_curve = true;
                            ui.close_menu();
                        }
                        if ui.button("Paste Equalizer APO / Peace curve text").clicked() {
                            do_paste = true;
                            ui.close_menu();
                        }
                        ui.separator();
                        if ui.button("Copy generated config").clicked() {
                            do_copy_config = true;
                            ui.close_menu();
                        }
                        ui.separator();
                        if ui.button("Reset all...").clicked() {
                            do_reset = true;
                            ui.close_menu();
                        }
                        let backup_available = self.studio.backup_exists;
                        if ui
                            .add_enabled(backup_available, egui::Button::new("Restore backup..."))
                            .clicked()
                        {
                            do_restore = true;
                            ui.close_menu();
                        }
                    });
                    ui.menu_button("Device Management", |ui| {
                        if ui.button("Select active audio devices...").clicked() {
                            do_open_devices = true;
                            ui.close_menu();
                        }
                    });
                    ui.menu_button("Help", |ui| {
                        if ui.button("Look for release updates").clicked() {
                            do_check_release_updates = true;
                            ui.close_menu();
                        }
                        if ui.button("Look for beta updates").clicked() {
                            do_check_beta_updates = true;
                            ui.close_menu();
                        }
                    });
                });
            });
        if do_reset {
            self.request_reset();
        }
        if do_restore {
            self.request_restore();
        }
        if do_import_curve {
            self.import_curve();
        }
        if do_export_curve {
            self.export_curve();
        }
        if do_paste {
            self.curve_paste_open = true;
        }
        if do_copy_config {
            let ctx = ctx.clone();
            self.copy_config(&ctx);
        }
        if do_check_release_updates {
            self.start_update_check(ctx, lyra_eq_backend::update::UpdateChannel::Release);
        }
        if do_check_beta_updates {
            self.start_update_check(ctx, lyra_eq_backend::update::UpdateChannel::Beta);
        }
        if do_open_devices {
            self.open_device_manager();
        }
    }

    fn ui_header(&mut self, ctx: &egui::Context) {
        egui::TopBottomPanel::top("studio_header")
            .frame(
                egui::Frame::new()
                    .fill(bg())
                    .inner_margin(Margin::symmetric(22, 14)),
            )
            .show(ctx, |ui| {
                ui.allocate_ui_with_layout(
                    Vec2::new(ui.available_width(), 48.0),
                    Layout::left_to_right(Align::Center),
                    |ui| {
                        brand_mark(ui);
                        ui.add_space(6.0);
                        ui.vertical(|ui| {
                            ui.horizontal(|ui| {
                                ui.spacing_mut().item_spacing.x = 6.0;
                                ui.label(RichText::new("Lyra").font(heading_font(24.0)).color(text()));
                                ui.label(RichText::new("EQ").font(heading_font(24.0)).color(accent()));
                            });
                            ui.label(body_text("Local audio configuration console", 11.5, text_soft()));
                        });
                        ui.add_space(22.0);
                        if nav_tab(ui, self.tab == Tab::Equalizer, "Equalizer").clicked() {
                            self.tab = Tab::Equalizer;
                        }
                        if nav_tab(ui, self.tab == Tab::Room, "Room Simulator").clicked() {
                            self.tab = Tab::Room;
                        }
                        ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                            let bypass = self.studio.eq.bypass;
                            let processing = status_badge(
                                ui,
                                "Processing",
                                if bypass { "Inactive" } else { "Active" },
                                if bypass { warning() } else { success() },
                            );
                            if processing.hovered() {
                                ui.ctx().set_cursor_icon(egui::CursorIcon::PointingHand);
                            }
                            let processing = processing.on_hover_text(
                                "Click to toggle all EQ and room-simulation processing (bypass).",
                            );
                            if processing.clicked() {
                                let next = !bypass;
                                self.record_undo(None);
                                self.studio.eq.bypass = next;
                                self.studio.mark_dirty();
                                self.ensure_curve();
                                if let Err(error) = self.studio.flush_now() {
                                    self.notify(format!("Could not update processing switch: {error}"), true);
                                }
                                ui.ctx().request_repaint();
                            }
                            ui.add_space(4.0);
                            let bands = self.studio.eq.bands.len();
                            let _ = status_badge(
                                ui,
                                "Bands",
                                &format!("{} {}", bands, if bands == 1 { "band" } else { "bands" }),
                                text(),
                            );
                            ui.add_space(8.0);
                            let mut selected_theme = self.theme;
                            egui::ComboBox::from_id_salt("theme_selector")
                                .selected_text(selected_theme.label())
                                .width(168.0)
                                .show_ui(ui, |ui| {
                                    ui.set_min_width(190.0);
                                    for candidate in ThemeId::ALL {
                                        if theme_option_row(ui, candidate, selected_theme == candidate).clicked() {
                                            selected_theme = candidate;
                                        }
                                    }
                                });
                            theme_swatches(ui, selected_theme, 10.0);
                            ui.label(body_text("Theme", 9.5, text_faint()));
                            if selected_theme != self.theme {
                                self.theme = selected_theme;
                                set_theme(selected_theme);
                                apply_style(ctx);
                                save_theme_preference(&self.studio.data_dir, selected_theme);
                                ctx.request_repaint();
                            }
                        });
                    },
                );
            });
    }

    fn ui_connection_strip(&mut self, ctx: &egui::Context) {
        egui::TopBottomPanel::top("studio_connection")
            .frame(
                egui::Frame::new()
                    .fill(input_bg())
                    .stroke(Stroke::new(1.0, border()))
                    .inner_margin(Margin::symmetric(22, 7)),
            )
            .show(ctx, |ui| {
                ui.allocate_ui_with_layout(
                    Vec2::new(ui.available_width(), 28.0),
                    Layout::left_to_right(Align::Center),
                    |ui| {
                        ui.label(body_text("TARGET", 9.5, text_faint()));
                        let target = self.studio.target_path.display().to_string();
                        let target_width = (ui.available_width()
                            - 780.0
                            - peak_meter_ui::extra_width(&self.peak_meter))
                            .max(140.0);
                        ui.allocate_ui_with_layout(
                            Vec2::new(target_width, 18.0),
                            Layout::left_to_right(Align::Center),
                            |ui| {
                                ui.add(egui::Label::new(body_text(&target, 11.5, text_soft())).truncate())
                                    .on_hover_text(&target);
                            },
                        );
                        ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                            ui.label(body_text(
                                self.studio.last_write.as_deref().unwrap_or("Never"),
                                11.5,
                                text_soft(),
                            ));
                            ui.label(body_text("LAST WRITE", 9.5, text_faint()));
                            ui.add_space(14.0);
                            let (status, color) = self.status_text();
                            status_dot(ui, color);
                            ui.label(body_text(&status, 11.5, color));
                            ui.label(body_text("CONFIG", 9.5, text_faint()));
                            ui.add_space(14.0);
                            peak_meter_ui::ui(&mut self.peak_meter, ui);
                            ui.add_space(4.0);
                            let split = self.peak_meter.is_split();
                            if ui
                                .selectable_label(split, "L/R")
                                .on_hover_text("Split peak meter into left and right channels")
                                .clicked()
                            {
                                self.peak_meter.toggle_split();
                            }
                        });
                    },
                );
            });
    }

    fn ui_notice(&mut self, ctx: &egui::Context) {
        let Some(notice) = self.notice.clone() else {
            return;
        };
        let mut dismiss = false;
        egui::TopBottomPanel::top("studio_notice")
            .frame(egui::Frame::new().fill(bg()).inner_margin(Margin::symmetric(22, 10)))
            .show(ctx, |ui| {
                let show = |ui: &mut egui::Ui, dismiss: &mut bool| {
                    ui.horizontal(|ui| {
                        ui.label(body_text(
                            notice.text.clone(),
                            12.5,
                            if notice.error { error_text() } else { info_text() },
                        ));
                        ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                            if ui.add(egui::Button::new("Dismiss").min_size(Vec2::new(0.0, 26.0))).clicked() {
                                *dismiss = true;
                            }
                        });
                    });
                };
                if notice.error {
                    error_notice(ui, |ui| {
                        ui.set_width(ui.available_width());
                        show(ui, &mut dismiss);
                    });
                } else {
                    info_notice(ui, |ui| {
                        ui.set_width(ui.available_width());
                        show(ui, &mut dismiss);
                    });
                }
            });
        if dismiss {
            self.notice = None;
        }
    }

    fn ui_confirm_dialog(&mut self, ctx: &egui::Context) {
        let Some(confirm) = self.confirm else {
            return;
        };
        let mut decision: Option<bool> = None;
        egui::Window::new("Confirm")
            .collapsible(false)
            .resizable(false)
            .anchor(Align2::CENTER_CENTER, Vec2::ZERO)
            .frame(
                egui::Frame::new()
                    .fill(surface_raised())
                    .stroke(Stroke::new(1.0, border_strong()))
                    .corner_radius(12)
                    .inner_margin(Margin::same(18)),
            )
            .show(ctx, |ui| {
                ui.set_min_width(360.0);
                ui.label(heading_text("Confirm action", 15.0, text_header()));
                ui.add_space(4.0);
                let message = match confirm {
                    ConfirmAction::Reset => "Reset all bands and master settings? This replaces the current configuration.",
                    ConfirmAction::RestoreBackup => "Restore the backup? This replaces the current configuration and resets Lyra EQ to flat.",
                };
                ui.label(body_text(message, 12.5, text_soft()));
                ui.add_space(14.0);
                ui.horizontal(|ui| {
                    if styled_button(ui, "Confirm", ButtonKind::Primary, false).clicked() {
                        decision = Some(true);
                    }
                    if styled_button(ui, "Cancel", ButtonKind::Normal, false).clicked() {
                        decision = Some(false);
                    }
                });
            });
        match decision {
            Some(true) => self.perform_confirm(),
            Some(false) => self.confirm = None,
            None => {}
        }
    }

    fn ui_eq_sidebar(&mut self, ui: &mut egui::Ui) {
        // Selected band card.
        card(ui, |ui| {
            let selected_index = self
                .selected_band
                .as_ref()
                .and_then(|id| self.studio.eq.bands.iter().position(|b| &b.id == id));
            let subtitle = match selected_index {
                Some(index) => format!("Band {} of {}", index + 1, self.studio.eq.bands.len()),
                None => "No band selected".to_string(),
            };
            section_header(ui, "Selected band", &subtitle);
            ui.add_space(8.0);
            if let Some(index) = selected_index {
                let mut edited = self.studio.eq.bands[index].clone();
                let before = edited.clone();
                ui.checkbox(&mut edited.enabled, "Band enabled");
                ui.add_space(4.0);
                field_label(ui, "Filter type");
                let full_width = ui.available_width();
                egui::ComboBox::from_id_salt("band_editor_type")
                    .selected_text(filter_type_label(&edited.kind))
                    .width(full_width)
                    .show_ui(ui, |ui| {
                        for kind in FILTER_TYPES {
                            ui.selectable_value(&mut edited.kind, kind.to_string(), filter_type_label(kind));
                        }
                    });
                ui.add_space(4.0);
                field_label(ui, "Frequency (Hz)");
                styled_drag_value(ui, &mut edited.frequency, MIN_FREQUENCY..=MAX_FREQUENCY, 0.5, 2, full_width);
                ui.add_space(4.0);
                let half = ((full_width - 8.0) / 2.0).max(80.0);
                ui.horizontal(|ui| {
                    ui.vertical(|ui| {
                        ui.set_width(half);
                        field_label(ui, "Gain (dB)");
                        styled_drag_value(ui, &mut edited.gain, -MAX_GAIN..=MAX_GAIN, 0.1, 3, half);
                    });
                    ui.vertical(|ui| {
                        ui.set_width(half);
                        field_label(ui, "Q factor");
                        styled_drag_value(ui, &mut edited.q, MIN_Q..=MAX_Q, 0.01, 3, half);
                    });
                });
                let effective = effective_q(&edited, self.studio.eq.q_mode);
                if matches!(edited.kind.as_str(), "PK" | "LSC" | "HSC")
                    && (effective - edited.q).abs() > 1e-6
                {
                    ui.label(body_text(
                        format!(
                            "Effective Q with {} mode: {:.3}",
                            self.studio.eq.q_mode.label(),
                            effective
                        ),
                        10.0,
                        text_faint(),
                    ));
                }
                if edited != before {
                    let key = if edited.enabled != before.enabled || edited.kind != before.kind {
                        None
                    } else if edited.frequency != before.frequency {
                        Some(format!("editor-{}-frequency", before.id))
                    } else if edited.gain != before.gain {
                        Some(format!("editor-{}-gain", before.id))
                    } else {
                        Some(format!("editor-{}-q", before.id))
                    };
                    self.apply_band_edit(index, edited, key);
                }
                ui.add_space(12.0);
                if styled_button(ui, "Delete selected band", ButtonKind::Danger, true).clicked() {
                    self.delete_selected_band();
                }
            } else {
                ui.label(body_text("Select a node on the graph or a row in the table to edit it.", 12.0, text_faint()));
                ui.add_space(12.0);
                let response = ui.add_enabled_ui(false, |ui| styled_button(ui, "Delete selected band", ButtonKind::Danger, true));
                let _ = response;
            }
        });
        ui.add_space(16.0);

        // Master card.
        card(ui, |ui| {
            section_header(ui, "Master", "Output level and processing");
            ui.add_space(8.0);
            let mut preamp = self.studio.eq.preamp;
            let mut preamp_changed = false;
            let full_width = ui.available_width();
            ui.horizontal(|ui| {
                ui.label(body_text("Preamp (dB)", 11.5, text_soft()));
                ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                    if styled_drag_value(ui, &mut preamp, -MAX_GAIN..=MAX_GAIN, 0.1, 2, 94.0).changed() {
                        preamp_changed = true;
                    }
                });
            });
            ui.add_space(2.0);
            if ui
                .add_sized(
                    [full_width, 20.0],
                    egui::Slider::new(&mut preamp, -60.0..=60.0).show_value(false),
                )
                .changed()
            {
                preamp_changed = true;
            }
            let (scale_rect, _) = ui.allocate_exact_size(Vec2::new(full_width, 14.0), Sense::hover());
            let scale_painter = ui.painter();
            scale_painter.text(scale_rect.left_top(), Align2::LEFT_TOP, "-60", FontId::proportional(10.0), text_faint());
            scale_painter.text(scale_rect.center_top(), Align2::CENTER_TOP, "0", FontId::proportional(10.0), text_faint());
            scale_painter.text(scale_rect.right_top(), Align2::RIGHT_TOP, "+60", FontId::proportional(10.0), text_faint());
            if preamp_changed {
                self.record_undo(Some("preamp"));
                self.studio.eq.preamp = preamp.clamp(-MAX_GAIN, MAX_GAIN);
                self.studio.mark_dirty();
                self.ensure_curve();
            }
            ui.add_space(8.0);
            let mut bypass = self.studio.eq.bypass;
            if ui.checkbox(&mut bypass, "Bypass all filters").changed() {
                self.record_undo(None);
                self.studio.eq.bypass = bypass;
                self.studio.mark_dirty();
                self.ensure_curve();
            }
            ui.add_space(6.0);
            field_label(ui, "Graph range");
            let mut range = self.studio.eq.range;
            egui::ComboBox::from_id_salt("graph_range_combo")
                .selected_text(format!("±{} dB", range))
                .width(full_width)
                .show_ui(ui, |ui| {
                    ui.selectable_value(&mut range, 12, "±12 dB");
                    ui.selectable_value(&mut range, 24, "±24 dB");
                    ui.selectable_value(&mut range, 48, "±48 dB");
                });
            if range != self.studio.eq.range {
                self.studio.eq.range = range;
                self.studio.mark_dirty();
                self.ensure_curve();
            }
            ui.add_space(8.0);
            field_label(ui, "EQ mode");
            let mut curve_mode = self.studio.eq.curve_mode;
            egui::ComboBox::from_id_salt("eq_curve_mode")
                .selected_text(match curve_mode {
                    CurveMode::Biquad => "PEQ — per-band filters",
                    CurveMode::Clamped => "GEQ — graphic curve",
                })
                .width(full_width)
                .show_ui(ui, |ui| {
                    ui.selectable_value(&mut curve_mode, CurveMode::Biquad, "PEQ — per-band filters");
                    ui.selectable_value(&mut curve_mode, CurveMode::Clamped, "GEQ — graphic curve");
                });
            if curve_mode != self.studio.eq.curve_mode {
                self.record_undo(None);
                self.studio.eq.curve_mode = curve_mode;
                self.studio.mark_dirty();
                self.ensure_curve();
            }
            ui.label(body_text(
                "GEQ disabled (PEQ): every band has its own filter type (PK/LSC/HSC/LP/HP/BP/NO/AP) and Q, exported as Filter lines. GEQ enabled: filter points join linearly in log-frequency, each segment clamped to the next point, exported as GraphicEQ.",
                10.5,
                text_faint(),
            ));
            ui.add_space(8.0);
            field_label(ui, "Band Q mode");
            let mut q_mode = self.studio.eq.q_mode;
            egui::ComboBox::from_id_salt("eq_q_mode")
                .selected_text(q_mode.label())
                .width(full_width)
                .show_ui(ui, |ui| {
                    for mode in [QMode::Constant, QMode::Proportional, QMode::Asymmetric] {
                        ui.selectable_value(&mut q_mode, mode, mode.label());
                    }
                });
            if q_mode != self.studio.eq.q_mode {
                self.record_undo(None);
                self.studio.eq.q_mode = q_mode;
                self.studio.mark_dirty();
                self.ensure_curve();
            }
            ui.label(body_text(
                "Constant keeps the entered Q at every gain. Proportional scales Q with |gain| / 6 dB (wider at low gain, narrower at high boost/cut). Asymmetric keeps boost Q constant; cuts widen below -3 dB and narrow beyond -3 dB.",
                10.5,
                text_faint(),
            ));
        });
        ui.add_space(16.0);

        // Presets card.
        card(ui, |ui| {
            section_header(ui, "Presets", "Replace all bands with a starting point");
            ui.add_space(8.0);
            let presets = ["Flat", "Bass Boost", "Vocal Presence", "Loudness", "Large Room EQ"];
            let preset_keys = ["flat", "bass", "vocal", "loudness", "room"];
            let full_width = ui.available_width();
            field_label(ui, "Starting point");
            egui::ComboBox::from_id_salt("preset_combo")
                .selected_text(presets[self.preset_choice.min(presets.len() - 1)])
                .width(full_width)
                .show_ui(ui, |ui| {
                    for (index, name) in presets.iter().enumerate() {
                        ui.selectable_value(&mut self.preset_choice, index, *name);
                    }
                });
            ui.add_space(10.0);
            if styled_button(ui, "Apply preset", ButtonKind::Normal, true).clicked() {
                let key = preset_keys[self.preset_choice.min(preset_keys.len() - 1)];
                self.apply_preset(key);
            }
        });
        ui.add_space(16.0);

        // Saved configurations card.
        card(ui, |ui| {
            section_header(ui, "Saved configurations", "Store and reload your EQ setups");
            ui.add_space(8.0);
            let full_width = ui.available_width();
            let mut name = self.saved_config_name.clone();
            let mut save_clicked = false;
            let response = ui.add_sized(
                [full_width, 30.0],
                egui::TextEdit::singleline(&mut name)
                    .hint_text(placeholder_text("Configuration name"))
                    .vertical_align(Align::Center)
                    .margin(Margin::symmetric(10, 0)),
            );
            if response.lost_focus() && ui.input(|i| i.key_pressed(egui::Key::Enter)) {
                save_clicked = true;
            }
            ui.add_space(6.0);
            if styled_button(ui, "Save current configuration", ButtonKind::Normal, true).clicked() {
                save_clicked = true;
            }
            self.saved_config_name = name;
            if save_clicked {
                let target = self.saved_config_name.trim().to_string();
                match self.studio.save_config_named(&target) {
                    Ok(saved_name) => {
                        self.saved_config_name.clear();
                        self.saved_config_selected = Some(saved_name);
                    }
                    Err(error) => self.notify(format!("Could not save configuration: {}", error), true),
                }
            }
            ui.add_space(8.0);
            if self.studio.saved_configs.is_empty() {
                ui.label(body_text("No saved configurations yet.", 11.0, text_faint()));
                return;
            }
            let selection_valid = self
                .saved_config_selected
                .as_deref()
                .map(|selected| self.studio.saved_configs.iter().any(|saved| saved.name.eq_ignore_ascii_case(selected)))
                .unwrap_or(false);
            if !selection_valid {
                self.saved_config_selected = self.studio.saved_configs.first().map(|saved| saved.name.clone());
            }
            let mut selected_name = self.saved_config_selected.clone().unwrap_or_default();
            let selected_label = self
                .studio
                .saved_configs
                .iter()
                .find(|saved| saved.name.eq_ignore_ascii_case(&selected_name))
                .map(|saved| saved_config_label(saved))
                .unwrap_or_else(|| "Select a saved configuration".to_string());
            let mut load_clicked = false;
            let mut delete_clicked = false;
            egui::ComboBox::from_id_salt("saved_config_combo")
                .selected_text(selected_label)
                .width(full_width)
                .show_ui(ui, |ui| {
                    for saved in &self.studio.saved_configs {
                        ui.selectable_value(&mut selected_name, saved.name.clone(), saved_config_label(saved));
                    }
                });
            ui.add_space(6.0);
            ui.columns(2, |columns| {
                if styled_button(&mut columns[0], "Load", ButtonKind::Primary, true).clicked() {
                    load_clicked = true;
                }
                if styled_button(&mut columns[1], "Delete", ButtonKind::Danger, true).clicked() {
                    delete_clicked = true;
                }
            });
            self.saved_config_selected = if selected_name.is_empty() {
                None
            } else {
                Some(selected_name.clone())
            };
            if load_clicked && !selected_name.is_empty() {
                self.record_undo(None);
                match self.studio.load_saved_config(&selected_name) {
                    Ok(_) => {
                        self.selected_band = None;
                        self.ensure_curve();
                    }
                    Err(error) => self.notify(format!("Could not load configuration: {}", error), true),
                }
            }
            if delete_clicked && !selected_name.is_empty() {
                match self.studio.delete_saved_config(&selected_name) {
                    Ok(()) => {
                        self.saved_config_selected = self.studio.saved_configs.first().map(|saved| saved.name.clone());
                    }
                    Err(error) => self.notify(format!("Could not delete configuration: {}", error), true),
                }
            }
        });
        ui.add_space(16.0);
    }

    fn ui_eq_main(&mut self, ui: &mut egui::Ui) {
        // Graph panel card.
        card(ui, |ui| {
            let mut do_flatten = false;
            let mut do_undo = false;
            let mut do_add = false;
            ui.horizontal(|ui| {
                ui.vertical(|ui| {
                    ui.label(heading_text("Frequency response", 15.0, text_header()));
                    let subtitle = match self.studio.eq.curve_mode {
                        CurveMode::Biquad => format!(
                            "PEQ · live per-band filter magnitude · {:.0} Hz–{:.0} kHz",
                            MIN_FREQUENCY,
                            MAX_FREQUENCY / 1000.0
                        ),
                        CurveMode::Clamped => "GEQ · graphic point curve clamped to next point".to_string(),
                    };
                    ui.label(body_text(subtitle, 11.0, text_soft()));
                });
                ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                    ui.label(body_text(format!("±{} dB", self.studio.eq.range), 12.0, text_soft()));
                    ui.add_space(4.0);
                    if styled_button(ui, "+ Add band", ButtonKind::Primary, false).clicked() {
                        do_add = true;
                    }
                    let is_flat = self.studio.eq.bands.iter().all(|band| band.gain.abs() < 1e-9)
                        && self.studio.eq.preamp.abs() < 1e-9;
                    ui.add_enabled_ui(!is_flat, |ui| {
                        if styled_button(ui, "Flatten", ButtonKind::Normal, false).clicked() {
                            do_flatten = true;
                        }
                    });
                    ui.add_enabled_ui(!self.undo_stack.is_empty(), |ui| {
                        if styled_button(ui, "Undo", ButtonKind::Normal, false).clicked() {
                            do_undo = true;
                        }
                    });
                });
            });
            if do_add {
                self.add_band(None, None);
            }
            if do_flatten {
                self.flatten_eq();
            }
            if do_undo {
                self.undo_last_change();
            }
            ui.add_space(10.0);
            let graph_height = (ui.ctx().screen_rect().height() * 0.34).clamp(270.0, 380.0);
            let (response, painter) = ui.allocate_painter(
                Vec2::new(ui.available_width().max(260.0), graph_height),
                Sense::click_and_drag(),
            );
            self.draw_eq_graph(ui, &response, &painter);
            ui.add_space(8.0);
            ui.horizontal(|ui| {
                let help = match self.studio.eq.curve_mode {
                    CurveMode::Biquad => "PEQ (GEQ disabled): drag a node to adjust frequency and gain; scroll over a node to adjust Q. Each band keeps its own filter type (PK/LSC/HSC/LP/HP/BP/NO/AP). Double-click to add a band; Ctrl+Z undoes.",
                    CurveMode::Clamped => "GEQ enabled: drag a point to adjust frequency and gain. The curve joins sorted points linearly in log-frequency and stays within each segment's endpoint gains (filter type/Q are not used). Double-click to add a point; Ctrl+Z undoes.",
                };
                ui.add(egui::Label::new(body_text(help, 11.0, text_faint())).wrap());
                ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                    ui.label(body_text("dB / Hz", 11.0, text_soft()));
                });
            });
        });
        ui.add_space(16.0);

        // Bands table card fills the remaining height so its bottom snaps to the window bottom.
        fill_card(ui, |ui| {
            let mut add_clicked = false;
            ui.horizontal(|ui| {
                ui.vertical(|ui| {
                    ui.label(heading_text("Filter bands", 15.0, text_header()));
                    ui.label(body_text("Select a row to edit its precise settings", 11.0, text_soft()));
                });
                ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                    if styled_button(ui, "+ Add band", ButtonKind::Primary, false).clicked() {
                        add_clicked = true;
                    }
                });
            });
            if add_clicked {
                self.add_band(None, None);
            }
            ui.add_space(10.0);
            let table_width = ui.available_width();
            let column_spacing = ui.spacing().item_spacing.x;
            let usable = (table_width - 20.0 - column_spacing * 5.0 - 12.0).clamp(430.0, 780.0);
            let base_widths: [f32; 6] = [38.0, 44.0, 190.0, 130.0, 110.0, 92.0];
            let base_sum: f32 = base_widths.iter().sum();
            let widths: [f32; 6] = if usable <= base_sum {
                let scale = (usable / base_sum).max(0.8);
                std::array::from_fn(|index| base_widths[index] * scale)
            } else {
                let extra = usable - base_sum;
                let weights = [0.0f32, 0.0, 1.0, 2.0, 1.5, 1.0];
                std::array::from_fn(|index| base_widths[index] + extra * weights[index] / 5.5)
            };
            egui::Frame::new()
                .fill(table_header_bg())
                .corner_radius(5)
                .inner_margin(Margin::symmetric(10, 7))
                .show(ui, |ui| {
                    ui.set_width(ui.available_width());
                    ui.horizontal(|ui| {
                        for (index, header) in ["#", "ON", "TYPE", "FREQUENCY  HZ", "GAIN  DB", "Q"].iter().enumerate() {
                            table_cell(ui, widths[index], |ui| {
                                ui.label(body_text(*header, 9.5, text_soft()));
                            });
                        }
                    });
                });
            ui.add_space(4.0);
            let scroll_height = ui.available_height().max(60.0);
            egui::ScrollArea::vertical()
                .auto_shrink([false, false])
                .id_salt("bands_scroll")
                .max_height(scroll_height)
                .show(ui, |ui| {
                    let band_count = self.studio.eq.bands.len();
                    if band_count == 0 {
                        ui.add_space(14.0);
                        ui.label(body_text("No filter bands. Use + Add band or double-click the graph.", 12.0, text_faint()));
                        return;
                    }
                    let mut clicked_row: Option<usize> = None;
                    let mut pending_edits: Vec<(usize, Band, Option<String>)> = Vec::new();
                    let peq_mode = self.studio.eq.curve_mode == CurveMode::Biquad;
                    if let Some(focus_id) = self.scroll_band_into_view.as_deref() {
                        if !self.studio.eq.bands.iter().any(|band| band.id == focus_id) {
                            self.scroll_band_into_view = None;
                        }
                    }
                    for index in 0..band_count {
                        let mut edited = self.studio.eq.bands[index].clone();
                        let before = edited.clone();
                        let selected = self.selected_band.as_deref() == Some(before.id.as_str());
                        let row_bg = if selected {
                            table_row_selected()
                        } else if index % 2 == 0 {
                            table_row_even()
                        } else {
                            table_row_odd()
                        };
                        let row_stroke = if selected {
                            Stroke::new(1.0, accent_dim())
                        } else {
                            Stroke::NONE
                        };
                        let row_response = egui::Frame::new()
                            .fill(row_bg)
                            .stroke(row_stroke)
                            .corner_radius(5)
                            .inner_margin(Margin::symmetric(10, 4))
                            .show(ui, |ui| {
                                ui.set_width(ui.available_width());
                                ui.horizontal(|ui| {
                                    table_cell(ui, widths[0], |ui| {
                                        if ui.selectable_label(selected, format!("{}", index + 1)).clicked() {
                                            clicked_row = Some(index);
                                        }
                                    });
                                    table_cell(ui, widths[1], |ui| {
                                        ui.checkbox(&mut edited.enabled, "");
                                    });
                                    table_cell(ui, widths[2], |ui| {
                                        if peq_mode {
                                            egui::ComboBox::from_id_salt(("band_type", index))
                                                .selected_text(filter_type_label(&edited.kind))
                                                .width(widths[2] - 12.0)
                                                .show_ui(ui, |ui| {
                                                    for kind in FILTER_TYPES {
                                                        ui.selectable_value(&mut edited.kind, kind.to_string(), filter_type_label(kind));
                                                    }
                                                });
                                        } else {
                                            ui.label(body_text("GEQ point", 10.5, text_faint()));
                                        }
                                    });
                                    table_cell(ui, widths[3], |ui| {
                                        styled_drag_value(ui, &mut edited.frequency, MIN_FREQUENCY..=MAX_FREQUENCY, 1.0, 2, widths[3] - 8.0);
                                    });
                                    table_cell(ui, widths[4], |ui| {
                                        styled_drag_value(ui, &mut edited.gain, -MAX_GAIN..=MAX_GAIN, 0.1, 3, widths[4] - 8.0);
                                    });
                                    table_cell(ui, widths[5], |ui| {
                                        if peq_mode {
                                            styled_drag_value(ui, &mut edited.q, MIN_Q..=MAX_Q, 0.01, 3, widths[5] - 8.0);
                                        } else {
                                            ui.label(body_text("—", 11.0, text_faint()));
                                        }
                                    });
                                });
                            });
                        if self.scroll_band_into_view.as_deref() == Some(before.id.as_str()) {
                            row_response.response.scroll_to_me(Some(Align::Center));
                            self.scroll_band_into_view = None;
                        }
                        if edited != before {
                            let key = if edited.enabled != before.enabled || edited.kind != before.kind {
                                None
                            } else if edited.frequency != before.frequency {
                                Some(format!("table-{}-frequency", before.id))
                            } else if edited.gain != before.gain {
                                Some(format!("table-{}-gain", before.id))
                            } else {
                                Some(format!("table-{}-q", before.id))
                            };
                            pending_edits.push((index, edited, key));
                        }
                    }
                    for (index, edited, key) in pending_edits {
                        self.apply_band_edit(index, edited, key);
                    }
                    if let Some(index) = clicked_row {
                        self.selected_band = self.studio.eq.bands.get(index).map(|b| b.id.clone());
                    }
                });
        });
    }

    fn draw_eq_graph(&mut self, ui: &mut egui::Ui, response: &egui::Response, painter: &egui::Painter) {
        let rect = response.rect;
        let metrics = GraphMetrics {
            left: rect.left() as f64 + 48.0,
            right: (rect.right() as f64 - 18.0).max(rect.left() as f64 + 49.0),
            top: rect.top() as f64 + 15.0,
            bottom: (rect.bottom() as f64 - 30.0).max(rect.top() as f64 + 16.0),
        };
        self.graph_metrics = Some(metrics);
        painter.rect_filled(rect, CornerRadius::same(7), graph_bg());
        painter.rect_stroke(
            rect,
            CornerRadius::same(7),
            Stroke::new(1.0, graph_border()),
            StrokeKind::Inside,
        );
        if rect.width() < 100.0 || rect.height() < 100.0 || metrics.right <= metrics.left || metrics.bottom <= metrics.top {
            return;
        }
        let range = self.studio.eq.range as f64;
        let frequency_ratio = MAX_FREQUENCY / MIN_FREQUENCY;
        let freq_to_x = |freq: f64| -> f64 {
            let ratio = (freq.clamp(MIN_FREQUENCY, MAX_FREQUENCY) / MIN_FREQUENCY).ln() / frequency_ratio.ln();
            metrics.left + ratio * (metrics.right - metrics.left)
        };
        let x_to_freq = |x: f64| -> f64 {
            let ratio = ((x - metrics.left) / (metrics.right - metrics.left)).clamp(0.0, 1.0);
            MIN_FREQUENCY * frequency_ratio.powf(ratio)
        };
        let gain_to_y = |gain: f64| -> f64 {
            let ratio = (range - gain.clamp(-range, range)) / (range * 2.0);
            metrics.top + ratio * (metrics.bottom - metrics.top)
        };
        let y_to_gain = |y: f64| -> f64 {
            let ratio = ((y - metrics.top) / (metrics.bottom - metrics.top)).clamp(0.0, 1.0);
            range - ratio * range * 2.0
        };
        let clamped_mode = self.studio.eq.curve_mode == CurveMode::Clamped;
        let preamp = self.studio.eq.preamp;
        let handle_y = |gain: f64| -> f64 {
            if clamped_mode {
                gain_to_y(gain + preamp)
            } else {
                gain_to_y(gain)
            }
        };
        let handle_gain = |y: f64| -> f64 {
            let gain = y_to_gain(y);
            if clamped_mode { gain - preamp } else { gain }
        };

        for (index, freq) in GRAPH_TICKS.iter().enumerate() {
            let x = freq_to_x(*freq);
            painter.line_segment(
                [Pos2::new(x as f32, metrics.top as f32), Pos2::new(x as f32, metrics.bottom as f32)],
                Stroke::new(
                    1.0,
                    if *freq == 1000.0 {
                        graph_grid_major()
                    } else {
                        graph_grid_minor()
                    },
                ),
            );
            let align = if index == 0 {
                Align2::LEFT_TOP
            } else if index == GRAPH_TICKS.len() - 1 {
                Align2::RIGHT_TOP
            } else {
                Align2::CENTER_TOP
            };
            painter.text(
                Pos2::new(x as f32, metrics.bottom as f32 + 9.0),
                align,
                format_frequency(*freq),
                FontId::proportional(11.0),
                text_muted(),
            );
        }
        let step = if range == 12.0 { 3.0 } else if range == 24.0 { 6.0 } else { 12.0 };
        let mut gain = -range;
        while gain <= range + 1e-9 {
            let y = gain_to_y(gain);
            painter.line_segment(
                [Pos2::new(metrics.left as f32, y as f32), Pos2::new(metrics.right as f32, y as f32)],
                Stroke::new(
                    1.0,
                    if gain == 0.0 {
                        graph_grid_zero()
                    } else {
                        graph_grid_minor()
                    },
                ),
            );
            let label = if gain > 0.0 {
                format!("+{}", gain as i32)
            } else {
                format!("{}", gain as i32)
            };
            painter.text(
                Pos2::new(metrics.left as f32 - 8.0, y as f32),
                Align2::RIGHT_CENTER,
                label,
                FontId::proportional(11.0),
                text_muted(),
            );
            gain += step;
        }

        // Pointer interactions are handled before drawing so the curve and
        // filter points update in the same frame as the pointer movement.
        let pointer = response
            .interact_pointer_pos()
            .or_else(|| ui.input(|i| i.pointer.hover_pos()));
        let inside_plot = |pos: Pos2| -> bool {
            let x = pos.x as f64;
            let y = pos.y as f64;
            x >= metrics.left && x <= metrics.right && y >= metrics.top && y <= metrics.bottom
        };
        let band_at_point = |px: f64, py: f64, bands: &[Band], selected: &Option<String>| -> Option<usize> {
            let mut order: Vec<usize> = (0..bands.len()).collect();
            if let Some(sel) = selected.as_ref().and_then(|id| bands.iter().position(|b| &b.id == id)) {
                order.retain(|i| *i != sel);
                order.push(sel);
            }
            order.into_iter().find(|&index| {
                let band = &bands[index];
                let bx = freq_to_x(band.frequency);
                let by = handle_y(band.gain);
                ((px - bx).powi(2) + (py - by).powi(2)).sqrt() <= 12.0
            })
        };

        let pressed_this_frame = response.hovered() && ui.input(|i| i.pointer.primary_pressed());
        if pressed_this_frame && self.graph_drag.is_none() {
            if let Some(pos) = pointer {
                if inside_plot(pos) {
                    if let Some(index) = band_at_point(pos.x as f64, pos.y as f64, &self.studio.eq.bands, &self.selected_band) {
                        let band = &self.studio.eq.bands[index];
                        let band_x = freq_to_x(band.frequency) as f32;
                        let band_y = handle_y(band.gain) as f32;
                        let grab_offset = Vec2::new(pos.x - band_x, pos.y - band_y);
                        let band_id = band.id.clone();
                        self.selected_band = Some(band_id.clone());
                        self.begin_drag_undo();
                        self.graph_drag = Some(GraphDrag { band_id, grab_offset });
                    }
                }
            }
        }
        if response.clicked() {
            if let Some(pos) = pointer {
                if inside_plot(pos) {
                    if let Some(index) = band_at_point(pos.x as f64, pos.y as f64, &self.studio.eq.bands, &self.selected_band) {
                        let band_id = self.studio.eq.bands[index].id.clone();
                        self.selected_band = Some(band_id.clone());
                        self.scroll_band_into_view = Some(band_id);
                    }
                }
            }
        }

        let primary_down = ui.input(|i| i.pointer.primary_down());
        let drag_pointer = pointer.or_else(|| ui.input(|i| i.pointer.latest_pos()));
        if self.graph_drag.is_some() && primary_down {
            if let Some(pos) = drag_pointer {
                let (band_id, grab_offset) = match self.graph_drag.as_ref() {
                    Some(drag) => (drag.band_id.clone(), drag.grab_offset),
                    None => (String::new(), Vec2::ZERO),
                };
                if let Some(index) = self.studio.eq.bands.iter().position(|b| b.id == band_id) {
                    let effective_x = (pos.x - grab_offset.x) as f64;
                    let effective_y = (pos.y - grab_offset.y) as f64;
                    let freq = x_to_freq(effective_x).clamp(MIN_FREQUENCY, MAX_FREQUENCY);
                    let gain = handle_gain(effective_y).clamp(-MAX_GAIN, MAX_GAIN);
                    if (self.studio.eq.bands[index].frequency - freq).abs() > 1e-9
                        || (self.studio.eq.bands[index].gain - gain).abs() > 1e-9
                    {
                        self.record_undo(None);
                        self.studio.eq.bands[index].frequency = freq;
                        self.studio.eq.bands[index].gain = gain;
                        self.studio.mark_dirty();
                    }
                }
            }
        }
        if self.graph_drag.is_some() && (response.drag_stopped() || ui.input(|i| i.pointer.primary_released() || !i.pointer.primary_down())) {
            self.graph_drag = None;
            self.end_drag_undo();
        }

        // Wheel over a band adjusts Q.
        if response.hovered() {
            if let Some(pos) = pointer.or_else(|| ui.input(|i| i.pointer.hover_pos())) {
                if inside_plot(pos) {
                    if let Some(index) = band_at_point(pos.x as f64, pos.y as f64, &self.studio.eq.bands, &self.selected_band) {
                        let scroll = ui.input(|i| i.raw_scroll_delta.y);
                        if scroll != 0.0 && self.studio.eq.curve_mode == CurveMode::Biquad {
                            let old_q = self.studio.eq.bands[index].q;
                            let q = (old_q * (-f64::from(scroll) * 0.002).exp()).clamp(MIN_Q, MAX_Q);
                            if (q - old_q).abs() > 1e-12 {
                                self.selected_band = Some(self.studio.eq.bands[index].id.clone());
                                let key = format!("wheel-{}", self.studio.eq.bands[index].id);
                                self.record_undo(Some(&key));
                                self.studio.eq.bands[index].q = q;
                                self.studio.mark_dirty();
                            }
                        }
                    }
                }
            }
        }

        if response.double_clicked() {
            if let Some(pos) = pointer.or_else(|| ui.input(|i| i.pointer.hover_pos())) {
                if inside_plot(pos) {
                    let freq = x_to_freq(pos.x as f64);
                    let gain = handle_gain(pos.y as f64);
                    self.add_band(Some(freq), Some(gain));
                }
            }
        }

        if self.graph_drag.is_some() {
            ui.ctx().set_cursor_icon(egui::CursorIcon::Grabbing);
        } else if let Some(pos) = ui.input(|i| i.pointer.hover_pos()) {
            if rect.contains(pos) {
                let over_band = inside_plot(pos)
                    && band_at_point(pos.x as f64, pos.y as f64, &self.studio.eq.bands, &self.selected_band).is_some();
                ui.ctx().set_cursor_icon(if over_band { egui::CursorIcon::Grab } else { egui::CursorIcon::Crosshair });
            }
        }

        self.ensure_curve();
        let zero_y = gain_to_y(0.0);
        let mut points: Vec<Pos2> = Vec::with_capacity(self.curve_cache.len());
        for (index, value) in self.curve_cache.iter().enumerate() {
            let x = metrics.left + (index as f64 / (self.curve_cache.len() - 1) as f64) * (metrics.right - metrics.left);
            let gain = if value.is_finite() { *value } else { 0.0 };
            points.push(Pos2::new(x as f32, gain_to_y(gain) as f32));
        }
        // Vertical-gradient translucent area fill.
        let color_for_y = |y: f32| -> Color32 {
            let t = ((y as f64 - metrics.top) / (metrics.bottom - metrics.top).max(1.0)).clamp(0.0, 1.0);
            let alpha = (38.0 - t * 26.0).round() as u8;
            accent_strong_alpha(alpha)
        };
        let mut mesh = Mesh::default();
        for pair in points.windows(2) {
            let a = pair[0];
            let b = pair[1];
            let a0 = Pos2::new(a.x, zero_y as f32);
            let b0 = Pos2::new(b.x, zero_y as f32);
            let base = mesh.vertices.len() as u32;
            mesh.colored_vertex(a, color_for_y(a.y));
            mesh.colored_vertex(b, color_for_y(b.y));
            mesh.colored_vertex(a0, color_for_y(a0.y));
            mesh.colored_vertex(b0, color_for_y(b0.y));
            mesh.add_triangle(base, base + 1, base + 2);
            mesh.add_triangle(base + 1, base + 3, base + 2);
        }
        painter.add(Shape::mesh(mesh));
        if points.len() >= 2 {
            painter.add(Shape::line(
                points.clone(),
                Stroke::new(5.0, accent_strong_alpha(28)),
            ));
            painter.add(Shape::line(points, Stroke::new(1.8, accent())));
        }

        // Band handles (selected drawn last/on top).
        let mut ordered: Vec<usize> = (0..self.studio.eq.bands.len()).collect();
        if let Some(selected) = self
            .selected_band
            .as_ref()
            .and_then(|id| self.studio.eq.bands.iter().position(|b| &b.id == id))
        {
            ordered.retain(|i| *i != selected);
            ordered.push(selected);
        }
        for index in ordered {
            let band = &self.studio.eq.bands[index];
            let x = freq_to_x(band.frequency) as f32;
            let y = handle_y(band.gain) as f32;
            let is_selected = self.selected_band.as_deref() == Some(band.id.as_str());
            let enabled = band.enabled;
            let radius = if is_selected { 8.0 } else { 6.5 };
            let stroke_color = if is_selected {
                selected()
            } else if enabled {
                band_enabled_stroke()
            } else {
                text_faint()
            };
            painter.circle_filled(Pos2::new(x, y), radius + 3.0, with_alpha(bg(), 80));
            painter.circle_filled(Pos2::new(x, y), radius, band_handle_bg());
            painter.circle_stroke(
                Pos2::new(x, y),
                radius,
                Stroke::new(if is_selected { 2.2 } else { 1.5 }, stroke_color),
            );
            painter.circle_filled(
                Pos2::new(x, y),
                2.0,
                if is_selected {
                    selected()
                } else if enabled {
                    accent()
                } else {
                    text_faint()
                },
            );
        }

    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn theme_preference_round_trips_and_defaults_to_crimson() {
        let dir = std::env::temp_dir().join(format!("lyra-eq-theme-{}", std::process::id()));
        let _ = std::fs::create_dir_all(&dir);
        let _ = std::fs::remove_file(theme_preference_path(&dir));
        assert_eq!(load_theme_preference(&dir), ThemeId::Crimson);
        save_theme_preference(&dir, ThemeId::Violet);
        assert_eq!(load_theme_preference(&dir), ThemeId::Violet);
        std::fs::write(theme_preference_path(&dir), "{\"theme\":\"bogus\"}").unwrap();
        assert_eq!(load_theme_preference(&dir), ThemeId::Crimson);
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn adding_band_preserves_existing_bands_and_places_point_safely() {
        let existing = vec![
            Band::new("PK", 120.0, 4.0, 1.2),
            Band::new("PK", 1000.0, -3.0, 2.0),
        ];
        let mut bands = existing.clone();
        let id = append_band(&mut bands, None, None);
        assert_eq!(&bands[..existing.len()], existing.as_slice());
        let added = bands.last().unwrap();
        assert_eq!(added.id, id);
        assert_eq!(added.gain, 0.0);
        assert!(added.frequency >= MIN_FREQUENCY && added.frequency <= MAX_FREQUENCY);
        for band in &existing {
            let separation = (added.frequency / band.frequency).max(band.frequency / added.frequency);
            assert!(separation >= 1.12, "new band too close to {} Hz", band.frequency);
        }
        let before_state = lyra_eq_backend::dsp::EqState {
            bands: existing,
            ..lyra_eq_backend::dsp::EqState::default()
        };
        let after_state = lyra_eq_backend::dsp::EqState {
            bands,
            ..lyra_eq_backend::dsp::EqState::default()
        };
        let before = response_curve(&before_state, 48000.0, 600);
        let after = response_curve(&after_state, 48000.0, 600);
        assert!(before.iter().zip(after.iter()).all(|(a, b)| (a - b).abs() < 1e-9));
    }

    #[test]
    fn import_file_resolves_included_equalizer_apo_configs() {
        let dir = std::env::temp_dir().join(format!("lyra-eq-include-{}", std::process::id()));
        let _ = std::fs::create_dir_all(&dir);
        std::fs::write(dir.join("peace.txt"), "Preamp: -3 dB\r\nFilter: ON PK Fc 1000 Hz Gain 4 dB Q 1.2\r\n").unwrap();
        std::fs::write(dir.join("config.txt"), "Include: peace.txt\r\nDevice: all\r\n").unwrap();
        let text = read_eq_import_text(&dir.join("config.txt")).expect("read include");
        let imported = import_eq_curve(&text).expect("parse include");
        assert_eq!(imported.state.preamp, -3.0);
        assert_eq!(imported.state.bands.len(), 1);
        assert!((imported.state.bands[0].frequency - 1000.0).abs() < 1e-9);
        assert!((imported.state.bands[0].gain - 4.0).abs() < 1e-9);
        let _ = std::fs::remove_dir_all(&dir);
    }
}

