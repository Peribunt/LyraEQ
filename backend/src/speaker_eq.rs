//! Measured speaker catalog and room-aware headphone target matching.
//!
//! Speaker frequency responses come from the accurate (quality=high)
//! measurements published by Spinorama (ASR, Erin's Audio Corner and vendor
//! anechoic measurements). Selected curves are cached under the active data
//! directory. A speaker target combines the measured on-axis response with the
//! current Room Simulator pair's binaural response at the listener so the
//! correction follows the constructed room.

use crate::dsp::{response_at, Band};
use crate::headphone_eq::{
    fnv1a64, http_download_file, http_get_bytes_with_auth, http_get_text,
    http_get_text_with_auth, percent_encode_segment, HeadphoneCorrection, HeadphoneCurve,
    HeadphoneEntry, WooferConfig,
};
use crate::room_audio;
use crate::room_data::RoomState;
use serde::{Deserialize, Serialize};
use serde_json::Value;
use std::env;
use std::fs;
use std::os::windows::process::CommandExt;
use std::path::{Path, PathBuf};
use std::process::Command;
use std::time::{SystemTime, UNIX_EPOCH};

const CATALOG_URL: &str = "https://www.spinorama.org/json/metadata.json";
const API_BASE_URL: &str = "https://api.spinorama.org/v1";
const DEMO_API_BASE_URL: &str = "https://api.spinorama.org/demo/v1";
const MIRROR_MEASUREMENTS_BASE_URL: &str =
    "https://raw.githubusercontent.com/alankila/spinorama-html/main/measurements";
const OVSKA_MEASUREMENTS_BASE_URL: &str =
    "https://raw.githubusercontent.com/ovska/spin/claude/spin-loudspeaker-viewer-10ffhm/public/data";
const API_KEY_FILE: &str = "spinorama-api-key.txt";
const API_KEY_ENV: &str = "SPINORAMA_API_KEY";
const GRAPH_MEASUREMENT: &str = "On Axis";
const GRAPH_NAMES: [&str; 3] = ["On Axis", "Listening Window", "Estimated In-Room Response"];
const CREATE_NO_WINDOW: u32 = 0x0800_0000;
const FIT_SAMPLE_RATE: f64 = 48000.0;
const BAND_Q: f64 = 4.3;
const MAX_CORRECTION_DB: f64 = 18.0;
const BAND_CENTERS: [f64; 31] = [
    20.0, 25.0, 31.5, 40.0, 50.0, 63.0, 80.0, 100.0, 125.0, 160.0, 200.0, 250.0, 315.0,
    400.0, 500.0, 630.0, 800.0, 1000.0, 1250.0, 1600.0, 2000.0, 2500.0, 3150.0, 4000.0,
    5000.0, 6300.0, 8000.0, 10000.0, 12500.0, 16000.0, 20000.0,
];

#[derive(Clone, Debug, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "camelCase")]
pub struct SpeakerEntry {
    pub id: String,
    pub name: String,
    pub brand: String,
    pub model: String,
    pub measurement: String,
    pub origin: String,
    pub shape: String,
    pub speaker_type: String,
    pub display_name: String,
}

#[derive(Clone, Debug, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct SpeakerCurve {
    pub entry: SpeakerEntry,
    pub frequencies: Vec<f64>,
    pub on_axis_db: Vec<f64>,
}

fn default_speaker_crossover_hz() -> f64 {
    80.0
}

#[derive(Clone, Copy, Debug, Serialize, Deserialize, PartialEq)]
#[serde(rename_all = "camelCase")]
pub struct SpeakerMatchOptions {
    #[serde(default)]
    pub add_woofer: bool,
    #[serde(default = "default_speaker_crossover_hz")]
    pub crossover_hz: f64,
    #[serde(default)]
    pub woofer_gain_db: f64,
}

impl Default for SpeakerMatchOptions {
    fn default() -> Self {
        SpeakerMatchOptions {
            add_woofer: false,
            crossover_hz: default_speaker_crossover_hz(),
            woofer_gain_db: 0.0,
        }
    }
}

impl SpeakerMatchOptions {
    pub fn normalized(self) -> Self {
        SpeakerMatchOptions {
            add_woofer: self.add_woofer,
            crossover_hz: if self.crossover_hz.is_finite() {
                self.crossover_hz.clamp(40.0, 300.0)
            } else {
                default_speaker_crossover_hz()
            },
            woofer_gain_db: if self.woofer_gain_db.is_finite() {
                self.woofer_gain_db.clamp(-18.0, 12.0)
            } else {
                0.0
            },
        }
    }
}

#[derive(Clone, Debug, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct SpeakerMatchCurve {
    pub headphone: HeadphoneEntry,
    pub speaker: SpeakerEntry,
    pub frequencies: Vec<f64>,
    pub headphone_db: Vec<f64>,
    pub target_db: Vec<f64>,
    pub correction_db: Vec<f64>,
    pub correction: HeadphoneCorrection,
    pub room_signature: String,
    pub options: SpeakerMatchOptions,
}

fn cache_dir(data_dir: &Path) -> PathBuf {
    data_dir.join("speaker-curves")
}

fn catalog_path(data_dir: &Path) -> PathBuf {
    cache_dir(data_dir).join("catalog.json")
}

fn curve_path(data_dir: &Path, id: &str) -> PathBuf {
    cache_dir(data_dir)
        .join("curves")
        .join(format!("{:016x}.json", fnv1a64(id)))
}

fn sanitize_filename(name: &str) -> String {
    name.chars()
        .map(|character| {
            if matches!(character, '|' | ':' | '<' | '>' | '"' | '\\' | '/' | '?' | '*') {
                '_'
            } else {
                character
            }
        })
        .collect()
}

fn is_high_quality(measurement: &Value) -> bool {
    measurement
        .get("quality")
        .and_then(Value::as_str)
        .map(|quality| quality.eq_ignore_ascii_case("high"))
        .unwrap_or(false)
}

fn speaker_curve_api_url(base: &str, entry: &SpeakerEntry) -> String {
    format!(
        "{}/speaker/{}/version/{}/measurements/{}?measurement_format=json",
        base,
        percent_encode_segment(&entry.name),
        percent_encode_segment(&entry.measurement),
        percent_encode_segment(GRAPH_MEASUREMENT)
    )
}

/// URL of the measured on-axis graph for a Spinorama speaker entry.
pub fn speaker_curve_url(entry: &SpeakerEntry) -> String {
    speaker_curve_api_url(API_BASE_URL, entry)
}

/// Demo API URL used when no personal Spinorama API key is configured.
pub fn speaker_curve_demo_url(entry: &SpeakerEntry) -> String {
    speaker_curve_api_url(DEMO_API_BASE_URL, entry)
}

/// Public Spinorama build mirror containing the raw measurement ZIP archive.
pub fn speaker_curve_mirror_url(entry: &SpeakerEntry) -> String {
    format!(
        "{}/{}/{}.zip",
        MIRROR_MEASUREMENTS_BASE_URL,
        percent_encode_segment(&entry.name),
        percent_encode_segment(&entry.measurement)
    )
}

fn ovska_slug(name: &str) -> String {
    let mut slug = String::with_capacity(name.len());
    let mut pending_dash = false;
    for character in name.chars() {
        if character.is_ascii_alphanumeric() {
            if pending_dash && !slug.is_empty() {
                slug.push('-');
            }
            pending_dash = false;
            slug.push(character.to_ascii_lowercase());
        } else {
            pending_dash = true;
        }
    }
    slug
}

/// Public Spinorama build mirror containing compact `.spb` speaker curves.
pub fn speaker_curve_ovska_url(entry: &SpeakerEntry) -> String {
    format!(
        "{}/{}.spb",
        OVSKA_MEASUREMENTS_BASE_URL,
        percent_encode_segment(&ovska_slug(&entry.name))
    )
}

/// Parse the Spinorama metadata export and retain speakers with an accurate
/// (`quality = high`) measurement. Each speaker gets its default high-quality
/// measurement when available, otherwise the first high-quality measurement.
pub fn parse_catalog(text: &str) -> Result<Vec<SpeakerEntry>, String> {
    let root: Value =
        serde_json::from_str(text).map_err(|error| format!("parse Spinorama metadata: {}", error))?;
    let object = root
        .as_object()
        .ok_or_else(|| "Spinorama metadata was not a JSON object.".to_string())?;
    let mut entries = Vec::new();
    for (name, value) in object {
        let Some(speaker) = value.as_object() else {
            continue;
        };
        let brand = speaker
            .get("brand")
            .and_then(Value::as_str)
            .unwrap_or("")
            .trim();
        let model = speaker
            .get("model")
            .and_then(Value::as_str)
            .unwrap_or("")
            .trim();
        if brand.is_empty() || model.is_empty() {
            continue;
        }
        let Some(measurements) = speaker.get("measurements").and_then(Value::as_object) else {
            continue;
        };
        let mut selected: Option<String> = None;
        if let Some(default_key) = speaker.get("default_measurement").and_then(Value::as_str) {
            if measurements
                .get(default_key)
                .map(is_high_quality)
                .unwrap_or(false)
            {
                selected = Some(default_key.to_string());
            }
        }
        if selected.is_none() {
            let mut keys: Vec<&String> = measurements.keys().collect();
            keys.sort();
            for key in keys {
                if measurements.get(key).map(is_high_quality).unwrap_or(false) {
                    selected = Some(key.clone());
                    break;
                }
            }
        }
        let Some(measurement_key) = selected else {
            continue;
        };
        let Some(measurement) = measurements.get(&measurement_key) else {
            continue;
        };
        let origin = measurement
            .get("origin")
            .and_then(Value::as_str)
            .unwrap_or("")
            .trim();
        if origin.is_empty() {
            continue;
        }
        let shape = speaker
            .get("shape")
            .and_then(Value::as_str)
            .unwrap_or("")
            .trim();
        let speaker_type = speaker
            .get("type")
            .and_then(Value::as_str)
            .unwrap_or("")
            .trim();
        let id = format!("{}|{}", sanitize_filename(name), measurement_key);
        let origin_label = origin.strip_prefix("Vendors-").unwrap_or(origin);
        let display_name = format!("{} — {} ({})", name, origin_label, measurement_key);
        entries.push(SpeakerEntry {
            id,
            name: name.clone(),
            brand: brand.to_string(),
            model: model.to_string(),
            measurement: measurement_key,
            origin: origin.to_string(),
            shape: shape.to_string(),
            speaker_type: speaker_type.to_string(),
            display_name,
        });
    }
    entries.sort_by(|left, right| {
        left.brand
            .to_lowercase()
            .cmp(&right.brand.to_lowercase())
            .then_with(|| left.model.to_lowercase().cmp(&right.model.to_lowercase()))
            .then_with(|| left.name.to_lowercase().cmp(&right.name.to_lowercase()))
            .then_with(|| left.measurement.cmp(&right.measurement))
    });
    entries.dedup_by(|left, right| left.id == right.id);
    Ok(entries)
}

pub fn cached_catalog(data_dir: &Path) -> Vec<SpeakerEntry> {
    fs::read_to_string(catalog_path(data_dir))
        .ok()
        .and_then(|text| serde_json::from_str::<Vec<SpeakerEntry>>(&text).ok())
        .unwrap_or_default()
}

pub fn load_catalog(data_dir: &Path, refresh: bool) -> Result<Vec<SpeakerEntry>, String> {
    if !refresh {
        let cached = cached_catalog(data_dir);
        if !cached.is_empty() {
            return Ok(cached);
        }
    }
    let text = http_get_text(CATALOG_URL)?;
    let entries = parse_catalog(&text)?;
    if entries.is_empty() {
        return Err("Spinorama speaker index contained no high-quality measurements.".to_string());
    }
    let dir = cache_dir(data_dir);
    fs::create_dir_all(&dir).map_err(|error| format!("create speaker cache: {}", error))?;
    let text =
        serde_json::to_string(&entries).map_err(|error| format!("serialize speaker catalog: {}", error))?;
    fs::write(catalog_path(data_dir), text).map_err(|error| format!("write speaker catalog: {}", error))?;
    Ok(entries)
}

fn base64_decode(text: &str) -> Result<Vec<u8>, String> {
    let mut table = [255u8; 256];
    for (index, byte) in b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"
        .iter()
        .enumerate()
    {
        table[*byte as usize] = index as u8;
    }
    let mut output = Vec::with_capacity(text.len() * 3 / 4);
    let mut accumulator = 0u32;
    let mut bits = 0u32;
    for byte in text.bytes() {
        if byte.is_ascii_whitespace() || byte == b'=' {
            continue;
        }
        let value = table
            .get(byte as usize)
            .copied()
            .unwrap_or(255);
        if value == 255 {
            return Err("invalid base64 data in graph JSON".to_string());
        }
        accumulator = (accumulator << 6) | value as u32;
        bits += 6;
        if bits >= 8 {
            bits -= 8;
            output.push((accumulator >> bits) as u8);
            accumulator &= (1u32 << bits).wrapping_sub(1);
        }
    }
    Ok(output)
}

fn decode_plotly_array(value: Option<&Value>) -> Result<Vec<f64>, String> {
    let value = value.ok_or_else(|| "graph trace has no array value".to_string())?;
    if let Some(array) = value.as_array() {
        return Ok(array
            .iter()
            .map(|item| item.as_f64().unwrap_or(f64::NAN))
            .collect());
    }
    let object = value
        .as_object()
        .ok_or_else(|| "graph trace array was not an array or Plotly object".to_string())?;
    if let Some(bdata) = object.get("bdata").and_then(Value::as_str) {
        let bytes = base64_decode(bdata)?;
        let dtype = object.get("dtype").and_then(Value::as_str).unwrap_or("f8");
        if dtype == "f4" {
            return Ok(bytes
                .chunks_exact(4)
                .map(|chunk| f32::from_le_bytes([chunk[0], chunk[1], chunk[2], chunk[3]]) as f64)
                .collect());
        }
        return Ok(bytes
            .chunks_exact(8)
            .map(|chunk| {
                f64::from_le_bytes([
                    chunk[0], chunk[1], chunk[2], chunk[3], chunk[4], chunk[5], chunk[6], chunk[7],
                ])
            })
            .collect());
    }
    if let Some(array) = object.get("data").and_then(Value::as_array) {
        return Ok(array
            .iter()
            .map(|item| item.as_f64().unwrap_or(f64::NAN))
            .collect());
    }
    Err("graph trace array had no bdata or data field".to_string())
}

fn normalize_graph_value(text: &str) -> Result<Value, String> {
    let mut value: Value =
        serde_json::from_str(text).map_err(|error| format!("parse speaker graph JSON: {}", error))?;
    for _ in 0..4 {
        if let Some(error) = value.get("error").and_then(Value::as_str) {
            return Err(format!("Spinorama API error: {}", error));
        }
        if value.get("data").and_then(Value::as_array).is_some() {
            return Ok(value);
        }
        value = if let Some(inner) = value.as_str() {
            serde_json::from_str(inner).map_err(|error| format!("parse speaker graph JSON: {}", error))?
        } else if let Some(first) = value.as_array().and_then(|array| array.first()) {
            first.clone()
        } else {
            return Err("speaker graph JSON has no data traces".to_string());
        };
    }
    Err("speaker graph JSON nesting is too deep".to_string())
}

/// Decode the Spinorama Plotly graph JSON into an on-axis FR curve.
pub fn parse_graph_curve(text: &str) -> Result<(Vec<f64>, Vec<f64>), String> {
    let root = normalize_graph_value(text)?;
    let traces = root
        .get("data")
        .and_then(Value::as_array)
        .ok_or_else(|| "speaker graph JSON has no data traces".to_string())?;
    let mut selected: Option<&Value> = None;
    for wanted in GRAPH_NAMES {
        if let Some(trace) = traces
            .iter()
            .find(|trace| trace.get("name").and_then(Value::as_str) == Some(wanted))
        {
            selected = Some(trace);
            break;
        }
    }
    let trace = selected.ok_or_else(|| "speaker graph has no on-axis curve trace".to_string())?;
    let xs = decode_plotly_array(trace.get("x"))?;
    let ys = decode_plotly_array(trace.get("y"))?;
    let count = xs.len().min(ys.len());
    let mut pairs: Vec<(f64, f64)> = Vec::with_capacity(count);
    for index in 0..count {
        let frequency = xs[index];
        let level = ys[index];
        if frequency.is_finite()
            && level.is_finite()
            && frequency >= 20.0
            && frequency <= 20000.0
        {
            pairs.push((frequency, level));
        }
    }
    finish_curve_pairs(pairs)
}

fn finish_curve_pairs(mut pairs: Vec<(f64, f64)>) -> Result<(Vec<f64>, Vec<f64>), String> {
    pairs.sort_by(|left, right| left.0.total_cmp(&right.0));
    let mut frequencies: Vec<f64> = Vec::new();
    let mut levels: Vec<f64> = Vec::new();
    for (frequency, level) in pairs {
        if let Some(last) = frequencies.last() {
            if (frequency - *last).abs() < 1e-6 {
                continue;
            }
        }
        frequencies.push(frequency);
        levels.push(level);
    }
    if frequencies.len() < 2 {
        return Err("speaker graph contained fewer than two usable FR points.".to_string());
    }
    Ok((frequencies, levels))
}

fn parse_measurement_number(text: &str) -> Option<f64> {
    let normalized = text.trim().trim_matches('"').replace(',', "");
    normalized.parse::<f64>().ok()
}

fn parse_on_axis_columns(text: &str) -> Result<(Vec<f64>, Vec<f64>), String> {
    let mut pairs: Vec<(f64, f64)> = Vec::new();
    for line in text.lines() {
        let mut fields = line.split('\t');
        let Some(frequency_text) = fields.next() else {
            continue;
        };
        let Some(level_text) = fields.next() else {
            continue;
        };
        let Some(frequency) = parse_measurement_number(frequency_text) else {
            continue;
        };
        let Some(level) = parse_measurement_number(level_text) else {
            continue;
        };
        if frequency.is_finite()
            && level.is_finite()
            && (20.0..=20000.0).contains(&frequency)
        {
            pairs.push((frequency, level));
        }
    }
    finish_curve_pairs(pairs)
}

fn parse_whitespace_on_axis(text: &str) -> Result<(Vec<f64>, Vec<f64>), String> {
    let mut pairs: Vec<(f64, f64)> = Vec::new();
    for line in text.lines() {
        let mut fields = line.split_whitespace();
        let Some(frequency_text) = fields.next() else {
            continue;
        };
        let Some(level_text) = fields.next() else {
            continue;
        };
        let Some(frequency) = parse_measurement_number(frequency_text) else {
            continue;
        };
        let Some(level) = parse_measurement_number(level_text) else {
            continue;
        };
        if frequency.is_finite()
            && level.is_finite()
            && (20.0..=20000.0).contains(&frequency)
        {
            pairs.push((frequency, level));
        }
    }
    finish_curve_pairs(pairs)
}

fn resolve_spb_array(
    value: &Value,
    lengths: &[usize],
    offsets: &[usize],
    payload: &[u8],
) -> Result<Vec<f64>, String> {
    if let Some(index) = value.get("$f32").and_then(Value::as_u64) {
        let index = index as usize;
        let length = *lengths
            .get(index)
            .ok_or_else(|| "Spinorama .spb array index was out of range.".to_string())?;
        let offset = *offsets
            .get(index)
            .ok_or_else(|| "Spinorama .spb array offset was out of range.".to_string())?;
        let start = offset
            .checked_mul(4)
            .ok_or_else(|| "Spinorama .spb array offset overflowed.".to_string())?;
        let end = start
            .checked_add(
                length
                    .checked_mul(4)
                    .ok_or_else(|| "Spinorama .spb array length overflowed.".to_string())?,
            )
            .ok_or_else(|| "Spinorama .spb array end overflowed.".to_string())?;
        let slice = payload
            .get(start..end)
            .ok_or_else(|| "Spinorama .spb payload was truncated.".to_string())?;
        return Ok(slice
            .chunks_exact(4)
            .map(|chunk| f32::from_le_bytes([chunk[0], chunk[1], chunk[2], chunk[3]]) as f64)
            .collect());
    }
    if let Some(array) = value.as_array() {
        return Ok(array
            .iter()
            .map(|item| item.as_f64().unwrap_or(f64::NAN))
            .collect());
    }
    Err("Spinorama .spb curve was not an array.".to_string())
}

fn parse_spb_curve(bytes: &[u8]) -> Result<(Vec<f64>, Vec<f64>), String> {
    if bytes.len() < 4 {
        return Err("Spinorama .spb file was truncated.".to_string());
    }
    let header_length = u32::from_le_bytes([bytes[0], bytes[1], bytes[2], bytes[3]]) as usize;
    if header_length == 0 || 4usize.saturating_add(header_length) > bytes.len() {
        return Err("Spinorama .spb header length was invalid.".to_string());
    }
    let root: Value = serde_json::from_slice(&bytes[4..4 + header_length])
        .map_err(|error| format!("parse Spinorama .spb header: {}", error))?;
    let header = root
        .get("header")
        .ok_or_else(|| "Spinorama .spb file has no header.".to_string())?;
    let lengths: Vec<usize> = root
        .get("lengths")
        .and_then(Value::as_array)
        .ok_or_else(|| "Spinorama .spb file has no lengths.".to_string())?
        .iter()
        .map(|value| value.as_u64().map(|length| length as usize))
        .collect::<Option<Vec<_>>>()
        .ok_or_else(|| "Spinorama .spb lengths were invalid.".to_string())?;
    let mut offsets = Vec::with_capacity(lengths.len());
    let mut total = 0usize;
    for length in &lengths {
        offsets.push(total);
        total = total
            .checked_add(*length)
            .ok_or_else(|| "Spinorama .spb payload length overflowed.".to_string())?;
    }
    let payload_offset = (4usize + header_length + 3) & !3;
    if payload_offset > bytes.len() {
        return Err("Spinorama .spb payload offset was invalid.".to_string());
    }
    let payload = &bytes[payload_offset..];
    if payload.len() < total.saturating_mul(4) {
        return Err("Spinorama .spb payload was truncated.".to_string());
    }
    let frequencies = resolve_spb_array(
        header
            .get("freqHz")
            .ok_or_else(|| "Spinorama .spb file has no frequency grid.".to_string())?,
        &lengths,
        &offsets,
        payload,
    )?;
    let on_axis_value = header
        .get("cea2034")
        .and_then(|value| value.get("onAxis"))
        .or_else(|| {
            header
                .get("horizontal")
                .and_then(|value| value.get("On Axis"))
        })
        .ok_or_else(|| "Spinorama .spb file has no on-axis curve.".to_string())?;
    let levels = resolve_spb_array(on_axis_value, &lengths, &offsets, payload)?;
    let count = frequencies.len().min(levels.len());
    let mut pairs: Vec<(f64, f64)> = Vec::with_capacity(count);
    for index in 0..count {
        let frequency = frequencies[index];
        let level = levels[index];
        if frequency.is_finite()
            && level.is_finite()
            && (20.0..=20000.0).contains(&frequency)
        {
            pairs.push((frequency, level));
        }
    }
    finish_curve_pairs(pairs)
}

fn load_curve_from_ovska(entry: &SpeakerEntry) -> Result<(Vec<f64>, Vec<f64>), String> {
    let bytes = http_get_bytes_with_auth(&speaker_curve_ovska_url(entry), None)?;
    parse_spb_curve(&bytes)
}

fn load_curve_from_zip_mirror(entry: &SpeakerEntry) -> Result<(Vec<f64>, Vec<f64>), String> {
    let url = speaker_curve_mirror_url(entry);
    let stamp = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|duration| duration.as_nanos())
        .unwrap_or(0);
    let zip_path = env::temp_dir().join(format!(
        "lyra-spinorama-{}-{}.zip",
        std::process::id(),
        stamp
    ));
    http_download_file(&url, &zip_path, None)?;
    let result = (|| {
        for archive_name in ["CEA2034.txt", "SPL Horizontal.txt"] {
            let Ok(output) = Command::new("tar.exe")
                .arg("-xf")
                .arg(&zip_path)
                .arg("-O")
                .arg(archive_name)
                .creation_flags(CREATE_NO_WINDOW)
                .output()
            else {
                continue;
            };
            if !output.status.success() || output.stdout.is_empty() {
                continue;
            }
            let text = String::from_utf8_lossy(&output.stdout);
            if let Ok(curve) = parse_on_axis_columns(&text) {
                return Ok(curve);
            }
        }
        if let Ok(listing) = Command::new("tar.exe")
            .arg("-tf")
            .arg(&zip_path)
            .creation_flags(CREATE_NO_WINDOW)
            .output()
        {
            let listing = String::from_utf8_lossy(&listing.stdout);
            if let Some(entry) = listing.lines().find(|line| {
                let lower = line.to_ascii_lowercase();
                lower.ends_with("_h 0.txt")
                    || lower.ends_with(" h 0.txt")
                    || lower.ends_with("on axis.txt")
            }) {
                if let Ok(output) = Command::new("tar.exe")
                    .arg("-xf")
                    .arg(&zip_path)
                    .arg("-O")
                    .arg(entry.trim())
                    .creation_flags(CREATE_NO_WINDOW)
                    .output()
                {
                    if output.status.success() && !output.stdout.is_empty() {
                        let text = String::from_utf8_lossy(&output.stdout);
                        if let Ok(curve) = parse_whitespace_on_axis(&text) {
                            return Ok(curve);
                        }
                    }
                }
            }
        }
        Err("Spinorama measurement archive contained no on-axis curve.".to_string())
    })();
    let _ = fs::remove_file(&zip_path);
    result
}

fn load_curve_from_mirror(entry: &SpeakerEntry) -> Result<(Vec<f64>, Vec<f64>), String> {
    if let Ok(curve) = load_curve_from_ovska(entry) {
        return Ok(curve);
    }
    load_curve_from_zip_mirror(entry)
}

pub fn cached_curve(data_dir: &Path, id: &str) -> Option<SpeakerCurve> {
    fs::read_to_string(curve_path(data_dir, id))
        .ok()
        .and_then(|text| serde_json::from_str::<SpeakerCurve>(&text).ok())
}

fn spinorama_api_key(data_dir: &Path) -> Option<String> {
    env::var(API_KEY_ENV)
        .ok()
        .map(|value| value.trim().to_string())
        .filter(|value| !value.is_empty())
        .or_else(|| {
            fs::read_to_string(data_dir.join(API_KEY_FILE))
                .ok()
                .map(|value| value.trim().to_string())
                .filter(|value| !value.is_empty())
        })
}

fn spinorama_key_required_message() -> String {
    format!(
        "Spinorama now requires a personal API key for full-catalog speaker curves. Request one at https://api.spinorama.org/docs and set {} or save it to {} in the Lyra data folder. The 10-speaker Spinorama demo set remains available without a key.",
        API_KEY_ENV, API_KEY_FILE
    )
}

fn spinorama_download_error(error: String, has_key: bool) -> String {
    if error.contains("401") || error.contains("403") {
        if has_key {
            return format!(
                "Spinorama API rejected the configured API key ({}). Check {} or {} and request a key at https://api.spinorama.org/docs.",
                error, API_KEY_ENV, API_KEY_FILE
            );
        }
        return spinorama_key_required_message();
    }
    if !has_key && error.contains("404") {
        return spinorama_key_required_message();
    }
    error
}

fn fetch_api_curve(
    entry: &SpeakerEntry,
    token: Option<&str>,
) -> Result<(Vec<f64>, Vec<f64>), String> {
    let url = if token.is_some() {
        speaker_curve_url(entry)
    } else {
        speaker_curve_demo_url(entry)
    };
    let text = http_get_text_with_auth(&url, token)
        .map_err(|error| spinorama_download_error(error, token.is_some()))?;
    if token.is_none() {
        if let Ok(value) = serde_json::from_str::<Value>(&text) {
            if let Some(error) = value.get("error").and_then(Value::as_str) {
                return Err(format!("Spinorama API error: {}", error));
            }
        }
    }
    parse_graph_curve(&text)
}

pub fn load_curve(
    data_dir: &Path,
    entry: &SpeakerEntry,
    refresh: bool,
) -> Result<SpeakerCurve, String> {
    if !refresh {
        if let Some(curve) = cached_curve(data_dir, &entry.id) {
            return Ok(curve);
        }
    }
    let api_key = spinorama_api_key(data_dir);
    let (frequencies, on_axis_db) = match fetch_api_curve(entry, api_key.as_deref()) {
        Ok(curve) => curve,
        Err(api_error) => match load_curve_from_mirror(entry) {
            Ok(curve) => curve,
            Err(mirror_error) => {
                if api_key.is_some() {
                    return Err(api_error);
                }
                return Err(format!(
                    "{} Fallback measurement mirror also failed: {}",
                    spinorama_key_required_message(),
                    mirror_error
                ));
            }
        },
    };
    let curve = SpeakerCurve {
        entry: entry.clone(),
        frequencies,
        on_axis_db,
    };
    let path = curve_path(data_dir, &entry.id);
    if let Some(parent) = path.parent() {
        fs::create_dir_all(parent).map_err(|error| format!("create speaker cache: {}", error))?;
    }
    let text =
        serde_json::to_string(&curve).map_err(|error| format!("serialize speaker curve: {}", error))?;
    fs::write(&path, text).map_err(|error| format!("write speaker curve cache: {}", error))?;
    Ok(curve)
}

fn interpolate_log(frequencies: &[f64], values: &[f64], frequency: f64) -> f64 {
    let count = frequencies.len().min(values.len());
    if count == 0 {
        return 0.0;
    }
    if count == 1 {
        return if values[0].is_finite() { values[0] } else { 0.0 };
    }
    let target = frequency.max(1.0);
    if target <= frequencies[0] {
        return if values[0].is_finite() { values[0] } else { 0.0 };
    }
    if target >= frequencies[count - 1] {
        return if values[count - 1].is_finite() { values[count - 1] } else { 0.0 };
    }
    let mut low = 0usize;
    let mut high = count - 1;
    while high - low > 1 {
        let middle = (low + high) / 2;
        if frequencies[middle] <= target {
            low = middle;
        } else {
            high = middle;
        }
    }
    let f_low = frequencies[low].max(1e-9);
    let f_high = frequencies[high].max(1e-9);
    let span = (f_high / f_low).ln();
    let ratio = if span.abs() > 1e-12 {
        ((target / f_low).ln() / span).clamp(0.0, 1.0)
    } else {
        0.0
    };
    let v_low = if values[low].is_finite() { values[low] } else { 0.0 };
    let v_high = if values[high].is_finite() { values[high] } else { 0.0 };
    v_low + (v_high - v_low) * ratio
}

fn smooth_log_curve(frequencies: &[f64], values: &[f64], fwhm_octaves: f64) -> Vec<f64> {
    let count = frequencies.len().min(values.len());
    if count == 0 {
        return Vec::new();
    }
    if count < 3 {
        return values[..count].to_vec();
    }
    let sigma = fwhm_octaves.max(0.01) / 2.3548200450309493;
    let cutoff = sigma * 3.0;
    let logs: Vec<f64> = frequencies[..count]
        .iter()
        .map(|frequency| frequency.max(1.0).ln())
        .collect();
    let mut result = vec![0.0; count];
    for index in 0..count {
        let mut weighted = 0.0;
        let mut total = 0.0;
        for other in 0..count {
            let distance = (logs[other] - logs[index]).abs();
            if distance > cutoff {
                continue;
            }
            let weight = (-0.5 * (distance / sigma).powi(2)).exp();
            let value = if values[other].is_finite() { values[other] } else { 0.0 };
            weighted += weight * value;
            total += weight;
        }
        result[index] = if total > 0.0 {
            weighted / total
        } else if values[index].is_finite() {
            values[index]
        } else {
            0.0
        };
    }
    result
}

fn normalize_mean(frequencies: &[f64], values: &[f64], low: f64, high: f64) -> Vec<f64> {
    let count = frequencies.len().min(values.len());
    let mut sum = 0.0;
    let mut pairs = 0usize;
    for index in 0..count {
        let frequency = frequencies[index];
        let value = values[index];
        if frequency >= low && frequency <= high && value.is_finite() {
            sum += value;
            pairs += 1;
        }
    }
    if pairs == 0 {
        for index in 0..count {
            let value = values[index];
            if value.is_finite() {
                sum += value;
                pairs += 1;
            }
        }
    }
    let mean = if pairs > 0 { sum / pairs as f64 } else { 0.0 };
    values[..count]
        .iter()
        .map(|value| {
            if value.is_finite() {
                *value - mean
            } else {
                0.0
            }
        })
        .collect()
}

fn build_frequency_grid(
    headphone: &HeadphoneCurve,
    _speaker: &SpeakerCurve,
) -> Result<(Vec<f64>, Vec<f64>), String> {
    let count = headphone.frequencies.len().min(headphone.smoothed_db.len());
    let mut frequencies = Vec::with_capacity(count);
    let mut levels = Vec::with_capacity(count);
    for index in 0..count {
        let frequency = headphone.frequencies[index];
        let level = headphone.smoothed_db[index];
        if frequency.is_finite()
            && level.is_finite()
            && frequency >= 20.0
            && frequency <= 20000.0
        {
            frequencies.push(frequency);
            levels.push(level);
        }
    }
    if frequencies.len() < 32 {
        return Err("Headphone FR has too few points in 20 Hz..20 kHz for a speaker target.".to_string());
    }
    Ok((frequencies, levels))
}

fn band_response_db(center: f64, gain: f64, frequency: f64) -> f64 {
    if gain.abs() < 1e-9 {
        return 0.0;
    }
    let band = Band::new("PK", center, gain, BAND_Q);
    let value = response_at(&band, frequency, FIT_SAMPLE_RATE);
    if value.is_finite() {
        value
    } else {
        0.0
    }
}

fn solve_linear_system(mut matrix: Vec<Vec<f64>>, mut rhs: Vec<f64>) -> Vec<f64> {
    let count = rhs.len();
    if count == 0 {
        return Vec::new();
    }
    for column in 0..count {
        let mut pivot = column;
        let mut best = matrix[column][column].abs();
        for row in (column + 1)..count {
            let candidate = matrix[row][column].abs();
            if candidate > best {
                best = candidate;
                pivot = row;
            }
        }
        if best < 1e-12 {
            continue;
        }
        if pivot != column {
            matrix.swap(column, pivot);
            rhs.swap(column, pivot);
        }
        let diagonal = matrix[column][column];
        for row in (column + 1)..count {
            let factor = matrix[row][column] / diagonal;
            if factor.abs() < 1e-15 {
                continue;
            }
            for k in column..count {
                matrix[row][k] -= factor * matrix[column][k];
            }
            rhs[row] -= factor * rhs[column];
        }
    }
    let mut solution = vec![0.0; count];
    for row in (0..count).rev() {
        let diagonal = matrix[row][row];
        if diagonal.abs() < 1e-12 {
            continue;
        }
        let mut value = rhs[row];
        for column in (row + 1)..count {
            value -= matrix[row][column] * solution[column];
        }
        solution[row] = value / diagonal;
    }
    solution
}

fn solve_least_squares(rows: &[Vec<f64>], target: &[f64], ridge: f64) -> Vec<f64> {
    let count = rows.first().map(|row| row.len()).unwrap_or(0);
    if count == 0 || rows.is_empty() {
        return Vec::new();
    }
    let mut normal = vec![vec![0.0; count]; count];
    let mut rhs = vec![0.0; count];
    for (row, desired) in rows.iter().zip(target.iter()) {
        for column in 0..count {
            let value = row[column];
            rhs[column] += value * desired;
            for other in column..count {
                normal[column][other] += value * row[other];
            }
        }
    }
    for column in 0..count {
        for other in 0..column {
            normal[column][other] = normal[other][column];
        }
        normal[column][column] += ridge;
    }
    solve_linear_system(normal, rhs)
}

fn fit_bands(frequencies: &[f64], desired_db: &[f64]) -> Vec<Band> {
    let fit_frequencies: Vec<f64> = (0..128)
        .map(|index| 20.0 * 1000.0f64.powf(index as f64 / 127.0))
        .collect();
    let fit_desired: Vec<f64> = fit_frequencies
        .iter()
        .map(|frequency| interpolate_log(frequencies, desired_db, *frequency))
        .collect();
    let count = BAND_CENTERS.len();
    let mut columns = vec![vec![0.0; count]; fit_frequencies.len()];
    for (row, frequency) in fit_frequencies.iter().enumerate() {
        for (column, center) in BAND_CENTERS.iter().enumerate() {
            columns[row][column] = band_response_db(*center, 1.0, *frequency);
        }
    }
    let mut gains = solve_least_squares(&columns, &fit_desired, 0.05);
    for gain in &mut gains {
        *gain = gain.clamp(-MAX_CORRECTION_DB, MAX_CORRECTION_DB);
    }
    for _iteration in 0..3 {
        let mut model = vec![0.0; fit_frequencies.len()];
        for (row, frequency) in fit_frequencies.iter().enumerate() {
            for (column, center) in BAND_CENTERS.iter().enumerate() {
                model[row] += band_response_db(*center, gains[column], *frequency);
            }
        }
        let residual: Vec<f64> = fit_desired
            .iter()
            .zip(model.iter())
            .map(|(desired, actual)| desired - actual)
            .collect();
        let step = 0.25;
        let mut jacobian = vec![vec![0.0; count]; fit_frequencies.len()];
        for (row, frequency) in fit_frequencies.iter().enumerate() {
            for (column, center) in BAND_CENTERS.iter().enumerate() {
                let plus = band_response_db(*center, gains[column] + step, *frequency);
                let minus = band_response_db(*center, gains[column] - step, *frequency);
                jacobian[row][column] = (plus - minus) / (2.0 * step);
            }
        }
        let delta = solve_least_squares(&jacobian, &residual, 0.1);
        for (gain, change) in gains.iter_mut().zip(delta.iter()) {
            *gain = (*gain + change * 0.8).clamp(-MAX_CORRECTION_DB, MAX_CORRECTION_DB);
        }
    }
    BAND_CENTERS
        .iter()
        .zip(gains.iter())
        .filter(|(_, gain)| gain.abs() >= 0.05 && gain.is_finite())
        .map(|(center, gain)| Band::new("PK", *center, *gain, BAND_Q))
        .collect()
}

fn max_response_db(bands: &[Band]) -> f64 {
    let mut maximum = 0.0f64;
    for index in 0..256 {
        let frequency = 20.0 * 1000.0f64.powf(index as f64 / 255.0);
        let mut level = 0.0;
        for band in bands {
            let value = response_at(band, frequency, FIT_SAMPLE_RATE);
            if value.is_finite() {
                level += value;
            }
        }
        if level > maximum {
            maximum = level;
        }
    }
    maximum
}

pub fn room_signature(room: &RoomState, options: &SpeakerMatchOptions) -> String {
    let normalized = room.normalized();
    let options = options.normalized();
    let mut json = serde_json::to_string(&normalized).unwrap_or_default();
    if options.add_woofer {
        json.push_str(&format!(
            "|woofer|{:.3}|{:.3}",
            options.crossover_hz, options.woofer_gain_db
        ));
    }
    format!("{:016x}", fnv1a64(&json))
}

fn crossover_power_weights(frequency: f64, crossover_hz: f64) -> (f64, f64) {
    let ratio = (frequency.max(1.0) / crossover_hz.max(1.0)).powi(4);
    let low = 1.0 / (1.0 + ratio);
    let high = ratio / (1.0 + ratio);
    (high, low)
}

fn build_speaker_match(
    headphone: &HeadphoneCurve,
    speaker: &SpeakerCurve,
    frequencies: Vec<f64>,
    headphone_levels: Vec<f64>,
    room_curve: &[f64],
    woofer_room_curve: Option<&[f64]>,
    options: SpeakerMatchOptions,
    room_signature: String,
) -> Result<SpeakerMatchCurve, String> {
    let options = options.normalized();
    if frequencies.len() != headphone_levels.len() || frequencies.len() != room_curve.len() {
        return Err("Speaker target curve data lengths did not match.".to_string());
    }
    if frequencies.len() < 32 {
        return Err("Speaker target curve has too few frequency points.".to_string());
    }
    let speaker_at: Vec<f64> = frequencies
        .iter()
        .map(|frequency| {
            interpolate_log(&speaker.frequencies, &speaker.on_axis_db, *frequency)
        })
        .collect();
    let target_raw: Vec<f64> = if options.add_woofer {
        let woofer_curve = woofer_room_curve
            .ok_or_else(|| "Woofer room response was not available.".to_string())?;
        if woofer_curve.len() != frequencies.len() {
            return Err("Woofer room response length did not match the target grid.".to_string());
        }
        let speaker_normalized = normalize_mean(&frequencies, &speaker_at, 100.0, 10000.0);
        let crossover_hz = options.crossover_hz.max(1.0);
        frequencies
            .iter()
            .enumerate()
            .map(|(index, frequency)| {
                let (high_power, low_power) = crossover_power_weights(*frequency, crossover_hz);
                let main_db = speaker_normalized[index]
                    + room_curve[index]
                    + 10.0 * high_power.max(1e-15).log10();
                let woofer_db = options.woofer_gain_db
                    + woofer_curve[index]
                    + 10.0 * low_power.max(1e-15).log10();
                let main_power = 10.0f64.powf(main_db.clamp(-80.0, 40.0) / 10.0);
                let woofer_power = 10.0f64.powf(woofer_db.clamp(-80.0, 40.0) / 10.0);
                10.0 * (main_power + woofer_power).max(1e-24).log10()
            })
            .collect()
    } else {
        speaker_at
            .iter()
            .zip(room_curve.iter())
            .map(|(speaker_level, room_level)| speaker_level + room_level)
            .collect()
    };
    let target_smoothed = smooth_log_curve(&frequencies, &target_raw, 0.33);
    let target_normalized = normalize_mean(&frequencies, &target_smoothed, 100.0, 10000.0);
    let headphone_normalized = normalize_mean(&frequencies, &headphone_levels, 100.0, 10000.0);
    let desired: Vec<f64> = target_normalized
        .iter()
        .zip(headphone_normalized.iter())
        .map(|(target, headphone_level)| {
            (target - headphone_level).clamp(-MAX_CORRECTION_DB, MAX_CORRECTION_DB)
        })
        .collect();
    let correction_db = smooth_log_curve(&frequencies, &desired, 0.22);
    let bands = fit_bands(&frequencies, &correction_db);
    if bands.is_empty() {
        return Err("Could not derive correction filters for the speaker target.".to_string());
    }
    let preamp_db = {
        let maximum = max_response_db(&bands);
        if maximum > 0.0 {
            -(maximum + 0.2)
        } else {
            0.0
        }
    };
    let mut target_label = speaker.entry.display_name.clone();
    let mut name = format!("{} → {}", headphone.entry.name, speaker.entry.name);
    let mut source = format!(
        "{} + {} · room speaker match",
        headphone.entry.source, speaker.entry.origin
    );
    if options.add_woofer {
        target_label.push_str(&format!(" + woofer {:.0} Hz", options.crossover_hz));
        name.push_str(&format!(" + woofer {:.0} Hz", options.crossover_hz));
        source.push_str(&format!(
            " · woofer {:.0} Hz {:+.1} dB",
            options.crossover_hz, options.woofer_gain_db
        ));
    }
    let woofer = if options.add_woofer {
        Some(WooferConfig {
            crossover_hz: options.crossover_hz,
            gain_db: options.woofer_gain_db,
        })
    } else {
        None
    };
    let correction = HeadphoneCorrection {
        id: headphone.entry.id.clone(),
        name,
        source,
        preamp_db,
        bands,
        kind: "speaker".to_string(),
        target: target_label,
        target_id: speaker.entry.id.clone(),
        room_signature: room_signature.clone(),
        woofer,
    };
    Ok(SpeakerMatchCurve {
        headphone: headphone.entry.clone(),
        speaker: speaker.entry.clone(),
        frequencies,
        headphone_db: headphone_normalized,
        target_db: target_normalized,
        correction_db,
        correction,
        room_signature,
        options,
    })
}

/// Build a speaker-room correction using an already-loaded speaker curve.
/// The current room is synthesized to obtain the speaker pair's binaural
/// in-room magnitude response at the listener. When requested, a virtual
/// front-center floor woofer is added to the room simulation with a
/// complementary second-order crossover and independently adjustable level.
pub fn match_speaker_curves_in_room(
    headphone: &HeadphoneCurve,
    speaker: &SpeakerCurve,
    room: &RoomState,
    options: SpeakerMatchOptions,
) -> Result<SpeakerMatchCurve, String> {
    let options = options.normalized();
    let (frequencies, headphone_levels) = build_frequency_grid(headphone, speaker)?;
    let normalized_room = room.normalized();
    let has_room_woofers = !normalized_room.woofers.is_empty();
    let room_curve = if options.add_woofer && has_room_woofers {
        room_audio::room_source_group_curve(&normalized_room, true, false, false, &frequencies)
    } else {
        room_audio::room_pair_response_curve(&normalized_room, &frequencies)
    };
    if room_curve.len() != frequencies.len() {
        return Err("Room response curve generation failed.".to_string());
    }
    let woofer_curve = if options.add_woofer {
        let curve = if has_room_woofers {
            room_audio::room_source_group_curve(&normalized_room, false, true, false, &frequencies)
        } else {
            room_audio::virtual_woofer_room_curve(&normalized_room, &frequencies)
        };
        if curve.len() != frequencies.len() {
            return Err("Woofer room response curve generation failed.".to_string());
        }
        Some(curve)
    } else {
        None
    };
    build_speaker_match(
        headphone,
        speaker,
        frequencies,
        headphone_levels,
        &room_curve,
        woofer_curve.as_deref(),
        options,
        room_signature(room, &options),
    )
}

/// Download/cache the selected speaker measurement and build the room-aware
/// headphone correction.
pub fn match_speaker_in_room(
    data_dir: &Path,
    headphone: &HeadphoneCurve,
    speaker_entry: &SpeakerEntry,
    room: &RoomState,
    options: SpeakerMatchOptions,
) -> Result<SpeakerMatchCurve, String> {
    let speaker_curve = load_curve(data_dir, speaker_entry, false)?;
    match_speaker_curves_in_room(headphone, &speaker_curve, room, options)
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::dsp::Band;

    fn base64_encode(bytes: &[u8]) -> String {
        const ALPHABET: &[u8; 64] =
            b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        let mut output = String::new();
        for chunk in bytes.chunks(3) {
            let first = chunk[0] as u32;
            let second = chunk.get(1).copied().unwrap_or(0) as u32;
            let third = chunk.get(2).copied().unwrap_or(0) as u32;
            let value = (first << 16) | (second << 8) | third;
            output.push(ALPHABET[((value >> 18) & 0x3f) as usize] as char);
            output.push(ALPHABET[((value >> 12) & 0x3f) as usize] as char);
            output.push(if chunk.len() > 1 {
                ALPHABET[((value >> 6) & 0x3f) as usize] as char
            } else {
                '='
            });
            output.push(if chunk.len() > 2 {
                ALPHABET[(value & 0x3f) as usize] as char
            } else {
                '='
            });
        }
        output
    }

    #[test]
    fn catalog_parser_keeps_high_quality_measurements() {
        let fixture = r#"{
            "Test Studio One": {
                "brand": "Test Studio",
                "model": "One",
                "type": "active",
                "shape": "bookshelves",
                "default_measurement": "asr",
                "measurements": {
                    "asr": {"origin": "ASR", "quality": "high"},
                    "low": {"origin": "Misc", "quality": "low"}
                }
            },
            "Vendor Monitor": {
                "brand": "Vendor",
                "model": "Monitor",
                "default_measurement": "low",
                "measurements": {
                    "low": {"origin": "Vendors-Vendor", "quality": "low"},
                    "vendor": {"origin": "Vendors-Vendor", "quality": "high"}
                }
            },
            "Noisy Speaker": {
                "brand": "Noisy",
                "model": "Speaker",
                "measurements": {
                    "misc": {"origin": "Misc", "quality": "low"}
                }
            }
        }"#;
        let entries = parse_catalog(fixture).unwrap();
        assert_eq!(entries.len(), 2);
        let vendor = entries.iter().find(|entry| entry.name == "Vendor Monitor").unwrap();
        assert_eq!(vendor.measurement, "vendor");
        assert_eq!(vendor.origin, "Vendors-Vendor");
        assert!(vendor.display_name.contains("Vendor Monitor"));
        assert_eq!(
            speaker_curve_url(vendor),
            "https://api.spinorama.org/v1/speaker/Vendor%20Monitor/version/vendor/measurements/On%20Axis?measurement_format=json"
        );
        assert_eq!(
            speaker_curve_demo_url(vendor),
            "https://api.spinorama.org/demo/v1/speaker/Vendor%20Monitor/version/vendor/measurements/On%20Axis?measurement_format=json"
        );
        assert_eq!(
            speaker_curve_mirror_url(vendor),
            "https://raw.githubusercontent.com/alankila/spinorama-html/main/measurements/Vendor%20Monitor/vendor.zip"
        );
        assert_eq!(
            speaker_curve_ovska_url(vendor),
            "https://raw.githubusercontent.com/ovska/spin/claude/spin-loudspeaker-viewer-10ffhm/public/data/vendor-monitor.spb"
        );
        let studio = entries.iter().find(|entry| entry.name == "Test Studio One").unwrap();
        assert_eq!(studio.measurement, "asr");
        assert_eq!(studio.shape, "bookshelves");
        assert_eq!(
            speaker_curve_url(studio),
            "https://api.spinorama.org/v1/speaker/Test%20Studio%20One/version/asr/measurements/On%20Axis?measurement_format=json"
        );
    }

    #[test]
    fn graph_parser_decodes_plotly_bdata_and_plain_arrays() {
        let frequencies = [20.5f64, 1000.0, 20000.0];
        let levels = [70.0f64, 80.5, 60.25];
        let x_bytes: Vec<u8> = frequencies.iter().flat_map(|value| value.to_le_bytes()).collect();
        let y_bytes: Vec<u8> = levels.iter().flat_map(|value| value.to_le_bytes()).collect();
        let fixture = format!(
            r#"{{"data":[
                {{"name":"Band ±3dB","x":[1.0,2.0],"y":[3.0,4.0]}},
                {{"name":"On Axis","x":{{"dtype":"f8","bdata":"{}"}},"y":{{"dtype":"f8","bdata":"{}"}}}}
            ]}}"#,
            base64_encode(&x_bytes),
            base64_encode(&y_bytes)
        );
        let (parsed_frequencies, parsed_levels) = parse_graph_curve(&fixture).unwrap();
        assert_eq!(parsed_frequencies, frequencies.to_vec());
        assert_eq!(parsed_levels, levels.to_vec());

        let plain = r#"{"data":[{"name":"On Axis","x":[20,100,20000],"y":[70,80,60]}]}"#;
        let (plain_frequencies, plain_levels) = parse_graph_curve(plain).unwrap();
        assert_eq!(plain_frequencies, vec![20.0, 100.0, 20000.0]);
        assert_eq!(plain_levels, vec![70.0, 80.0, 60.0]);

        let inner = serde_json::to_string(&serde_json::json!({
            "data": [{"name": "On Axis", "x": [20, 100, 20000], "y": [70, 80, 60]}]
        }))
        .unwrap();
        let api = serde_json::to_string(&vec![inner]).unwrap();
        let (api_frequencies, api_levels) = parse_graph_curve(&api).unwrap();
        assert_eq!(api_frequencies, vec![20.0, 100.0, 20000.0]);
        assert_eq!(api_levels, vec![70.0, 80.0, 60.0]);
        let error = parse_graph_curve(r#"{"error":"Speaker KEF R3 is not part of the demo set!"}"#).unwrap_err();
        assert!(error.contains("not part of the demo set"));
    }

    #[test]
    fn raw_measurement_parser_reads_cea2034_and_spl_horizontal() {
        let cea = "\"CEA2034\"\n\
            \"On Axis\"\t\t\"Listening Window\"\n\
            \"Frequency [Hz]\"\t\"SPL\"\t\"Frequency [Hz]\"\t\"SPL\"\n\
            20.5078\t55.0272\t20.5078\t54.8145\n\
            1,000\t80.0\t1,000\t79.5\n\
            20,000\t60.0\t20,000\t59.0\n";
        let (frequencies, levels) = parse_on_axis_columns(cea).unwrap();
        assert_eq!(frequencies, vec![20.5078, 1000.0, 20000.0]);
        assert_eq!(levels, vec![55.0272, 80.0, 60.0]);

        let spl = "\"SPL Horizontal\"\n\
            \"On-Axis\"\t\t\"10°\"\t\t\"-10°\"\n\
            \"Frequency / Hz\"\t\"SPL\"\t\"Frequency / Hz\"\t\"SPL\"\n\
            20.5078\t49.9495\t20.5078\t49.8839\n\
            1000\t75.0\t1000\t74.5\n\
            20000\t55.0\t20000\t54.0\n";
        let (frequencies, levels) = parse_on_axis_columns(spl).unwrap();
        assert_eq!(frequencies, vec![20.5078, 1000.0, 20000.0]);
        assert_eq!(levels, vec![49.9495, 75.0, 55.0]);

        let vacs = "Freq[Hz]     dBSPL  Phase[Deg]\n\
            2.0507813e+01 5.9063309e+01 1.7078473e+02\n\
            1.0000000e+03 8.0000000e+01 0.0e+00\n";
        let (frequencies, levels) = parse_whitespace_on_axis(vacs).unwrap();
        assert_eq!(frequencies.len(), 2);
        assert!((frequencies[0] - 20.5078125).abs() < 1e-4);
        assert_eq!(frequencies[1], 1000.0);
        assert!((levels[0] - 59.063309).abs() < 1e-3);
        assert_eq!(levels[1], 80.0);
    }

    #[test]
    fn spb_parser_reads_frequency_and_on_axis_curves() {
        let header = r#"{"header":{"freqHz":{"$f32":0},"cea2034":{"onAxis":{"$f32":1}}},"lengths":[3,3]}"#;
        let mut bytes = Vec::new();
        bytes.extend_from_slice(&(header.len() as u32).to_le_bytes());
        bytes.extend_from_slice(header.as_bytes());
        while bytes.len() % 4 != 0 {
            bytes.push(0);
        }
        for value in [20.5f32, 1000.0, 20000.0, 70.0, 80.5, 60.25] {
            bytes.extend_from_slice(&value.to_le_bytes());
        }
        let (frequencies, levels) = parse_spb_curve(&bytes).unwrap();
        assert_eq!(frequencies, vec![20.5, 1000.0, 20000.0]);
        assert_eq!(levels, vec![70.0, 80.5, 60.25]);
        let truncated = parse_spb_curve(&bytes[..bytes.len() - 4]).unwrap_err();
        assert!(truncated.contains("truncated"));
    }

    fn synthetic_headphone() -> HeadphoneCurve {
        let frequencies: Vec<f64> = (0..128)
            .map(|index| 20.0 * 1000.0f64.powf(index as f64 / 127.0))
            .collect();
        let smoothed_db: Vec<f64> = frequencies
            .iter()
            .map(|frequency| {
                let low_bass_rolloff = -6.0 / (1.0 + (frequency / 80.0).powf(2.0));
                let ear_gain = 4.0 * (-0.5 * ((frequency / 3000.0).log10() / 0.25).powi(2)).exp();
                low_bass_rolloff + ear_gain
            })
            .collect();
        let entry = HeadphoneEntry {
            id: "test/over-ear/Test Headphone".to_string(),
            name: "Test Headphone".to_string(),
            source: "Test".to_string(),
            measurement: "Rig".to_string(),
            display_name: "Test Headphone — Test (Rig)".to_string(),
        };
        HeadphoneCurve {
            entry,
            frequencies: frequencies.clone(),
            raw_db: smoothed_db.clone(),
            smoothed_db: smoothed_db.clone(),
            target_db: vec![0.0; frequencies.len()],
            equalization_db: vec![0.0; frequencies.len()],
            correction: HeadphoneCorrection {
                id: "test/over-ear/Test Headphone".to_string(),
                name: "Test Headphone".to_string(),
                source: "Test".to_string(),
                preamp_db: 0.0,
                bands: vec![Band::new("PK", 1000.0, 0.0, 1.0)],
                kind: "autoeq".to_string(),
                target: String::new(),
                target_id: String::new(),
                room_signature: String::new(),
                woofer: None,
            },
        }
    }

    fn synthetic_speaker() -> SpeakerCurve {
        let frequencies: Vec<f64> = (0..64)
            .map(|index| 20.0 * 1000.0f64.powf(index as f64 / 63.0))
            .collect();
        let on_axis_db: Vec<f64> = frequencies
            .iter()
            .map(|frequency| 1.5 * (frequency / 2000.0).log10())
            .collect();
        let entry = SpeakerEntry {
            id: "Test Studio One|asr".to_string(),
            name: "Test Studio One".to_string(),
            brand: "Test Studio".to_string(),
            model: "One".to_string(),
            measurement: "asr".to_string(),
            origin: "ASR".to_string(),
            shape: "bookshelves".to_string(),
            speaker_type: "active".to_string(),
            display_name: "Test Studio One — ASR (asr)".to_string(),
        };
        SpeakerCurve {
            entry,
            frequencies,
            on_axis_db,
        }
    }

    #[test]
    fn speaker_match_adds_room_curve_and_fits_finite_filters() {
        let headphone = synthetic_headphone();
        let speaker = synthetic_speaker();
        let (frequencies, headphone_levels) =
            build_frequency_grid(&headphone, &speaker).unwrap();
        let flat_room = vec![0.0; frequencies.len()];
        let flat = build_speaker_match(
            &headphone,
            &speaker,
            frequencies.clone(),
            headphone_levels.clone(),
            &flat_room,
            None,
            SpeakerMatchOptions::default(),
            "flat".to_string(),
        )
        .unwrap();
        let mut shaped_room = vec![0.0; frequencies.len()];
        for (index, frequency) in frequencies.iter().enumerate() {
            shaped_room[index] = if *frequency < 150.0 {
                6.0
            } else if *frequency > 6000.0 {
                -5.0
            } else {
                0.0
            };
        }
        let shaped = build_speaker_match(
            &headphone,
            &speaker,
            frequencies.clone(),
            headphone_levels,
            &shaped_room,
            None,
            SpeakerMatchOptions::default(),
            "shaped".to_string(),
        )
        .unwrap();
        assert_eq!(flat.correction.kind, "speaker");
        assert_eq!(flat.correction.target_id, speaker.entry.id);
        assert!(!flat.correction.bands.is_empty());
        assert!(flat.correction.bands.len() <= BAND_CENTERS.len());
        assert!(flat.correction.preamp_db <= 0.0);
        assert!(flat
            .correction
            .bands
            .iter()
            .all(|band| band.gain.is_finite() && band.frequency.is_finite()));
        assert!(flat
            .target_db
            .iter()
            .chain(flat.correction_db.iter())
            .all(|value| value.is_finite()));
        assert_ne!(flat.target_db, shaped.target_db);
        assert_ne!(flat.correction_db, shaped.correction_db);
        assert_eq!(flat.room_signature, "flat");
        assert_eq!(shaped.room_signature, "shaped");
    }

    #[test]
    fn fitted_filters_follow_desired_correction_curve() {
        let frequencies: Vec<f64> = (0..128)
            .map(|index| 20.0 * 1000.0f64.powf(index as f64 / 127.0))
            .collect();
        let desired: Vec<f64> = frequencies
            .iter()
            .map(|frequency| {
                let log = (frequency / 1000.0).log10();
                5.0 * (-0.5 * (log / 0.55).powi(2)).exp()
                    - 3.0 * (-0.5 * ((log + 0.7) / 0.25).powi(2)).exp()
            })
            .collect();
        let bands = fit_bands(&frequencies, &desired);
        assert!(!bands.is_empty());
        let fit_frequencies: Vec<f64> = (0..128)
            .map(|index| 20.0 * 1000.0f64.powf(index as f64 / 127.0))
            .collect();
        let mut error = 0.0;
        for frequency in &fit_frequencies {
            let wanted = interpolate_log(&frequencies, &desired, *frequency);
            let actual: f64 = bands
                .iter()
                .map(|band| response_at(band, *frequency, FIT_SAMPLE_RATE))
                .filter(|value| value.is_finite())
                .sum();
            error += (wanted - actual).powi(2);
        }
        let rms = (error / fit_frequencies.len() as f64).sqrt();
        assert!(rms < 2.0, "band fit RMS was {:.2} dB", rms);
    }

    #[test]
    fn woofer_option_extends_bass_for_rolled_off_speaker() {
        let headphone = synthetic_headphone();
        let mut speaker = synthetic_speaker();
        for (frequency, level) in speaker
            .frequencies
            .iter()
            .zip(speaker.on_axis_db.iter_mut())
        {
            let rolloff = -30.0 / (1.0 + (*frequency / 120.0).powf(2.0));
            *level = rolloff + 1.5 * (*frequency / 2000.0).log10();
        }
        let (frequencies, headphone_levels) =
            build_frequency_grid(&headphone, &speaker).unwrap();
        let flat_room = vec![0.0; frequencies.len()];
        let no_woofer = build_speaker_match(
            &headphone,
            &speaker,
            frequencies.clone(),
            headphone_levels.clone(),
            &flat_room,
            None,
            SpeakerMatchOptions::default(),
            "no-woofer".to_string(),
        )
        .unwrap();
        let options = SpeakerMatchOptions {
            add_woofer: true,
            crossover_hz: 80.0,
            woofer_gain_db: 0.0,
        };
        let with_woofer = build_speaker_match(
            &headphone,
            &speaker,
            frequencies.clone(),
            headphone_levels,
            &flat_room,
            Some(&flat_room),
            options,
            "woofer".to_string(),
        )
        .unwrap();
        let low_index = frequencies
            .iter()
            .position(|frequency| *frequency >= 25.0)
            .unwrap();
        assert!(
            with_woofer.target_db[low_index] > no_woofer.target_db[low_index] + 12.0,
            "woofer target at 25 Hz should extend rolled-off speaker bass: {} vs {}",
            with_woofer.target_db[low_index],
            no_woofer.target_db[low_index]
        );
        assert_eq!(
            with_woofer.correction.woofer,
            Some(WooferConfig {
                crossover_hz: 80.0,
                gain_db: 0.0,
            })
        );
        assert!(with_woofer.correction.name.contains("woofer 80 Hz"));
        assert!(with_woofer.correction.target.contains("woofer 80 Hz"));
        assert!(no_woofer.correction.woofer.is_none());
        assert_eq!(with_woofer.options, options);
    }

    #[test]
    fn room_signature_changes_with_room_state_and_woofer_options() {
        let room = RoomState::default();
        let mut modified = room.clone();
        modified.width += 0.5;
        let none = SpeakerMatchOptions::default();
        assert_ne!(
            room_signature(&room, &none),
            room_signature(&modified, &none)
        );
        assert_eq!(room_signature(&room, &none), room_signature(&room, &none));
        let woofer = SpeakerMatchOptions {
            add_woofer: true,
            crossover_hz: 80.0,
            woofer_gain_db: 0.0,
        };
        let woofer_other = SpeakerMatchOptions {
            add_woofer: true,
            crossover_hz: 120.0,
            woofer_gain_db: 0.0,
        };
        assert_ne!(
            room_signature(&room, &none),
            room_signature(&room, &woofer)
        );
        assert_ne!(
            room_signature(&room, &woofer),
            room_signature(&room, &woofer_other)
        );
    }
}
