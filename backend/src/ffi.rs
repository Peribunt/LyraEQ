//! Stable C ABI for Lyra EQ's backend DLL.
//!
//! Every `*_call` entry point accepts a JSON payload and returns an allocated
//! JSON envelope `{"ok": true, "result": ...}` or
//! `{"ok": false, "error": "..."}`. Free returned strings with
//! `lyra_backend_string_free`.

use crate::audio_devices::{self, AudioDevice, DeviceUpdate};
use crate::dsp::{
    effective_q, generate_config, generate_curve_config, import_eq_curve, preset_bands,
    response_curve, Band, EqState, QMode, DEFAULT_SAMPLE_RATE, FILTER_TYPES, MAX_FREQUENCY,
    MAX_GAIN, MAX_Q, MIN_FREQUENCY, MIN_Q,
};
use crate::head_tracking::{
    apply_calibration, apply_tracking_pose, facing_from_yaw, recenter_config, CalibrationResult,
    HeadPose, HeadTrackingConfig, HeadTrackingState, HeadTrackingStatus, HeadTracker,
    ARGUS_LANDMARK_COUNT,
};
use crate::headphone_eq::{self, HeadphoneCorrection, HeadphoneEntry};
use crate::speaker_eq::{self, SpeakerEntry, SpeakerMatchOptions};
use crate::peak_meter::{linear_to_db, PeakMeter};
use crate::room_acoustics::{compute_reflection_summary, EnumerateOptions, ReflectionSummary};
use crate::room_audio::{
    encode_stereo_float32_wav, render_test_stimulus, synthesize_room_response, RoomResponse,
    SynthOptions,
};
use crate::room_data::{
    compute_room_metrics, ear_resonance_curve, normalize_room_value, BandMetric, EarCurve,
    RoomMetrics, RoomState, MATERIALS,
};
use crate::studio::{play_preview_wav, stop_preview, Studio};
use crate::update::{check_and_download, launch_installer, UpdateChannel};
use serde_json::{json, Value};
use std::ffi::{c_char, CStr, CString};
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::path::PathBuf;
use std::ptr;
use std::time::Duration;

const ABI_VERSION: u32 = 1;
const BACKEND_VERSION: &str = concat!(env!("CARGO_PKG_VERSION"), "\0");

fn string_ptr(text: String) -> *mut c_char {
    let clean = text.replace('\0', "");
    CString::new(clean)
        .map(CString::into_raw)
        .unwrap_or(ptr::null_mut())
}

fn ok_value(value: Value) -> *mut c_char {
    string_ptr(json!({ "ok": true, "result": value }).to_string())
}

fn err_value(error: impl Into<String>) -> *mut c_char {
    string_ptr(json!({ "ok": false, "error": error.into() }).to_string())
}

unsafe fn read_c_string(pointer: *const c_char) -> Result<String, String> {
    if pointer.is_null() {
        return Err("null string pointer".to_string());
    }
    CStr::from_ptr(pointer)
        .to_str()
        .map(str::to_owned)
        .map_err(|_| "string is not valid UTF-8".to_string())
}

unsafe fn read_optional_c_string(pointer: *const c_char) -> Result<Option<String>, String> {
    if pointer.is_null() {
        return Ok(None);
    }
    let text = read_c_string(pointer)?;
    if text.is_empty() {
        Ok(None)
    } else {
        Ok(Some(text))
    }
}

unsafe fn set_out_error(out_error: *mut *mut c_char, message: impl Into<String>) {
    if !out_error.is_null() {
        *out_error = string_ptr(message.into());
    }
}

fn parse_payload(payload: Option<&str>) -> Result<Value, String> {
    let text = payload.unwrap_or("").trim();
    if text.is_empty() {
        Ok(Value::Null)
    } else {
        serde_json::from_str(text).map_err(|error| format!("invalid JSON payload: {error}"))
    }
}

fn string_arg(value: &Value, keys: &[&str]) -> Result<String, String> {
    if let Some(text) = value.as_str() {
        return Ok(text.to_string());
    }
    if let Some(object) = value.as_object() {
        for key in keys {
            if let Some(text) = object.get(*key).and_then(Value::as_str) {
                return Ok(text.to_string());
            }
        }
    }
    Err(format!(
        "expected a JSON string or object containing {}",
        keys.join("/")
    ))
}

fn object_arg<'a>(value: &'a Value, keys: &[&str]) -> &'a Value {
    if let Some(object) = value.as_object() {
        for key in keys {
            if let Some(inner) = object.get(*key) {
                return inner;
            }
        }
    }
    value
}

fn eq_state_from_value(value: &Value) -> EqState {
    EqState::normalize_from_value(object_arg(value, &["state", "eq"]))
}

fn room_state_from_value(value: &Value) -> RoomState {
    normalize_room_value(object_arg(value, &["room"]))
}

fn metrics_json(metrics: &RoomMetrics) -> Value {
    json!({
        "soundSpeedMps": metrics.sound_speed,
        "temperatureC": metrics.temperature_c,
        "headWidthM": metrics.head_width_m,
        "earToEarM": metrics.ear_to_ear_m,
        "earCanalLengthM": metrics.ear_canal_length_m,
        "volumeM3": metrics.volume_m3,
        "surfaceAreaM2": metrics.surface_area_m2,
        "meanFreePathM": metrics.mean_free_path_m,
        "reflectionRatePerSec": metrics.reflection_rate_per_sec,
        "schroederHz": metrics.schroeder_hz,
        "wallAreaM2": metrics.wall_area_m2,
        "floorAreaM2": metrics.floor_area_m2,
        "ceilingAreaM2": metrics.ceiling_area_m2,
        "bands": metrics.bands.iter().map(band_metric_json).collect::<Vec<_>>(),
    })
}

fn band_metric_json(band: &BandMetric) -> Value {
    json!({
        "frequencyHz": band.frequency_hz,
        "absorption": band.absorption,
        "reflectionCoefficient": band.reflection_coefficient,
        "rt60Sabine": band.rt60_sabine,
        "rt60Eyring": band.rt60_eyring,
        "decayDbPerSec": band.decay_db_per_sec,
        "reflectionRatePerSec": band.reflection_rate_per_sec,
        "reflectionsBefore60Db": band.reflections_before_60_db,
    })
}

fn ear_curve_json(curve: &EarCurve) -> Value {
    json!({
        "quarterWaveHz": curve.quarter_wave_hz,
        "frequencies": curve.frequencies,
        "gainDb": curve.gain_db,
    })
}

fn reflection_summary_json(summary: &ReflectionSummary) -> Value {
    json!({
        "maxOrder": summary.max_order,
        "maxTimeSec": summary.max_time_sec,
        "totalPaths": summary.total_paths,
        "totalReflections": summary.total_reflections,
        "byOrder": summary.by_order.iter().map(|entry| json!({
            "order": entry.order,
            "count": entry.count,
        })).collect::<Vec<_>>(),
        "speakers": summary.speakers.iter().map(|speaker| json!({
            "index": speaker.index,
            "directDistanceM": speaker.direct_distance_m,
            "directDelayMs": speaker.direct_delay_ms,
            "pathCount": speaker.path_count,
            "reflectionCount": speaker.reflection_count,
            "nearestReflectionMs": speaker.nearest_reflection_ms,
            "byOrder": speaker.by_order.iter().map(|entry| json!({
                "order": entry.order,
                "count": entry.count,
            })).collect::<Vec<_>>(),
        })).collect::<Vec<_>>(),
        "earsLeft": {
            "pathCount": summary.ears_left.path_count,
            "reflectionCount": summary.ears_left.reflection_count,
        },
        "earsRight": {
            "pathCount": summary.ears_right.path_count,
            "reflectionCount": summary.ears_right.reflection_count,
        },
    })
}

fn device_json(device: &AudioDevice) -> Value {
    json!({
        "id": device.id,
        "name": device.name,
        "input": device.input,
        "installed": device.installed,
        "disabled": device.disabled,
        "unplugged": device.unplugged,
        "kind": device.kind_label(),
        "state": device.state_label(),
        "active": device.is_active(),
    })
}

fn devices_json() -> Value {
    Value::Array(audio_devices::enumerate_devices().iter().map(device_json).collect())
}

fn stateless_call(method: &str, payload: &Value) -> Result<Value, String> {
    match method {
        "backend.info" => Ok(json!({
            "name": "Lyra EQ Backend",
            "version": env!("CARGO_PKG_VERSION"),
            "abiVersion": ABI_VERSION,
        })),
        "eq.constants" => Ok(json!({
            "filterTypes": FILTER_TYPES,
            "minFrequency": MIN_FREQUENCY,
            "maxFrequency": MAX_FREQUENCY,
            "maxGain": MAX_GAIN,
            "minQ": MIN_Q,
            "maxQ": MAX_Q,
            "defaultSampleRate": DEFAULT_SAMPLE_RATE,
            "presets": ["flat", "bass", "vocal", "loudness", "room"],
            "qModes": [
                { "id": "constant", "label": QMode::Constant.label() },
                { "id": "proportional", "label": QMode::Proportional.label() },
                { "id": "asymmetric", "label": QMode::Asymmetric.label() },
            ],
        })),
        "eq.default" => Ok(serde_json::to_value(EqState::default()).unwrap_or(Value::Null)),
        "eq.normalize" => {
            let state = eq_state_from_value(payload);
            Ok(serde_json::to_value(state.normalized()).unwrap_or(Value::Null))
        }
        "eq.presets" => {
            let name = string_arg(payload, &["name", "preset"])?;
            Ok(serde_json::to_value(preset_bands(&name)).unwrap_or(Value::Null))
        }
        "eq.generate_config" => {
            let state = eq_state_from_value(payload);
            Ok(Value::String(generate_config(&state.normalized())))
        }
        "eq.generate_curve_config" => {
            let state = eq_state_from_value(payload);
            Ok(Value::String(generate_curve_config(&state.normalized())))
        }
        "eq.response_curve" => {
            let state = eq_state_from_value(payload).normalized();
            let sample_rate = payload
                .get("sampleRate")
                .or_else(|| payload.get("sample_rate"))
                .and_then(Value::as_f64)
                .unwrap_or(DEFAULT_SAMPLE_RATE);
            let points = payload
                .get("points")
                .and_then(Value::as_u64)
                .unwrap_or(600)
                .clamp(2, 16384) as usize;
            Ok(json!(response_curve(&state, sample_rate, points)))
        }
        "eq.effective_q" => {
            let band_value = object_arg(payload, &["band"]);
            let band = Band::normalize_value(Some(band_value));
            let q_mode = payload
                .get("qMode")
                .or_else(|| payload.get("q_mode"))
                .and_then(Value::as_str)
                .map(|mode| match mode.to_ascii_lowercase().as_str() {
                    "proportional" | "prop" => QMode::Proportional,
                    "asymmetric" | "asym" => QMode::Asymmetric,
                    _ => QMode::Constant,
                })
                .unwrap_or_default();
            Ok(json!({ "effectiveQ": effective_q(&band, q_mode) }))
        }
        "eq.import_text" => {
            let text = string_arg(payload, &["text", "value"])?;
            let imported = import_eq_curve(&text)?;
            Ok(json!({
                "state": imported.state,
                "ignoredLines": imported.ignored_lines,
            }))
        }
        "room.default" => Ok(serde_json::to_value(RoomState::default()).unwrap_or(Value::Null)),
        "room.normalize" => {
            let room = room_state_from_value(payload);
            Ok(serde_json::to_value(room.normalized()).unwrap_or(Value::Null))
        }
        "room.materials" => Ok(Value::Array(
            MATERIALS
                .iter()
                .map(|material| {
                    json!({
                        "id": material.id,
                        "label": material.label,
                        "absorption": material.absorption,
                    })
                })
                .collect(),
        )),
        "room.metrics" => {
            let room = room_state_from_value(payload);
            Ok(metrics_json(&compute_room_metrics(&room.normalized())))
        }
        "room.reflection_summary" => {
            let room = room_state_from_value(payload).normalized();
            let mut options = EnumerateOptions::default();
            if let Some(order) = payload.get("maxOrder").and_then(Value::as_i64) {
                options.max_order = Some(order as i32);
            }
            if let Some(time) = payload.get("maxTimeSec").and_then(Value::as_f64) {
                options.max_time_sec = Some(time);
            }
            Ok(reflection_summary_json(&compute_reflection_summary(&room, &options)))
        }
        "room.ear_curve" => {
            let points = payload
                .get("points")
                .and_then(Value::as_u64)
                .unwrap_or(96)
                .clamp(1, 4096) as usize;
            let temperature = payload
                .get("temperatureC")
                .and_then(Value::as_f64)
                .unwrap_or(20.0);
            Ok(ear_curve_json(&ear_resonance_curve(points, temperature)))
        }
        "head_tracking.limits" => Ok(json!({
            "minFovDegrees": crate::head_tracking::MIN_FOV_DEGREES,
            "maxFovDegrees": crate::head_tracking::MAX_FOV_DEGREES,
            "minYawMultiplier": crate::head_tracking::MIN_YAW_MULTIPLIER,
            "maxYawMultiplier": crate::head_tracking::MAX_YAW_MULTIPLIER,
        })),
        "head_tracking.default_config" => {
            Ok(serde_json::to_value(HeadTrackingConfig::default()).unwrap_or(Value::Null))
        }
        "head_tracking.normalize_config" => {
            let config: HeadTrackingConfig = serde_json::from_value(object_arg(payload, &["config"]).clone())
                .map_err(|error| format!("invalid head tracking config: {error}"))?;
            Ok(serde_json::to_value(config.normalized()).unwrap_or(Value::Null))
        }
        "head_tracking.facing_from_yaw" => {
            let config: HeadTrackingConfig = serde_json::from_value(object_arg(payload, &["config"]).clone())
                .map_err(|error| format!("invalid head tracking config: {error}"))?;
            let yaw = payload.get("yaw").and_then(Value::as_f64).unwrap_or(0.0) as f32;
            Ok(json!({ "facing": facing_from_yaw(&config, yaw) }))
        }
        "head_tracking.recenter_config" => {
            let config: HeadTrackingConfig = serde_json::from_value(object_arg(payload, &["config"]).clone())
                .map_err(|error| format!("invalid head tracking config: {error}"))?;
            let yaw = payload.get("yaw").and_then(Value::as_f64).unwrap_or(0.0) as f32;
            Ok(serde_json::to_value(recenter_config(&config, yaw)).unwrap_or(Value::Null))
        }
        "head_tracking.apply_pose" => {
            let mut config: HeadTrackingConfig = serde_json::from_value(
                object_arg(payload, &["config"]).clone(),
            )
            .map_err(|error| format!("invalid head tracking config: {error}"))?;
            let pose_value = object_arg(payload, &["pose"]);
            let pose = HeadPose {
                yaw: pose_value.get("yaw").and_then(Value::as_f64).unwrap_or(0.0) as f32,
                pitch: pose_value.get("pitch").and_then(Value::as_f64).unwrap_or(0.0) as f32,
                roll: pose_value.get("roll").and_then(Value::as_f64).unwrap_or(0.0) as f32,
                pose_rms: pose_value.get("poseRms").and_then(Value::as_f64).unwrap_or(0.0) as f32,
                detection_score: pose_value
                    .get("detectionScore")
                    .and_then(Value::as_f64)
                    .unwrap_or(0.0) as f32,
            };
            let mut needs_calibration = payload
                .get("needsCalibration")
                .and_then(Value::as_bool)
                .unwrap_or(false);
            let mut facing = payload
                .get("facing")
                .and_then(Value::as_f64)
                .unwrap_or(0.0);
            let (config_changed, facing_changed) =
                apply_tracking_pose(&mut config, pose, &mut needs_calibration, &mut facing);
            Ok(json!({
                "config": config.normalized(),
                "needsCalibration": needs_calibration,
                "facing": facing,
                "configChanged": config_changed,
                "facingChanged": facing_changed,
            }))
        }
        "head_tracking.apply_calibration" => {
            let config: HeadTrackingConfig = serde_json::from_value(
                object_arg(payload, &["config"]).clone(),
            )
            .map_err(|error| format!("invalid head tracking config: {error}"))?;
            let result_value = object_arg(payload, &["result"]);
            let result = CalibrationResult {
                yaw_center_deg: result_value
                    .get("yawCenterDeg")
                    .and_then(Value::as_f64)
                    .unwrap_or(0.0) as f32,
                yaw_multiplier: result_value
                    .get("yawMultiplier")
                    .and_then(Value::as_f64)
                    .unwrap_or(1.0) as f32,
                left_delta_deg: result_value
                    .get("leftDeltaDeg")
                    .and_then(Value::as_f64)
                    .unwrap_or(0.0) as f32,
                right_delta_deg: result_value
                    .get("rightDeltaDeg")
                    .and_then(Value::as_f64)
                    .unwrap_or(0.0) as f32,
            };
            Ok(serde_json::to_value(apply_calibration(&config, &result)).unwrap_or(Value::Null))
        }
        "devices.list" => Ok(devices_json()),
        "devices.is_elevated" => Ok(json!(audio_devices::is_elevated())),
        "devices.apply" => {
            let updates_value = if let Some(array) = payload.as_array() {
                Value::Array(array.clone())
            } else {
                payload
                    .get("updates")
                    .cloned()
                    .ok_or_else(|| "missing updates array".to_string())?
            };
            let updates: Vec<DeviceUpdate> = serde_json::from_value(updates_value)
                .map_err(|error| format!("invalid device updates: {error}"))?;
            audio_devices::apply_device_updates_direct(&updates)?;
            Ok(devices_json())
        }
        "devices.set_enabled" => {
            let update = DeviceUpdate {
                id: payload
                    .get("id")
                    .and_then(Value::as_str)
                    .ok_or_else(|| "missing device id".to_string())?
                    .to_string(),
                input: payload.get("input").and_then(Value::as_bool).unwrap_or(false),
                enabled: payload
                    .get("enabled")
                    .and_then(Value::as_bool)
                    .ok_or_else(|| "missing enabled boolean".to_string())?,
            };
            audio_devices::apply_device_updates_direct(&[update])?;
            Ok(devices_json())
        }
        "sound.render_stimulus" => {
            let kind = payload
                .get("kind")
                .and_then(Value::as_str)
                .unwrap_or("click");
            let sample_rate = payload
                .get("sampleRate")
                .and_then(Value::as_u64)
                .unwrap_or(48_000) as u32;
            Ok(json!(render_test_stimulus(kind, sample_rate)))
        }
        "update.check" => {
            let current_version = payload
                .get("currentVersion")
                .and_then(Value::as_str)
                .ok_or_else(|| "missing currentVersion".to_string())?;
            let channel_name = payload
                .get("channel")
                .and_then(Value::as_str)
                .unwrap_or("release");
            let channel = match channel_name.to_ascii_lowercase().as_str() {
                "beta" => UpdateChannel::Beta,
                _ => UpdateChannel::Release,
            };
            let result = check_and_download(current_version, channel)?;
            Ok(match result {
                Some((version, installer)) => json!({
                    "updateAvailable": true,
                    "version": version,
                    "installer": installer.to_string_lossy(),
                }),
                None => json!({ "updateAvailable": false }),
            })
        }
        "update.launch_installer" => {
            let path = string_arg(payload, &["path", "installer"])?;
            launch_installer(&PathBuf::from(path))?;
            Ok(Value::Null)
        }
        "sound.play_file" => {
            let path = string_arg(payload, &["path"])?;
            play_preview_wav(&PathBuf::from(path))?;
            Ok(Value::Null)
        }
        "sound.stop" => {
            stop_preview();
            Ok(Value::Null)
        }
        _ => Err(format!("unknown backend method: {method}")),
    }
}

fn studio_call(studio: &mut Studio, method: &str, payload: &Value) -> Result<Value, String> {
    match method {
        "studio.snapshot" => Ok(json!({
            "configPath": studio.target_path.to_string_lossy(),
            "backupPath": studio.backup_path.to_string_lossy(),
            "dataDir": studio.data_dir.to_string_lossy(),
            "statePath": studio.state_path.to_string_lossy(),
            "roomStatePath": studio.room_state_path.to_string_lossy(),
            "roomAppliedPath": studio.room_applied_path.to_string_lossy(),
            "savedRoomsPath": studio.saved_rooms_path.to_string_lossy(),
            "savedConfigsPath": studio.saved_configs_path.to_string_lossy(),
            "eq": studio.eq,
            "room": studio.room,
            "roomApplied": studio.room_applied,
            "originalMixEnabled": studio.original_mix_enabled,
            "originalMixDb": studio.original_mix_db,
            "roomPreampDb": studio.room_preamp_db,
            "roomBypassEq": studio.room_bypass_eq,
            "headTracking": studio.head_tracking,
            "headphoneCorrection": studio.headphone_correction,
            "dirty": studio.dirty,
            "pending": studio.pending(),
            "lastWrite": studio.last_write,
            "lastError": studio.last_error,
            "backupExists": studio.backup_exists,
            "startupMessage": studio.startup_message,
            "liveRoomEnabled": studio.live_room_enabled(),
        })),
        "eq.get" => Ok(serde_json::to_value(&studio.eq).unwrap_or(Value::Null)),
        "eq.set" => {
            let next = eq_state_from_value(payload).normalized();
            studio.eq = next.clone();
            studio.mark_dirty();
            Ok(serde_json::to_value(next).unwrap_or(Value::Null))
        }
        "eq.reset" => {
            studio.reset_eq();
            Ok(serde_json::to_value(&studio.eq).unwrap_or(Value::Null))
        }
        "room.get" => Ok(serde_json::to_value(&studio.room).unwrap_or(Value::Null)),
        "room.set" => {
            let next = room_state_from_value(payload).normalized();
            studio.room = next.clone();
            studio.mark_dirty();
            Ok(serde_json::to_value(next).unwrap_or(Value::Null))
        }
        "config.compose" => Ok(Value::String(studio.compose_config())),
        "config.preview" => Ok(Value::String(studio.room_preview_config())),
        "room.snippet" => Ok(Value::String(studio.room_snippet())),
        "room.applied_json" => {
            let value = serde_json::from_str::<Value>(&studio.room_applied_json())
                .map_err(|error| format!("invalid room applied JSON: {error}"))?;
            Ok(value)
        }
        "room.live_enabled" => Ok(json!(studio.live_room_enabled())),
        "room.publish" => {
            studio.publish_room_params()?;
            Ok(Value::Null)
        }
        "room.enable_live" => {
            studio.enable_live_room()?;
            Ok(json!(studio.live_room_enabled()))
        }
        "room.poll_live" => {
            studio.poll_live_room(std::time::Instant::now());
            Ok(json!(studio.live_room_enabled()))
        }
        "room.set_applied" => {
            let applied = if let Some(flag) = payload.as_bool() {
                flag
            } else {
                payload
                    .get("applied")
                    .and_then(Value::as_bool)
                    .ok_or_else(|| "missing applied boolean".to_string())?
            };
            studio.set_room_applied(applied)?;
            Ok(json!(studio.room_applied))
        }
        "room.set_original_mix" => {
            let enabled = payload
                .get("enabled")
                .and_then(Value::as_bool)
                .unwrap_or(false);
            let db = payload.get("db").and_then(Value::as_f64).unwrap_or(0.0);
            studio.set_original_mix(enabled, db);
            Ok(Value::Null)
        }
        "room.set_preamp" => {
            let db = if let Some(number) = payload.as_f64() {
                number
            } else {
                payload
                    .get("db")
                    .and_then(Value::as_f64)
                    .ok_or_else(|| "missing preamp db".to_string())?
            };
            studio.set_room_preamp(db);
            Ok(json!(studio.room_preamp_db))
        }
        "room.set_bypass_eq" => {
            let bypass = if let Some(flag) = payload.as_bool() {
                flag
            } else if let Some(flag) = payload.get("enabled").and_then(Value::as_bool) {
                flag
            } else {
                payload
                    .get("bypass")
                    .and_then(Value::as_bool)
                    .ok_or_else(|| "missing bypass boolean".to_string())?
            };
            studio.set_room_bypass_eq(bypass);
            Ok(json!(studio.room_bypass_eq))
        }
        "room.add_woofer" => {
            let added = studio.room.add_woofer();
            if added {
                studio.mark_dirty();
            }
            Ok(json!({
                "added": added,
                "woofers": studio.room.woofers,
            }))
        }
        "room.remove_woofer" => {
            let index = if let Some(number) = payload.as_u64() {
                number as usize
            } else {
                payload
                    .get("index")
                    .and_then(Value::as_u64)
                    .ok_or_else(|| "missing woofer index".to_string())? as usize
            };
            let removed = studio.room.remove_woofer(index);
            if removed {
                studio.mark_dirty();
            }
            Ok(json!({
                "removed": removed,
                "woofers": studio.room.woofers,
            }))
        }
        "head_tracking.get" => Ok(serde_json::to_value(&studio.head_tracking).unwrap_or(Value::Null)),
        "head_tracking.set" => {
            let config: HeadTrackingConfig = serde_json::from_value(object_arg(payload, &["config"]).clone())
                .map_err(|error| format!("invalid head tracking config: {error}"))?;
            studio.head_tracking = config.normalized();
            studio.mark_dirty();
            Ok(serde_json::to_value(&studio.head_tracking).unwrap_or(Value::Null))
        }
        "studio.mark_dirty" => {
            studio.mark_dirty();
            Ok(Value::Null)
        }
        "studio.pending" => Ok(json!(studio.pending())),
        "studio.poll_flush" => {
            let debounce_ms = payload
                .get("debounceMs")
                .and_then(Value::as_u64)
                .unwrap_or(600);
            Ok(json!(studio.poll_flush(Duration::from_millis(debounce_ms))))
        }
        "studio.flush" => {
            studio.flush_now()?;
            Ok(Value::Null)
        }
        "studio.try_flush" => {
            studio.try_flush();
            Ok(studio.last_error.clone().map_or(Value::Null, Value::String))
        }
        "studio.save_room_state" => {
            studio.save_room_state_now();
            Ok(Value::Null)
        }
        "studio.restore_backup" => {
            studio.restore_backup()?;
            Ok(Value::Null)
        }
        "studio.play_file" => {
            let path = string_arg(payload, &["path"])?;
            play_preview_wav(&PathBuf::from(path))?;
            Ok(Value::Null)
        }
        "studio.stop_preview" => {
            stop_preview();
            Ok(Value::Null)
        }
        "headphones.catalog" => {
            let refresh = payload
                .get("refresh")
                .and_then(Value::as_bool)
                .unwrap_or(false);
            let entries = headphone_eq::load_catalog(&studio.data_dir, refresh)?;
            Ok(serde_json::to_value(entries).unwrap_or(Value::Null))
        }
        "headphones.curve" => {
            let refresh = payload
                .get("refresh")
                .and_then(Value::as_bool)
                .unwrap_or(false);
            let entry: HeadphoneEntry = if let Some(text) = payload.as_str() {
                let catalog = headphone_eq::load_catalog(&studio.data_dir, false)?;
                catalog
                    .into_iter()
                    .find(|entry| entry.id == text)
                    .ok_or_else(|| format!("unknown headphone entry: {}", text))?
            } else {
                let entry_value = object_arg(payload, &["entry"]).clone();
                serde_json::from_value(entry_value)
                    .map_err(|error| format!("invalid headphone entry: {}", error))?
            };
            let curve = headphone_eq::load_curve(&studio.data_dir, &entry, refresh)?;
            Ok(serde_json::to_value(curve).unwrap_or(Value::Null))
        }
        "headphones.get" => Ok(serde_json::to_value(&studio.headphone_correction).unwrap_or(Value::Null)),
        "headphones.apply" => {
            let curve = if payload.get("correction").is_some() {
                let correction: HeadphoneCorrection =
                    serde_json::from_value(payload.get("correction").cloned().unwrap_or(Value::Null))
                        .map_err(|error| format!("invalid headphone correction: {}", error))?;
                studio.set_headphone_correction(Some(correction.clone()));
                correction
            } else if payload.get("bands").is_some() {
                let correction: HeadphoneCorrection = serde_json::from_value(payload.clone())
                    .map_err(|error| format!("invalid headphone correction: {}", error))?;
                studio.set_headphone_correction(Some(correction.clone()));
                correction
            } else {
                let entry: HeadphoneEntry = if let Some(text) = payload.as_str() {
                    let catalog = headphone_eq::load_catalog(&studio.data_dir, false)?;
                    catalog
                        .into_iter()
                        .find(|entry| entry.id == text)
                        .ok_or_else(|| format!("unknown headphone entry: {}", text))?
                } else {
                    let entry_value = object_arg(payload, &["entry"]).clone();
                    serde_json::from_value(entry_value)
                        .map_err(|error| format!("invalid headphone entry: {}", error))?
                };
                let curve = headphone_eq::load_curve(&studio.data_dir, &entry, false)?;
                studio.set_headphone_correction(Some(curve.correction.clone()));
                curve.correction
            };
            Ok(serde_json::to_value(curve).unwrap_or(Value::Null))
        }
        "headphones.clear" => {
            studio.set_headphone_correction(None);
            Ok(Value::Null)
        }
        "speakers.catalog" => {
            let refresh = payload
                .get("refresh")
                .and_then(Value::as_bool)
                .unwrap_or(false);
            let entries = speaker_eq::load_catalog(&studio.data_dir, refresh)?;
            Ok(serde_json::to_value(entries).unwrap_or(Value::Null))
        }
        "speakers.curve" => {
            let refresh = payload
                .get("refresh")
                .and_then(Value::as_bool)
                .unwrap_or(false);
            let entry: SpeakerEntry = if let Some(text) = payload.as_str() {
                let catalog = speaker_eq::load_catalog(&studio.data_dir, false)?;
                catalog
                    .into_iter()
                    .find(|entry| entry.id == text)
                    .ok_or_else(|| format!("unknown speaker entry: {}", text))?
            } else {
                let entry_value = object_arg(payload, &["entry"]).clone();
                serde_json::from_value(entry_value)
                    .map_err(|error| format!("invalid speaker entry: {}", error))?
            };
            let curve = speaker_eq::load_curve(&studio.data_dir, &entry, refresh)?;
            Ok(serde_json::to_value(curve).unwrap_or(Value::Null))
        }
        "speakers.match" => {
            let speaker_payload = payload.get("speaker").cloned().unwrap_or(Value::Null);
            let speaker_entry: SpeakerEntry = if let Some(text) = speaker_payload.as_str() {
                let catalog = speaker_eq::load_catalog(&studio.data_dir, false)?;
                catalog
                    .into_iter()
                    .find(|entry| entry.id == text)
                    .ok_or_else(|| format!("unknown speaker entry: {}", text))?
            } else {
                let entry_value = if let Some(entry) = speaker_payload.get("entry") {
                    entry.clone()
                } else {
                    speaker_payload
                };
                serde_json::from_value(entry_value)
                    .map_err(|error| format!("invalid speaker entry: {}", error))?
            };
            let headphone_payload = payload.get("headphone").cloned().unwrap_or(Value::Null);
            let headphone_entry: HeadphoneEntry = if let Some(text) = headphone_payload.as_str() {
                let catalog = headphone_eq::load_catalog(&studio.data_dir, false)?;
                catalog
                    .into_iter()
                    .find(|entry| entry.id == text)
                    .ok_or_else(|| format!("unknown headphone entry: {}", text))?
            } else {
                let entry_value = if let Some(entry) = headphone_payload.get("entry") {
                    entry.clone()
                } else {
                    headphone_payload
                };
                serde_json::from_value(entry_value)
                    .map_err(|error| format!("invalid headphone entry: {}", error))?
            };
            let headphone_curve = headphone_eq::load_curve(&studio.data_dir, &headphone_entry, false)?;
            let speaker_curve = speaker_eq::load_curve(&studio.data_dir, &speaker_entry, false)?;
            let options = if let Some(value) = payload.get("options") {
                serde_json::from_value::<SpeakerMatchOptions>(value.clone())
                    .map_err(|error| format!("invalid speaker match options: {}", error))?
                    .normalized()
            } else {
                SpeakerMatchOptions {
                    add_woofer: payload
                        .get("woofer")
                        .or_else(|| payload.get("addWoofer"))
                        .and_then(Value::as_bool)
                        .unwrap_or(false),
                    crossover_hz: payload
                        .get("crossoverHz")
                        .and_then(Value::as_f64)
                        .unwrap_or(80.0),
                    woofer_gain_db: payload
                        .get("wooferGainDb")
                        .and_then(Value::as_f64)
                        .unwrap_or(0.0),
                }
                .normalized()
            };
            let matched = speaker_eq::match_speaker_curves_in_room(
                &headphone_curve,
                &speaker_curve,
                &studio.room,
                options,
            )?;
            let apply = payload
                .get("apply")
                .and_then(Value::as_bool)
                .unwrap_or(false);
            if apply {
                studio.set_headphone_correction(Some(matched.correction.clone()));
            }
            Ok(serde_json::to_value(matched).unwrap_or(Value::Null))
        }
        "saved_rooms.list" => Ok(Value::Array(
            studio
                .saved_rooms
                .iter()
                .map(|saved| json!({ "name": saved.name, "room": saved.room }))
                .collect(),
        )),
        "saved_rooms.save" => {
            let name = string_arg(payload, &["name"])?;
            Ok(Value::String(studio.save_room_named(&name)?))
        }
        "saved_rooms.load" => {
            let name = string_arg(payload, &["name"])?;
            Ok(serde_json::to_value(studio.load_saved_room(&name)?).unwrap_or(Value::Null))
        }
        "saved_rooms.delete" => {
            let name = string_arg(payload, &["name"])?;
            studio.delete_saved_room(&name)?;
            Ok(Value::Null)
        }
        "saved_configs.list" => Ok(Value::Array(
            studio
                .saved_configs
                .iter()
                .map(|saved| json!({ "name": saved.name, "eq": saved.eq }))
                .collect(),
        )),
        "saved_configs.save" => {
            let name = string_arg(payload, &["name"])?;
            Ok(Value::String(studio.save_config_named(&name)?))
        }
        "saved_configs.load" => {
            let name = string_arg(payload, &["name"])?;
            Ok(serde_json::to_value(studio.load_saved_config(&name)?).unwrap_or(Value::Null))
        }
        "saved_configs.delete" => {
            let name = string_arg(payload, &["name"])?;
            studio.delete_saved_config(&name)?;
            Ok(Value::Null)
        }
        _ => Err(format!("unknown studio method: {method}")),
    }
}

/// Backend version string (static storage; do not free).
#[no_mangle]
pub extern "C" fn lyra_backend_version() -> *const c_char {
    BACKEND_VERSION.as_ptr() as *const c_char
}

/// Backend C ABI version.
#[no_mangle]
pub extern "C" fn lyra_backend_abi_version() -> u32 {
    ABI_VERSION
}

/// Free a string returned by any `lyra_*` function.
#[no_mangle]
pub unsafe extern "C" fn lyra_backend_string_free(text: *mut c_char) {
    if !text.is_null() {
        drop(CString::from_raw(text));
    }
}

/// Free a binary buffer returned by `lyra_room_response_encode_wav`.
#[no_mangle]
pub unsafe extern "C" fn lyra_backend_bytes_free(data: *mut u8, length: usize) {
    if !data.is_null() && length > 0 {
        let slice = ptr::slice_from_raw_parts_mut(data, length);
        drop(Box::from_raw(slice));
    }
}

/// Stateless backend JSON-RPC entry point.
#[no_mangle]
pub unsafe extern "C" fn lyra_backend_call(
    method: *const c_char,
    payload_json: *const c_char,
) -> *mut c_char {
    let result = catch_unwind(AssertUnwindSafe(|| {
        let method = read_c_string(method)?;
        let payload_text = if payload_json.is_null() {
            None
        } else {
            Some(read_c_string(payload_json)?)
        };
        let payload = parse_payload(payload_text.as_deref())?;
        stateless_call(&method, &payload)
    }));
    match result {
        Ok(Ok(value)) => ok_value(value),
        Ok(Err(error)) => err_value(error),
        Err(_) => err_value("backend panic"),
    }
}

/// Opaque Studio session handle.
pub struct LyraStudio {
    studio: Studio,
}

/// Create a Studio session. Empty/null paths use Lyra EQ defaults.
#[no_mangle]
pub unsafe extern "C" fn lyra_studio_create(
    config_path: *const c_char,
    data_dir: *const c_char,
    no_sync: i32,
    out_error: *mut *mut c_char,
) -> *mut LyraStudio {
    if !out_error.is_null() {
        *out_error = ptr::null_mut();
    }
    let result = catch_unwind(AssertUnwindSafe(|| {
        let config = read_optional_c_string(config_path)?.map(PathBuf::from);
        let data = read_optional_c_string(data_dir)?.map(PathBuf::from);
        Studio::new(config, data, no_sync != 0)
    }));
    match result {
        Ok(Ok(studio)) => Box::into_raw(Box::new(LyraStudio { studio })),
        Ok(Err(error)) => {
            set_out_error(out_error, error);
            ptr::null_mut()
        }
        Err(_) => {
            set_out_error(out_error, "backend panic while creating studio");
            ptr::null_mut()
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn lyra_studio_destroy(studio: *mut LyraStudio) {
    if !studio.is_null() {
        drop(Box::from_raw(studio));
    }
}

/// Stateful Studio JSON-RPC entry point.
#[no_mangle]
pub unsafe extern "C" fn lyra_studio_call(
    studio: *mut LyraStudio,
    method: *const c_char,
    payload_json: *const c_char,
) -> *mut c_char {
    if studio.is_null() {
        return err_value("null studio handle");
    }
    let result = catch_unwind(AssertUnwindSafe(|| {
        let handle = &mut *studio;
        let method = read_c_string(method)?;
        let payload_text = if payload_json.is_null() {
            None
        } else {
            Some(read_c_string(payload_json)?)
        };
        let payload = parse_payload(payload_text.as_deref())?;
        studio_call(&mut handle.studio, &method, &payload)
    }));
    match result {
        Ok(Ok(value)) => ok_value(value),
        Ok(Err(error)) => err_value(error),
        Err(_) => err_value("backend panic"),
    }
}

/// Opaque synthesized room response.
pub struct LyraRoomResponse {
    response: RoomResponse,
}

/// Synthesize a stereo room response. Negative max_order/only_speaker and
/// non-positive max_time_sec use room/backend defaults.
#[no_mangle]
pub unsafe extern "C" fn lyra_room_synthesize(
    room_json: *const c_char,
    sample_rate: u32,
    max_order: i32,
    max_time_sec: f64,
    include_tail: i32,
    only_speaker: i32,
    normalize: i32,
    out_error: *mut *mut c_char,
) -> *mut LyraRoomResponse {
    if !out_error.is_null() {
        *out_error = ptr::null_mut();
    }
    let result = catch_unwind(AssertUnwindSafe(|| {
        let text = read_c_string(room_json)?;
        let value: Value = serde_json::from_str(&text)
            .map_err(|error| format!("invalid room JSON: {error}"))?;
        let room = normalize_room_value(object_arg(&value, &["room"]));
        let options = SynthOptions {
            sample_rate,
            max_order: if max_order < 0 { None } else { Some(max_order) },
            max_time_sec: if max_time_sec.is_finite() && max_time_sec > 0.0 {
                Some(max_time_sec)
            } else {
                None
            },
            include_late_tail: include_tail != 0,
            only_speaker: if only_speaker < 0 {
                None
            } else {
                Some(only_speaker as usize)
            },
            tail_seed_salt: 0,
            normalize: normalize != 0,
            duration_sec: None,
        };
        Ok::<RoomResponse, String>(synthesize_room_response(&room, &options))
    }));
    match result {
        Ok(Ok(response)) => Box::into_raw(Box::new(LyraRoomResponse { response })),
        Ok(Err(error)) => {
            set_out_error(out_error, error);
            ptr::null_mut()
        }
        Err(_) => {
            set_out_error(out_error, "backend panic while synthesizing room response");
            ptr::null_mut()
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn lyra_room_response_destroy(response: *mut LyraRoomResponse) {
    if !response.is_null() {
        drop(Box::from_raw(response));
    }
}

#[no_mangle]
pub unsafe extern "C" fn lyra_room_response_sample_rate(response: *const LyraRoomResponse) -> u32 {
    if response.is_null() {
        0
    } else {
        (&*response).response.sample_rate
    }
}

#[no_mangle]
pub unsafe extern "C" fn lyra_room_response_length(response: *const LyraRoomResponse) -> usize {
    if response.is_null() {
        0
    } else {
        (&*response).response.left.len()
    }
}

#[no_mangle]
pub unsafe extern "C" fn lyra_room_response_left(response: *const LyraRoomResponse) -> *const f32 {
    if response.is_null() {
        ptr::null()
    } else {
        (&*response).response.left.as_ptr()
    }
}

#[no_mangle]
pub unsafe extern "C" fn lyra_room_response_right(response: *const LyraRoomResponse) -> *const f32 {
    if response.is_null() {
        ptr::null()
    } else {
        (&*response).response.right.as_ptr()
    }
}

#[no_mangle]
pub unsafe extern "C" fn lyra_room_response_metadata_json(
    response: *const LyraRoomResponse,
) -> *mut c_char {
    if response.is_null() {
        return err_value("null room response handle");
    }
    let result = catch_unwind(AssertUnwindSafe(|| {
        let response = &(&*response).response;
        json!({
            "sampleRate": response.sample_rate,
            "lengthSamples": response.left.len(),
            "durationSec": response.duration_sec,
            "peakAbs": response.peak_abs,
            "peakTimeMsLeft": response.peak_time_ms_left,
            "peakTimeMsRight": response.peak_time_ms_right,
            "virtualChannels": response.virtual_channels,
            "earlyPathCount": response.early_path_count,
            "reflectionOrder": response.reflection_order,
            "maxTimeSec": response.max_time_sec,
            "metrics": metrics_json(&response.metrics),
            "earCurve": ear_curve_json(&response.ear_curve),
        })
    }));
    match result {
        Ok(value) => ok_value(value),
        Err(_) => err_value("backend panic"),
    }
}

/// Encode the response as stereo float32 WAV; free with `lyra_backend_bytes_free`.
#[no_mangle]
pub unsafe extern "C" fn lyra_room_response_encode_wav(
    response: *const LyraRoomResponse,
    out_length: *mut usize,
) -> *mut u8 {
    if !out_length.is_null() {
        *out_length = 0;
    }
    if response.is_null() {
        return ptr::null_mut();
    }
    let result = catch_unwind(AssertUnwindSafe(|| {
        let response = &(&*response).response;
        encode_stereo_float32_wav(&response.left, &response.right, response.sample_rate)
    }));
    match result {
        Ok(bytes) => {
            let length = bytes.len();
            if !out_length.is_null() {
                *out_length = length;
            }
            let boxed = bytes.into_boxed_slice();
            Box::into_raw(boxed) as *mut u8
        }
        Err(_) => ptr::null_mut(),
    }
}

/// Opaque peak meter handle.
pub struct LyraPeakMeter {
    meter: PeakMeter,
}

#[no_mangle]
pub extern "C" fn lyra_peak_meter_create() -> *mut LyraPeakMeter {
    let result = catch_unwind(AssertUnwindSafe(|| {
        Box::into_raw(Box::new(LyraPeakMeter {
            meter: PeakMeter::start(),
        }))
    }));
    result.unwrap_or(ptr::null_mut())
}

#[no_mangle]
pub unsafe extern "C" fn lyra_peak_meter_destroy(meter: *mut LyraPeakMeter) {
    if !meter.is_null() {
        drop(Box::from_raw(meter));
    }
}

/// Peak meter methods: snapshot, reset, toggle_split, shutdown.
#[no_mangle]
pub unsafe extern "C" fn lyra_peak_meter_call(
    meter: *mut LyraPeakMeter,
    method: *const c_char,
    payload_json: *const c_char,
) -> *mut c_char {
    if meter.is_null() {
        return err_value("null peak meter handle");
    }
    let result = catch_unwind(AssertUnwindSafe(|| {
        let handle = &mut *meter;
        let method = read_c_string(method)?;
        let payload_text = if payload_json.is_null() {
            None
        } else {
            Some(read_c_string(payload_json)?)
        };
        let _payload = parse_payload(payload_text.as_deref())?;
        match method.as_str() {
            "snapshot" => {
                let snapshot = handle.meter.snapshot();
                Ok(json!({
                    "current": snapshot.current,
                    "hold": snapshot.hold,
                    "clipped": snapshot.clipped,
                    "currentDb": snapshot.current.map(linear_to_db),
                    "holdDb": snapshot.hold.map(linear_to_db),
                    "error": snapshot.error,
                    "sourceIsApo": snapshot.source_is_apo,
                    "split": snapshot.split,
                }))
            }
            "reset" => {
                handle.meter.reset_hold();
                Ok(Value::Null)
            }
            "toggle_split" => {
                handle.meter.toggle_split();
                Ok(json!(handle.meter.is_split()))
            }
            "shutdown" => {
                handle.meter.shutdown();
                Ok(Value::Null)
            }
            _ => Err(format!("unknown peak meter method: {method}")),
        }
    }));
    match result {
        Ok(Ok(value)) => ok_value(value),
        Ok(Err(error)) => err_value(error),
        Err(_) => err_value("backend panic"),
    }
}

/// Opaque head tracker handle.
pub struct LyraHeadTracker {
    tracker: HeadTracker,
}

#[no_mangle]
pub extern "C" fn lyra_head_tracker_create() -> *mut LyraHeadTracker {
    let result = catch_unwind(AssertUnwindSafe(|| {
        Box::into_raw(Box::new(LyraHeadTracker {
            tracker: HeadTracker::new(),
        }))
    }));
    result.unwrap_or(ptr::null_mut())
}

#[no_mangle]
pub unsafe extern "C" fn lyra_head_tracker_destroy(tracker: *mut LyraHeadTracker) {
    if !tracker.is_null() {
        drop(Box::from_raw(tracker));
    }
}

/// Copy the latest normalized 468-point face mesh as interleaved x,y pairs.
/// Returns the number of points copied (0 when no face is detected).
#[no_mangle]
pub unsafe extern "C" fn lyra_head_tracker_mesh(
    tracker: *mut LyraHeadTracker,
    out_xy: *mut f32,
    capacity_points: u32,
) -> u32 {
    if tracker.is_null() || out_xy.is_null() || capacity_points == 0 {
        return 0;
    }
    let result = catch_unwind(AssertUnwindSafe(|| {
        let handle = &*tracker;
        let capacity = (capacity_points as usize).min(ARGUS_LANDMARK_COUNT);
        let out = std::slice::from_raw_parts_mut(out_xy, capacity * 2);
        handle.tracker.copy_face_mesh(out) as u32
    }));
    result.unwrap_or(0)
}

fn head_status_json(status: &HeadTrackingStatus, tracker: &HeadTracker) -> Value {
    let (state, error) = match &status.state {
        HeadTrackingState::Disabled => ("disabled", Value::Null),
        HeadTrackingState::Starting => ("starting", Value::Null),
        HeadTrackingState::WaitingForFace => ("waiting_for_face", Value::Null),
        HeadTrackingState::Tracking => ("tracking", Value::Null),
        HeadTrackingState::LowConfidence => ("low_confidence", Value::Null),
        HeadTrackingState::NoCamera => ("no_camera", Value::Null),
        HeadTrackingState::Error(message) => ("error", Value::String(message.clone())),
    };
    let pose_json = |pose: HeadPose| {
        json!({
            "yaw": pose.yaw,
            "pitch": pose.pitch,
            "roll": pose.roll,
            "poseRms": pose.pose_rms,
            "detectionScore": pose.detection_score,
        })
    };
    json!({
        "state": state,
        "error": error,
        "pose": status.pose.map(pose_json),
        "lastPose": tracker.last_pose().map(pose_json),
        "cameraCount": status.camera_count,
        "framesProcessed": status.frames_processed,
        "needsCalibration": tracker.needs_calibration(),
        "running": tracker.is_running(),
    })
}

/// Head tracker methods: sync, poll, stop, is_running, clear_calibration.
#[no_mangle]
pub unsafe extern "C" fn lyra_head_tracker_call(
    tracker: *mut LyraHeadTracker,
    method: *const c_char,
    payload_json: *const c_char,
) -> *mut c_char {
    if tracker.is_null() {
        return err_value("null head tracker handle");
    }
    let result = catch_unwind(AssertUnwindSafe(|| {
        let handle = &mut *tracker;
        let method = read_c_string(method)?;
        let payload_text = if payload_json.is_null() {
            None
        } else {
            Some(read_c_string(payload_json)?)
        };
        let payload = parse_payload(payload_text.as_deref())?;
        match method.as_str() {
            "sync" => {
                let config: HeadTrackingConfig = serde_json::from_value(
                    object_arg(&payload, &["config"]).clone(),
                )
                .map_err(|error| format!("invalid head tracking config: {error}"))?;
                let config = config.normalized();
                handle.tracker.sync(&config);
                Ok(serde_json::to_value(config).unwrap_or(Value::Null))
            }
            "poll" => {
                let status = handle.tracker.poll_status();
                Ok(head_status_json(&status, &handle.tracker))
            }
            "status" => {
                let status = handle.tracker.status_snapshot();
                Ok(head_status_json(&status, &handle.tracker))
            }
            "stop" => {
                handle.tracker.stop();
                Ok(Value::Null)
            }
            "is_running" => Ok(json!(handle.tracker.is_running())),
            "needs_calibration" => Ok(json!(handle.tracker.needs_calibration())),
            "clear_calibration" => {
                handle.tracker.clear_calibration();
                Ok(Value::Null)
            }
            _ => Err(format!("unknown head tracker method: {method}")),
        }
    }));
    match result {
        Ok(Ok(value)) => ok_value(value),
        Ok(Err(error)) => err_value(error),
        Err(_) => err_value("backend panic"),
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    fn call_backend(method: &str, payload: Value) -> Value {
        let method = CString::new(method).unwrap();
        let payload = CString::new(payload.to_string()).unwrap();
        let raw = unsafe { lyra_backend_call(method.as_ptr(), payload.as_ptr()) };
        assert!(!raw.is_null());
        let text = unsafe { CStr::from_ptr(raw).to_str().unwrap().to_string() };
        unsafe { lyra_backend_string_free(raw) };
        serde_json::from_str(&text).unwrap()
    }

    #[test]
    fn stateless_ffi_round_trips_eq_and_room() {
        let default_eq = call_backend("eq.default", Value::Null);
        assert_eq!(default_eq["ok"], true);
        let normalized = call_backend("eq.normalize", json!({ "preamp": 999.0 }));
        assert_eq!(normalized["result"]["preamp"], 30.0);
        let config = call_backend(
            "eq.generate_config",
            json!({ "preamp": -2.0, "bands": [] }),
        );
        assert_eq!(config["ok"], true);
        assert!(config["result"].as_str().unwrap().contains("Preamp: -2"));
        let imported = call_backend(
            "eq.import_text",
            json!("Filter 1: ON PK Fc 1000 Hz Gain 3 dB Q 1.0\n"),
        );
        assert_eq!(imported["ok"], true);
        assert_eq!(imported["result"]["state"]["bands"][0]["gain"], 3.0);

        let room = call_backend("room.default", Value::Null);
        let metrics = call_backend("room.metrics", room["result"].clone());
        assert_eq!(metrics["ok"], true);
        assert!(metrics["result"]["volumeM3"].as_f64().unwrap() > 0.0);
        let materials = call_backend("room.materials", Value::Null);
        assert!(materials["result"].as_array().unwrap().len() >= 9);
        let devices = call_backend("devices.list", Value::Null);
        assert_eq!(devices["ok"], true);
        assert!(devices["result"].is_array());
        let elevated = call_backend("devices.is_elevated", Value::Null);
        assert!(elevated["result"].is_boolean());
    }

    #[test]
    fn ffi_studio_handle_manages_state_and_saved_rooms() {
        let dir = std::env::temp_dir().join(format!(
            "lyra-backend-ffi-{}-{}",
            std::process::id(),
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .map(|d| d.as_nanos())
                .unwrap_or(0)
        ));
        std::fs::create_dir_all(&dir).unwrap();
        let config_path = dir.join("config.txt");
        let data_dir = dir.join("data");
        let config_c = CString::new(config_path.to_string_lossy().to_string()).unwrap();
        let data_c = CString::new(data_dir.to_string_lossy().to_string()).unwrap();
        let mut error: *mut c_char = ptr::null_mut();
        let studio = unsafe {
            lyra_studio_create(
                config_c.as_ptr(),
                data_c.as_ptr(),
                1,
                &mut error as *mut *mut c_char,
            )
        };
        assert!(!studio.is_null());
        if !error.is_null() {
            unsafe { lyra_backend_string_free(error) };
        }
        let call = |method: &str, payload: Value| -> Value {
            let method = CString::new(method).unwrap();
            let payload = CString::new(payload.to_string()).unwrap();
            let raw = unsafe { lyra_studio_call(studio, method.as_ptr(), payload.as_ptr()) };
            assert!(!raw.is_null());
            let text = unsafe { CStr::from_ptr(raw).to_str().unwrap().to_string() };
            unsafe { lyra_backend_string_free(raw) };
            serde_json::from_str(&text).unwrap()
        };
        let snapshot = call("studio.snapshot", Value::Null);
        assert_eq!(snapshot["ok"], true);
        assert_eq!(snapshot["result"]["eq"]["version"], 1);
        let set_room = call(
            "room.set",
            json!({ "width": 12.0, "depth": 8.0, "height": 3.0 }),
        );
        assert_eq!(set_room["result"]["width"], 12.0);
        let saved = call("saved_rooms.save", json!("Test room"));
        assert_eq!(saved["result"], "Test room");
        let listed = call("saved_rooms.list", Value::Null);
        assert_eq!(listed["result"].as_array().unwrap().len(), 1);
        unsafe { lyra_studio_destroy(studio) };
        let _ = std::fs::remove_dir_all(dir);
    }

    #[test]
    fn ffi_room_synthesis_and_peak_meter_handles() {
        let room = call_backend("room.default", Value::Null)["result"].clone();
        let room_c = CString::new(room.to_string()).unwrap();
        let mut error: *mut c_char = ptr::null_mut();
        let response = unsafe {
            lyra_room_synthesize(
                room_c.as_ptr(),
                48_000,
                1,
                0.05,
                0,
                0,
                1,
                &mut error as *mut *mut c_char,
            )
        };
        assert!(!response.is_null());
        let length = unsafe { lyra_room_response_length(response) };
        assert!(length > 0);
        assert_eq!(unsafe { lyra_room_response_sample_rate(response) }, 48_000);
        let meta = unsafe { lyra_room_response_metadata_json(response) };
        let meta_text = unsafe { CStr::from_ptr(meta).to_str().unwrap().to_string() };
        unsafe { lyra_backend_string_free(meta) };
        let meta_value: Value = serde_json::from_str(&meta_text).unwrap();
        assert_eq!(meta_value["ok"], true);
        let mut wav_len = 0usize;
        let wav = unsafe { lyra_room_response_encode_wav(response, &mut wav_len as *mut usize) };
        assert!(!wav.is_null());
        assert!(wav_len > 44);
        unsafe { lyra_backend_bytes_free(wav, wav_len) };
        unsafe { lyra_room_response_destroy(response) };

        let meter = lyra_peak_meter_create();
        assert!(!meter.is_null());
        let method = CString::new("snapshot").unwrap();
        let raw = unsafe { lyra_peak_meter_call(meter, method.as_ptr(), ptr::null()) };
        let text = unsafe { CStr::from_ptr(raw).to_str().unwrap().to_string() };
        unsafe { lyra_backend_string_free(raw) };
        let value: Value = serde_json::from_str(&text).unwrap();
        assert_eq!(value["ok"], true);
        assert_eq!(value["result"]["split"], false);
        unsafe { lyra_peak_meter_destroy(meter) };
    }
}
