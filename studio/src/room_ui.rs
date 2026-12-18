//! Native Room Simulator tab: top-down direct resize, 3D viewport with view
//! frustum, physics readouts/charts, BRIR synthesis preview and APO circuit.

use crate::room_topdown::{
    canvas_to_room, create_top_down_layout, hit_test_top_down, hit_test_wall_top_down, room_to_canvas,
    EdgeSide, HitTopDown, RectD, Stage,
};
use crate::room_view3d::{
    build_scene_3d, get_dimension_drag_vector, get_speaker_height_drag_vector, hit_test_room_3d,
    hit_test_wall_3d, project_room_corner_xy, Axis3D, Hit3D, Scene3D, ScreenPoint, View3DState,
};
use crate::ui_theme::*;
use lyra_eq_backend::headphone_eq::{self, HeadphoneCorrection, HeadphoneCurve, HeadphoneEntry};
use lyra_eq_backend::speaker_eq::{
    self, SpeakerCurve, SpeakerEntry, SpeakerMatchCurve, SpeakerMatchOptions,
};
use lyra_eq_backend::head_tracking::{
    apply_calibration, apply_tracking_pose, centered_yaw_deg, facing_from_yaw, normalize_facing,
    recenter_config, CalibrationCapture, CalibrationStep, HeadCalibration, HeadTracker,
    HeadTrackingConfig, HeadTrackingState, HeadTrackingStatus, MAX_FOV_DEGREES,
    MAX_POSE_RMS_PIXELS, MAX_YAW_MULTIPLIER, MIN_FOV_DEGREES, MIN_YAW_MULTIPLIER,
};
use lyra_eq_backend::room_acoustics::{compute_reflection_summary, EnumerateOptions, ReflectionSummary};
use lyra_eq_backend::room_audio::{
    encode_stereo_float32_wav, encode_pcm16_wav, convolve_fft, mix_dry_into_stereo,
    render_test_stimulus, synthesize_room_response, RoomResponse, SynthOptions,
};
use lyra_eq_backend::room_data::{
    compute_room_metrics, ear_resonance_curve, source_label, EarCurve, RoomMetrics, RoomState,
    UnitSystem, WallSide, EAR_TO_EAR_M, MAX_REFLECTION_ORDER, MAX_REFLECTION_TIME_MS,
    MAX_ROOM_DIMENSION_M, MAX_ROOM_HEIGHT_M, MAX_TEMPERATURE_C, MAX_WOOFER_LOWPASS_HZ,
    MAX_WOOFERS, MATERIALS, MIN_REFLECTION_ORDER, MIN_REFLECTION_TIME_MS, MIN_ROOM_DIMENSION_M,
    MIN_ROOM_HEIGHT_M, MIN_TEMPERATURE_C, MIN_WOOFER_LOWPASS_HZ,
};
use lyra_eq_backend::studio::{play_preview_wav, stop_preview, Studio};
use eframe::egui;
use egui::{
    Align, Align2, Color32, CornerRadius, FontId, Layout, Margin, Mesh, Pos2, Rect, Sense, Shape,
    Stroke, StrokeKind, Vec2,
};
use std::path::Path;

const GRID_STEPS: [f64; 8] = [0.1, 0.2, 0.25, 0.5, 1.0, 2.0, 5.0, 10.0];

fn units_preference_path(data_dir: &Path) -> std::path::PathBuf {
    data_dir.join("ui-units.json")
}

fn load_units_preference(data_dir: &Path) -> UnitSystem {
    let units = std::fs::read_to_string(units_preference_path(data_dir))
        .ok()
        .and_then(|text| serde_json::from_str::<serde_json::Value>(&text).ok())
        .and_then(|value| value.get("units").and_then(|v| v.as_str()).map(UnitSystem::parse));
    units.unwrap_or_default()
}

fn save_units_preference(data_dir: &Path, units: UnitSystem) {
    let content = serde_json::json!({ "units": units.key() }).to_string();
    let _ = std::fs::write(units_preference_path(data_dir), content);
}

fn format_length(units: UnitSystem, meters: f64, decimals: usize) -> String {
    format!(
        "{:.*} {}",
        decimals,
        units.length_from_meters(meters),
        units.length_symbol()
    )
}

fn format_room_dimensions(units: UnitSystem, width: f64, depth: f64, height: f64) -> String {
    format!(
        "{:.1} x {:.1} x {:.1} {}",
        units.length_from_meters(width),
        units.length_from_meters(depth),
        units.length_from_meters(height),
        units.length_symbol()
    )
}

fn material_label(material_id: &str) -> &'static str {
    MATERIALS
        .iter()
        .find(|material| material.id == material_id)
        .map(|material| material.label)
        .unwrap_or("Drywall (gypsum board)")
}


const INSET_EDGES: [(usize, usize); 12] = [
    (0, 1), (2, 3), (4, 5), (6, 7), (0, 2), (1, 3),
    (4, 6), (5, 7), (0, 4), (1, 5), (2, 6), (3, 7),
];

#[derive(Clone)]
enum TopDrag {
    None,
    Listener,
    Speaker(usize),
    Woofer(usize),
    RoomResize {
        edges: Vec<EdgeSide>,
        base_room: RoomState,
        start_scale: f64,
        start_rect: RectD,
        current_stage: Stage,
    },
}

enum ViewDrag {
    None,
    Axis {
        axis: Axis3D,
        base_room: RoomState,
        base_value: f64,
        last_value: f64,
        start_pos: Pos2,
        drag_dx: f64,
        drag_dy: f64,
    },
    SpeakerHeight {
        index: usize,
        base_room: RoomState,
        base_value: f64,
        last_value: f64,
        start_pos: Pos2,
        drag_dx: f64,
        drag_dy: f64,
    },
    Orbit {
        base_view: View3DState,
        start_pos: Pos2,
    },
    Orient {
        base_view: View3DState,
        start_pos: Pos2,
    },
    Roll {
        base_view: View3DState,
        start_pos: Pos2,
    },
}

#[derive(Clone, Copy, PartialEq, Eq)]
enum HeadphoneTargetMode {
    AutoEq,
    SpeakerRoom,
}

pub struct RoomUi {
    pub view3d: View3DState,
    units: UnitSystem,
    context_wall: Option<WallSide>,
    context_wall_in_3d: bool,
    top_drag: TopDrag,
    view_drag: ViewDrag,
    derived_key: String,
    metrics: Option<RoomMetrics>,
    ear_curve: Option<EarCurve>,
    summary: Option<ReflectionSummary>,
    synth_cache: Option<(String, RoomResponse)>,
    stimulus_kind: usize,
    save_room_name: String,
    saved_room_selected: Option<String>,
    room_notice: Option<(String, bool)>,
    hp_catalog: Vec<HeadphoneEntry>,
    hp_search: String,
    hp_selected: Option<String>,
    hp_curve: Option<HeadphoneCurve>,
    hp_notice: Option<(String, bool)>,
    hp_mode_initialized: bool,
    hp_target_mode: HeadphoneTargetMode,
    sp_catalog: Vec<SpeakerEntry>,
    sp_search: String,
    sp_selected: Option<String>,
    sp_curve: Option<SpeakerCurve>,
    sp_match: Option<SpeakerMatchCurve>,
    sp_woofer_gain_db: f64,
    audio_status: String,
    playing: bool,
    preview_config_copy: Option<&'static str>,
    head_tracker: HeadTracker,
    head_calibration: Option<HeadCalibration>,
    head_calibration_error: Option<String>,
    head_calibration_summary: Option<String>,
}

impl RoomUi {
    pub fn new(data_dir: &Path) -> Self {
        let units = load_units_preference(data_dir);
        RoomUi {
            view3d: View3DState::default(),
            units,
            context_wall: None,
            context_wall_in_3d: false,
            top_drag: TopDrag::None,
            view_drag: ViewDrag::None,
            derived_key: String::new(),
            metrics: None,
            ear_curve: None,
            summary: None,
            synth_cache: None,
            stimulus_kind: 0,
            save_room_name: String::new(),
            saved_room_selected: None,
            room_notice: None,
            hp_catalog: headphone_eq::cached_catalog(data_dir),
            hp_search: String::new(),
            hp_selected: None,
            hp_curve: None,
            hp_notice: None,
            hp_mode_initialized: false,
            hp_target_mode: HeadphoneTargetMode::AutoEq,
            sp_catalog: speaker_eq::cached_catalog(data_dir),
            sp_search: String::new(),
            sp_selected: None,
            sp_curve: None,
            sp_match: None,
            sp_woofer_gain_db: 0.0,
            audio_status: "Idle".to_string(),
            playing: false,
            preview_config_copy: None,
            head_tracker: HeadTracker::new(),
            head_calibration: None,
            head_calibration_error: None,
            head_calibration_summary: None,
        }
    }

    /// Poll the Argus worker and drive the Room Simulator listener facing from
    /// the current head yaw. Returns true while head tracking is enabled so the
    /// app keeps repainting for live pose updates.
    pub fn poll_head_tracking(&mut self, studio: &mut Studio) -> bool {
        let mut config = studio.head_tracking.normalized();
        if studio.head_tracking != config {
            studio.head_tracking = config.clone();
        }
        self.head_tracker.sync(&config);
        let status = self.head_tracker.poll_status();
        if !config.enabled {
            self.head_calibration = None;
            self.head_calibration_error = None;
        } else if self.head_calibration.is_none() && status.state == HeadTrackingState::Tracking {
            if let Some(pose) = status.pose {
                let mut needs_calibration = self.head_tracker.needs_calibration();
                let mut facing = studio.room.listener.facing_deg;
                let (config_changed, facing_changed) =
                    apply_tracking_pose(&mut config, pose, &mut needs_calibration, &mut facing);
                if config_changed {
                    studio.head_tracking = config.clone();
                    studio.mark_dirty();
                }
                if facing_changed {
                    studio.room.listener.facing_deg = normalize_facing(facing);
                }
                if !needs_calibration {
                    self.head_tracker.clear_calibration();
                }
            }
        }
        config.enabled
    }

    pub fn shutdown_head_tracking(&mut self) {
        self.head_tracker.stop();
    }

    pub fn is_dragging(&self) -> bool {
        !matches!(self.top_drag, TopDrag::None) || !matches!(self.view_drag, ViewDrag::None)
    }

    fn notify(&mut self, text: impl Into<String>, error: bool) {
        self.room_notice = Some((text.into(), error));
    }

    fn wall_material_menu(&mut self, ui: &mut egui::Ui, wall: WallSide, studio: &mut Studio) {
        ui.set_min_width(230.0);
        ui.label(heading_text(wall.label(), 12.5, text_header()));
        ui.label(body_text(
            format!("Current: {}", material_label(studio.room.wall_material(wall))),
            10.5,
            text_faint(),
        ));
        ui.separator();
        for material in MATERIALS {
            let selected = studio.room.wall_material(wall) == material.id;
            if ui.selectable_label(selected, material.label).clicked() {
                if !selected {
                    let mut next = studio.room.clone();
                    next.set_wall_material(wall, material.id);
                    studio.room = next.normalized();
                    studio.mark_dirty();
                    self.notify(format!("{} set to {}", wall.label(), material.label), false);
                }
                ui.close_menu();
            }
        }
        if studio.room.wall_material_override(wall).is_some() {
            ui.separator();
            let default_label = material_label(&studio.room.wall_material);
            if ui
                .button(format!("Use default wall material ({})", default_label))
                .clicked()
            {
                let mut next = studio.room.clone();
                next.clear_wall_material_override(wall);
                studio.room = next.normalized();
                studio.mark_dirty();
                self.notify(format!("{} restored to default wall material", wall.label()), false);
                ui.close_menu();
            }
        }
    }

    fn ensure_derived(&mut self, room: &RoomState) {
        let key = serde_json::to_string(&room.normalized()).unwrap_or_default();
        if self.derived_key != key || self.metrics.is_none() || self.ear_curve.is_none() || self.summary.is_none() {
            let normalized = room.normalized();
            self.metrics = Some(compute_room_metrics(&normalized));
            self.ear_curve = Some(ear_resonance_curve(96, normalized.temperature_c));
            self.summary = Some(compute_reflection_summary(&normalized, &EnumerateOptions::default()));
            self.derived_key = key;
        }
    }

    fn ensure_synth(&mut self, room: &RoomState) -> bool {
        let key = serde_json::to_string(&room.normalized()).unwrap_or_default();
        if self.synth_cache.as_ref().map(|(k, _)| k == &key).unwrap_or(false) {
            self.audio_status = "Response ready (cached)".to_string();
            return true;
        }
        self.audio_status = "Computing response...".to_string();
        match std::panic::catch_unwind(|| synthesize_room_response(&room.normalized(), &SynthOptions::default())) {
            Ok(response) => {
                self.audio_status = format!(
                    "Ready: {:.2} s, {} virtual channels",
                    response.duration_sec, response.virtual_channels
                );
                self.synth_cache = Some((key, response));
                true
            }
            Err(_) => {
                self.audio_status = "Simulation failed".to_string();
                false
            }
        }
    }

    fn stop_audio(&mut self) {
        if self.playing {
            stop_preview();
            self.playing = false;
            self.audio_status = "Stopped".to_string();
        }
    }

    fn play_audio(
        &mut self,
        room: &RoomState,
        original_mix_enabled: bool,
        original_mix_db: f64,
        room_preamp_db: f64,
        correction: Option<&HeadphoneCorrection>,
        eq: &lyra_eq_backend::dsp::EqState,
        room_bypass_eq: bool,
    ) {
        if self.playing {
            stop_preview();
            self.playing = false;
        }
        if !self.ensure_synth(room) {
            return;
        }
        let Some((_, response)) = self.synth_cache.as_ref() else {
            return;
        };
        let kinds = ["click", "noise", "sweep"];
        let kind = kinds[self.stimulus_kind.min(kinds.len() - 1)];
        let stimulus = render_test_stimulus(kind, response.sample_rate);
        let mut left = convolve_fft(&stimulus, &response.left);
        let mut right = convolve_fft(&stimulus, &response.right);
        let preamp_gain = 10.0f32.powf((room_preamp_db.clamp(-60.0, 0.0) / 20.0) as f32);
        if (preamp_gain - 1.0).abs() > 1e-6 {
            for sample in &mut left {
                *sample *= preamp_gain;
            }
            for sample in &mut right {
                *sample *= preamp_gain;
            }
        }
        let dry_mix = original_mix_enabled;
        let mix_db = original_mix_db.clamp(-60.0, 6.0);
        let dry_gain = if dry_mix {
            10.0f32.powf((mix_db / 20.0) as f32)
        } else {
            0.0
        };
        if dry_mix {
            if room_bypass_eq && !eq.bypass {
                let mut dry_left = stimulus.clone();
                let mut dry_right = stimulus.clone();
                lyra_eq_backend::dsp::apply_state_to_stereo(
                    &mut dry_left,
                    &mut dry_right,
                    response.sample_rate as f64,
                    eq,
                );
                for index in 0..stimulus.len() {
                    if index < left.len() {
                        left[index] += dry_left[index] * dry_gain;
                    }
                    if index < right.len() {
                        right[index] += dry_right[index] * dry_gain;
                    }
                }
            } else {
                mix_dry_into_stereo(&mut left, &mut right, &stimulus, dry_gain);
            }
        }
        if !room_bypass_eq && !eq.bypass {
            lyra_eq_backend::dsp::apply_state_to_stereo(
                &mut left,
                &mut right,
                response.sample_rate as f64,
                eq,
            );
        }
        if let Some(correction) = correction {
            headphone_eq::apply_correction_to_stereo(
                &mut left,
                &mut right,
                response.sample_rate as f64,
                correction,
            );
        }
        let gain = 0.35f32;
        let left: Vec<f32> = left.iter().map(|v| (v * gain).clamp(-1.0, 1.0)).collect();
        let right: Vec<f32> = right.iter().map(|v| (v * gain).clamp(-1.0, 1.0)).collect();
        let bytes = encode_pcm16_wav(&left, &right, response.sample_rate);
        let path = std::env::temp_dir().join("eqapo-studio-preview.wav");
        if let Err(error) = std::fs::write(&path, &bytes) {
            self.audio_status = format!("Preview write failed: {}", error);
            return;
        }
        match play_preview_wav(&path) {
            Ok(()) => {
                self.playing = true;
                self.audio_status = if dry_mix {
                    format!("Playing {} through BRIR + original channels ({:.1} dB)", kind, mix_db)
                } else {
                    format!("Playing {} through BRIR", kind)
                };
            }
            Err(error) => {
                self.playing = false;
                self.audio_status = format!("Playback failed: {}", error);
            }
        }
    }

    fn download_brir(&mut self, room: &RoomState, correction: Option<&HeadphoneCorrection>) {
        if !self.ensure_synth(room) {
            return;
        }
        let Some((_, response)) = self.synth_cache.as_ref() else {
            return;
        };
        let mut left = response.left.clone();
        let mut right = response.right.clone();
        if let Some(correction) = correction {
            headphone_eq::apply_correction_to_stereo(
                &mut left,
                &mut right,
                response.sample_rate as f64,
                correction,
            );
        }
        let units = self.units;
        let default_name = format!(
            "room-brir-{:.1}x{:.1}x{:.1}-{}.wav",
            units.length_from_meters(room.width),
            units.length_from_meters(room.depth),
            units.length_from_meters(room.height),
            units.length_symbol()
        );
        let Some(path) = rfd::FileDialog::new()
            .add_filter("WAV audio", &["wav"])
            .set_file_name(default_name)
            .save_file()
        else {
            return;
        };
        let bytes = encode_stereo_float32_wav(&left, &right, response.sample_rate);
        match std::fs::write(&path, &bytes) {
            Ok(()) => {
                self.audio_status = "BRIR WAV downloaded".to_string();
            }
            Err(error) => {
                self.audio_status = format!("Download failed: {}", error);
            }
        }
    }

    fn ui_saved_rooms(&mut self, ui: &mut egui::Ui, studio: &mut Studio) {
        card(ui, |ui| {
            ui.label(heading_text("Saved rooms", 15.0, text_header()));
            ui.label(body_text(
                "Save the current room layout and settings, or load a saved room into the simulator.",
                10.5,
                text_faint(),
            ));
            ui.add_space(8.0);
            let mut name = self.save_room_name.clone();
            let input_width = (ui.available_width() - 128.0).max(160.0);
            let mut save_clicked = false;
            ui.horizontal(|ui| {
                let response = ui.add_sized(
                    [input_width, 30.0],
                    egui::TextEdit::singleline(&mut name)
                        .hint_text(placeholder_text("Room name (blank = dimensions)"))
                        .vertical_align(Align::Center)
                        .margin(Margin::symmetric(12, 0)),
                );
                if response.lost_focus() && ui.input(|i| i.key_pressed(egui::Key::Enter)) {
                    save_clicked = true;
                }
                if styled_button(ui, "Save room", ButtonKind::Primary, false).clicked() {
                    save_clicked = true;
                }
            });
            self.save_room_name = name;
            if save_clicked {
                let mut target = self.save_room_name.trim().to_string();
                if target.is_empty() {
                    let units = self.units;
                    target = format!(
                        "{:.1}x{:.1}x{:.1} {}",
                        units.length_from_meters(studio.room.width),
                        units.length_from_meters(studio.room.depth),
                        units.length_from_meters(studio.room.height),
                        units.length_symbol()
                    );
                }
                match studio.save_room_named(&target) {
                    Ok(saved_name) => {
                        self.save_room_name.clear();
                        self.saved_room_selected = Some(saved_name);
                    }
                    Err(error) => self.notify(format!("Could not save room: {}", error), true),
                }
            }
            ui.add_space(8.0);
            if studio.saved_rooms.is_empty() {
                ui.label(body_text("No saved rooms yet.", 11.0, text_faint()));
                return;
            }
            let selection_valid = self
                .saved_room_selected
                .as_deref()
                .map(|name| studio.saved_rooms.iter().any(|saved| saved.name.eq_ignore_ascii_case(name)))
                .unwrap_or(false);
            if !selection_valid {
                self.saved_room_selected = studio.saved_rooms.first().map(|saved| saved.name.clone());
            }
            let mut selected_name = self.saved_room_selected.clone().unwrap_or_default();
            let selected_label = studio
                .saved_rooms
                .iter()
                .find(|saved| saved.name.eq_ignore_ascii_case(&selected_name))
                .map(|saved| {
                    format!(
                        "{} ({})",
                        saved.name,
                        format_room_dimensions(self.units, saved.room.width, saved.room.depth, saved.room.height)
                    )
                })
                .unwrap_or_else(|| "Select a saved room".to_string());
            let combo_width = (ui.available_width() - 152.0).max(150.0);
            let mut load_clicked = false;
            let mut delete_clicked = false;
            ui.horizontal(|ui| {
                egui::ComboBox::from_id_salt("saved_room_combo")
                    .selected_text(selected_label)
                    .width(combo_width)
                    .show_ui(ui, |ui| {
                        for saved in &studio.saved_rooms {
                            let label = format!(
                                "{} ({})",
                                saved.name,
                                format_room_dimensions(self.units, saved.room.width, saved.room.depth, saved.room.height)
                            );
                            ui.selectable_value(&mut selected_name, saved.name.clone(), label);
                        }
                    });
                if styled_button(ui, "Load", ButtonKind::Normal, false).clicked() {
                    load_clicked = true;
                }
                if styled_button(ui, "Delete", ButtonKind::Danger, false).clicked() {
                    delete_clicked = true;
                }
            });
            self.saved_room_selected = if selected_name.is_empty() {
                None
            } else {
                Some(selected_name.clone())
            };
            if load_clicked && !selected_name.is_empty() {
                if let Err(error) = studio.load_saved_room(&selected_name) {
                    self.notify(format!("Could not load room: {}", error), true);
                }
            }
            if delete_clicked && !selected_name.is_empty() {
                match studio.delete_saved_room(&selected_name) {
                    Ok(()) => {
                        self.saved_room_selected = studio.saved_rooms.first().map(|saved| saved.name.clone());
                    }
                    Err(error) => self.notify(format!("Could not delete room: {}", error), true),
                }
            }
        });
    }

    fn head_tracking_status_line(
        status: &HeadTrackingStatus,
        config: &HeadTrackingConfig,
    ) -> (String, Color32) {
        match &status.state {
            HeadTrackingState::Disabled => ("Head tracking stopped.".to_string(), text_faint()),
            HeadTrackingState::Starting => (
                "Starting camera and loading Argus models...".to_string(),
                warning(),
            ),
            HeadTrackingState::WaitingForFace => (
                "Waiting for a face (holding the last listener facing).".to_string(),
                warning(),
            ),
            HeadTrackingState::Tracking => {
                if let Some(pose) = status.pose {
                    let centered = centered_yaw_deg(config, pose.yaw);
                    let mapped = facing_from_yaw(config, pose.yaw);
                    (
                        format!(
                            "Tracking · yaw {:+.1}° (0° = center) · pitch {:+.1}° · roll {:+.1}° · RMS {:.1} px · listener facing {:.1}°",
                            centered, pose.pitch, pose.roll, pose.pose_rms, mapped
                        ),
                        success(),
                    )
                } else {
                    ("Tracking · pose unavailable".to_string(), warning())
                }
            }
            HeadTrackingState::LowConfidence => {
                if let Some(pose) = status.pose {
                    (
                        format!(
                            "Low confidence (RMS {:.1} > {:.0} px) — holding listener facing",
                            pose.pose_rms, MAX_POSE_RMS_PIXELS
                        ),
                        warning(),
                    )
                } else {
                    ("Low confidence — holding listener facing".to_string(), warning())
                }
            }
            HeadTrackingState::NoCamera => (
                "No webcam found (check the camera is connected and not in use by another app)."
                    .to_string(),
                warning(),
            ),
            HeadTrackingState::Error(message) => (message.clone(), danger()),
        }
    }

    fn ui_head_tracking(
        &mut self,
        ui: &mut egui::Ui,
        studio: &mut Studio,
        calibration_space: bool,
    ) {
        let status = self.head_tracker.status_snapshot();
        let last_pose = self.head_tracker.last_pose();
        let mut config = studio.head_tracking.normalized();
        let original = config.clone();
        let calibration_before = self.head_calibration.clone();
        let calibration_error = self.head_calibration_error.clone();
        let calibration_summary = self.head_calibration_summary.clone();
        let mut recenter = false;
        let mut retry_camera = false;
        let mut start_calibration = false;
        let mut cancel_calibration = false;
        card(ui, |ui| {
            ui.label(heading_text("Head tracking (Argus)", 15.0, text_header()));
            if let Some(calibration) = &calibration_before {
                let step = calibration.step();
                ui.label(body_text(
                    "Listener facing is zeroed and held while you complete the three calibration poses.",
                    10.5,
                    text_faint(),
                ));
                ui.add_space(8.0);
                ui.label(heading_text(
                    &format!("Step {} of 3", step.number()),
                    13.0,
                    text_header(),
                ));
                ui.label(heading_text(step.instruction(), 15.0, text_header()));
                ui.label(body_text(
                    if step == CalibrationStep::Center {
                        "Hold this pose and press Space to confirm. This pose and Listener facing become 0°."
                    } else {
                        "Hold this pose and press Space to confirm."
                    },
                    11.0,
                    text_soft(),
                ));
                ui.add_space(6.0);
                if let Some(error) = &calibration_error {
                    ui.label(body_text(error, 11.0, warning()));
                    ui.add_space(4.0);
                }
                if let Some(pose) = status.pose.or(last_pose) {
                    if let Some(centered) = calibration.centered_yaw_deg(pose.yaw) {
                        ui.label(body_text(
                            format!(
                                "Current pose · yaw {:+.1}° (0° = center) · RMS {:.1} px",
                                centered, pose.pose_rms
                            ),
                            11.0,
                            text_soft(),
                        ));
                    } else {
                        ui.label(body_text(
                            format!(
                                "Current pose · yaw {:+.1}° (raw; becomes 0° after center capture) · pitch {:+.1}° · roll {:+.1}° · RMS {:.1} px",
                                pose.yaw, pose.pitch, pose.roll, pose.pose_rms
                            ),
                            11.0,
                            text_soft(),
                        ));
                    }
                } else {
                    ui.label(body_text(
                        "Waiting for a confident head pose...",
                        11.0,
                        warning(),
                    ));
                }
                if calibration.center_yaw_deg().is_some() {
                    if let Some(left_delta) = calibration.left_delta_deg() {
                        ui.label(body_text(
                            format!(
                                "Captured · center 0.0° · left pose {:+.1}°",
                                left_delta
                            ),
                            10.5,
                            text_soft(),
                        ));
                    } else {
                        ui.label(body_text(
                            "Captured · center 0.0°",
                            10.5,
                            text_soft(),
                        ));
                    }
                }
                if status.state != HeadTrackingState::Tracking {
                    ui.add_space(4.0);
                    ui.horizontal_wrapped(|ui| {
                        let (status_text, status_color) =
                            Self::head_tracking_status_line(&status, &config);
                        ui.label(body_text(status_text, 10.5, status_color));
                        if matches!(
                            status.state,
                            HeadTrackingState::NoCamera | HeadTrackingState::Error(_)
                        ) {
                            if styled_button(ui, "Retry camera", ButtonKind::Normal, false).clicked() {
                                retry_camera = true;
                            }
                        }
                    });
                }
                ui.add_space(4.0);
                ui.horizontal_wrapped(|ui| {
                    if styled_button(ui, "Cancel calibration", ButtonKind::Normal, false).clicked() {
                        cancel_calibration = true;
                    }
                    ui.label(body_text("Space confirms the current pose.", 10.5, text_faint()));
                });
            } else {
                ui.label(body_text(
                    "Uses the connected webcam for face detection and head-pose yaw. Listener facing follows head movement; the last facing is held when no face is visible.",
                    10.5,
                    text_faint(),
                ));
                ui.add_space(8.0);
                ui.checkbox(
                    &mut config.enabled,
                    "Link webcam head orientation to the listener facing",
                );
                if config.enabled {
                    ui.add_space(8.0);
                    let column = ((ui.available_width() - 15.0) / 4.0).max(110.0);
                    let mut camera_index_value = config.camera_index as f64;
                    let mut fov_value = config.horizontal_fov_deg as f64;
                    let mut yaw_multiplier_value = config.yaw_multiplier as f64;
                    ui.horizontal(|ui| {
                        field_cell(ui, column, "Camera index", |ui| {
                            styled_drag_value(ui, &mut camera_index_value, 0.0..=15.0, 1.0, 0, column - 4.0);
                        });
                        field_cell(ui, column, "Horizontal FOV (deg)", |ui| {
                            styled_drag_value(
                                ui,
                                &mut fov_value,
                                MIN_FOV_DEGREES as f64..=MAX_FOV_DEGREES as f64,
                                1.0,
                                1,
                                column - 4.0,
                            );
                        });
                        field_cell(ui, column, "Yaw multiplier", |ui| {
                            styled_drag_value(
                                ui,
                                &mut yaw_multiplier_value,
                                MIN_YAW_MULTIPLIER as f64..=MAX_YAW_MULTIPLIER as f64,
                                0.05,
                                2,
                                column - 4.0,
                            );
                        });
                        field_cell(ui, column, "Center facing", |ui| {
                            ui.add_enabled_ui(false, |ui| {
                                let mut reference = config.base_facing_deg;
                                styled_drag_value(ui, &mut reference, 0.0..=359.0, 1.0, 1, column - 4.0);
                            });
                        });
                    });
                    config.camera_index = camera_index_value.round().clamp(0.0, 15.0) as u32;
                    config.horizontal_fov_deg = fov_value.clamp(MIN_FOV_DEGREES as f64, MAX_FOV_DEGREES as f64) as f32;
                    config.yaw_multiplier = yaw_multiplier_value
                        .clamp(MIN_YAW_MULTIPLIER as f64, MAX_YAW_MULTIPLIER as f64) as f32;
                    ui.add_space(6.0);
                    ui.horizontal_wrapped(|ui| {
                        ui.checkbox(&mut config.invert_yaw, "Invert yaw direction");
                        if styled_button(ui, "Recentre", ButtonKind::Normal, false).clicked() {
                            recenter = true;
                        }
                        if styled_button(ui, "Calibrate", ButtonKind::Normal, false).clicked() {
                            start_calibration = true;
                        }
                    });
                    ui.add_space(6.0);
                    ui.horizontal_wrapped(|ui| {
                        let (status_text, status_color) =
                            Self::head_tracking_status_line(&status, &config);
                        ui.label(body_text(status_text, 11.0, status_color));
                        if matches!(
                            status.state,
                            HeadTrackingState::NoCamera | HeadTrackingState::Error(_)
                        ) {
                            if styled_button(ui, "Retry camera", ButtonKind::Normal, false).clicked() {
                                retry_camera = true;
                            }
                        }
                    });
                    if let Some(pose) = status.pose.or(last_pose) {
                        let centered = centered_yaw_deg(&config, pose.yaw);
                        ui.label(body_text(
                            format!(
                                "Last pose · yaw {:+.1}° (0° = center) · pitch {:+.1}° · roll {:+.1}° · RMS {:.1} px",
                                centered, pose.pitch, pose.roll, pose.pose_rms
                            ),
                            10.5,
                            text_soft(),
                        ));
                    }
                    if let Some(count) = status.camera_count {
                        ui.label(body_text(format!("Cameras detected: {}", count), 10.5, text_faint()));
                    }
                    if let Some(summary) = &calibration_summary {
                        ui.add_space(4.0);
                        ui.label(body_text(summary, 10.5, success()));
                    }
                    ui.add_space(4.0);
                    ui.label(body_text(
                        "While tracking is enabled Listener facing is driven by Argus. Yaw and Listener facing are zeroed to the calibrated center pose (0°). Center facing is the room orientation used at 0°. Calibrate measures left/right turns from the center and derives the yaw multiplier; Recentre treats the current head position as 0° and zeroes Listener facing. Yaw direction: turning left decreases listener facing.",
                        10.5,
                        text_faint(),
                    ));
                }
            }
        });
        if retry_camera {
            self.head_tracker.stop();
        }
        if cancel_calibration || !config.enabled {
            self.head_calibration = None;
            self.head_calibration_error = None;
        }
        if calibration_space {
            if let Some(mut calibration) = self.head_calibration.take() {
                let live_pose = if status.state == HeadTrackingState::Tracking {
                    status.pose.or(last_pose)
                } else {
                    None
                };
                match live_pose {
                    Some(pose) => match calibration.capture(pose.yaw) {
                        Ok(CalibrationCapture::Progress(_step)) => {
                            self.head_calibration_error = None;
                            self.head_calibration = Some(calibration);
                        }
                        Ok(CalibrationCapture::Complete(result)) => {
                            config = apply_calibration(&config, &result);
                            self.head_calibration_error = None;
                            self.head_calibration_summary = Some(format!(
                                "Calibration complete · center 0.0° · Listener facing 0.0° · left turn {:.1}° · right turn {:.1}° → yaw multiplier {:.2}×",
                                result.left_delta_deg.abs(),
                                result.right_delta_deg.abs(),
                                result.yaw_multiplier
                            ));
                            self.head_tracker.clear_calibration();
                        }
                        Err(message) => {
                            self.head_calibration_error = Some(message);
                            self.head_calibration = Some(calibration);
                        }
                    },
                    None => {
                        self.head_calibration = Some(calibration);
                        self.head_calibration_error = Some(
                            "Waiting for a confident face pose. Face the camera and hold still, then press Space again."
                                .to_string(),
                        );
                    }
                }
            }
        }
        if start_calibration && config.enabled {
            self.head_calibration = Some(HeadCalibration::start());
            self.head_calibration_error = None;
            self.head_calibration_summary = None;
            studio.room.listener.facing_deg = 0.0;
            studio.mark_dirty();
        }
        if recenter {
            let center_yaw = status
                .pose
                .or(last_pose)
                .map(|pose| pose.yaw)
                .unwrap_or(config.yaw_center_deg);
            config = recenter_config(&config, center_yaw);
            studio.room.listener.facing_deg = 0.0;
            self.head_tracker.clear_calibration();
            self.head_calibration_error = None;
            self.head_calibration_summary = None;
        }
        if config != original {
            studio.head_tracking = config.normalized();
            studio.mark_dirty();
        } else if recenter {
            studio.mark_dirty();
        }
    }

    pub fn ui_setup(&mut self, ui: &mut egui::Ui, studio: &mut Studio) {
        let calibration_space = if self.head_calibration.is_some() {
            ui.ctx()
                .input_mut(|input| input.consume_key(egui::Modifiers::NONE, egui::Key::Space))
        } else {
            false
        };
        egui::ScrollArea::vertical().auto_shrink([false, false]).id_salt("room_setup_scroll").show(ui, |ui| {
            self.ui_saved_rooms(ui, studio);
            ui.add_space(12.0);
            card(ui, |ui| {
                ui.label(heading_text("Room geometry and sources", 15.0, text_header()));
                ui.label(body_text(
                    "Drag room edges/corners to resize (resets listener to centre and speakers to symmetric defaults); drag A/B, WF or the listener on the plan. Right-click a wall in the plan or 3D view to assign its material.",
                    10.5,
                    text_faint(),
                ));
                ui.add_space(8.0);
                ui.horizontal(|ui| {
                    ui.label(body_text("Units", 10.5, text_soft()));
                    let mut selected_units = self.units;
                    egui::ComboBox::from_id_salt("room_units")
                        .selected_text(selected_units.label())
                        .width(170.0)
                        .show_ui(ui, |ui| {
                            ui.selectable_value(&mut selected_units, UnitSystem::Metric, UnitSystem::Metric.label());
                            ui.selectable_value(&mut selected_units, UnitSystem::Imperial, UnitSystem::Imperial.label());
                        });
                    if selected_units != self.units {
                        self.units = selected_units;
                        save_units_preference(&studio.data_dir, selected_units);
                    }
                });
                if let Some((text, error)) = self.room_notice.clone() {
                    ui.add_space(8.0);
                    let mut dismiss = false;
                    if error {
                        error_notice(ui, |ui| {
                            ui.set_width(ui.available_width());
                            ui.horizontal(|ui| {
                                ui.label(body_text(text.clone(), 11.5, error_text()));
                                ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                                    if ui.add(egui::Button::new("Dismiss").min_size(Vec2::new(0.0, 24.0))).clicked() {
                                        dismiss = true;
                                    }
                                });
                            });
                        });
                    } else {
                        info_notice(ui, |ui| {
                            ui.set_width(ui.available_width());
                            ui.horizontal(|ui| {
                                ui.label(body_text(text.clone(), 11.5, info_text()));
                                ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                                    if ui.add(egui::Button::new("Dismiss").min_size(Vec2::new(0.0, 24.0))).clicked() {
                                        dismiss = true;
                                    }
                                });
                            });
                        });
                    }
                    if dismiss {
                        self.room_notice = None;
                    }
                }
                ui.add_space(10.0);

                let units = self.units;
                let original_room = studio.room.clone();
                let width_initial = units.length_from_meters(original_room.width);
                let depth_initial = units.length_from_meters(original_room.depth);
                let height_initial = units.length_from_meters(original_room.height);
                let temperature_initial = units.temperature_from_celsius(original_room.temperature_c);
                let mut width = width_initial;
                let mut depth = depth_initial;
                let mut height = height_initial;
                let mut temperature = temperature_initial;
                let mut facing = studio.room.listener.facing_deg;
                let mut reflection_order = studio.room.reflection_order;
                let mut max_time = studio.room.max_reflection_time_ms;
                let mut wall_material = studio.room.wall_material.clone();
                let mut floor_material = studio.room.floor_material.clone();
                let mut ceiling_material = studio.room.ceiling_material.clone();
                let head_tracking_enabled = studio.head_tracking.enabled;
                let cell_width = ((ui.available_width() - 20.0) / 3.0).max(112.0);
                let dimension_range = units.length_from_meters(MIN_ROOM_DIMENSION_M)
                    ..=units.length_from_meters(MAX_ROOM_DIMENSION_M);
                let height_range = units.length_from_meters(MIN_ROOM_HEIGHT_M)
                    ..=units.length_from_meters(MAX_ROOM_HEIGHT_M);
                let temperature_range = units.temperature_from_celsius(MIN_TEMPERATURE_C)
                    ..=units.temperature_from_celsius(MAX_TEMPERATURE_C);
                let length_speed = units.length_from_meters(0.1);

                ui.horizontal(|ui| {
                    field_cell(ui, cell_width, &format!("Width ({})", units.length_symbol()), |ui| {
                        styled_drag_value(ui, &mut width, dimension_range.clone(), length_speed, 2, cell_width - 4.0);
                    });
                    field_cell(ui, cell_width, &format!("Depth ({})", units.length_symbol()), |ui| {
                        styled_drag_value(ui, &mut depth, dimension_range.clone(), length_speed, 2, cell_width - 4.0);
                    });
                    field_cell(ui, cell_width, &format!("Height ({})", units.length_symbol()), |ui| {
                        styled_drag_value(ui, &mut height, height_range.clone(), length_speed, 2, cell_width - 4.0);
                    });
                });
                ui.horizontal(|ui| {
                    field_cell(ui, cell_width, &format!("Temperature ({})", units.temperature_symbol()), |ui| {
                        styled_drag_value(ui, &mut temperature, temperature_range.clone(), 0.5, 1, cell_width - 4.0);
                    });
                    field_cell(ui, cell_width, "Listener facing (deg)", |ui| {
                        ui.add_enabled_ui(!head_tracking_enabled, |ui| {
                            styled_drag_value(ui, &mut facing, 0.0..=359.0, 1.0, 1, cell_width - 4.0);
                        });
                    });
                    field_cell(ui, cell_width, "Reflection order", |ui| {
                        egui::ComboBox::from_id_salt("room_reflection_order")
                            .selected_text(if reflection_order == 0 {
                                "0 (direct only)".to_string()
                            } else {
                                reflection_order.to_string()
                            })
                            .width(cell_width - 8.0)
                            .show_ui(ui, |ui| {
                                for order in MIN_REFLECTION_ORDER..=MAX_REFLECTION_ORDER {
                                    ui.selectable_value(
                                        &mut reflection_order,
                                        order,
                                        if order == 0 { "0 (direct only)".to_string() } else { order.to_string() },
                                    );
                                }
                            });
                    });
                });
                ui.horizontal(|ui| {
                    field_cell(ui, cell_width, "Max reflection time (ms)", |ui| {
                        styled_drag_value(ui, &mut max_time, MIN_REFLECTION_TIME_MS..=MAX_REFLECTION_TIME_MS, 5.0, 0, cell_width - 4.0);
                    });
                    field_cell(ui, cell_width, "Wall material", |ui| {
                        material_combo(ui, "room_wall_material", &mut wall_material, cell_width - 8.0);
                    });
                    field_cell(ui, cell_width, "Floor material", |ui| {
                        material_combo(ui, "room_floor_material", &mut floor_material, cell_width - 8.0);
                    });
                });
                ui.horizontal(|ui| {
                    field_cell(ui, cell_width, "Ceiling material", |ui| {
                        material_combo(ui, "room_ceiling_material", &mut ceiling_material, cell_width - 8.0);
                    });
                });
                ui.label(body_text(
                    format!(
                        "Wall materials · Left: {} · Right: {} · Front: {} · Back: {}",
                        material_label(studio.room.wall_material(WallSide::Left)),
                        material_label(studio.room.wall_material(WallSide::Right)),
                        material_label(studio.room.wall_material(WallSide::Front)),
                        material_label(studio.room.wall_material(WallSide::Back))
                    ),
                    10.5,
                    text_soft(),
                ));

                let width = if width != width_initial {
                    units.length_to_meters(width).clamp(MIN_ROOM_DIMENSION_M, MAX_ROOM_DIMENSION_M)
                } else {
                    original_room.width
                };
                let depth = if depth != depth_initial {
                    units.length_to_meters(depth).clamp(MIN_ROOM_DIMENSION_M, MAX_ROOM_DIMENSION_M)
                } else {
                    original_room.depth
                };
                let height = if height != height_initial {
                    units.length_to_meters(height).clamp(MIN_ROOM_HEIGHT_M, MAX_ROOM_HEIGHT_M)
                } else {
                    original_room.height
                };
                let temperature = if temperature != temperature_initial {
                    units
                        .temperature_to_celsius(temperature)
                        .clamp(MIN_TEMPERATURE_C, MAX_TEMPERATURE_C)
                } else {
                    original_room.temperature_c
                };

                if width != original_room.width
                    || depth != original_room.depth
                    || height != original_room.height
                    || temperature != original_room.temperature_c
                    || facing != original_room.listener.facing_deg
                    || reflection_order != original_room.reflection_order
                    || max_time != original_room.max_reflection_time_ms
                    || wall_material != original_room.wall_material
                    || floor_material != original_room.floor_material
                    || ceiling_material != original_room.ceiling_material
                {
                    let dims_changed = width != original_room.width || depth != original_room.depth || height != original_room.height;
                    let mut next = studio.room.clone();
                    next.width = width;
                    next.depth = depth;
                    next.height = height;
                    next.temperature_c = temperature;
                    next.listener.facing_deg = facing;
                    next.reflection_order = reflection_order;
                    next.max_reflection_time_ms = max_time;
                    if wall_material != original_room.wall_material {
                        next.set_all_wall_materials(&wall_material);
                    }
                    next.floor_material = floor_material;
                    next.ceiling_material = ceiling_material;
                    next = next.normalized();
                    if dims_changed {
                        next = next.with_dimensions_reset_sources(next.width, next.depth, next.height);
                    }
                    if next != studio.room {
                        studio.room = next;
                        studio.mark_dirty();
                    }
                }

                ui.add_space(10.0);
                let canvas_w = ui.available_width().max(260.0);
                let (response, painter) = ui.allocate_painter(Vec2::new(canvas_w, 350.0), Sense::click_and_drag());
                self.top_down_canvas(ui, &response, &painter, studio);
                ui.add_space(6.0);
                soft_card(ui, |ui| {
                    ui.set_width(ui.available_width());
                    ui.label(body_text(
                        format!(
                            "Listener · x {} · y {} · facing {:.1} deg",
                            format_length(units, studio.room.listener.x, 2),
                            format_length(units, studio.room.listener.y, 2),
                            studio.room.listener.facing_deg
                        ),
                        11.5,
                        text_soft(),
                    ));
                });
                ui.add_space(8.0);
                let speaker_width = ((ui.available_width() - 10.0) / 2.0).max(140.0);
                ui.horizontal(|ui| {
                    for index in 0..studio.room.speakers.len().min(2) {
                        let mut speaker = studio.room.speakers[index].clone();
                        let before = speaker.clone();
                        let label = if index == 0 { "Speaker A" } else { "Speaker B" };
                        let color = if index == 0 { accent_strong() } else { selected() };
                        let content_width = (speaker_width - 20.0).max(120.0);
                        egui::Frame::new()
                            .fill(surface_soft())
                            .stroke(Stroke::new(1.0, border()))
                            .corner_radius(8)
                            .inner_margin(Margin::same(10))
                            .show(ui, |ui| {
                                ui.allocate_ui_with_layout(
                                    Vec2::new(content_width, 0.0),
                                    Layout::top_down(Align::Min),
                                    |ui| {
                                        ui.set_width(content_width);
                                        ui.label(heading_text(label, 12.0, color));
                                        ui.add_space(6.0);
                                        let half = ((content_width - 8.0) / 2.0).max(70.0);
                                        ui.horizontal(|ui| {
                                            ui.vertical(|ui| {
                                                ui.set_width(half);
                                                field_label(ui, "Gain (dB)");
                                                styled_drag_value(ui, &mut speaker.gain_db, -24.0..=24.0, 0.5, 1, half);
                                            });
                                            ui.vertical(|ui| {
                                                ui.set_width(half);
                                                field_label(ui, "Polarity");
                                                egui::ComboBox::from_id_salt(("room_speaker_polarity", index))
                                                    .selected_text(if speaker.polarity == -1 { "Invert" } else { "Normal" })
                                                    .width(half - 4.0)
                                                    .show_ui(ui, |ui| {
                                                        ui.selectable_value(&mut speaker.polarity, 1, "Normal");
                                                        ui.selectable_value(&mut speaker.polarity, -1, "Invert");
                                                    });
                                            });
                                        });
                                        ui.add_space(6.0);
                                        let z_initial = units.length_from_meters(speaker.z);
                                        let mut z_display = z_initial;
                                        field_label(ui, &format!("Height ({})", units.length_symbol()));
                                        styled_drag_value(
                                            ui,
                                            &mut z_display,
                                            0.0..=units.length_from_meters(studio.room.height.max(0.1)),
                                            units.length_from_meters(0.05),
                                            2,
                                            content_width,
                                        );
                                        if z_display != z_initial {
                                            speaker.z = units.length_to_meters(z_display);
                                        }
                                        ui.add_space(6.0);
                                        ui.label(body_text(
                                            format!(
                                                "x {} · y {} · z {} · gain {:.1} dB",
                                                format_length(units, speaker.x, 2),
                                                format_length(units, speaker.y, 2),
                                                format_length(units, speaker.z, 2),
                                                speaker.gain_db
                                            ),
                                            11.0,
                                            text_soft(),
                                        ));
                                    },
                                );
                            });
                        if speaker != before {
                            studio.room.speakers[index] = speaker;
                            studio.room = studio.room.normalized();
                            studio.mark_dirty();
                        }
                    }
                });
                ui.add_space(10.0);
                let mut add_woofer = false;
                let mut remove_woofer: Option<usize> = None;
                ui.horizontal_wrapped(|ui| {
                    ui.label(heading_text("Woofers (WF)", 12.0, text_header()));
                    ui.add_space(4.0);
                    ui.add_enabled_ui(studio.room.woofers.len() < MAX_WOOFERS, |ui| {
                        if styled_button(ui, "Add woofer", ButtonKind::Normal, false).clicked() {
                            add_woofer = true;
                        }
                    });
                    ui.label(body_text(
                        format!("{}/{}", studio.room.woofers.len(), MAX_WOOFERS),
                        10.0,
                        text_faint(),
                    ));
                });
                if add_woofer && studio.room.add_woofer() {
                    studio.mark_dirty();
                }
                let mut lowpass_display = studio.room.woofer_lowpass_hz;
                ui.horizontal(|ui| {
                    ui.label(body_text("WF low-pass", 10.5, text_soft()));
                    ui.add(
                        egui::Slider::new(
                            &mut lowpass_display,
                            MIN_WOOFER_LOWPASS_HZ..=MAX_WOOFER_LOWPASS_HZ,
                        )
                        .suffix(" Hz")
                        .fixed_decimals(0),
                    );
                });
                ui.label(body_text(
                    "WF sources are bass-only: frequencies above this 24 dB/oct low-pass cutoff are attenuated in the room simulation.",
                    10.0,
                    text_faint(),
                ));
                if (lowpass_display - studio.room.woofer_lowpass_hz).abs() > 1e-9 {
                    studio.room.woofer_lowpass_hz = lowpass_display
                        .clamp(MIN_WOOFER_LOWPASS_HZ, MAX_WOOFER_LOWPASS_HZ);
                    studio.room = studio.room.normalized();
                    studio.mark_dirty();
                }
                if studio.room.woofers.is_empty() {
                    ui.label(body_text(
                        "No woofers. Added woofers become movable WF sources mixed with A/B in the room simulation.",
                        10.5,
                        text_faint(),
                    ));
                }
                for index in 0..studio.room.woofers.len() {
                    let mut woofer = studio.room.woofers[index].clone();
                    let before = woofer.clone();
                    let label = woofer_label(index);
                    ui.add_space(6.0);
                    egui::Frame::new()
                        .fill(surface_soft())
                        .stroke(Stroke::new(1.0, border()))
                        .corner_radius(8)
                        .inner_margin(Margin::same(10))
                        .show(ui, |ui| {
                            ui.set_width(ui.available_width());
                            ui.horizontal(|ui| {
                                ui.label(heading_text(format!("{} · Woofer", label), 12.0, warning()));
                                ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                                    if styled_button(ui, "Remove", ButtonKind::Danger, false).clicked() {
                                        remove_woofer = Some(index);
                                    }
                                });
                            });
                            let content_width = ui.available_width().max(120.0);
                            let half = ((content_width - 8.0) / 2.0).max(70.0);
                            ui.add_space(6.0);
                            ui.horizontal(|ui| {
                                ui.vertical(|ui| {
                                    ui.set_width(half);
                                    field_label(ui, "Gain (dB)");
                                    styled_drag_value(ui, &mut woofer.gain_db, -24.0..=24.0, 0.5, 1, half);
                                });
                                ui.vertical(|ui| {
                                    ui.set_width(half);
                                    field_label(ui, "Polarity");
                                    egui::ComboBox::from_id_salt(("room_woofer_polarity", index))
                                        .selected_text(if woofer.polarity == -1 { "Invert" } else { "Normal" })
                                        .width(half - 4.0)
                                        .show_ui(ui, |ui| {
                                            ui.selectable_value(&mut woofer.polarity, 1, "Normal");
                                            ui.selectable_value(&mut woofer.polarity, -1, "Invert");
                                        });
                                });
                            });
                            ui.add_space(6.0);
                            ui.horizontal(|ui| {
                                ui.vertical(|ui| {
                                    ui.set_width(half);
                                    let x_initial = units.length_from_meters(woofer.x);
                                    let mut x_display = x_initial;
                                    field_label(ui, &format!("X ({})", units.length_symbol()));
                                    styled_drag_value(
                                        ui,
                                        &mut x_display,
                                        0.0..=units.length_from_meters(studio.room.width.max(0.1)),
                                        units.length_from_meters(0.05),
                                        2,
                                        half,
                                    );
                                    if x_display != x_initial {
                                        woofer.x = units.length_to_meters(x_display);
                                    }
                                });
                                ui.vertical(|ui| {
                                    ui.set_width(half);
                                    let y_initial = units.length_from_meters(woofer.y);
                                    let mut y_display = y_initial;
                                    field_label(ui, &format!("Y ({})", units.length_symbol()));
                                    styled_drag_value(
                                        ui,
                                        &mut y_display,
                                        0.0..=units.length_from_meters(studio.room.depth.max(0.1)),
                                        units.length_from_meters(0.05),
                                        2,
                                        half,
                                    );
                                    if y_display != y_initial {
                                        woofer.y = units.length_to_meters(y_display);
                                    }
                                });
                            });
                            ui.add_space(6.0);
                            let z_initial = units.length_from_meters(woofer.z);
                            let mut z_display = z_initial;
                            field_label(ui, &format!("Height ({})", units.length_symbol()));
                            styled_drag_value(
                                ui,
                                &mut z_display,
                                0.0..=units.length_from_meters(studio.room.height.max(0.1)),
                                units.length_from_meters(0.05),
                                2,
                                content_width,
                            );
                            if z_display != z_initial {
                                woofer.z = units.length_to_meters(z_display);
                            }
                            ui.add_space(6.0);
                            ui.label(body_text(
                                format!(
                                    "{} · x {} · y {} · z {} · gain {:.1} dB",
                                    label,
                                    format_length(units, woofer.x, 2),
                                    format_length(units, woofer.y, 2),
                                    format_length(units, woofer.z, 2),
                                    woofer.gain_db
                                ),
                                11.0,
                                text_soft(),
                            ));
                        });
                    if woofer != before {
                        studio.room.woofers[index] = woofer;
                        studio.room = studio.room.normalized();
                        studio.mark_dirty();
                    }
                }
                if let Some(index) = remove_woofer {
                    if studio.room.remove_woofer(index) {
                        studio.mark_dirty();
                    }
                }
            });
            ui.add_space(16.0);
            self.ui_head_tracking(ui, studio, calibration_space);
            ui.add_space(16.0);

            card(ui, |ui| {
                ui.horizontal(|ui| {
                    ui.vertical(|ui| {
                        ui.label(heading_text("3D view", 15.0, text_header()));
                        ui.label(body_text(
                            "Perspective world-space room with view frustum, resize handles and room orientation",
                            10.5,
                            text_faint(),
                        ));
                    });
                    ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                        if styled_button(ui, "Reset 3D view", ButtonKind::Normal, false).clicked() {
                            self.view3d = View3DState::default();
                        }
                        ui.add_space(8.0);
                        ui.label(body_text(
                            format!(
                                "View {:.0} deg / {:.0} deg · zoom {:.2}x",
                                self.view3d.camera_yaw_deg, self.view3d.camera_pitch_deg, self.view3d.zoom
                            ),
                            10.5,
                            text_faint(),
                        ));
                    });
                });
                ui.add_space(4.0);
                ui.label(body_text(
                    "Drag background: orbit · Wheel: zoom · Shift+drag: rotate room · Ctrl+drag: roll · Drag W/D/H handles to resize · Drag A/B/WF icons vertically to set height · Right-click a wall to set its material",
                    10.5,
                    text_faint(),
                ));
                ui.add_space(8.0);
                let (view_response, view_painter) = ui.allocate_painter(
                    Vec2::new(ui.available_width().max(260.0), 360.0),
                    Sense::click_and_drag(),
                );
                self.view3d_canvas(ui, &view_response, &view_painter, studio);
                ui.add_space(8.0);
                let mut yaw = self.view3d.room_yaw_deg;
                let mut pitch = self.view3d.room_pitch_deg;
                let mut roll = self.view3d.room_roll_deg;
                let orient_width = ((ui.available_width() - 20.0) / 3.0).max(100.0);
                ui.horizontal(|ui| {
                    field_cell(ui, orient_width, "Room yaw (deg, view-only)", |ui| {
                        styled_drag_value(ui, &mut yaw, 0.0..=359.0, 1.0, 1, orient_width - 4.0);
                    });
                    field_cell(ui, orient_width, "Room pitch (deg)", |ui| {
                        styled_drag_value(ui, &mut pitch, 0.0..=359.0, 1.0, 1, orient_width - 4.0);
                    });
                    field_cell(ui, orient_width, "Room roll (deg)", |ui| {
                        styled_drag_value(ui, &mut roll, 0.0..=359.0, 1.0, 1, orient_width - 4.0);
                    });
                });
                if yaw != self.view3d.room_yaw_deg || pitch != self.view3d.room_pitch_deg || roll != self.view3d.room_roll_deg {
                    self.view3d.room_yaw_deg = yaw;
                    self.view3d.room_pitch_deg = pitch;
                    self.view3d.room_roll_deg = roll;
                    self.view3d = self.view3d.normalized();
                }
            });
            ui.add_space(20.0);
        });
    }

    fn top_down_canvas(&mut self, ui: &mut egui::Ui, response: &egui::Response, painter: &egui::Painter, studio: &mut Studio) {
        let rect = response.rect;
        let origin = rect.min;
        let units = self.units;
        let width = rect.width() as f64;
        let height = rect.height() as f64;
        let pointer_local = |ui: &egui::Ui, response: &egui::Response| -> Option<(f64, f64)> {
            response
                .interact_pointer_pos()
                .or_else(|| ui.input(|i| i.pointer.interact_pos()))
                .or_else(|| ui.input(|i| i.pointer.hover_pos()))
                .map(|pos| ((pos.x - origin.x) as f64, (pos.y - origin.y) as f64))
        };
        let pressed = response.hovered() && ui.input(|i| i.pointer.primary_pressed());
        if (pressed || response.drag_started_by(egui::PointerButton::Primary)) && matches!(self.top_drag, TopDrag::None) {
            if let Some((lx, ly)) = pointer_local(ui, response) {
                match hit_test_top_down(lx, ly, width, height, &studio.room, None) {
                    HitTopDown::Listener => self.top_drag = TopDrag::Listener,
                    HitTopDown::Speaker(index) => self.top_drag = TopDrag::Speaker(index),
                    HitTopDown::Woofer(index) => self.top_drag = TopDrag::Woofer(index),
                    HitTopDown::RoomResize(edges) => {
                        let layout = create_top_down_layout(width, height, &studio.room, None);
                        if layout.scale_px_per_m > 0.0 && layout.room_rect.w > 0.0 && layout.room_rect.h > 0.0 {
                            self.top_drag = TopDrag::RoomResize {
                                edges,
                                base_room: studio.room.clone(),
                                start_scale: layout.scale_px_per_m,
                                start_rect: layout.room_rect,
                                current_stage: Stage {
                                    scale_px_per_m: layout.scale_px_per_m,
                                    origin_x: layout.room_rect.x,
                                    origin_y: layout.room_rect.y,
                                },
                            };
                        }
                    }
                    HitTopDown::None => {}
                }
            }
        }
        if response.dragged() {
            if let Some((lx, ly)) = pointer_local(ui, response) {
                let drag = std::mem::replace(&mut self.top_drag, TopDrag::None);
                match drag {
                    TopDrag::Listener => {
                        let layout = create_top_down_layout(width, height, &studio.room, None);
                        let (rx, ry) = canvas_to_room(&layout, lx, ly);
                        let x = (rx * 100.0).round() / 100.0;
                        let y = (ry * 100.0).round() / 100.0;
                        if studio.room.listener.x != x || studio.room.listener.y != y {
                            studio.room.listener.x = x;
                            studio.room.listener.y = y;
                            studio.room = studio.room.normalized();
                            studio.mark_dirty();
                        }
                        self.top_drag = TopDrag::Listener;
                    }
                    TopDrag::Speaker(index) => {
                        if index < studio.room.speakers.len() {
                            let layout = create_top_down_layout(width, height, &studio.room, None);
                            let (rx, ry) = canvas_to_room(&layout, lx, ly);
                            let x = (rx * 100.0).round() / 100.0;
                            let y = (ry * 100.0).round() / 100.0;
                            if studio.room.speakers[index].x != x || studio.room.speakers[index].y != y {
                                studio.room.speakers[index].x = x;
                                studio.room.speakers[index].y = y;
                                studio.room = studio.room.normalized();
                                studio.mark_dirty();
                            }
                        }
                        self.top_drag = TopDrag::Speaker(index);
                    }
                    TopDrag::Woofer(index) => {
                        if index < studio.room.woofers.len() {
                            let layout = create_top_down_layout(width, height, &studio.room, None);
                            let (rx, ry) = canvas_to_room(&layout, lx, ly);
                            let x = (rx * 100.0).round() / 100.0;
                            let y = (ry * 100.0).round() / 100.0;
                            if studio.room.woofers[index].x != x || studio.room.woofers[index].y != y {
                                studio.room.woofers[index].x = x;
                                studio.room.woofers[index].y = y;
                                studio.room = studio.room.normalized();
                                studio.mark_dirty();
                            }
                        }
                        self.top_drag = TopDrag::Woofer(index);
                    }
                    TopDrag::RoomResize { edges, base_room, start_scale, start_rect, current_stage } => {
                        if start_scale > 0.0 && start_rect.w > 0.0 && start_rect.h > 0.0 {
                            let anchor_left = start_rect.x;
                            let anchor_right = start_rect.x + start_rect.w;
                            let anchor_top = start_rect.y;
                            let anchor_bottom = start_rect.y + start_rect.h;
                            let mut new_width = base_room.width;
                            let mut new_depth = base_room.depth;
                            if edges.contains(&EdgeSide::Right) {
                                new_width = (lx - anchor_left) / start_scale;
                            } else if edges.contains(&EdgeSide::Left) {
                                new_width = (anchor_right - lx) / start_scale;
                            }
                            if edges.contains(&EdgeSide::Bottom) {
                                new_depth = (ly - anchor_top) / start_scale;
                            } else if edges.contains(&EdgeSide::Top) {
                                new_depth = (anchor_bottom - ly) / start_scale;
                            }
                            new_width = new_width.clamp(MIN_ROOM_DIMENSION_M, MAX_ROOM_DIMENSION_M);
                            new_depth = new_depth.clamp(MIN_ROOM_DIMENSION_M, MAX_ROOM_DIMENSION_M);
                            let origin_x = if edges.contains(&EdgeSide::Left) {
                                anchor_right - new_width * start_scale
                            } else {
                                anchor_left
                            };
                            let origin_y = if edges.contains(&EdgeSide::Top) {
                                anchor_bottom - new_depth * start_scale
                            } else {
                                anchor_top
                            };
                            let next_stage = Stage {
                                scale_px_per_m: start_scale,
                                origin_x,
                                origin_y,
                            };
                            let next_room = base_room.with_dimensions_reset_sources(new_width, new_depth, base_room.height);
                            if next_room != studio.room {
                                studio.room = next_room;
                                studio.mark_dirty();
                            }
                            self.top_drag = TopDrag::RoomResize {
                                edges,
                                base_room,
                                start_scale,
                                start_rect,
                                current_stage: next_stage,
                            };
                        } else {
                            let _ = current_stage;
                            self.top_drag = TopDrag::RoomResize { edges, base_room, start_scale, start_rect, current_stage };
                        }
                    }
                    TopDrag::None => {}
                }
            }
        }
        if response.drag_stopped() || ui.input(|i| i.pointer.primary_released()) {
            self.top_drag = TopDrag::None;
        }

        let fixed_stage = match &self.top_drag {
            TopDrag::RoomResize { current_stage, .. } => Some(*current_stage),
            _ => None,
        };
        let layout = create_top_down_layout(width, height, &studio.room, fixed_stage);
        let rect_room = layout.room_rect;
        painter.rect_filled(rect, CornerRadius::same(8), graph_bg());
        let to_screen = |x: f64, y: f64| -> Pos2 {
            Pos2::new(origin.x + x as f32, origin.y + y as f32)
        };
        if rect_room.w > 0.0 && rect_room.h > 0.0 {
            let room_rect = Rect::from_min_size(
                to_screen(rect_room.x, rect_room.y),
                Vec2::new(rect_room.w as f32, rect_room.h as f32),
            );
            painter.rect_filled(room_rect, CornerRadius::same(0), room_floor());
            // Grid.
            let scale = layout.scale_px_per_m;
            if scale > 0.0 && rect_room.w > 6.0 && rect_room.h > 6.0 {
                let target = 34.0 / scale;
                let step = GRID_STEPS.iter().copied().find(|s| *s >= target).unwrap_or(10.0);
                let x_count = ((layout.room.width - 1e-9) / step).floor().min(64.0) as i32;
                let y_count = ((layout.room.depth - 1e-9) / step).floor().min(64.0) as i32;
                for index in 1..=x_count {
                    let x = index as f64 * step;
                    if x >= layout.room.width - 1e-9 { break; }
                    let px = rect_room.x + x * scale;
                    painter.line_segment(
                        [to_screen(px, rect_room.y + 1.0), to_screen(px, rect_room.y + rect_room.h - 1.0)],
                        Stroke::new(1.0, room_grid()),
                    );
                }
                for index in 1..=y_count {
                    let y = index as f64 * step;
                    if y >= layout.room.depth - 1e-9 { break; }
                    let py = rect_room.y + y * scale;
                    painter.line_segment(
                        [to_screen(rect_room.x + 1.0, py), to_screen(rect_room.x + rect_room.w - 1.0, py)],
                        Stroke::new(1.0, room_grid()),
                    );
                }
            }
            // Room border and front wall highlight.
            painter.rect_stroke(room_rect, CornerRadius::same(0), Stroke::new(2.0, room_edge()), StrokeKind::Inside);
            painter.line_segment(
                [to_screen(rect_room.x, rect_room.y), to_screen(rect_room.x + rect_room.w, rect_room.y)],
                Stroke::new(1.5, accent_alpha(140)),
            );

            let listener_pos = room_to_canvas(&layout, layout.room.listener.x, layout.room.listener.y);
            let listener_screen = to_screen(listener_pos.0, listener_pos.1);
            let speaker_a = accent_strong();
            let speaker_b = selected();
            let speaker_icons = [speaker_a, speaker_b];
            let speaker_rgb = [[speaker_a.r(), speaker_a.g(), speaker_a.b()], [speaker_b.r(), speaker_b.g(), speaker_b.b()]];
            // Speaker cones.
            for (index, speaker) in layout.room.speakers.iter().enumerate() {
                let sp = room_to_canvas(&layout, speaker.x, speaker.y);
                let position = to_screen(sp.0, sp.1);
                let dx = listener_screen.x - position.x;
                let dy = listener_screen.y - position.y;
                let distance = (dx * dx + dy * dy).sqrt();
                let angle = if distance > 1e-3 { dy.atan2(dx) } else { -std::f32::consts::FRAC_PI_2 };
                let radius = (distance.min(rect_room.w as f32 * 0.25) * 0.5).clamp(12.0, 64.0);
                let half = std::f32::consts::FRAC_PI_6;
                let rgb = speaker_rgb[index % 2];
                let p1 = Pos2::new(position.x + (angle - half).cos() * radius, position.y + (angle - half).sin() * radius);
                let p2 = Pos2::new(position.x + (angle + half).cos() * radius, position.y + (angle + half).sin() * radius);
                painter.add(Shape::convex_polygon(
                    vec![position, p1, p2],
                    Color32::from_rgba_unmultiplied(rgb[0], rgb[1], rgb[2], 28),
                    Stroke::new(1.0, Color32::from_rgba_unmultiplied(rgb[0], rgb[1], rgb[2], 96)),
                ));
            }
            for (index, speaker) in layout.room.speakers.iter().enumerate() {
                let sp = room_to_canvas(&layout, speaker.x, speaker.y);
                let position = to_screen(sp.0, sp.1);
                let color = speaker_icons[index % 2];
                painter.circle_filled(position, 12.0, room_floor());
                painter.circle_stroke(position, 12.0, Stroke::new(2.0, color));
                painter.circle_stroke(position, 8.0, Stroke::new(1.0, Color32::from_rgba_unmultiplied(speaker_rgb[index % 2][0], speaker_rgb[index % 2][1], speaker_rgb[index % 2][2], 90)));
                painter.text(position, Align2::CENTER_CENTER, if index == 0 { "A" } else { "B" }, FontId::proportional(11.0), color);
            }
            let woofer_color = warning();
            for (index, woofer) in layout.room.woofers.iter().enumerate() {
                let sp = room_to_canvas(&layout, woofer.x, woofer.y);
                let position = to_screen(sp.0, sp.1);
                let dx = listener_screen.x - position.x;
                let dy = listener_screen.y - position.y;
                let distance = (dx * dx + dy * dy).sqrt();
                let angle = if distance > 1e-3 { dy.atan2(dx) } else { -std::f32::consts::FRAC_PI_2 };
                let radius = (distance.min(rect_room.w as f32 * 0.2) * 0.35).clamp(9.0, 40.0);
                let half = std::f32::consts::FRAC_PI_8;
                let p1 = Pos2::new(position.x + (angle - half).cos() * radius, position.y + (angle - half).sin() * radius);
                let p2 = Pos2::new(position.x + (angle + half).cos() * radius, position.y + (angle + half).sin() * radius);
                painter.add(Shape::convex_polygon(
                    vec![position, p1, p2],
                    Color32::from_rgba_unmultiplied(woofer_color.r(), woofer_color.g(), woofer_color.b(), 32),
                    Stroke::new(1.0, Color32::from_rgba_unmultiplied(woofer_color.r(), woofer_color.g(), woofer_color.b(), 96)),
                ));
                painter.circle_filled(position, 12.0, room_floor());
                painter.circle_stroke(position, 12.0, Stroke::new(2.0, woofer_color));
                painter.circle_stroke(
                    position,
                    7.0,
                    Stroke::new(1.0, with_alpha(woofer_color, 100)),
                );
                painter.text(
                    position,
                    Align2::CENTER_CENTER,
                    woofer_label(index),
                    FontId::proportional(if index == 0 { 10.0 } else { 8.5 }),
                    woofer_color,
                );
            }
            // Listener head, ears, facing arrow.
            let head_r = ((EAR_TO_EAR_M * 0.5 * layout.scale_px_per_m * 1.5) as f32).clamp(7.0, 18.0);
            let ear_r = (head_r * 0.42).max(2.5);
            let rad = (layout.room.listener.facing_deg as f32) * std::f32::consts::PI / 180.0;
            let fx = rad.sin();
            let fy = -rad.cos();
            let rx = rad.cos();
            let ry = rad.sin();
            for side in [-1.0f32, 1.0] {
                painter.circle_filled(Pos2::new(listener_screen.x + rx * head_r * side, listener_screen.y + ry * head_r * side), ear_r, room_listener_ear());
            }
            painter.circle_filled(listener_screen, head_r, room_speaker_fill());
            painter.circle_stroke(listener_screen, head_r, Stroke::new(1.8, text()));
            let tip = Pos2::new(listener_screen.x + fx * head_r * 2.6, listener_screen.y + fy * head_r * 2.6);
            painter.line_segment([Pos2::new(listener_screen.x + fx * (head_r + 1.5), listener_screen.y + fy * (head_r + 1.5)), tip], Stroke::new(2.0, text()));
            let back = head_r * 0.85;
            let wing = head_r * 0.5;
            painter.add(Shape::convex_polygon(
                vec![
                    tip,
                    Pos2::new(tip.x - fx * back - rx * wing, tip.y - fy * back - ry * wing),
                    Pos2::new(tip.x - fx * back + rx * wing, tip.y - fy * back + ry * wing),
                ],
                text(),
                Stroke::NONE,
            ));
            // Dimensions text.
            painter.text(to_screen(rect_room.x + rect_room.w / 2.0, (rect_room.y - 5.0).max(12.0)), Align2::CENTER_BOTTOM, format_length(units, layout.room.width, 2), FontId::proportional(11.0), text_faint());
            painter.text(to_screen((rect_room.x - 6.0).max(4.0), rect_room.y + rect_room.h / 2.0), Align2::CENTER_CENTER, format_length(units, layout.room.depth, 2), FontId::proportional(11.0), text_faint());
            // Resize handles.
            let accent = accent_alpha(185);
            let right = rect_room.x + rect_room.w;
            let bottom = rect_room.y + rect_room.h;
            for (cx, cy, w, h) in [
                (rect_room.x + rect_room.w / 2.0, rect_room.y, 18.0, 4.0),
                (rect_room.x + rect_room.w / 2.0, bottom, 18.0, 4.0),
                (rect_room.x, rect_room.y + rect_room.h / 2.0, 4.0, 18.0),
                (right, rect_room.y + rect_room.h / 2.0, 4.0, 18.0),
            ] {
                let r = Rect::from_center_size(to_screen(cx, cy), Vec2::new(w as f32, h as f32));
                painter.rect_filled(r, CornerRadius::same(1), accent);
            }
            for (cx, cy) in [(rect_room.x, rect_room.y), (right, rect_room.y), (rect_room.x, bottom), (right, bottom)] {
                let r = Rect::from_center_size(to_screen(cx, cy), Vec2::new(7.0, 7.0));
                painter.rect_filled(r, CornerRadius::same(0), room_floor());
                painter.rect_stroke(r, CornerRadius::same(0), Stroke::new(1.5, accent), StrokeKind::Inside);
            }
        }
        painter.rect_stroke(rect, CornerRadius::same(8), Stroke::new(1.0, border()), StrokeKind::Inside);

        if response.hovered() && matches!(self.top_drag, TopDrag::None) {
            if let Some(pos) = ui.input(|i| i.pointer.hover_pos()) {
                let lx = (pos.x - origin.x) as f64;
                let ly = (pos.y - origin.y) as f64;
                let cursor = match hit_test_top_down(lx, ly, width, height, &studio.room, None) {
                    HitTopDown::RoomResize(edges) => match (edges.contains(&EdgeSide::Left) || edges.contains(&EdgeSide::Right), edges.contains(&EdgeSide::Top) || edges.contains(&EdgeSide::Bottom)) {
                        (true, true) => egui::CursorIcon::ResizeNwSe,
                        (true, false) => egui::CursorIcon::ResizeHorizontal,
                        (false, true) => egui::CursorIcon::ResizeVertical,
                        _ => egui::CursorIcon::Default,
                    },
                    HitTopDown::Speaker(_) | HitTopDown::Woofer(_) | HitTopDown::Listener => {
                        egui::CursorIcon::Grab
                    }
                    HitTopDown::None => egui::CursorIcon::Default,
                };
                ui.ctx().set_cursor_icon(cursor);
            }
        }
        if response.secondary_clicked() {
            self.context_wall_in_3d = false;
            self.context_wall = pointer_local(ui, response)
                .and_then(|(lx, ly)| hit_test_wall_top_down(lx, ly, width, height, &studio.room, None));
        }
        if !self.context_wall_in_3d {
            if let Some(wall) = self.context_wall {
                response.context_menu(|ui| {
                    self.wall_material_menu(ui, wall, studio);
                });
            }
        }
    }

    fn view3d_canvas(&mut self, ui: &mut egui::Ui, response: &egui::Response, painter: &egui::Painter, studio: &mut Studio) {
        let rect = response.rect;
        let origin = rect.min;
        let units = self.units;
        let width = rect.width() as f64;
        let height = rect.height() as f64;
        let local_pointer = |ui: &egui::Ui, response: &egui::Response| -> Option<Pos2> {
            response
                .interact_pointer_pos()
                .or_else(|| ui.input(|i| i.pointer.interact_pos()))
                .or_else(|| ui.input(|i| i.pointer.hover_pos()))
        };
        let pressed = response.hovered() && ui.input(|i| i.pointer.primary_pressed());
        if (pressed || response.drag_started_by(egui::PointerButton::Primary)) && matches!(self.view_drag, ViewDrag::None) {
            if let Some(pos) = local_pointer(ui, response) {
                let lx = (pos.x - origin.x) as f64;
                let ly = (pos.y - origin.y) as f64;
                match hit_test_room_3d(lx, ly, width, height, &studio.room, &self.view3d) {
                    Hit3D::Handle(axis) => {
                        let (dx, dy) = get_dimension_drag_vector(axis, &studio.room, &self.view3d, width, height);
                        if (dx * dx + dy * dy).sqrt() > 0.5 {
                            let base_value = axis.value(&studio.room);
                            self.view_drag = ViewDrag::Axis {
                                axis,
                                base_room: studio.room.clone(),
                                base_value,
                                last_value: base_value,
                                start_pos: pos,
                                drag_dx: dx,
                                drag_dy: dy,
                            };
                        }
                    }
                    Hit3D::Speaker(index) => {
                        let (dx, dy) = get_speaker_height_drag_vector(index, &studio.room, &self.view3d, width, height);
                        if (dx * dx + dy * dy).sqrt() > 0.5 {
                            let base_value = studio.room.source(index).map(|s| s.z).unwrap_or(0.0);
                            self.view_drag = ViewDrag::SpeakerHeight {
                                index,
                                base_room: studio.room.clone(),
                                base_value,
                                last_value: base_value,
                                start_pos: pos,
                                drag_dx: dx,
                                drag_dy: dy,
                            };
                        } else {
                            let base_view = self.view3d.clone();
                            self.view_drag = ViewDrag::Orbit { base_view, start_pos: pos };
                        }
                    }
                    Hit3D::Background => {
                        let modifiers = ui.input(|i| i.modifiers);
                        let base_view = self.view3d.clone();
                        if modifiers.shift {
                            self.view_drag = ViewDrag::Orient { base_view, start_pos: pos };
                        } else if modifiers.ctrl || modifiers.command {
                            self.view_drag = ViewDrag::Roll { base_view, start_pos: pos };
                        } else {
                            self.view_drag = ViewDrag::Orbit { base_view, start_pos: pos };
                        }
                    }
                }
            }
        }
        if response.dragged() {
            if let Some(pos) = local_pointer(ui, response) {
                let drag = std::mem::replace(&mut self.view_drag, ViewDrag::None);
                match drag {
                    ViewDrag::Axis { axis, base_room, base_value, last_value, start_pos, drag_dx, drag_dy } => {
                        let len_sq = drag_dx * drag_dx + drag_dy * drag_dy;
                        if len_sq > 1e-6 {
                            let delta_meters = ((pos.x - start_pos.x) as f64 * drag_dx + (pos.y - start_pos.y) as f64 * drag_dy) / len_sq;
                            let min = if axis == Axis3D::Height { MIN_ROOM_HEIGHT_M } else { MIN_ROOM_DIMENSION_M };
                            let max = if axis == Axis3D::Height { MAX_ROOM_HEIGHT_M } else { MAX_ROOM_DIMENSION_M };
                            let value = (base_value + delta_meters).clamp(min, max);
                            let mut new_last = last_value;
                            if value != last_value {
                                new_last = value;
                                let (w, d, h) = match axis {
                                    Axis3D::Width => (value, base_room.depth, base_room.height),
                                    Axis3D::Depth => (base_room.width, value, base_room.height),
                                    Axis3D::Height => (base_room.width, base_room.depth, value),
                                };
                                let next_room = base_room.with_dimensions_reset_sources(w, d, h);
                                if next_room != studio.room {
                                    studio.room = next_room;
                                    studio.mark_dirty();
                                }
                            }
                            self.view_drag = ViewDrag::Axis {
                                axis, base_room, base_value, last_value: new_last, start_pos, drag_dx, drag_dy,
                            };
                        } else {
                            self.view_drag = ViewDrag::Axis { axis, base_room, base_value, last_value, start_pos, drag_dx, drag_dy };
                        }
                    }
                    ViewDrag::SpeakerHeight { index, base_room, base_value, last_value, start_pos, drag_dx, drag_dy } => {
                        let len_sq = drag_dx * drag_dx + drag_dy * drag_dy;
                        if len_sq > 1e-6 {
                            let delta_meters = ((pos.x - start_pos.x) as f64 * drag_dx + (pos.y - start_pos.y) as f64 * drag_dy) / len_sq;
                            let max_z = base_room.height.max(0.1);
                            let value = (base_value + delta_meters).clamp(0.0, max_z);
                            let mut new_last = last_value;
                            if value != last_value {
                                new_last = value;
                                let mut next = base_room.clone();
                                if let Some(speaker) = next.source_mut(index) {
                                    speaker.z = value;
                                    let next_room = next.normalized();
                                    if next_room != studio.room {
                                        studio.room = next_room;
                                        studio.mark_dirty();
                                    }
                                }
                            }
                            self.view_drag = ViewDrag::SpeakerHeight {
                                index, base_room, base_value, last_value: new_last, start_pos, drag_dx, drag_dy,
                            };
                        } else {
                            self.view_drag = ViewDrag::SpeakerHeight {
                                index, base_room, base_value, last_value, start_pos, drag_dx, drag_dy,
                            };
                        }
                    }
                    ViewDrag::Orbit { base_view, start_pos } => {
                        let dx = (pos.x - start_pos.x) as f64;
                        let dy = (pos.y - start_pos.y) as f64;
                        self.view3d = View3DState {
                            camera_yaw_deg: base_view.camera_yaw_deg - dx * 0.45,
                            camera_pitch_deg: base_view.camera_pitch_deg - dy * 0.35,
                            ..base_view.clone()
                        }.normalized();
                        self.view_drag = ViewDrag::Orbit { base_view: self.view3d.clone(), start_pos: pos };
                    }
                    ViewDrag::Orient { base_view, start_pos } => {
                        let dx = (pos.x - start_pos.x) as f64;
                        let dy = (pos.y - start_pos.y) as f64;
                        self.view3d = View3DState {
                            room_yaw_deg: base_view.room_yaw_deg + dx * 0.5,
                            room_pitch_deg: base_view.room_pitch_deg + dy * 0.5,
                            ..base_view.clone()
                        }.normalized();
                        self.view_drag = ViewDrag::Orient { base_view: self.view3d.clone(), start_pos: pos };
                    }
                    ViewDrag::Roll { base_view, start_pos } => {
                        let dx = (pos.x - start_pos.x) as f64;
                        self.view3d = View3DState {
                            room_roll_deg: base_view.room_roll_deg + dx * 0.5,
                            ..base_view.clone()
                        }.normalized();
                        self.view_drag = ViewDrag::Roll { base_view: self.view3d.clone(), start_pos: pos };
                    }
                    ViewDrag::None => {}
                }
            }
        }
        if response.drag_stopped() || ui.input(|i| i.pointer.primary_released()) {
            self.view_drag = ViewDrag::None;
        }
        if response.hovered() {
            // Take ownership of the scroll delta while the pointer is over the
            // 3D viewport; otherwise the parent setup ScrollArea also scrolls.
            let scroll = ui.input_mut(|input| {
                let delta = input.smooth_scroll_delta.y;
                input.smooth_scroll_delta = Vec2::ZERO;
                input.raw_scroll_delta = Vec2::ZERO;
                delta
            });
            if scroll != 0.0 {
                // Positive wheel delta is scrolling up: zoom in; negative
                // (scrolling down) zooms out.
                self.view3d = View3DState {
                    zoom: self.view3d.zoom * f64::from(scroll * 0.002).exp(),
                    ..self.view3d.clone()
                }.normalized();
            }
            if matches!(self.view_drag, ViewDrag::None) {
                if let Some(pos) = ui.input(|i| i.pointer.hover_pos()) {
                    let lx = (pos.x - origin.x) as f64;
                    let ly = (pos.y - origin.y) as f64;
                    let cursor = match hit_test_room_3d(lx, ly, width, height, &studio.room, &self.view3d) {
                        Hit3D::Handle(_) => egui::CursorIcon::PointingHand,
                        Hit3D::Speaker(_) => egui::CursorIcon::ResizeVertical,
                        Hit3D::Background => egui::CursorIcon::Grab,
                    };
                    ui.ctx().set_cursor_icon(cursor);
                }
            }
        }

        let scene = build_scene_3d(&studio.room, &self.view3d, width, height);
        painter.rect_filled(rect, CornerRadius::same(8), graph_bg());
        let to_screen = |p: ScreenPoint| -> Pos2 {
            Pos2::new(origin.x + p.x as f32, origin.y + p.y as f32)
        };
        let face_colors = room_face_colors();
        let mut faces = scene.faces.iter().collect::<Vec<_>>();
        faces.sort_by(|a, b| b.avg_depth.partial_cmp(&a.avg_depth).unwrap_or(std::cmp::Ordering::Equal));
        for face in faces {
            let points: Vec<Pos2> = face.points.iter().map(|p| to_screen(*p)).collect();
            let color = face_colors[face.kind.min(face_colors.len() - 1)];
            painter.add(Shape::convex_polygon(points, color, Stroke::NONE));
        }
        for segment in &scene.grid {
            painter.line_segment(
                [to_screen(segment.a), to_screen(segment.b)],
                Stroke::new(1.0, with_alpha(room_edge(), 88)),
            );
        }
        for edge in &scene.edges {
            painter.line_segment(
                [to_screen(edge.a), to_screen(edge.b)],
                Stroke::new(if edge.front { 1.4 } else { 1.1 }, if edge.front { accent_alpha(160) } else { room_edge() }),
            );
        }
        for speaker in &scene.speakers {
            let base = to_screen(speaker.base);
            let top = to_screen(speaker.top);
            let color = Color32::from_rgb(speaker.color[0], speaker.color[1], speaker.color[2]);
            painter.line_segment([base, top], Stroke::new(2.0, Color32::from_rgba_unmultiplied(speaker.color[0], speaker.color[1], speaker.color[2], 180)));
            painter.circle_filled(base, (speaker.radius as f32 * 0.34).max(2.0), Color32::from_rgba_unmultiplied(speaker.color[0], speaker.color[1], speaker.color[2], 90));
            painter.circle_filled(top, speaker.radius as f32, room_speaker_fill());
            painter.circle_stroke(top, speaker.radius as f32, Stroke::new(2.0, color));
            painter.text(top, Align2::CENTER_CENTER, &speaker.label, FontId::proportional(11.0), color);
        }
        if let Some(listener) = &scene.listener {
            let head = to_screen(listener.head);
            let radius = listener.radius as f32;
            painter.circle_filled(head, radius, room_speaker_fill());
            painter.circle_stroke(head, radius, Stroke::new(1.6, text()));
            painter.circle_filled(head, (radius * 0.18).max(1.5), text());
            if let Some(tip_point) = listener.tip {
                let tip = to_screen(tip_point);
                painter.line_segment([head, tip], Stroke::new(2.0, text()));
                let angle = (tip.y - head.y).atan2(tip.x - head.x);
                let wing = (radius * 0.55).max(4.0);
                painter.add(Shape::convex_polygon(
                    vec![
                        tip,
                        Pos2::new(tip.x - (angle - 0.5).cos() * wing, tip.y - (angle - 0.5).sin() * wing),
                        Pos2::new(tip.x - (angle + 0.5).cos() * wing, tip.y - (angle + 0.5).sin() * wing),
                    ],
                    text(),
                    Stroke::NONE,
                ));
            }
        }
        for handle in &scene.handles {
            let color = Color32::from_rgb(handle.color[0], handle.color[1], handle.color[2]);
            if let (Some(a), Some(b)) = (handle.line_a, handle.line_b) {
                painter.line_segment([to_screen(a), to_screen(b)], Stroke::new(2.0, Color32::from_rgba_unmultiplied(handle.color[0], handle.color[1], handle.color[2], 160)));
            }
            let center = Pos2::new(origin.x + handle.x as f32, origin.y + handle.y as f32);
            painter.circle_filled(center, 10.0, room_floor());
            painter.circle_stroke(center, 10.0, Stroke::new(2.2, color));
            painter.text(center, Align2::CENTER_CENTER, handle.label, FontId::proportional(11.0), color);
            let text_pos = Pos2::new((center.x).clamp(origin.x + 48.0, origin.x + rect.width() - 48.0), (center.y - 21.0).clamp(origin.y + 14.0, origin.y + rect.height() - 14.0));
            let text = format!("{} {}", handle.label, format_length(units, handle.value, 2));
            let bg_width = (text.chars().count() as f32 * 6.3 + 14.0).max(72.0);
            let bg = Rect::from_center_size(text_pos, Vec2::new(bg_width, 16.0));
            painter.rect_filled(bg, CornerRadius::same(3), room_overlay_bg());
            painter.text(text_pos, Align2::CENTER_CENTER, text, FontId::proportional(11.0), color);
        }

        // Overlay: view/room status, axis triad, frustum inset, help.
        let view = &self.view3d;
        let mut status = format!("view {:.0} deg / {:.0} deg | zoom {:.2}x | FOV {:.0} deg", view.camera_yaw_deg, view.camera_pitch_deg, view.zoom, scene.camera.fov_deg);
        if view.room_yaw_deg != 0.0 || view.room_pitch_deg != 0.0 || view.room_roll_deg != 0.0 {
            status.push_str(&format!(" | room {:.0}/{:.0}/{:.0}", view.room_yaw_deg, view.room_pitch_deg, view.room_roll_deg));
        }
        painter.text(Pos2::new(origin.x + 10.0, origin.y + 8.0), Align2::LEFT_TOP, status, FontId::proportional(11.0), text_soft());

        let base = Pos2::new(origin.x + rect.width() - 40.0, origin.y + 34.0);
        let axes = [
            ([1.0, 0.0, 0.0], accent(), "X"),
            ([0.0, 1.0, 0.0], selected(), "Y"),
            ([0.0, 0.0, 1.0], success(), "Z"),
        ];
        for (vec, color, label) in axes {
            let dx = (vec[0] * scene.camera.right[0] + vec[1] * scene.camera.right[1] + vec[2] * scene.camera.right[2]) * 22.0;
            let dy = -(vec[0] * scene.camera.up[0] + vec[1] * scene.camera.up[1] + vec[2] * scene.camera.up[2]) * 22.0;
            let end = Pos2::new(base.x + dx as f32, base.y + dy as f32);
            painter.line_segment([base, end], Stroke::new(1.6, color));
            painter.text(Pos2::new(base.x + dx as f32 * 1.18, base.y + dy as f32 * 1.18), Align2::CENTER_CENTER, label, FontId::proportional(9.0), color);
        }
        draw_frustum_inset(painter, origin, rect, &scene);
        painter.text(Pos2::new(origin.x + rect.width() - 10.0, origin.y + rect.height() - 9.0), Align2::RIGHT_BOTTOM, "drag empty space: orbit | shift+drag: rotate room | ctrl+drag: roll | wheel: zoom | right-click wall: material", FontId::proportional(10.5), text_faint());
        painter.rect_stroke(rect, CornerRadius::same(8), Stroke::new(1.0, border()), StrokeKind::Inside);
        if response.secondary_clicked() {
            self.context_wall_in_3d = true;
            self.context_wall = local_pointer(ui, response).and_then(|pos| {
                let lx = (pos.x - origin.x) as f64;
                let ly = (pos.y - origin.y) as f64;
                hit_test_wall_3d(lx, ly, width, height, &studio.room, &self.view3d)
            });
        }
        if self.context_wall_in_3d {
            if let Some(wall) = self.context_wall {
                response.context_menu(|ui| {
                    self.wall_material_menu(ui, wall, studio);
                });
            }
        }
    }

    fn speaker_match_options(&self, room: &RoomState) -> SpeakerMatchOptions {
        SpeakerMatchOptions {
            add_woofer: !room.woofers.is_empty(),
            crossover_hz: room.woofer_lowpass_hz,
            woofer_gain_db: self.sp_woofer_gain_db,
        }
        .normalized()
    }

    fn compute_speaker_preview(&mut self, studio: &Studio) -> bool {
        let options = self.speaker_match_options(&studio.room);
        let result = match (&self.hp_curve, &self.sp_curve) {
            (Some(headphone), Some(speaker)) => Some(speaker_eq::match_speaker_curves_in_room(
                headphone,
                speaker,
                &studio.room,
                options,
            )),
            _ => None,
        };
        match result {
            Some(Ok(matched)) => {
                self.sp_match = Some(matched);
                true
            }
            Some(Err(error)) => {
                self.sp_match = None;
                self.hp_notice = Some((format!("Speaker match failed: {}", error), true));
                false
            }
            None => {
                self.sp_match = None;
                false
            }
        }
    }

    fn ui_headphone_correction(&mut self, ui: &mut egui::Ui, studio: &mut Studio) {
        if !self.hp_mode_initialized {
            self.hp_mode_initialized = true;
            if let Some(active) = &studio.headphone_correction {
                if active.kind == "speaker" {
                    self.hp_target_mode = HeadphoneTargetMode::SpeakerRoom;
                    let target_id = active.target_id.clone();
                    self.sp_curve = speaker_eq::cached_curve(&studio.data_dir, &target_id);
                    if self.sp_curve.is_some() {
                        self.sp_selected = Some(target_id);
                    }
                    if let Some(woofer) = &active.woofer {
                        self.sp_woofer_gain_db = woofer.gain_db;
                    }
                }
            }
        }
        if self.hp_selected.is_none() {
            if let Some(active) = &studio.headphone_correction {
                self.hp_selected = Some(active.id.clone());
                if self.hp_curve.is_none() {
                    self.hp_curve = headphone_eq::cached_curve(&studio.data_dir, &active.id);
                }
            }
        }
        if self.hp_target_mode == HeadphoneTargetMode::SpeakerRoom
            && self.sp_match.is_none()
            && self.hp_curve.is_some()
            && self.sp_curve.is_some()
        {
            self.compute_speaker_preview(studio);
        }
        let active_correction = studio.headphone_correction.clone();
        let active_id = active_correction.as_ref().map(|correction| correction.id.clone());
        let active_kind = active_correction
            .as_ref()
            .map(|correction| correction.kind.clone())
            .unwrap_or_default();
        let active_target_id = active_correction
            .as_ref()
            .map(|correction| correction.target_id.clone())
            .unwrap_or_default();
        let active_room_signature = active_correction
            .as_ref()
            .map(|correction| correction.room_signature.clone())
            .unwrap_or_default();
        let current_room_signature =
            speaker_eq::room_signature(&studio.room, &self.speaker_match_options(&studio.room));
        let hp_catalog_len = self.hp_catalog.len();
        let sp_catalog_len = self.sp_catalog.len();
        let mode_before = self.hp_target_mode;
        let mut download_hp_catalog = false;
        let mut hp_selected_changed: Option<String> = None;
        let mut download_sp_catalog = false;
        let mut sp_selected_changed: Option<String> = None;
        let mut apply_autoeq = false;
        let mut apply_speaker = false;
        let mut clear_requested = false;
        let mut hp_search_clear = false;
        let mut sp_search_clear = false;
        let mut woofer_changed = false;
        let mut add_woofer_requested = false;
        let mut room_lowpass_value = studio.room.woofer_lowpass_hz;
        card(ui, |ui| {
            ui.label(heading_text("Advanced", 15.0, text_header()));
            ui.label(body_text("Headphone correction", 11.0, text_faint()));
            ui.add_space(6.0);
            ui.label(body_text(
                "Match your headphones to an AutoEq target or to a measured speaker pair in this room. Curves are cached locally.",
                11.0,
                text_soft(),
            ));
            ui.add_space(8.0);
            ui.separator();
            ui.add_space(6.0);
            ui.label(body_text("CORRECTION TARGET", 10.0, accent()));
            ui.add_space(4.0);
            let autoeq_selected = self.hp_target_mode == HeadphoneTargetMode::AutoEq;
            if styled_button(
                ui,
                if autoeq_selected {
                    "✓  AutoEq headphone target"
                } else {
                    "AutoEq headphone target"
                },
                if autoeq_selected { ButtonKind::Primary } else { ButtonKind::Normal },
                true,
            )
            .clicked()
            {
                self.hp_target_mode = HeadphoneTargetMode::AutoEq;
            }
            ui.add_space(4.0);
            let speaker_selected = self.hp_target_mode == HeadphoneTargetMode::SpeakerRoom;
            if styled_button(
                ui,
                if speaker_selected {
                    "✓  Measured speaker pair + room"
                } else {
                    "Measured speaker pair + room"
                },
                if speaker_selected { ButtonKind::Primary } else { ButtonKind::Normal },
                true,
            )
            .clicked()
            {
                self.hp_target_mode = HeadphoneTargetMode::SpeakerRoom;
            }
            ui.add_space(4.0);
            ui.label(body_text(
                match self.hp_target_mode {
                    HeadphoneTargetMode::AutoEq =>
                        "Applies the precomputed AutoEq parametric correction for the headphone measurement source.",
                    HeadphoneTargetMode::SpeakerRoom =>
                        "Matches the headphone to the selected speaker model (both room speakers) plus this room's pair response at the listener.",
                },
                10.5,
                text_faint(),
            ));
            if let Some((text, error)) = self.hp_notice.clone() {
                ui.add_space(6.0);
                let color = if error { danger() } else { info_text() };
                egui::Frame::new()
                    .fill(surface_soft())
                    .stroke(Stroke::new(1.0, if error { danger() } else { border() }))
                    .corner_radius(6)
                    .inner_margin(Margin::symmetric(10, 6))
                    .show(ui, |ui| {
                        ui.set_width(ui.available_width());
                        ui.add(egui::Label::new(body_text(text, 11.0, color)).wrap());
                    });
            }
            ui.add_space(8.0);
            ui.separator();
            ui.add_space(6.0);
            ui.label(body_text("HEADPHONE", 10.0, accent()));
            ui.add_space(4.0);
            if hp_catalog_len == 0 {
                ui.label(body_text(
                    "Download the AutoEq index to search measured headphones.",
                    11.0,
                    text_soft(),
                ));
                ui.add_space(4.0);
                if styled_button(
                    ui,
                    "Download AutoEq headphone catalog",
                    ButtonKind::Primary,
                    true,
                )
                .clicked()
                {
                    download_hp_catalog = true;
                }
            } else {
                ui.horizontal_wrapped(|ui| {
                    ui.label(body_text(
                        format!("AutoEq catalog · {} headphones", hp_catalog_len),
                        10.5,
                        text_faint(),
                    ));
                    if styled_button(ui, "Refresh", ButtonKind::Normal, false).clicked() {
                        download_hp_catalog = true;
                    }
                });
                ui.add_space(4.0);
                let has_query = !self.hp_search.trim().is_empty();
                ui.horizontal(|ui| {
                    let clear_width = if has_query { 58.0 } else { 0.0 };
                    let gap = if has_query { 6.0 } else { 0.0 };
                    let field_width = (ui.available_width() - clear_width - gap).max(140.0);
                    ui.add_sized(
                        [field_width, 30.0],
                        egui::TextEdit::singleline(&mut self.hp_search)
                            .hint_text(placeholder_text("Type model or source, e.g. HD 650"))
                            .vertical_align(Align::Center),
                    );
                    if has_query
                        && styled_button(ui, "Clear", ButtonKind::Normal, false).clicked()
                    {
                        self.hp_search.clear();
                    }
                });
                let query = self.hp_search.trim().to_lowercase();
                if !query.is_empty() {
                    let mut total = 0usize;
                    let mut suggestions: Vec<&HeadphoneEntry> = Vec::new();
                    for entry in self
                        .hp_catalog
                        .iter()
                        .filter(|entry| headphone_matches_query(entry, &query))
                    {
                        total += 1;
                        if suggestions.len() < 8 {
                            suggestions.push(entry);
                        }
                    }
                    ui.add_space(4.0);
                    if total == 0 {
                        ui.label(body_text(
                            "No matching headphones. Try a shorter model name or source.",
                            11.0,
                            text_faint(),
                        ));
                    } else {
                        egui::Frame::new()
                            .fill(surface_soft())
                            .stroke(Stroke::new(1.0, border()))
                            .corner_radius(8)
                            .inner_margin(Margin::same(6))
                            .show(ui, |ui| {
                                ui.set_width(ui.available_width());
                                for entry in suggestions {
                                    let subtitle = if entry.measurement.is_empty() {
                                        entry.source.clone()
                                    } else {
                                        format!("{} · {}", entry.source, entry.measurement)
                                    };
                                    let selected =
                                        self.hp_selected.as_deref() == Some(entry.id.as_str());
                                    if suggestion_row(ui, &entry.name, &subtitle, selected).clicked() {
                                        hp_selected_changed = Some(entry.id.clone());
                                        hp_search_clear = true;
                                    }
                                }
                                if total > 8 {
                                    ui.label(body_text(
                                        format!("{} matches · keep typing to narrow the list", total),
                                        10.0,
                                        text_faint(),
                                    ));
                                }
                            });
                    }
                }
                let selected_entry = self
                    .hp_selected
                    .as_ref()
                    .and_then(|id| self.hp_catalog.iter().find(|entry| &entry.id == id));
                if let Some(entry) = selected_entry {
                    let points = self
                        .hp_curve
                        .as_ref()
                        .filter(|curve| curve.entry.id == entry.id)
                        .map(|curve| curve.frequencies.len());
                    let mut subtitle = if entry.measurement.is_empty() {
                        entry.source.clone()
                    } else {
                        format!("{} · {}", entry.source, entry.measurement)
                    };
                    if let Some(points) = points {
                        subtitle.push_str(&format!(" · {} points", points));
                    }
                    ui.add_space(6.0);
                    egui::Frame::new()
                        .fill(surface_soft())
                        .stroke(Stroke::new(1.0, border()))
                        .corner_radius(8)
                        .inner_margin(Margin::same(10))
                        .show(ui, |ui| {
                            ui.set_width(ui.available_width());
                            ui.label(body_text("SELECTED HEADPHONE", 9.5, text_faint()));
                            ui.label(body_text(&entry.name, 12.5, text_header()));
                            ui.label(body_text(subtitle, 10.5, text_faint()));
                        });
                } else if query.is_empty() {
                    ui.add_space(4.0);
                    ui.label(body_text(
                        "Start typing above to see matching headphones.",
                        10.5,
                        text_faint(),
                    ));
                }
            }
            match self.hp_target_mode {
                    HeadphoneTargetMode::AutoEq => {
                        if let Some(curve) = &self.hp_curve {
                            ui.add_space(8.0);
                            draw_fr_graph(
                                ui,
                                &curve.frequencies,
                                &curve.smoothed_db,
                                &curve.target_db,
                                &curve.equalization_db,
                                "Headphone FR",
                                "AutoEq target",
                            );
                            ui.add_space(6.0);
                            let applied = active_kind != "speaker"
                                && active_id.as_deref() == Some(curve.entry.id.as_str());
                            if applied {
                                ui.horizontal_wrapped(|ui| {
                                    ui.label(body_text("✓  Correction applied", 11.5, success()));
                                    ui.label(body_text(
                                        format!(
                                            "{} filters · preamp {:.1} dB",
                                            curve.correction.bands.len(),
                                            curve.correction.preamp_db
                                        ),
                                        10.5,
                                        text_faint(),
                                    ));
                                });
                            } else {
                                if styled_button(
                                    ui,
                                    "Apply AutoEq correction",
                                    ButtonKind::Primary,
                                    true,
                                )
                                .clicked()
                                {
                                    apply_autoeq = true;
                                }
                                ui.add_space(2.0);
                                ui.label(body_text(
                                    format!(
                                        "{} filters · preamp {:.1} dB",
                                        curve.correction.bands.len(),
                                        curve.correction.preamp_db
                                    ),
                                    10.5,
                                    text_faint(),
                                ));
                            }
                        } else if active_correction.is_some() {
                            ui.add_space(6.0);
                            ui.label(body_text(
                                "Curve not cached locally; choose the headphone again to load it.",
                                11.0,
                                text_soft(),
                            ));
                        }
                    }
                    HeadphoneTargetMode::SpeakerRoom => {
                        ui.add_space(8.0);
                        ui.separator();
                        ui.add_space(6.0);
                        ui.label(body_text("SPEAKER PAIR TARGET", 10.0, accent()));
                        ui.add_space(4.0);
                        if sp_catalog_len == 0 {
                            ui.label(body_text(
                                "Download the Spinorama index to list accurately measured speakers.",
                                11.0,
                                text_soft(),
                            ));
                            ui.add_space(4.0);
                            if styled_button(
                                ui,
                                "Download Spinorama speaker catalog",
                                ButtonKind::Normal,
                                true,
                            )
                            .clicked()
                            {
                                download_sp_catalog = true;
                            }
                        } else {
                            ui.horizontal_wrapped(|ui| {
                                ui.label(body_text(
                                    format!(
                                        "Spinorama catalog · {} accurately measured speakers",
                                        sp_catalog_len
                                    ),
                                    10.5,
                                    text_faint(),
                                ));
                                if styled_button(ui, "Refresh", ButtonKind::Normal, false).clicked() {
                                    download_sp_catalog = true;
                                }
                            });
                            ui.add_space(4.0);
                            let has_sp_query = !self.sp_search.trim().is_empty();
                            ui.horizontal(|ui| {
                                let clear_width = if has_sp_query { 58.0 } else { 0.0 };
                                let gap = if has_sp_query { 6.0 } else { 0.0 };
                                let field_width =
                                    (ui.available_width() - clear_width - gap).max(140.0);
                                ui.add_sized(
                                    [field_width, 30.0],
                                    egui::TextEdit::singleline(&mut self.sp_search)
                                        .hint_text(placeholder_text(
                                            "Type brand or model, e.g. Genelec 8341A",
                                        ))
                                        .vertical_align(Align::Center),
                                );
                                if has_sp_query
                                    && styled_button(ui, "Clear", ButtonKind::Normal, false).clicked()
                                {
                                    self.sp_search.clear();
                                }
                            });
                            let sp_query = self.sp_search.trim().to_lowercase();
                            if !sp_query.is_empty() {
                                let mut total = 0usize;
                                let mut suggestions: Vec<&SpeakerEntry> = Vec::new();
                                for entry in self
                                    .sp_catalog
                                    .iter()
                                    .filter(|entry| speaker_matches_query(entry, &sp_query))
                                {
                                    total += 1;
                                    if suggestions.len() < 8 {
                                        suggestions.push(entry);
                                    }
                                }
                                ui.add_space(4.0);
                                if total == 0 {
                                    ui.label(body_text(
                                        "No matching speakers. Try a shorter brand or model name.",
                                        11.0,
                                        text_faint(),
                                    ));
                                } else {
                                    egui::Frame::new()
                                        .fill(surface_soft())
                                        .stroke(Stroke::new(1.0, border()))
                                        .corner_radius(8)
                                        .inner_margin(Margin::same(6))
                                        .show(ui, |ui| {
                                            ui.set_width(ui.available_width());
                                            for entry in suggestions {
                                                let origin_label = entry
                                                    .origin
                                                    .strip_prefix("Vendors-")
                                                    .unwrap_or(&entry.origin);
                                                let kind_label = if entry.shape.is_empty() {
                                                    entry.speaker_type.as_str()
                                                } else {
                                                    entry.shape.as_str()
                                                };
                                                let subtitle = format!(
                                                    "{} · {} · {}",
                                                    origin_label, entry.measurement, kind_label
                                                );
                                                let selected = self.sp_selected.as_deref()
                                                    == Some(entry.id.as_str());
                                                if suggestion_row(
                                                    ui,
                                                    &entry.name,
                                                    &subtitle,
                                                    selected,
                                                )
                                                .clicked()
                                                {
                                                    sp_selected_changed = Some(entry.id.clone());
                                                    sp_search_clear = true;
                                                }
                                            }
                                            if total > 8 {
                                                ui.label(body_text(
                                                    format!(
                                                        "{} matches · keep typing to narrow the list",
                                                        total
                                                    ),
                                                    10.0,
                                                    text_faint(),
                                                ));
                                            }
                                        });
                                }
                            }
                            let selected_speaker = self
                                .sp_selected
                                .as_ref()
                                .and_then(|id| {
                                    self.sp_catalog.iter().find(|entry| &entry.id == id)
                                })
                                .or_else(|| {
                                    self.sp_curve.as_ref().map(|curve| &curve.entry)
                                });
                            if let Some(entry) = selected_speaker {
                                let points = self
                                    .sp_curve
                                    .as_ref()
                                    .filter(|curve| curve.entry.id == entry.id)
                                    .map(|curve| curve.frequencies.len());
                                let origin_label = entry
                                    .origin
                                    .strip_prefix("Vendors-")
                                    .unwrap_or(&entry.origin);
                                let mut subtitle =
                                    format!("{} · {}", origin_label, entry.measurement);
                                if !entry.speaker_type.is_empty() {
                                    subtitle.push_str(&format!(" · {}", entry.speaker_type));
                                }
                                if let Some(points) = points {
                                    subtitle.push_str(&format!(" · {} points", points));
                                }
                                ui.add_space(6.0);
                                egui::Frame::new()
                                    .fill(surface_soft())
                                    .stroke(Stroke::new(1.0, border()))
                                    .corner_radius(8)
                                    .inner_margin(Margin::same(10))
                                    .show(ui, |ui| {
                                        ui.set_width(ui.available_width());
                                        ui.label(body_text(
                                            "SELECTED SPEAKER MODEL (A/B)",
                                            9.5,
                                            text_faint(),
                                        ));
                                        ui.label(body_text(&entry.name, 12.5, text_header()));
                                        ui.label(body_text(subtitle, 10.5, text_faint()));
                                    });
                            } else if sp_query.is_empty() {
                                ui.add_space(4.0);
                                ui.label(body_text(
                                    "Start typing above to see matching speakers.",
                                    10.5,
                                    text_faint(),
                                ));
                            }
                        }
                        ui.add_space(8.0);
                        let woofer_count = studio.room.woofers.len();
                        egui::Frame::new()
                            .fill(surface_soft())
                            .stroke(Stroke::new(1.0, border()))
                            .corner_radius(8)
                            .inner_margin(Margin::same(10))
                            .show(ui, |ui| {
                                ui.set_width(ui.available_width());
                                ui.horizontal_wrapped(|ui| {
                                    ui.label(body_text("ROOM WOOFERS", 9.5, text_faint()));
                                    ui.add_enabled_ui(woofer_count < MAX_WOOFERS, |ui| {
                                        if styled_button(
                                            ui,
                                            if woofer_count == 0 {
                                                "Add woofer WF"
                                            } else {
                                                "Add another woofer"
                                            },
                                            ButtonKind::Normal,
                                            false,
                                        )
                                        .clicked()
                                        {
                                            add_woofer_requested = true;
                                        }
                                    });
                                    ui.label(body_text(
                                        format!("{}/{}", woofer_count, MAX_WOOFERS),
                                        10.0,
                                        text_faint(),
                                    ));
                                });
                                if woofer_count == 0 {
                                    ui.label(body_text(
                                        "No room woofers. Adding one creates a movable WF source in the room plan and 3D view; it merges with A/B in the room simulation.",
                                        10.0,
                                        text_faint(),
                                    ));
                                } else {
                                    let labels: Vec<String> =
                                        (0..woofer_count).map(woofer_label).collect();
                                    ui.label(body_text(
                                        format!(
                                            "Active room sources merged with A/B: {}",
                                            labels.join(", ")
                                        ),
                                        10.5,
                                        text_soft(),
                                    ));
                                    ui.label(body_text(
                                        "WF sources are low-pass filtered in the room simulation; the same cutoff shapes the speaker-match crossover. Move or remove them in Room setup.",
                                        10.0,
                                        text_faint(),
                                    ));
                                    ui.add_space(4.0);
                                    ui.horizontal(|ui| {
                                        ui.label(body_text("WF low-pass", 10.5, text_soft()));
                                        let response = ui.add(
                                            egui::Slider::new(
                                                &mut room_lowpass_value,
                                                MIN_WOOFER_LOWPASS_HZ..=MAX_WOOFER_LOWPASS_HZ,
                                            )
                                            .suffix(" Hz")
                                            .fixed_decimals(0),
                                        );
                                        if slider_committed(&response) {
                                            woofer_changed = true;
                                        }
                                    });
                                    ui.horizontal(|ui| {
                                        ui.label(body_text("Woofer trim", 10.5, text_soft()));
                                        let response = ui.add(
                                            egui::Slider::new(
                                                &mut self.sp_woofer_gain_db,
                                                -12.0..=6.0,
                                            )
                                            .suffix(" dB")
                                            .fixed_decimals(1),
                                        );
                                        if slider_committed(&response) {
                                            woofer_changed = true;
                                        }
                                    });
                                }
                            });
                            if self.hp_curve.is_none() {
                                ui.add_space(8.0);
                                ui.label(body_text(
                                    "Choose a headphone above to build a speaker match.",
                                    11.0,
                                    text_faint(),
                                ));
                            } else if self.sp_curve.is_none() {
                                ui.add_space(8.0);
                                ui.label(body_text(
                                    "Choose a measured speaker model above to compute the room-aware target for the A/B pair.",
                                    11.0,
                                    text_faint(),
                                ));
                            } else if let Some(matched) = &self.sp_match {
                                ui.add_space(8.0);
                                draw_fr_graph(
                                    ui,
                                    &matched.frequencies,
                                    &matched.headphone_db,
                                    &matched.target_db,
                                    &matched.correction_db,
                                    "Headphone FR",
                                    if matched.options.add_woofer {
                                        "Speaker + room + WF"
                                    } else {
                                        "Speaker + room target"
                                    },
                                );
                                ui.add_space(6.0);
                                let preview_stale =
                                    matched.room_signature != current_room_signature;
                                let active_target_selected = active_kind == "speaker"
                                    && active_id.as_deref()
                                        == Some(matched.headphone.id.as_str())
                                    && active_target_id == matched.speaker.id;
                                let active_room_current = active_target_selected
                                    && active_room_signature == current_room_signature;
                                if active_room_current {
                                    ui.horizontal_wrapped(|ui| {
                                        ui.label(body_text(
                                            "✓  Correction applied",
                                            11.5,
                                            success(),
                                        ));
                                        ui.label(body_text(
                                            format!(
                                                "{} filters · preamp {:.1} dB",
                                                matched.correction.bands.len(),
                                                matched.correction.preamp_db
                                            ),
                                            10.5,
                                            text_faint(),
                                        ));
                                    });
                                } else {
                                    if active_target_selected {
                                        ui.label(body_text(
                                            "Room or woofer settings changed — apply again to update.",
                                            11.0,
                                            warning(),
                                        ));
                                        ui.add_space(4.0);
                                    }
                                    let button_label = if active_target_selected {
                                        "Re-apply for current room"
                                    } else {
                                        "Apply speaker match"
                                    };
                                    if styled_button(
                                        ui,
                                        button_label,
                                        ButtonKind::Primary,
                                        true,
                                    )
                                    .clicked()
                                    {
                                        apply_speaker = true;
                                    }
                                    ui.add_space(2.0);
                                    ui.label(body_text(
                                        format!(
                                            "{} filters · preamp {:.1} dB",
                                            matched.correction.bands.len(),
                                            matched.correction.preamp_db
                                        ),
                                        10.5,
                                        text_faint(),
                                    ));
                                }
                                ui.add_space(4.0);
                                ui.label(body_text(
                                    if matched.options.add_woofer {
                                        format!(
                                            "Target: speaker on-axis (A/B) + room pair + {} room woofer(s), crossover {:.0} Hz ({:+.1} dB trim).",
                                            studio.room.woofers.len(),
                                            matched.options.crossover_hz,
                                            matched.options.woofer_gain_db
                                        )
                                    } else {
                                        "Target: speaker on-axis (A/B) + current room pair response at the listener."
                                            .to_string()
                                    },
                                    10.5,
                                    text_faint(),
                                ));
                                if preview_stale {
                                    ui.label(body_text(
                                        "Preview uses earlier room/woofer settings; applying recomputes using current settings.",
                                        10.5,
                                        warning(),
                                    ));
                                }
                            } else {
                                ui.add_space(8.0);
                                ui.label(body_text(
                                    "Room match preview is not ready. Adjust the woofer or reselect the speaker to compute it.",
                                    11.0,
                                    text_faint(),
                                ));
                            }
                        }
                    }
            if let Some(active) = &active_correction {
                ui.add_space(10.0);
                ui.separator();
                ui.add_space(6.0);
                ui.label(body_text("ACTIVE CORRECTION", 10.0, accent()));
                ui.add_space(4.0);
                egui::Frame::new()
                    .fill(surface_soft())
                    .stroke(Stroke::new(1.0, border()))
                    .corner_radius(8)
                    .inner_margin(Margin::same(10))
                    .show(ui, |ui| {
                        ui.set_width(ui.available_width());
                        ui.label(body_text(&active.name, 12.0, text_header()));
                        let mut details = format!(
                            "{} filters · preamp {:.1} dB",
                            active.bands.len(),
                            active.preamp_db
                        );
                        if let Some(woofer) = &active.woofer {
                            details.push_str(&format!(
                                " · woofer {:.0} Hz ({:+.1} dB)",
                                woofer.crossover_hz, woofer.gain_db
                            ));
                        }
                        ui.label(body_text(details, 10.5, text_faint()));
                        ui.add_space(6.0);
                        if styled_button(ui, "Clear correction", ButtonKind::Normal, true).clicked()
                        {
                            clear_requested = true;
                        }
                    });
            }
        });
        if (room_lowpass_value - studio.room.woofer_lowpass_hz).abs() > 1e-9 {
            studio.room.woofer_lowpass_hz = room_lowpass_value
                .clamp(MIN_WOOFER_LOWPASS_HZ, MAX_WOOFER_LOWPASS_HZ);
            studio.room = studio.room.normalized();
            studio.mark_dirty();
        }
        if hp_search_clear {
            self.hp_search.clear();
        }
        if sp_search_clear {
            self.sp_search.clear();
        }
        if mode_before != self.hp_target_mode {
            self.hp_notice = None;
            self.sp_match = None;
            if self.hp_target_mode == HeadphoneTargetMode::SpeakerRoom {
                self.compute_speaker_preview(studio);
            }
        }
        if add_woofer_requested {
            if studio.room.add_woofer() {
                let label = woofer_label(studio.room.woofers.len().saturating_sub(1));
                studio.mark_dirty();
                self.sp_match = None;
                self.hp_notice = Some((format!("Added room woofer {} in Room setup.", label), false));
                if self.hp_curve.is_some() && self.sp_curve.is_some() {
                    self.compute_speaker_preview(studio);
                }
            }
        }
        if woofer_changed {
            self.sp_match = None;
            if self.hp_curve.is_some() && self.sp_curve.is_some() {
                self.compute_speaker_preview(studio);
            }
        }
        if download_hp_catalog {
            match headphone_eq::load_catalog(&studio.data_dir, true) {
                Ok(entries) => {
                    let count = entries.len();
                    self.hp_catalog = entries;
                    self.hp_notice = Some((format!("Downloaded {} headphones.", count), false));
                }
                Err(error) => {
                    self.hp_notice = Some((format!("Catalog download failed: {}", error), true));
                }
            }
        }
        if let Some(id) = hp_selected_changed {
            if let Some(entry) = self.hp_catalog.iter().find(|entry| entry.id == id).cloned() {
                self.hp_selected = Some(id);
                self.hp_notice = Some((format!("Loading {}...", entry.display_name), false));
                match headphone_eq::load_curve(&studio.data_dir, &entry, false) {
                    Ok(curve) => {
                        self.hp_notice = Some((
                            format!("Loaded {}", curve.entry.display_name),
                            false,
                        ));
                        self.hp_curve = Some(curve);
                    }
                    Err(error) => {
                        self.hp_curve = None;
                        self.hp_notice = Some((format!("Curve download failed: {}", error), true));
                    }
                }
                if self.hp_target_mode == HeadphoneTargetMode::SpeakerRoom {
                    self.sp_match = None;
                    self.compute_speaker_preview(studio);
                }
            }
        }
        if download_sp_catalog {
            match speaker_eq::load_catalog(&studio.data_dir, true) {
                Ok(entries) => {
                    let count = entries.len();
                    self.sp_catalog = entries;
                    self.hp_notice = Some((
                        format!("Downloaded {} accurately measured speakers.", count),
                        false,
                    ));
                }
                Err(error) => {
                    self.hp_notice =
                        Some((format!("Speaker catalog download failed: {}", error), true));
                }
            }
        }
        if let Some(id) = sp_selected_changed {
            if let Some(entry) = self.sp_catalog.iter().find(|entry| entry.id == id).cloned() {
                self.sp_selected = Some(id);
                self.hp_notice = Some((format!("Loading {}...", entry.display_name), false));
                match speaker_eq::load_curve(&studio.data_dir, &entry, false) {
                    Ok(curve) => {
                        self.hp_notice = Some((format!("Loaded {}", curve.entry.display_name), false));
                        self.sp_curve = Some(curve);
                        self.sp_match = None;
                        if self.hp_curve.is_some() {
                            self.compute_speaker_preview(studio);
                        }
                    }
                    Err(error) => {
                        self.sp_curve = None;
                        self.sp_match = None;
                        self.hp_notice = Some((format!("Speaker curve download failed: {}", error), true));
                    }
                }
            }
        }
        if apply_autoeq {
            if let Some(curve) = self.hp_curve.clone() {
                studio.set_headphone_correction(Some(curve.correction.clone()));
                match studio.flush_now() {
                    Ok(()) => {
                        self.hp_notice = Some((
                            format!("Applied AutoEq correction: {}", curve.entry.display_name),
                            false,
                        ));
                    }
                    Err(error) => {
                        self.hp_notice =
                            Some((format!("Could not apply correction: {}", error), true));
                    }
                }
            }
        }
        if apply_speaker {
            if let (Some(headphone), Some(speaker)) =
                (self.hp_curve.clone(), self.sp_curve.clone())
            {
                let options = self.speaker_match_options(&studio.room);
                match speaker_eq::match_speaker_curves_in_room(
                    &headphone,
                    &speaker,
                    &studio.room,
                    options,
                ) {
                    Ok(matched) => {
                        studio.set_headphone_correction(Some(matched.correction.clone()));
                        match studio.flush_now() {
                            Ok(()) => {
                                self.hp_notice = Some((
                                    format!(
                                        "Applied room speaker match: {} → {}",
                                        matched.headphone.name, matched.speaker.name
                                    ),
                                    false,
                                ));
                                self.sp_match = Some(matched);
                            }
                            Err(error) => {
                                self.hp_notice = Some((
                                    format!("Could not save correction: {}", error),
                                    true,
                                ));
                                self.sp_match = Some(matched);
                            }
                        }
                    }
                    Err(error) => {
                        self.hp_notice =
                            Some((format!("Speaker match failed: {}", error), true));
                    }
                }
            }
        }
        if clear_requested {
            studio.set_headphone_correction(None);
            match studio.flush_now() {
                Ok(()) => self.hp_notice = Some(("Headphone correction cleared.".to_string(), false)),
                Err(error) => {
                    self.hp_notice = Some((format!("Could not clear correction: {}", error), true));
                }
            }
        }
    }

    pub fn ui_analysis(&mut self, ui: &mut egui::Ui, studio: &mut Studio) {
        egui::ScrollArea::vertical().auto_shrink([false, false]).id_salt("room_analysis_scroll").show(ui, |ui| {
            self.ui_headphone_correction(ui, studio);
            ui.add_space(12.0);
            self.ensure_derived(&studio.room);
            let metrics = self.metrics.clone().unwrap();
            let ear_curve = self.ear_curve.clone().unwrap();
            let summary = self.summary.clone().unwrap();
            let room = studio.room.clone();

            card(ui, |ui| {
                ui.label(heading_text("Physics and early reflections", 15.0, text_header()));
                ui.label(body_text(
                    "Approximate ear model, not a measured HRTF; light base resonance plus directional front/back pinna cue per path",
                    10.5,
                    text_faint(),
                ));
                ui.add_space(10.0);
                let units = self.units;
                let readouts: [(&str, String); 8] = [
                    (
                        "Speed of sound",
                        format!(
                            "{:.1} {}",
                            units.speed_from_meters_per_second(metrics.sound_speed),
                            units.speed_symbol()
                        ),
                    ),
                    ("Head width", format_length(units, metrics.head_width_m, 3)),
                    ("Ear-to-ear span", format_length(units, metrics.ear_to_ear_m, 3)),
                    ("Ear canal quarter-wave", format!("{:.0} Hz", ear_curve.quarter_wave_hz)),
                    ("Ear resonance peak", ear_peak_summary(&ear_curve)),
                    (
                        "Room volume",
                        format!(
                            "{:.2} {}",
                            units.volume_from_cubic_meters(metrics.volume_m3),
                            units.volume_symbol()
                        ),
                    ),
                    (
                        "Surface area",
                        format!(
                            "{:.2} {}",
                            units.area_from_square_meters(metrics.surface_area_m2),
                            units.area_symbol()
                        ),
                    ),
                    ("Mean free path", format_length(units, metrics.mean_free_path_m, 3)),
                ];
                let readout_cols = if ui.available_width() >= 604.0 { 4 } else { 2 };
                egui::Grid::new("room_readouts").num_columns(readout_cols).spacing([8.0, 8.0]).show(ui, |ui| {
                    for (index, (label, value)) in readouts.iter().enumerate() {
                        readout_card(ui, label, value);
                        if (index + 1) % readout_cols == 0 {
                            ui.end_row();
                        }
                    }
                    if readouts.len() % readout_cols != 0 {
                        ui.end_row();
                    }
                });
            });
            ui.add_space(12.0);

            card(ui, |ui| {
                let avail_w = ui.available_width().max(320.0);
                let (ear_response, ear_painter) = ui.allocate_painter(Vec2::new(avail_w, 176.0), Sense::hover());
                draw_ear_chart(&ear_painter, ear_response.rect, &ear_curve);
                ui.add_space(10.0);
                let (decay_response, decay_painter) = ui.allocate_painter(Vec2::new(avail_w, 176.0), Sense::hover());
                draw_decay_chart(&decay_painter, decay_response.rect, &metrics);
                ui.add_space(10.0);
                let (order_response, order_painter) = ui.allocate_painter(Vec2::new(avail_w, 164.0), Sense::hover());
                draw_order_chart(&order_painter, order_response.rect, &summary);
            });
            ui.add_space(12.0);

            card(ui, |ui| {
                section_header(ui, "Reflection summary", "Aggregated image-source paths to the listener centre and each ear");
                ui.add_space(8.0);
                ui.label(body_text(
                    format!(
                        "Paths {}  ·  reflections {}  ·  reflection rate {:.0}/s",
                        summary.total_paths, summary.total_reflections, metrics.reflection_rate_per_sec
                    ),
                    11.5,
                    text_soft(),
                ));
                ui.add_space(6.0);
                ui.horizontal_wrapped(|ui| {
                    for entry in &summary.by_order {
                        egui::Frame::new()
                            .fill(surface_soft())
                            .stroke(Stroke::new(1.0, border()))
                            .corner_radius(10)
                            .inner_margin(Margin::symmetric(8, 3))
                            .show(ui, |ui| {
                                ui.label(body_text(format!("Order {}: {}", entry.order, entry.count), 10.5, text_soft()));
                            });
                    }
                });
                ui.add_space(8.0);
                for speaker in &summary.speakers {
                    let label = if speaker.index == 0 {
                        "Speaker A".to_string()
                    } else if speaker.index == 1 {
                        "Speaker B".to_string()
                    } else {
                        format!("Woofer {}", source_label(speaker.index))
                    };
                    let nearest = speaker
                        .nearest_reflection_ms
                        .map(|v| format!("{:.1} ms", v))
                        .unwrap_or_else(|| "none".to_string());
                    ui.label(body_text(
                        format!(
                            "{} · direct {} / {:.1} ms · nearest reflection {} · {} paths ({} refl.)",
                            label,
                            format_length(self.units, speaker.direct_distance_m, 2),
                            speaker.direct_delay_ms,
                            nearest,
                            speaker.path_count,
                            speaker.reflection_count
                        ),
                        11.5,
                        text_soft(),
                    ));
                }
                ui.label(body_text(
                    format!(
                        "Left ear · {} paths ({} refl.)    Right ear · {} paths ({} refl.)",
                        summary.ears_left.path_count,
                        summary.ears_left.reflection_count,
                        summary.ears_right.path_count,
                        summary.ears_right.reflection_count
                    ),
                    11.5,
                    text_soft(),
                ));
            });
            ui.add_space(12.0);

            card(ui, |ui| {
                section_header(ui, "Bands", "Per-band absorption, reflection, RT60 and decay");
                ui.add_space(8.0);
                egui::ScrollArea::horizontal().id_salt("room_band_table_scroll").show(ui, |ui| {
                    egui::Frame::new()
                        .fill(bg())
                        .stroke(Stroke::new(1.0, border()))
                        .corner_radius(8)
                        .inner_margin(Margin::same(10))
                        .show(ui, |ui| {
                            egui::Grid::new("room_band_table").striped(true).spacing([18.0, 5.0]).show(ui, |ui| {
                                for header in ["Hz", "Absorption", "Reflection", "RT60 (s)", "Decay (dB/s)", "Refl. to -60 dB"] {
                                    ui.label(body_text(header.to_uppercase(), 9.5, text_faint()));
                                }
                                ui.end_row();
                                for band in &metrics.bands {
                                    ui.label(body_text(format!("{}", band.frequency_hz), 11.5, text()));
                                    ui.label(body_text(format!("{:.3}", band.absorption), 11.5, text_soft()));
                                    ui.label(body_text(format!("{:.3}", band.reflection_coefficient), 11.5, text_soft()));
                                    ui.label(body_text(format!("{:.2}", band.rt60_sabine), 11.5, text_soft()));
                                    ui.label(body_text(format!("{:.1}", band.decay_db_per_sec), 11.5, text_soft()));
                                    ui.label(body_text(format!("{:.0}", band.reflections_before_60_db), 11.5, text_soft()));
                                    ui.end_row();
                                }
                            });
                        });
                });
            });
            ui.add_space(12.0);

            card(ui, |ui| {
                ui.label(heading_text("BRIR simulation and Equalizer APO output", 15.0, text_header()));
                ui.label(body_text(
                    "Stereo impulse response preview, WAV export and applied convolution circuit",
                    11.0,
                    text_soft(),
                ));
                ui.add_space(8.0);
                let status_color = if self.audio_status.starts_with("Playing") { accent() } else { text_soft() };
                ui.label(body_text(&self.audio_status.clone(), 11.5, status_color));
                ui.add_space(6.0);
                let mut do_compute = false;
                let mut do_play = false;
                let mut do_stop = false;
                let mut do_download = false;
                ui.horizontal_wrapped(|ui| {
                    if styled_button(ui, "Compute response", ButtonKind::Primary, false).clicked() {
                        do_compute = true;
                    }
                    ui.add_space(4.0);
                    ui.label(body_text("Test stimulus", 10.5, text_faint()));
                    let names = ["Click", "Noise burst", "Log sweep"];
                    egui::ComboBox::from_id_salt("room_stimulus_combo")
                        .selected_text(names[self.stimulus_kind.min(2)])
                        .width(130.0)
                        .show_ui(ui, |ui| {
                            for (index, name) in names.iter().enumerate() {
                                ui.selectable_value(&mut self.stimulus_kind, index, *name);
                            }
                        });
                    if styled_button(ui, "Play", ButtonKind::Normal, false).clicked() {
                        do_play = true;
                    }
                    if styled_button(ui, "Stop", ButtonKind::Normal, false).clicked() {
                        do_stop = true;
                    }
                    if styled_button(ui, "Download BRIR WAV", ButtonKind::Normal, false).clicked() {
                        do_download = true;
                    }
                });
                if do_compute {
                    self.ensure_synth(&room);
                }
                let correction = if studio.eq.bypass {
                    None
                } else {
                    studio.headphone_correction.as_ref()
                };
                if do_play {
                    self.play_audio(
                        &room,
                        studio.original_mix_enabled,
                        studio.original_mix_db,
                        studio.room_preamp_db,
                        correction,
                        &studio.eq,
                        studio.room_bypass_eq,
                    );
                }
                if do_stop {
                    self.stop_audio();
                }
                if do_download {
                    self.download_brir(&room, correction);
                }
                let synth_key = serde_json::to_string(&room.normalized()).unwrap_or_default();
                let synth_ready = self.synth_cache.as_ref().map(|(k, _)| k == &synth_key).unwrap_or(false);
                ui.add_space(8.0);
                if synth_ready {
                    if let Some((_, synth)) = &self.synth_cache {
                        let peak_db = if synth.peak_abs > 0.0 { 20.0 * synth.peak_abs.log10() } else { f64::NEG_INFINITY };
                        let near_a = self.summary.as_ref().and_then(|s| s.speakers.get(0)).and_then(|s| s.nearest_reflection_ms);
                        let near_b = self.summary.as_ref().and_then(|s| s.speakers.get(1)).and_then(|s| s.nearest_reflection_ms);
                        let synth_readouts: [(&str, String); 4] = [
                            ("Peak level", format!("{:.3} ({:.1} dBFS)", synth.peak_abs, peak_db)),
                            ("Peak time L / R", format!("{:.1} / {:.1} ms", synth.peak_time_ms_left, synth.peak_time_ms_right)),
                            ("Virtual channels", format!("{}", synth.virtual_channels)),
                            ("Early paths per ear", format!("{}", synth.early_path_count)),
                        ];
                        let synth_cols = if ui.available_width() >= 604.0 { 4 } else { 2 };
                        egui::Grid::new("room_sim_readouts").num_columns(synth_cols).spacing([8.0, 8.0]).show(ui, |ui| {
                            for (index, (label, value)) in synth_readouts.iter().enumerate() {
                                readout_card(ui, label, value);
                                if (index + 1) % synth_cols == 0 {
                                    ui.end_row();
                                }
                            }
                            if synth_readouts.len() % synth_cols != 0 {
                                ui.end_row();
                            }
                        });
                        ui.add_space(6.0);
                        ui.label(body_text(
                            format!(
                                "IR length {:.2} s ({} samples @ {} Hz) · nearest refl. A {} / B {} · {} reflections",
                                synth.duration_sec,
                                synth.length_samples,
                                synth.sample_rate,
                                near_a.map(|v| format!("{:.1} ms", v)).unwrap_or_else(|| "none".to_string()),
                                near_b.map(|v| format!("{:.1} ms", v)).unwrap_or_else(|| "none".to_string()),
                                summary.total_reflections
                            ),
                            11.0,
                            text_soft(),
                        ));
                    }
                } else {
                    ui.label(body_text("Run Compute response to synthesise the stereo room BRIR.", 11.0, text_faint()));
                }

                ui.add_space(12.0);
                ui.separator();
                ui.add_space(10.0);
                ui.label(heading_text("Equalizer APO room circuit (BRIR convolution)", 13.0, text_soft()));
                ui.add_space(6.0);
                let mut apply_action: Option<bool> = None;
                let mut bypass_eq_action: Option<bool> = None;
                let mut copy_snippet = false;
                egui::Frame::new()
                    .fill(accent_alpha(10))
                    .stroke(Stroke::new(1.0, border()))
                    .corner_radius(8)
                    .inner_margin(Margin::symmetric(12, 10))
                    .show(ui, |ui| {
                        ui.set_width(ui.available_width());
                        ui.horizontal_wrapped(|ui| {
                            let mut applied = studio.room_applied;
                            if ui
                                .checkbox(&mut applied, "Apply room circuit to all Equalizer APO audio devices")
                                .changed()
                            {
                                apply_action = Some(applied);
                            }
                            if styled_button(ui, "Copy snippet", ButtonKind::Normal, false).clicked() {
                                copy_snippet = true;
                            }
                        });
                        ui.add_space(6.0);
                        ui.horizontal_wrapped(|ui| {
                            let mut bypass_eq = studio.room_bypass_eq;
                            if ui
                                .checkbox(
                                    &mut bypass_eq,
                                    "Bypass EQ curve for room simulation",
                                )
                                .changed()
                            {
                                bypass_eq_action = Some(bypass_eq);
                            }
                        });
                        ui.add_space(4.0);
                        ui.label(body_text(
                            "Bypass applies only to the room-simulation path. If original channels are played alongside the room simulation, the main EQ bands and preamp still apply to those channels as usual; headphone correction remains active after the mix.",
                            10.5,
                            text_faint(),
                        ));
                        ui.add_space(4.0);
                        ui.label(body_text(
                            "Per-source BRIR convolution for A, B and any WF woofers (early reflections plus frequency-dependent RT60 echo tail), built for 44.1/48/96/192 kHz devices. BRIR WAVs are written beside the active Lyra EQ config for Equalizer APO's audio service; Lyra EQ bypass mutes it.",
                            10.5,
                            text_faint(),
                        ));
                    });
                if let Some(bypass_eq) = bypass_eq_action {
                    studio.set_room_bypass_eq(bypass_eq);
                    match studio.flush_now() {
                        Ok(()) => self.notify(
                            if bypass_eq {
                                "Room simulation will bypass the main EQ curve; original-channel mix keeps the main EQ."
                            } else {
                                "Room simulation will use the main EQ curve."
                            },
                            false,
                        ),
                        Err(error) => self.notify(
                            format!("Could not update EQ bypass: {}", error),
                            true,
                        ),
                    }
                }
                if let Some(applied) = apply_action {
                    self.audio_status = if applied { "Generating BRIRs...".to_string() } else { "Not applied".to_string() };
                    match studio.set_room_applied(applied) {
                        Ok(()) => {
                            self.audio_status = if applied {
                                "Applied to all Equalizer APO devices".to_string()
                            } else {
                                "Not applied".to_string()
                            };
                        }
                        Err(error) => {
                            self.audio_status = format!("Apply failed: {}", error);
                            self.notify(format!("Apply failed: {}", error), true);
                        }
                    }
                }
                ui.add_space(10.0);
                let stored_preamp_db = studio.room_preamp_db;
                let mut room_preamp_db = stored_preamp_db;
                egui::Frame::new()
                    .fill(accent_alpha(10))
                    .stroke(Stroke::new(1.0, border()))
                    .corner_radius(8)
                    .inner_margin(Margin::symmetric(12, 10))
                    .show(ui, |ui| {
                        ui.set_width(ui.available_width());
                        ui.horizontal(|ui| {
                            ui.label(body_text("Room preamp", 10.5, text_faint()));
                            ui.add_space(4.0);
                            styled_drag_value(
                                ui,
                                &mut room_preamp_db,
                                -60.0..=0.0,
                                0.5,
                                1,
                                96.0,
                            );
                            ui.add_space(4.0);
                            ui.label(body_text("dB", 10.5, text_faint()));
                        });
                        ui.add_space(4.0);
                        ui.label(body_text(
                            "Down-amplifies only the room-simulated output (early reflections and late tail). Original channels and the original-channel mix are unaffected; 0 dB is full room level.",
                            10.5,
                            text_faint(),
                        ));
                    });
                if (room_preamp_db - stored_preamp_db).abs() > 1e-9 {
                    studio.set_room_preamp(room_preamp_db);
                }
                ui.add_space(10.0);
                let stored_mix_enabled = studio.original_mix_enabled;
                let stored_mix_db = studio.original_mix_db;
                let mut original_mix_enabled = stored_mix_enabled;
                let mut original_mix_db = stored_mix_db;
                egui::Frame::new()
                    .fill(accent_alpha(10))
                    .stroke(Stroke::new(1.0, border()))
                    .corner_radius(8)
                    .inner_margin(Margin::symmetric(12, 10))
                    .show(ui, |ui| {
                        ui.set_width(ui.available_width());
                        ui.horizontal_wrapped(|ui| {
                            ui.checkbox(&mut original_mix_enabled, "Play original L/R channels alongside the room simulation");
                        });
                        if original_mix_enabled {
                            ui.add_space(6.0);
                            ui.horizontal(|ui| {
                                ui.label(body_text("Original channel volume", 10.5, text_faint()));
                                ui.add_space(4.0);
                                styled_drag_value(
                                    ui,
                                    &mut original_mix_db,
                                    -60.0..=6.0,
                                    0.5,
                                    1,
                                    96.0,
                                );
                                ui.add_space(4.0);
                                ui.label(body_text("dB", 10.5, text_faint()));
                            });
                        }
                        ui.add_space(4.0);
                        ui.label(body_text(
                            "Mixes the original L/R channels with the room simulation at the selected volume. The main EQ (preamp and bands) still applies to these original channels as usual, including when the room-simulation EQ bypass is enabled; headphone correction follows the mix. -60 dB is effectively room-only.",
                            10.5,
                            text_faint(),
                        ));
                    });
                if original_mix_enabled != stored_mix_enabled || (original_mix_db - stored_mix_db).abs() > 1e-9 {
                    studio.set_original_mix(original_mix_enabled, original_mix_db);
                }
                let snippet = studio.room_snippet();
                if copy_snippet {
                    ui.ctx().copy_text(snippet.clone());
                    self.notify("Room circuit snippet copied to clipboard.", false);
                }
                ui.add_space(8.0);
                egui::Frame::new()
                    .fill(graph_bg())
                    .stroke(Stroke::new(1.0, border()))
                    .corner_radius(8)
                    .inner_margin(Margin::same(10))
                    .show(ui, |ui| {
                        egui::ScrollArea::vertical().id_salt("room_snippet_scroll").max_height(230.0).show(ui, |ui| {
                            ui.add(
                                egui::Label::new(
                                    egui::RichText::new(&snippet)
                                        .font(FontId::monospace(11.5))
                                        .color(text_soft()),
                                )
                                .wrap(),
                            );
                        });
                    });
            });
            ui.add_space(20.0);
        });
    }
}

fn field_cell(ui: &mut egui::Ui, width: f32, label: &str, add: impl FnOnce(&mut egui::Ui)) {
    ui.vertical(|ui| {
        ui.set_width(width);
        field_label(ui, label);
        add(ui);
    });
}

fn material_combo(ui: &mut egui::Ui, id: &str, selected: &mut String, width: f32) {
    let current_label = MATERIALS.iter().find(|m| m.id == selected.as_str()).map(|m| m.label).unwrap_or("Drywall");
    egui::ComboBox::from_id_salt(id)
        .selected_text(current_label)
        .width(width)
        .show_ui(ui, |ui| {
            for material in MATERIALS {
                ui.selectable_value(selected, material.id.to_string(), material.label);
            }
        });
}

fn ear_peak_summary(curve: &EarCurve) -> String {
    let mut peak_hz = 0.0;
    let mut peak_gain = f64::NEG_INFINITY;
    for (freq, gain) in curve.frequencies.iter().zip(curve.gain_db.iter()) {
        if gain.is_finite() && *gain > peak_gain {
            peak_gain = *gain;
            peak_hz = *freq;
        }
    }
    if peak_hz > 0.0 && peak_gain.is_finite() {
        format!("{:.0} Hz ({:+.1} dB)", peak_hz, peak_gain)
    } else {
        "--".to_string()
    }
}

fn draw_chart_base(painter: &egui::Painter, rect: Rect, title: &str) -> Rect {
    painter.rect_filled(rect, CornerRadius::same(8), graph_bg());
    painter.rect_stroke(
        rect,
        CornerRadius::same(8),
        Stroke::new(1.0, graph_border()),
        StrokeKind::Inside,
    );
    painter.text(
        Pos2::new(rect.left() + 12.0, rect.top() + 8.0),
        Align2::LEFT_TOP,
        title,
        heading_font(12.0),
        text_header(),
    );
    Rect::from_min_max(
        Pos2::new(rect.left() + 44.0, rect.top() + 30.0),
        Pos2::new(rect.right() - 12.0, rect.bottom() - 24.0),
    )
}

fn nice_step(span: f64) -> f64 {
    let span = span.abs();
    if span <= 0.0 {
        return 1.0;
    }
    let raw = span / 4.0;
    let magnitude = 10.0f64.powf(raw.log10().floor());
    let normalized = raw / magnitude;
    let multiple = if normalized <= 1.0 { 1.0 } else if normalized <= 2.0 { 2.0 } else if normalized <= 2.5 { 2.5 } else if normalized <= 5.0 { 5.0 } else { 10.0 };
    multiple * magnitude
}

fn draw_ear_chart(painter: &egui::Painter, rect: Rect, curve: &EarCurve) {
    let plot = draw_chart_base(painter, rect, "Ear resonance model (gain vs frequency)");
    let mut min_gain = f64::INFINITY;
    let mut max_gain = f64::NEG_INFINITY;
    for gain in &curve.gain_db {
        if gain.is_finite() {
            min_gain = min_gain.min(*gain);
            max_gain = max_gain.max(*gain);
        }
    }
    if !min_gain.is_finite() || !max_gain.is_finite() || max_gain <= min_gain {
        min_gain = -24.0;
        max_gain = 18.0;
    }
    let step = nice_step(max_gain - min_gain);
    let lo = (min_gain / step).floor() * step;
    let hi = (max_gain / step).ceil() * step;
    let freq_to_x = |f: f64| -> f32 {
        let ratio = ((f.clamp(20.0, 20000.0) / 20.0).ln() / (20000.0f64 / 20.0).ln()).clamp(0.0, 1.0);
        plot.left() + ratio as f32 * plot.width()
    };
    let gain_to_y = |g: f64| -> f32 {
        let ratio = ((g - lo) / (hi - lo).max(1e-9)).clamp(0.0, 1.0);
        plot.bottom() - ratio as f32 * plot.height()
    };
    for tick in [20.0, 50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0, 20000.0] {
        let x = freq_to_x(tick);
        painter.line_segment([Pos2::new(x, plot.top()), Pos2::new(x, plot.bottom())], Stroke::new(1.0, if tick == 1000.0 { graph_grid_major() } else { graph_grid_minor() }));
        let label = if tick >= 1000.0 { format!("{}k", tick / 1000.0) } else { format!("{:.0}", tick) };
        painter.text(Pos2::new(x, plot.bottom() + 5.0), Align2::CENTER_TOP, label, FontId::proportional(9.5), text_faint());
    }
    let mut y = lo;
    while y <= hi + 1e-9 {
        let py = gain_to_y(y);
        painter.line_segment([Pos2::new(plot.left(), py), Pos2::new(plot.right(), py)], Stroke::new(1.0, graph_grid_minor()));
        painter.text(Pos2::new(plot.left() - 6.0, py), Align2::RIGHT_CENTER, format!("{:.0}", y), FontId::proportional(9.5), text_faint());
        y += step;
    }
    let points: Vec<Pos2> = curve
        .frequencies
        .iter()
        .zip(curve.gain_db.iter())
        .map(|(f, g)| Pos2::new(freq_to_x(*f), gain_to_y(*g)))
        .collect();
    let color_for_y = |y: f32| -> Color32 {
        let t = ((y - plot.top()) / plot.height().max(1.0)).clamp(0.0, 1.0);
        let alpha = (40.0 - t * 28.0).round() as u8;
        accent_strong_alpha(alpha)
    };
    let mut mesh = Mesh::default();
    for pair in points.windows(2) {
        let a = pair[0];
        let b = pair[1];
        let a0 = Pos2::new(a.x, plot.bottom());
        let b0 = Pos2::new(b.x, plot.bottom());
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
            Stroke::new(5.0, accent_strong_alpha(26)),
        ));
        painter.add(Shape::line(points, Stroke::new(1.8, accent())));
    }
    if let Some((f, g)) = curve.frequencies.iter().zip(curve.gain_db.iter()).max_by(|a, b| a.1.partial_cmp(b.1).unwrap_or(std::cmp::Ordering::Equal)) {
        let peak = Pos2::new(freq_to_x(*f), gain_to_y(*g));
        painter.circle_filled(peak, 5.0, with_alpha(selected(), 55));
        painter.circle_filled(peak, 3.0, selected());
    }
}

fn draw_decay_chart(painter: &egui::Painter, rect: Rect, metrics: &RoomMetrics) {
    let plot = draw_chart_base(painter, rect, "RT60 and decay by band");
    let max_rt = metrics.bands.iter().map(|b| b.rt60_sabine).fold(0.1f64, f64::max);
    let step = nice_step(max_rt);
    let hi = (max_rt / step).ceil() * step;
    for tick in 0..=4 {
        let value = hi * tick as f64 / 4.0;
        let y = plot.bottom() - (value / hi) as f32 * plot.height();
        painter.line_segment([Pos2::new(plot.left(), y), Pos2::new(plot.right(), y)], Stroke::new(1.0, graph_grid_minor()));
        painter.text(Pos2::new(plot.left() - 6.0, y), Align2::RIGHT_CENTER, format!("{:.2}", value), FontId::proportional(9.5), text_faint());
    }
    let count = metrics.bands.len().max(1) as f32;
    let slot = plot.width() / count;
    for (index, band) in metrics.bands.iter().enumerate() {
        let x0 = plot.left() + slot * index as f32 + slot * 0.18;
        let x1 = plot.left() + slot * (index + 1) as f32 - slot * 0.18;
        let h = ((band.rt60_sabine / hi).clamp(0.0, 1.0) as f32) * plot.height();
        let bar = Rect::from_min_max(Pos2::new(x0, plot.bottom() - h), Pos2::new(x1, plot.bottom()));
        painter.rect_filled(bar, CornerRadius::same(2), accent_strong_alpha(190));
        let label = if band.frequency_hz >= 1000.0 { format!("{}k", band.frequency_hz / 1000.0) } else { format!("{:.0}", band.frequency_hz) };
        painter.text(Pos2::new((x0 + x1) * 0.5, plot.bottom() + 5.0), Align2::CENTER_TOP, label, FontId::proportional(9.5), text_faint());
    }
}

fn draw_order_chart(painter: &egui::Painter, rect: Rect, summary: &ReflectionSummary) {
    let plot = draw_chart_base(painter, rect, "Reflection paths by order");
    let max_count = summary.by_order.iter().map(|e| e.count).max().unwrap_or(1).max(1) as f32;
    let count = summary.by_order.len().max(1) as f32;
    let slot = plot.width() / count;
    for (index, entry) in summary.by_order.iter().enumerate() {
        let x0 = plot.left() + slot * index as f32 + slot * 0.18;
        let x1 = plot.left() + slot * (index + 1) as f32 - slot * 0.18;
        let h = (entry.count as f32 / max_count) * plot.height();
        let bar = Rect::from_min_max(Pos2::new(x0, plot.bottom() - h), Pos2::new(x1, plot.bottom()));
        painter.rect_filled(bar, CornerRadius::same(2), with_alpha(selected(), 190));
        painter.text(Pos2::new((x0 + x1) * 0.5, plot.bottom() + 5.0), Align2::CENTER_TOP, format!("{}", entry.order), FontId::proportional(9.5), text_faint());
        if entry.count > 0 {
            painter.text(Pos2::new((x0 + x1) * 0.5, plot.bottom() - h - 4.0), Align2::CENTER_BOTTOM, format!("{}", entry.count), FontId::proportional(9.0), text_soft());
        }
    }
}

fn woofer_label(index: usize) -> String {
    source_label(2 + index)
}

fn suggestion_row(
    ui: &mut egui::Ui,
    title: &str,
    subtitle: &str,
    selected: bool,
) -> egui::Response {
    let width = ui.available_width().max(120.0);
    let (rect, response) = ui.allocate_exact_size(Vec2::new(width, 40.0), Sense::click());
    let hovered = response.hovered();
    let fill = if selected {
        accent_alpha(30)
    } else if hovered {
        blend(input_bg(), accent(), 0.14)
    } else {
        input_bg()
    };
    let stroke_color = if selected || hovered {
        accent_dim()
    } else {
        border()
    };
    let painter = ui.painter_at(rect);
    painter.rect_filled(rect, CornerRadius::same(6), fill);
    painter.rect_stroke(
        rect,
        CornerRadius::same(6),
        Stroke::new(1.0, stroke_color),
        StrokeKind::Inside,
    );
    painter.text(
        Pos2::new(rect.left() + 10.0, rect.top() + 5.0),
        Align2::LEFT_TOP,
        title,
        FontId::proportional(12.0),
        if selected { accent() } else { text() },
    );
    painter.text(
        Pos2::new(rect.left() + 10.0, rect.top() + 22.0),
        Align2::LEFT_TOP,
        subtitle,
        FontId::proportional(10.0),
        text_faint(),
    );
    response.on_hover_text(format!("{}\n{}", title, subtitle))
}

fn slider_committed(response: &egui::Response) -> bool {
    response.drag_stopped()
        || response.lost_focus()
        || (response.changed() && !response.dragged())
}

fn headphone_matches_query(entry: &HeadphoneEntry, query: &str) -> bool {
    if query.is_empty() {
        return true;
    }
    let display = entry.display_name.to_lowercase();
    let source = entry.source.to_lowercase();
    let measurement = entry.measurement.to_lowercase();
    query
        .split_whitespace()
        .all(|token| display.contains(token) || source.contains(token) || measurement.contains(token))
}

fn speaker_matches_query(entry: &SpeakerEntry, query: &str) -> bool {
    if query.is_empty() {
        return true;
    }
    let display = entry.display_name.to_lowercase();
    let brand = entry.brand.to_lowercase();
    let model = entry.model.to_lowercase();
    let origin = entry.origin.to_lowercase();
    let measurement = entry.measurement.to_lowercase();
    let shape = entry.shape.to_lowercase();
    query.split_whitespace().all(|token| {
        display.contains(token)
            || brand.contains(token)
            || model.contains(token)
            || origin.contains(token)
            || measurement.contains(token)
            || shape.contains(token)
    })
}

fn draw_fr_graph(
    ui: &mut egui::Ui,
    frequencies: &[f64],
    measured: &[f64],
    target: &[f64],
    correction: &[f64],
    measured_label: &str,
    target_label: &str,
) {
    let width = ui.available_width().max(280.0);
    let (response, painter) = ui.allocate_painter(Vec2::new(width, 180.0), Sense::hover());
    let rect = response.rect;
    painter.rect_filled(rect, CornerRadius::same(7), graph_bg());
    painter.rect_stroke(
        rect,
        CornerRadius::same(7),
        Stroke::new(1.0, graph_border()),
        StrokeKind::Inside,
    );
    let left = rect.left() as f64 + 38.0;
    let right = rect.right() as f64 - 10.0;
    let top = rect.top() as f64 + 10.0;
    let bottom = rect.bottom() as f64 - 20.0;
    if right <= left || bottom <= top {
        return;
    }
    let mut low = f64::INFINITY;
    let mut high = f64::NEG_INFINITY;
    for values in [measured, target, correction] {
        for value in values.iter().filter(|value| value.is_finite()) {
            low = low.min(*value);
            high = high.max(*value);
        }
    }
    if !low.is_finite() || !high.is_finite() {
        return;
    }
    let mut low = (low - 2.0).floor();
    let mut high = (high + 2.0).ceil();
    if high - low < 12.0 {
        let middle = (high + low) / 2.0;
        low = (middle - 6.0).floor();
        high = (middle + 6.0).ceil();
    }
    let f_min = 20.0f64;
    let f_max = 20000.0f64;
    let log_ratio = (f_max / f_min).ln();
    let x_for = |frequency: f64| -> f64 {
        let ratio = (frequency.clamp(f_min, f_max) / f_min).ln() / log_ratio;
        left + ratio * (right - left)
    };
    let y_for = |db: f64| -> f64 {
        let ratio = (high - db.clamp(low, high)) / (high - low);
        top + ratio * (bottom - top)
    };
    for tick in [20.0, 50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0, 20000.0] {
        let x = x_for(tick);
        painter.line_segment(
            [Pos2::new(x as f32, top as f32), Pos2::new(x as f32, bottom as f32)],
            Stroke::new(1.0, graph_grid_minor()),
        );
        let label = if tick >= 1000.0 {
            format!("{}k", tick / 1000.0)
        } else {
            format!("{}", tick)
        };
        painter.text(
            Pos2::new(x as f32, rect.bottom() - 12.0),
            Align2::CENTER_TOP,
            label,
            FontId::proportional(9.5),
            text_faint(),
        );
    }
    for db in [low, (low + high) / 2.0, high] {
        let y = y_for(db);
        painter.line_segment(
            [Pos2::new(left as f32, y as f32), Pos2::new(right as f32, y as f32)],
            Stroke::new(1.0, if db.abs() < 0.01 { graph_grid_zero() } else { graph_grid_minor() }),
        );
        painter.text(
            Pos2::new(rect.left() + 3.0, y as f32),
            Align2::LEFT_CENTER,
            format!("{:.0}", db),
            FontId::proportional(9.5),
            text_faint(),
        );
    }
    let draw_series = |values: &[f64], color: Color32, width: f32| {
        let points: Vec<Pos2> = frequencies
            .iter()
            .zip(values.iter())
            .filter(|(frequency, value)| frequency.is_finite() && value.is_finite() && **frequency > 0.0)
            .map(|(frequency, value)| Pos2::new(x_for(*frequency) as f32, y_for(*value) as f32))
            .collect();
        if points.len() >= 2 {
            painter.add(Shape::line(points, Stroke::new(width, color)));
        }
    };
    draw_series(target, selected(), 1.4);
    draw_series(correction, success(), 1.4);
    draw_series(measured, accent(), 1.9);
    ui.horizontal_wrapped(|ui| {
        ui.label(body_text(measured_label, 10.0, accent()));
        ui.label(body_text(target_label, 10.0, selected()));
        ui.label(body_text("Correction", 10.0, success()));
        ui.label(body_text(format!("{:.0} to {:.0} dB", low, high), 10.0, text_faint()));
    });
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn unit_preference_round_trips_and_defaults_to_metric() {
        let dir = std::env::temp_dir().join(format!(
            "lyra-room-units-{}-{}",
            std::process::id(),
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .map(|d| d.as_nanos())
                .unwrap_or(0)
        ));
        std::fs::create_dir_all(&dir).unwrap();
        let _ = std::fs::remove_file(units_preference_path(&dir));
        assert_eq!(load_units_preference(&dir), UnitSystem::Metric);
        save_units_preference(&dir, UnitSystem::Imperial);
        assert_eq!(load_units_preference(&dir), UnitSystem::Imperial);
        std::fs::write(units_preference_path(&dir), "{\"units\":\"bogus\"}").unwrap();
        assert_eq!(load_units_preference(&dir), UnitSystem::Metric);
        let _ = std::fs::remove_dir_all(dir);
    }

    #[test]
    fn unit_formatting_uses_feet_and_fahrenheit() {
        let metric_room = format_room_dimensions(UnitSystem::Metric, 5.0, 4.0, 2.7);
        assert_eq!(metric_room, "5.0 x 4.0 x 2.7 m");
        let imperial_room = format_room_dimensions(UnitSystem::Imperial, 50.0, 50.0, 25.0);
        assert_eq!(imperial_room, "164.0 x 164.0 x 82.0 ft");
        assert_eq!(format_length(UnitSystem::Imperial, 1.0, 2), "3.28 ft");
        assert_eq!(UnitSystem::Imperial.temperature_from_celsius(20.0), 68.0);
        assert_eq!(UnitSystem::Imperial.temperature_symbol(), "°F");
    }
}

fn draw_frustum_inset(painter: &egui::Painter, origin: Pos2, rect: Rect, scene: &Scene3D) {
    if rect.width() < 180.0 || rect.height() < 120.0 {
        return;
    }
    let panel = Rect::from_min_size(Pos2::new(origin.x + 10.0, origin.y + rect.height() - 98.0), Vec2::new(108.0, 88.0));
    painter.rect_filled(panel, CornerRadius::same(6), room_panel_bg());
    painter.rect_stroke(panel, CornerRadius::same(6), Stroke::new(1.0, with_alpha(room_edge(), 190)), StrokeKind::Inside);
    painter.text(Pos2::new(panel.left() + 6.0, panel.top() + 5.0), Align2::LEFT_TOP, "VIEW FRUSTUM", FontId::proportional(8.5), text_soft());
    let content = Rect::from_min_max(Pos2::new(panel.left() + 2.0, panel.top() + 16.0), Pos2::new(panel.right() - 2.0, panel.bottom() - 2.0));
    let clip = painter.with_clip_rect(content);
    let camera = &scene.camera;
    let room = &camera.room;
    let view = &camera.view;
    let mut points = [[0.0f64; 3]; 8];
    let mut min_x = f64::INFINITY;
    let mut max_x = f64::NEG_INFINITY;
    let mut min_y = f64::INFINITY;
    let mut max_y = f64::NEG_INFINITY;
    for index in 0..8 {
        let world = project_room_corner_xy(room, view, index);
        points[index] = world;
        min_x = min_x.min(world[0]);
        max_x = max_x.max(world[0]);
        min_y = min_y.min(world[1]);
        max_y = max_y.max(world[1]);
    }
    let extent = (max_x - min_x).max(max_y - min_y).max(0.001);
    let cw = content.width() as f64;
    let ch = content.height() as f64;
    let scale = (cw.min(ch) * 0.44) / extent;
    let mid_x = (min_x + max_x) / 2.0;
    let mid_y = (min_y + max_y) / 2.0;
    let cx = content.center().x as f64;
    let cy = content.center().y as f64;
    let map = |wx: f64, wy: f64| -> Pos2 {
        Pos2::new((cx + (wx - mid_x) * scale) as f32, (cy + (wy - mid_y) * scale) as f32)
    };
    for (a, b) in INSET_EDGES {
        clip.line_segment([map(points[a][0], points[a][1]), map(points[b][0], points[b][1])], Stroke::new(1.0, with_alpha(room_edge(), 200)));
    }
    let eye_len = (camera.eye[0] * camera.eye[0] + camera.eye[1] * camera.eye[1]).sqrt().max(1e-9);
    let cam_radius = cw.min(ch) * 0.43;
    let cam = Pos2::new(
        (cx + (camera.eye[0] / eye_len) * cam_radius) as f32,
        (cy + (camera.eye[1] / eye_len) * cam_radius) as f32,
    );
    let dir_angle = (-camera.eye[1]).atan2(-camera.eye[0]);
    let half_h = (camera.fov_rad / 2.0).tan().mul_add(camera.aspect, 0.0).atan();
    let ray_len = cam_radius * 2.4;
    for sign in [-1.0f64, 1.0] {
        let angle = dir_angle + sign * half_h;
        clip.line_segment(
            [cam, Pos2::new((cam.x as f64 + angle.cos() * ray_len) as f32, (cam.y as f64 + angle.sin() * ray_len) as f32)],
            Stroke::new(1.0, accent_alpha(160)),
        );
    }
    clip.circle_filled(cam, 2.6, accent());
}
