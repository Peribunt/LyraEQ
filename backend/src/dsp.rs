//! Lyra EQ DSP and configuration engine.
//! Mirrors the RBJ biquad arithmetic used by Equalizer APO's BiQuad filters.

use serde::{Deserialize, Serialize};
use serde_json::Value;
use std::collections::HashMap;
use std::sync::atomic::{AtomicU64, Ordering};
use std::time::{SystemTime, UNIX_EPOCH};

pub const FILTER_TYPES: [&str; 8] = ["PK", "LSC", "HSC", "LPQ", "HPQ", "BP", "NO", "AP"];
pub const MIN_FREQUENCY: f64 = 1.0;
pub const MAX_FREQUENCY: f64 = 20000.0;
pub const MAX_GAIN: f64 = 60.0;
pub const MAX_PREAMP: f64 = 30.0;
pub const MIN_Q: f64 = 0.01;
pub const MAX_Q: f64 = 100.0;
pub const DEFAULT_SAMPLE_RATE: f64 = 48000.0;

static ID_COUNTER: AtomicU64 = AtomicU64::new(1);

pub fn generate_id() -> String {
    let counter = ID_COUNTER.fetch_add(1, Ordering::Relaxed);
    let nanos = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_nanos() as u64)
        .unwrap_or(0);
    let a = (nanos as u32) ^ (counter as u32).rotate_left(11);
    let b = ((nanos >> 32) as u16) ^ (counter as u16);
    let c = ((nanos >> 48) as u16).wrapping_add(0x4a00);
    let d = ((counter as u32).wrapping_mul(0x9e3779b9) >> 16) as u16;
    format!(
        "{:08x}-{:04x}-4{:03x}-{:04x}-{:012x}",
        a,
        b,
        c & 0x0fff,
        0x8000 | (d & 0x3fff),
        ((nanos as u64) << 13) ^ counter
    )
}

pub fn clamp(value: f64, min: f64, max: f64) -> f64 {
    if !value.is_finite() {
        return min;
    }
    value.min(max).max(min)
}

pub fn finite_or(value: f64, fallback: f64) -> f64 {
    if value.is_finite() { value } else { fallback }
}

pub fn clean_zero(value: f64) -> f64 {
    if value == 0.0 { 0.0 } else { value }
}

pub fn value_f64(value: Option<&Value>, fallback: f64) -> f64 {
    match value {
        Some(Value::Number(number)) => number
            .as_f64()
            .filter(|v| v.is_finite())
            .unwrap_or(fallback),
        Some(Value::String(text)) => {
            let trimmed = text.trim();
            if trimmed.is_empty() {
                fallback
            } else {
                trimmed
                    .parse::<f64>()
                    .ok()
                    .filter(|v| v.is_finite())
                    .unwrap_or(fallback)
            }
        }
        _ => fallback,
    }
}

pub fn format_fixed(value: f64, digits: usize) -> String {
    let safe = if value.is_finite() { value } else { 0.0 };
    let text = format!("{:.*}", digits, safe);
    if text.starts_with("-0") && text[1..].chars().all(|c| c == '0' || c == '.') {
        text[1..].to_string()
    } else {
        text
    }
}

pub fn format_trimmed(value: f64, max_decimals: usize) -> String {
    let safe = if value.is_finite() { value } else { 0.0 };
    let mut text = format!("{:.*}", max_decimals, safe);
    if text.contains('.') {
        while text.ends_with('0') {
            text.pop();
        }
        if text.ends_with('.') {
            text.pop();
        }
    }
    if text == "-0" { "0".to_string() } else { text }
}

pub fn format_number(value: f64) -> String {
    if !value.is_finite() {
        return String::new();
    }
    let rounded = (value * 1000.0).round() / 1000.0;
    let clean = if rounded == 0.0 { 0.0 } else { rounded };
    if (clean.fract()).abs() < 1e-9 {
        format!("{}", clean as i64)
    } else {
        let mut text = format!("{:.3}", clean);
        while text.ends_with('0') {
            text.pop();
        }
        if text.ends_with('.') {
            text.pop();
        }
        text
    }
}

pub fn format_frequency(value: f64) -> String {
    if value >= 1000.0 {
        format!("{}k", format_number(value / 1000.0))
    } else {
        format_number(value)
    }
}

#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
pub struct Band {
    pub id: String,
    #[serde(rename = "type")]
    pub kind: String,
    pub frequency: f64,
    pub gain: f64,
    pub q: f64,
    pub enabled: bool,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub channel: Option<String>,
}

fn clean_channel(value: Option<&str>) -> Option<String> {
    let raw = value?.trim();
    if raw.is_empty() || raw.eq_ignore_ascii_case("all") {
        return None;
    }
    let cleaned: String = raw.chars().filter(|c| !c.is_control()).collect();
    let cleaned = cleaned.trim();
    if cleaned.is_empty() { None } else { Some(cleaned.to_string()) }
}

impl Band {
    pub fn new(kind: &str, frequency: f64, gain: f64, q: f64) -> Self {
        Band {
            id: generate_id(),
            kind: if FILTER_TYPES.contains(&kind) { kind } else { "PK" }.to_string(),
            frequency,
            gain,
            q,
            enabled: true,
            channel: None,
        }
    }

    pub fn normalize_value(raw: Option<&Value>) -> Band {
        let object = raw.and_then(|v| v.as_object());
        let mut id = object
            .and_then(|o| o.get("id"))
            .and_then(|v| v.as_str())
            .filter(|s| !s.is_empty() && s.len() <= 128)
            .map(|s| s.to_string())
            .unwrap_or_else(generate_id);
        if id.is_empty() {
            id = generate_id();
        }
        let kind = object
            .and_then(|o| o.get("type"))
            .and_then(|v| v.as_str())
            .filter(|s| FILTER_TYPES.contains(s))
            .unwrap_or("PK")
            .to_string();
        let frequency = clamp(value_f64(object.and_then(|o| o.get("frequency")), 1000.0), MIN_FREQUENCY, MAX_FREQUENCY);
        let gain = clamp(value_f64(object.and_then(|o| o.get("gain")), 0.0), -MAX_GAIN, MAX_GAIN);
        let q = clamp(value_f64(object.and_then(|o| o.get("q")), 1.0), MIN_Q, MAX_Q);
        let enabled = !matches!(object.and_then(|o| o.get("enabled")), Some(Value::Bool(false)));
        let channel = clean_channel(object.and_then(|o| o.get("channel")).and_then(|v| v.as_str()));
        let _ = object;
        Band { id, kind, frequency, gain, q, enabled, channel }
    }
}

#[derive(Clone, Copy, Debug, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "camelCase")]
pub enum CurveMode {
    Biquad,
    Clamped,
}

impl Default for CurveMode {
    fn default() -> Self {
        CurveMode::Biquad
    }
}

#[derive(Clone, Copy, Debug, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "camelCase")]
pub enum QMode {
    Constant,
    Proportional,
    Asymmetric,
}

impl Default for QMode {
    fn default() -> Self {
        QMode::Constant
    }
}

impl QMode {
    pub fn label(self) -> &'static str {
        match self {
            QMode::Constant => "Constant",
            QMode::Proportional => "Proportional",
            QMode::Asymmetric => "Asymmetric",
        }
    }
}

#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
pub struct EqState {
    pub version: u32,
    pub preamp: f64,
    pub bypass: bool,
    pub range: i32,
    pub bands: Vec<Band>,
    #[serde(default)]
    pub curve_mode: CurveMode,
    #[serde(default)]
    pub q_mode: QMode,
}

impl Default for EqState {
    fn default() -> Self {
        EqState {
            version: 1,
            preamp: 0.0,
            bypass: false,
            range: 12,
            bands: Vec::new(),
            curve_mode: CurveMode::Biquad,
            q_mode: QMode::Constant,
        }
    }
}

impl EqState {
    pub fn normalize_from_value(raw: &Value) -> EqState {
        let source = match raw.as_object() {
            Some(object) => object,
            None => return EqState::default(),
        };
        let mut bands: Vec<Band> = Vec::new();
        let mut ids = std::collections::HashSet::new();
        if let Some(Value::Array(list)) = source.get("bands") {
            for item in list {
                let mut band = Band::normalize_value(Some(item));
                while ids.contains(&band.id) {
                    band.id = generate_id();
                }
                ids.insert(band.id.clone());
                bands.push(band);
            }
        }
        let range_value = value_f64(source.get("range"), 12.0).round() as i32;
        let range = if [12, 24, 48].contains(&range_value) { range_value } else { 12 };
        let curve_mode = match source
            .get("curveMode")
            .or_else(|| source.get("curve_mode"))
            .and_then(|value| value.as_str())
            .map(|text| text.to_ascii_lowercase())
        {
            Some(mode) if mode == "clamped" || mode == "graphic" => CurveMode::Clamped,
            _ => CurveMode::Biquad,
        };
        let q_mode = match source
            .get("qMode")
            .or_else(|| source.get("q_mode"))
            .and_then(|value| value.as_str())
            .map(|text| text.to_ascii_lowercase())
        {
            Some(mode) if mode == "proportional" || mode == "prop" => QMode::Proportional,
            Some(mode) if mode == "asymmetric" || mode == "asym" => QMode::Asymmetric,
            _ => QMode::Constant,
        };
        EqState {
            version: 1,
            preamp: clamp(value_f64(source.get("preamp"), 0.0), -MAX_PREAMP, MAX_PREAMP),
            bypass: matches!(source.get("bypass"), Some(Value::Bool(true))),
            range,
            bands,
            curve_mode,
            q_mode,
        }
    }

    pub fn from_json_str(text: &str) -> EqState {
        match serde_json::from_str::<Value>(text) {
            Ok(value) => EqState::normalize_from_value(&value),
            Err(_) => EqState::default(),
        }
    }

    pub fn to_json_pretty(&self) -> String {
        serde_json::to_string_pretty(self).unwrap_or_else(|_| "{}".to_string())
    }

    pub fn normalized(&self) -> EqState {
        EqState::normalize_from_value(&serde_json::to_value(self).unwrap_or(Value::Null))
    }

    pub fn selected(&self, id: &Option<String>) -> Option<usize> {
        id.as_ref().and_then(|wanted| self.bands.iter().position(|band| &band.id == wanted))
    }
}

pub fn distributed_frequencies(count: usize) -> Vec<f64> {
    if count == 0 {
        return Vec::new();
    }
    if count == 1 {
        return vec![1000.0];
    }
    let ratio = MAX_FREQUENCY / MIN_FREQUENCY;
    (0..count)
        .map(|index| MIN_FREQUENCY * ratio.powf(index as f64 / (count - 1) as f64))
        .collect()
}

pub fn preset_bands(name: &str) -> Vec<Band> {
    match name {
        "bass" => vec![
            Band::new("LSC", 85.0, 4.5, 0.7),
            Band::new("PK", 180.0, 2.0, 1.0),
        ],
        "vocal" => vec![
            Band::new("PK", 300.0, -1.5, 1.1),
            Band::new("PK", 2400.0, 3.0, 0.9),
            Band::new("PK", 4500.0, 1.5, 1.2),
        ],
        "loudness" => vec![
            Band::new("LSC", 90.0, 4.0, 0.7),
            Band::new("HSC", 8500.0, 2.5, 0.7),
        ],
        "room" => vec![
            Band::new("PK", 55.0, -3.0, 2.5),
            Band::new("PK", 110.0, -2.5, 2.0),
            Band::new("PK", 240.0, -2.0, 1.4),
        ],
        _ => Vec::new(),
    }
}

fn append_curve_lines(state: &EqState, lines: &mut Vec<String>) {
    lines.push(format!("Preamp: {}", format_trimmed(state.preamp, 2)));
    if state.curve_mode == CurveMode::Clamped {
        if state.bands.iter().any(|band| band.enabled) {
            let nodes = clamped_nodes(state);
            let clauses: Vec<String> = nodes
                .iter()
                .map(|(frequency, gain)| format!("{} {}", format_trimmed(*frequency, 2), format_trimmed(*gain, 2)))
                .collect();
            lines.push(format!("GraphicEQ: {}", clauses.join("; ")));
        }
        return;
    }
    let mut filter_index = 0usize;
    let mut active_channel: Option<String> = None;
    for band in &state.bands {
        if !band.enabled {
            continue;
        }
        let band_channel = clean_channel(band.channel.as_deref());
        if band_channel != active_channel {
            lines.push(format!("Channel: {}", band_channel.as_deref().unwrap_or("all")));
            active_channel = band_channel;
        }
        filter_index += 1;
        let frequency = format_trimmed(band.frequency, 2);
        let q = format_trimmed(effective_q(band, state.q_mode), 3);
        let has_gain = matches!(band.kind.as_str(), "PK" | "LSC" | "HSC");
        if has_gain {
            lines.push(format!(
                "Filter {}: ON {} Fc {} Hz Gain {} dB Q {}",
                filter_index,
                band.kind,
                frequency,
                format_trimmed(band.gain, 3),
                q
            ));
        } else {
            lines.push(format!(
                "Filter {}: ON {} Fc {} Hz Q {}",
                filter_index,
                band.kind,
                frequency,
                q
            ));
        }
    }
}

/// Generate only the Equalizer APO curve notation (Preamp plus Filter/GraphicEQ lines).
pub fn generate_curve_config(state: &EqState) -> String {
    let mut lines = Vec::new();
    append_curve_lines(state, &mut lines);
    format!("{}\r\n", lines.join("\r\n"))
}

fn config_header_lines() -> Vec<String> {
    vec![
        "# Lyra EQ".to_string(),
        "# Generated file. Manual edits may be replaced by Lyra EQ.".to_string(),
        "# One-time pre-Lyra EQ backup suffix: .eapo-studio-backup".to_string(),
    ]
}

/// Header-only configuration text for custom routing blocks.
pub fn generate_config_header() -> String {
    format!("{}\r\n", config_header_lines().join("\r\n"))
}

/// Process stereo samples through an EqState (preamp plus enabled biquad bands).
/// Used by the Room Simulator preview to apply the main EQ curve to original/dry
/// channels while bypassing it on the room simulation path.
pub fn apply_state_to_stereo(left: &mut [f32], right: &mut [f32], sample_rate: f64, state: &EqState) {
    if state.bypass {
        return;
    }
    let sr = if sample_rate.is_finite() && sample_rate > 0.0 {
        sample_rate
    } else {
        DEFAULT_SAMPLE_RATE
    };
    let preamp = 10.0f64.powf(state.preamp / 20.0);
    let filters: Vec<Biquad> = state
        .bands
        .iter()
        .filter(|band| band.enabled)
        .map(|band| biquad_coefficients_with_q_mode(band, state.q_mode, sr))
        .collect();
    if filters.is_empty() && (preamp - 1.0).abs() < 1e-12 {
        return;
    }
    for channel in [left, right] {
        let mut states = vec![(0.0f64, 0.0f64); filters.len()];
        for sample in channel.iter_mut() {
            let mut value = *sample as f64 * preamp;
            for (index, biquad) in filters.iter().enumerate() {
                let (z1, z2) = states[index];
                let output = biquad.b0 * value + z1;
                let next_z1 = biquad.b1 * value - biquad.a1 * output + z2;
                let next_z2 = biquad.b2 * value - biquad.a2 * output;
                states[index] = (next_z1, next_z2);
                value = output;
            }
            *sample = value as f32;
        }
    }
}

/// Generate the Equalizer APO configuration for an EQ state (without room block).
pub fn generate_config(state: &EqState) -> String {
    let mut lines = config_header_lines();
    if state.bypass {
        lines.push("# Lyra EQ bypass is ON: audio passes without Lyra EQ filters or preamp.".to_string());
        return format!("{}\r\n", lines.join("\r\n"));
    }
    append_curve_lines(state, &mut lines);
    format!("{}\r\n", lines.join("\r\n"))
}

/// Generate a header-only configuration when the main EQ curve is bypassed
/// while room simulation remains active.
pub fn generate_config_without_curve(state: &EqState) -> String {
    let mut lines = config_header_lines();
    if state.bypass {
        lines.push("# Lyra EQ bypass is ON: audio passes without Lyra EQ filters or preamp.".to_string());
    } else {
        lines.push(
            "# Room Simulator EQ bypass is ON: main EQ curve omitted; room circuit and headphone correction remain active."
                .to_string(),
        );
    }
    format!("{}\r\n", lines.join("\r\n"))
}

fn clamped_nodes(state: &EqState) -> Vec<(f64, f64)> {
    let mut points: Vec<(f64, f64)> = state
        .bands
        .iter()
        .filter(|band| band.enabled)
        .map(|band| (band.frequency.clamp(MIN_FREQUENCY, MAX_FREQUENCY), band.gain))
        .collect();
    points.sort_by(|a, b| a.0.total_cmp(&b.0));
    let mut merged: Vec<(f64, f64)> = Vec::new();
    for (frequency, gain) in points {
        if let Some(last) = merged.last_mut() {
            if (last.0 - frequency).abs() < 1e-6 {
                last.1 = clamp(last.1 + gain, -MAX_GAIN, MAX_GAIN);
                continue;
            }
        }
        merged.push((frequency, gain));
    }
    if merged.is_empty() {
        return vec![(MIN_FREQUENCY, 0.0), (MAX_FREQUENCY, 0.0)];
    }
    if merged[0].0 > MIN_FREQUENCY + 1e-6 {
        merged.insert(0, (MIN_FREQUENCY, 0.0));
    }
    if merged[merged.len() - 1].0 < MAX_FREQUENCY - 1e-6 {
        merged.push((MAX_FREQUENCY, 0.0));
    }
    merged
}

fn clamped_gain_at(nodes: &[(f64, f64)], frequency: f64) -> f64 {
    if nodes.is_empty() {
        return 0.0;
    }
    if frequency <= nodes[0].0 {
        return nodes[0].1;
    }
    let last = nodes[nodes.len() - 1];
    if frequency >= last.0 {
        return last.1;
    }
    for pair in nodes.windows(2) {
        let (f0, g0) = pair[0];
        let (f1, g1) = pair[1];
        if frequency >= f0 && frequency <= f1 {
            if (f1 - f0).abs() < 1e-12 {
                return g1;
            }
            let t = ((frequency.ln() - f0.ln()) / (f1.ln() - f0.ln())).clamp(0.0, 1.0);
            let value = g0 + t * (g1 - g0);
            let lo = g0.min(g1);
            let hi = g0.max(g1);
            return value.clamp(lo, hi);
        }
    }
    last.1
}

pub fn clamped_response_curve(state: &EqState, points: usize) -> Vec<f64> {
    let points = points.clamp(2, 16384);
    let mut result = vec![0.0; points];
    if state.bypass {
        return result;
    }
    let nodes = clamped_nodes(state);
    let ratio = MAX_FREQUENCY / MIN_FREQUENCY;
    for (index, value) in result.iter_mut().enumerate() {
        let frequency = MIN_FREQUENCY * ratio.powf(index as f64 / (points - 1) as f64);
        *value = state.preamp + clamped_gain_at(&nodes, frequency);
    }
    result
}

#[derive(Clone, Copy, Debug)]
pub struct Biquad {
    pub b0: f64,
    pub b1: f64,
    pub b2: f64,
    pub a1: f64,
    pub a2: f64,
}

const Q_MODE_PROPORTIONAL_REFERENCE_DB: f64 = 6.0;
const Q_MODE_ASYMMETRIC_CUT_REFERENCE_DB: f64 = 3.0;
const Q_MODE_MIN_SCALE: f64 = 0.25;

/// Effective Q after applying the selected band Q mode.
///
/// Constant: use the entered Q at every gain setting.
/// Proportional: Q scales with `|gain| / 6 dB` (wider at low gain, narrower at
/// high boost/cut), clamped to the normal Q range.
/// Asymmetric: boosts keep the entered Q; cuts below -3 dB widen at low cut
/// depths and narrow beyond -3 dB (`|gain| / 3 dB`).
pub fn effective_q(band: &Band, q_mode: QMode) -> f64 {
    let base = clamp(band.q, MIN_Q, MAX_Q);
    if !matches!(band.kind.as_str(), "PK" | "LSC" | "HSC") {
        return base;
    }
    let gain = finite_or(band.gain, 0.0);
    let magnitude = gain.abs();
    if magnitude < 0.001 || q_mode == QMode::Constant {
        return base;
    }
    let scale = match q_mode {
        QMode::Constant => 1.0,
        QMode::Proportional => {
            (magnitude / Q_MODE_PROPORTIONAL_REFERENCE_DB).max(Q_MODE_MIN_SCALE)
        }
        QMode::Asymmetric => {
            if gain < 0.0 {
                (magnitude / Q_MODE_ASYMMETRIC_CUT_REFERENCE_DB).max(Q_MODE_MIN_SCALE)
            } else {
                1.0
            }
        }
    };
    clamp(base * scale, MIN_Q, MAX_Q)
}

pub fn biquad_coefficients(band: &Band, sample_rate: f64) -> Biquad {
    biquad_coefficients_with_q_mode(band, QMode::Constant, sample_rate)
}

pub fn biquad_coefficients_with_q_mode(
    band: &Band,
    q_mode: QMode,
    sample_rate: f64,
) -> Biquad {
    let kind = match band.kind.as_str() {
        "PK" => "PEAKING",
        "LSC" => "LOW_SHELF",
        "HSC" => "HIGH_SHELF",
        "LPQ" => "LOW_PASS",
        "HPQ" => "HIGH_PASS",
        "BP" => "BAND_PASS",
        "NO" => "NOTCH",
        "AP" => "ALL_PASS",
        _ => "PEAKING",
    };
    let shelf = kind == "LOW_SHELF" || kind == "HIGH_SHELF";
    let is_peak_or_shelf = kind == "PEAKING" || shelf;
    let a = 10.0f64.powf(band.gain / if is_peak_or_shelf { 40.0 } else { 20.0 });
    let omega = 2.0 * std::f64::consts::PI * band.frequency / sample_rate.max(1.0);
    let sn = omega.sin();
    let cs = omega.cos();
    let q = effective_q(band, q_mode);
    let alpha = sn / (2.0 * q.max(1e-9));
    let beta = 2.0 * a.sqrt() * alpha;
    let (b0, b1, b2, a0, a1, a2) = match kind {
        "LOW_PASS" => ((1.0 - cs) / 2.0, 1.0 - cs, (1.0 - cs) / 2.0, 1.0 + alpha, -2.0 * cs, 1.0 - alpha),
        "HIGH_PASS" => ((1.0 + cs) / 2.0, -(1.0 + cs), (1.0 + cs) / 2.0, 1.0 + alpha, -2.0 * cs, 1.0 - alpha),
        "BAND_PASS" => (alpha, 0.0, -alpha, 1.0 + alpha, -2.0 * cs, 1.0 - alpha),
        "NOTCH" => (1.0, -2.0 * cs, 1.0, 1.0 + alpha, -2.0 * cs, 1.0 - alpha),
        "ALL_PASS" => (1.0 - alpha, -2.0 * cs, 1.0 + alpha, 1.0 + alpha, -2.0 * cs, 1.0 - alpha),
        "PEAKING" => (1.0 + alpha * a, -2.0 * cs, 1.0 - alpha * a, 1.0 + alpha / a, -2.0 * cs, 1.0 - alpha / a),
        "LOW_SHELF" => (
            a * ((a + 1.0) - (a - 1.0) * cs + beta),
            2.0 * a * ((a - 1.0) - (a + 1.0) * cs),
            a * ((a + 1.0) - (a - 1.0) * cs - beta),
            (a + 1.0) + (a - 1.0) * cs + beta,
            -2.0 * ((a - 1.0) + (a + 1.0) * cs),
            (a + 1.0) + (a - 1.0) * cs - beta,
        ),
        "HIGH_SHELF" => (
            a * ((a + 1.0) + (a - 1.0) * cs + beta),
            -2.0 * a * ((a - 1.0) + (a + 1.0) * cs),
            a * ((a + 1.0) + (a - 1.0) * cs - beta),
            (a + 1.0) - (a - 1.0) * cs + beta,
            2.0 * ((a - 1.0) - (a + 1.0) * cs),
            (a + 1.0) - (a - 1.0) * cs - beta,
        ),
        _ => (1.0, 0.0, 0.0, 1.0, 0.0, 0.0),
    };
    Biquad { b0: b0 / a0, b1: b1 / a0, b2: b2 / a0, a1: a1 / a0, a2: a2 / a0 }
}

pub fn gain_at(coefficients: &Biquad, frequency: f64, sample_rate: f64) -> f64 {
    let omega = 2.0 * std::f64::consts::PI * frequency / sample_rate.max(1.0);
    let sn = (omega / 2.0).sin();
    let phi = sn * sn;
    let Biquad { b0, b1, b2, a1, a2 } = *coefficients;
    let numerator = (b0 + b1 + b2).powi(2)
        - 4.0 * (b0 * b1 + 4.0 * b0 * b2 + b1 * b2) * phi
        + 16.0 * b0 * b2 * phi * phi;
    let denominator = (1.0 + a1 + a2).powi(2)
        - 4.0 * (a1 + 4.0 * a2 + a1 * a2) * phi
        + 16.0 * a2 * phi * phi;
    if numerator <= 0.0 && denominator <= 0.0 {
        return f64::NAN;
    }
    if numerator <= 0.0 {
        return f64::NEG_INFINITY;
    }
    if denominator <= 0.0 {
        return f64::INFINITY;
    }
    10.0 * numerator.log10() - 10.0 * denominator.log10()
}

pub fn response_at(band: &Band, frequency: f64, sample_rate: f64) -> f64 {
    if !band.enabled {
        return 0.0;
    }
    gain_at(&biquad_coefficients(band, sample_rate), frequency, sample_rate)
}

pub fn response_curve(state: &EqState, sample_rate: f64, points: usize) -> Vec<f64> {
    if state.curve_mode == CurveMode::Clamped {
        return clamped_response_curve(state, points);
    }
    let points = points.clamp(2, 16384);
    let mut result = vec![0.0; points];
    if state.bypass {
        return result;
    }
    let coefficients: Vec<Biquad> = state
        .bands
        .iter()
        .filter(|band| band.enabled)
        .map(|band| biquad_coefficients_with_q_mode(band, state.q_mode, sample_rate))
        .collect();
    let ratio = MAX_FREQUENCY / MIN_FREQUENCY;
    for index in 0..points {
        let frequency = MIN_FREQUENCY * ratio.powf(index as f64 / (points - 1) as f64);
        let mut gain = state.preamp;
        for coefficient in &coefficients {
            gain += gain_at(coefficient, frequency, sample_rate);
        }
        result[index] = gain;
    }
    result
}

#[derive(Clone, Debug)]
pub struct EqImportResult {
    pub state: EqState,
    pub ignored_lines: usize,
}

fn numeric_prefix(text: &str) -> String {
    let normalized = text.trim().replace(',', ".");
    let chars: Vec<char> = normalized.chars().collect();
    let mut out = String::new();
    let mut i = 0usize;
    if i < chars.len() && (chars[i] == '+' || chars[i] == '-') {
        out.push(chars[i]);
        i += 1;
    }
    let mut seen_dot = false;
    while i < chars.len() {
        let c = chars[i];
        if c.is_ascii_digit() {
            out.push(c);
            i += 1;
        } else if c == '.' && !seen_dot {
            seen_dot = true;
            out.push(c);
            i += 1;
        } else if (c == 'e' || c == 'E') && !out.is_empty() {
            out.push(c);
            i += 1;
            if i < chars.len() && (chars[i] == '+' || chars[i] == '-') {
                out.push(chars[i]);
                i += 1;
            }
        } else {
            break;
        }
    }
    out
}

fn parse_number_token(text: &str) -> Option<f64> {
    let prefix = numeric_prefix(text);
    if prefix.is_empty() || prefix == "." || prefix == "+" || prefix == "-" {
        return None;
    }
    prefix.parse::<f64>().ok().filter(|value| value.is_finite())
}

fn parse_frequency_token(text: &str) -> Option<f64> {
    let prefix = numeric_prefix(text);
    let value = prefix.parse::<f64>().ok().filter(|value| value.is_finite())?;
    if prefix.len() >= 5 && !prefix.contains('e') && !prefix.contains('E') {
        let bytes = prefix.as_bytes();
        if bytes[bytes.len() - 4] == b'.' {
            return Some(value * 1000.0);
        }
    }
    Some(value)
}

fn parse_flag_token(text: &str) -> bool {
    matches!(text.trim().to_ascii_lowercase().as_str(), "1" | "true" | "yes" | "on")
}

fn bw_to_q(bandwidth_octaves: f64) -> f64 {
    let bw = bandwidth_octaves.abs().clamp(0.05, 10.0);
    let two = 2.0f64.powf(bw);
    let q = two.sqrt() / (two - 1.0);
    if q.is_finite() { q.clamp(MIN_Q, MAX_Q) } else { 1.0 }
}

fn shelf_q_from_s(slope_s: f64, gain_db: f64) -> f64 {
    let a = 10.0f64.powf(gain_db / 40.0);
    let s = slope_s.max(0.02);
    let term = (a + 1.0 / a) * (1.0 / s - 1.0) + 2.0;
    if term <= 1e-9 || !term.is_finite() {
        return 0.7071;
    }
    (1.0 / term.sqrt()).clamp(MIN_Q, MAX_Q)
}

fn shelf_s_from_q(q: f64, gain_db: f64) -> f64 {
    let a = 10.0f64.powf(gain_db / 40.0);
    let denom = (a + 1.0 / a).max(1e-9);
    let s = 1.0 / ((1.0 / (q * q) - 2.0) / denom + 1.0);
    if s.is_finite() && s > 0.02 { s } else { 0.9 }
}

fn map_filter_kind(token: &str) -> Option<&'static str> {
    let upper = token.trim().to_ascii_uppercase();
    match upper.as_str() {
        "PK" | "PEQ" | "MODAL" | "PEAKING" => Some("PK"),
        "LP" | "LPQ" | "LOWPASS" | "LOW_PASS" | "BWLP" | "LRLP" => Some("LPQ"),
        "HP" | "HPQ" | "HIGHPASS" | "HIGH_PASS" | "BWHP" | "LRHP" => Some("HPQ"),
        "BP" | "BANDPASS" | "BAND_PASS" => Some("BP"),
        "LS" | "LSC" | "LSQ" | "LSCQ" | "LOWSHELF" | "LOW_SHELF" => Some("LSC"),
        "HS" | "HSC" | "HSQ" | "HSCQ" | "HIGHSHELF" | "HIGH_SHELF" => Some("HSC"),
        "NO" | "NOTCH" => Some("NO"),
        "AP" | "ALLPASS" | "ALL_PASS" => Some("AP"),
        _ => None,
    }
}

fn peace_filter_kind(id: i32) -> &'static str {
    match id {
        1 | 10 | 12 => "LPQ",
        2 | 11 => "HPQ",
        3 => "BP",
        4 | 8 | 14 => "LSC",
        5 | 9 | 15 => "HSC",
        6 => "NO",
        16 => "AP",
        _ => "PK",
    }
}

fn graphic_q_for_neighbors(nodes: &[(f64, f64)], index: usize) -> f64 {
    let len = nodes.len();
    if len <= 1 {
        return 1.41;
    }
    let bandwidth = if index > 0 && index + 1 < len {
        ((nodes[index + 1].0 / nodes[index - 1].0).log2() / 2.0).abs()
    } else if index == 0 {
        (nodes[1].0 / nodes[0].0).log2().abs()
    } else {
        (nodes[len - 1].0 / nodes[len - 2].0).log2().abs()
    };
    bw_to_q(bandwidth.clamp(0.1, 4.0))
}

fn graphic_nodes_to_bands(mut nodes: Vec<(f64, f64)>) -> Vec<Band> {
    nodes.retain(|(frequency, gain)| frequency.is_finite() && gain.is_finite() && *frequency > 0.0);
    for (frequency, gain) in &mut nodes {
        *frequency = clamp(*frequency, MIN_FREQUENCY, MAX_FREQUENCY);
        *gain = clamp(*gain, -MAX_GAIN, MAX_GAIN);
    }
    nodes.sort_by(|a, b| a.0.total_cmp(&b.0));
    let mut merged: Vec<(f64, f64)> = Vec::new();
    for (frequency, gain) in nodes {
        if let Some(last) = merged.last_mut() {
            if (last.0 - frequency).abs() < 1e-6 {
                last.1 = gain;
                continue;
            }
        }
        merged.push((frequency, gain));
    }
    let mut bands = Vec::with_capacity(merged.len());
    for (index, (frequency, gain)) in merged.iter().enumerate() {
        let q = graphic_q_for_neighbors(&merged, index);
        bands.push(Band::new("PK", *frequency, *gain, q));
    }
    bands
}

fn parse_apo_filter(params: &str) -> Option<Band> {
    let normalized = params.replace(',', ".");
    let tokens: Vec<&str> = normalized.split_whitespace().collect();
    if tokens.len() < 3 {
        return None;
    }
    let enabled = match tokens[0].to_ascii_uppercase().as_str() {
        "ON" => true,
        "OFF" => false,
        _ => return None,
    };
    let raw_type = tokens[1].to_ascii_uppercase();
    let kind = map_filter_kind(&raw_type)?;
    let mut index = 2usize;
    let mut slope: Option<f64> = None;
    if index < tokens.len() {
        let lower = tokens[index].to_ascii_lowercase();
        if lower.ends_with("db") {
            if let Some(value) = parse_number_token(tokens[index]) {
                slope = Some(value);
                index += 1;
            }
        } else if index + 1 < tokens.len() && tokens[index + 1].eq_ignore_ascii_case("db") {
            if let Some(value) = parse_number_token(tokens[index]) {
                slope = Some(value);
                index += 2;
            }
        }
    }
    let mut frequency: Option<f64> = None;
    let mut gain = 0.0f64;
    let mut q: Option<f64> = None;
    let mut bandwidth: Option<f64> = None;
    while index < tokens.len() {
        match tokens[index].to_ascii_lowercase().as_str() {
            "fc" => {
                if index + 1 >= tokens.len() {
                    break;
                }
                frequency = parse_frequency_token(tokens[index + 1]);
                index += 2;
                if index < tokens.len() && tokens[index].eq_ignore_ascii_case("hz") {
                    index += 1;
                }
            }
            "gain" => {
                if index + 1 >= tokens.len() {
                    break;
                }
                gain = parse_number_token(tokens[index + 1]).unwrap_or(0.0);
                index += 2;
                if index < tokens.len() && tokens[index].eq_ignore_ascii_case("db") {
                    index += 1;
                }
            }
            "q" => {
                if index + 1 >= tokens.len() {
                    break;
                }
                q = parse_number_token(tokens[index + 1]);
                index += 2;
            }
            "bw" => {
                if index + 1 >= tokens.len() {
                    break;
                }
                bandwidth = parse_number_token(tokens[index + 1]);
                index += 2;
                if index < tokens.len() && tokens[index].eq_ignore_ascii_case("oct") {
                    index += 1;
                }
            }
            _ => {
                index += 1;
            }
        }
    }
    let mut frequency = frequency?;
    gain = clamp(gain, -MAX_GAIN, MAX_GAIN);
    let q_final = if matches!(kind, "LSC" | "HSC") {
        let (q_value, s_value) = if let Some(q_input) = q {
            let q_value = clamp(q_input, MIN_Q, MAX_Q);
            (q_value, shelf_s_from_q(q_value, gain))
        } else if let Some(slope_db) = slope {
            let s_value = (slope_db / 12.0).clamp(0.05, 4.0);
            (shelf_q_from_s(s_value, gain), s_value)
        } else {
            let s_value = 0.9;
            (shelf_q_from_s(s_value, gain), s_value)
        };
        if !raw_type.ends_with('C') {
            let factor = 10.0f64.powf((gain.abs() / 80.0 / s_value.max(0.05)).min(2.0));
            frequency = if kind == "LSC" { frequency * factor } else { frequency / factor };
        }
        q_value
    } else if let Some(q_input) = q {
        q_input
    } else if let Some(bw) = bandwidth {
        bw_to_q(bw)
    } else {
        match kind {
            "LPQ" | "HPQ" | "BP" => std::f64::consts::FRAC_1_SQRT_2,
            "NO" => 30.0,
            "AP" => 0.707,
            _ => 1.0,
        }
    };
    let mut band = Band::new(
        kind,
        clamp(frequency, MIN_FREQUENCY, MAX_FREQUENCY),
        gain,
        clamp(q_final, MIN_Q, MAX_Q),
    );
    band.enabled = enabled;
    Some(band)
}

fn parse_graphic_eq_nodes(params: &str) -> Vec<(f64, f64)> {
    let normalized = if params.contains('.') {
        params.to_string()
    } else {
        params.replace(',', ".")
    };
    let mut numbers: Vec<f64> = Vec::new();
    let mut current = String::new();
    let flush = |current: &mut String, numbers: &mut Vec<f64>| {
        if !current.is_empty() {
            if let Ok(value) = current.parse::<f64>() {
                if value.is_finite() {
                    numbers.push(value);
                }
            }
            current.clear();
        }
    };
    for ch in normalized.chars() {
        if (ch == '-' || ch == '+') && !current.is_empty() && !current.ends_with('e') && !current.ends_with('E') {
            flush(&mut current, &mut numbers);
            current.push(ch);
        } else if ch.is_ascii_digit() || ch == '.' || ch == '-' || ch == '+' || ch == 'e' || ch == 'E' {
            current.push(ch);
        } else {
            flush(&mut current, &mut numbers);
        }
    }
    flush(&mut current, &mut numbers);
    let mut nodes = Vec::new();
    let mut index = 0usize;
    while index + 1 < numbers.len() {
        nodes.push((numbers[index], numbers[index + 1]));
        index += 2;
    }
    nodes
}

fn parse_apo_text(text: &str) -> Result<EqImportResult, String> {
    let mut preamp = 0.0f64;
    let mut bands: Vec<Band> = Vec::new();
    let mut graphic_nodes: Vec<(f64, f64)> = Vec::new();
    let mut ignored_lines = 0usize;
    let mut current_channel: Option<String> = None;
    for raw_line in text.lines() {
        let line = raw_line.trim();
        if line.is_empty() || line.starts_with('#') || line.starts_with(';') {
            continue;
        }
        let line = line.split('#').next().unwrap_or(line).trim();
        if line.is_empty() {
            continue;
        }
        let Some((command, params)) = line.split_once(':') else {
            ignored_lines += 1;
            continue;
        };
        let command = command.trim().to_ascii_lowercase();
        if command == "preamp" {
            if let Some(value) = parse_number_token(params) {
                preamp += value;
            } else {
                ignored_lines += 1;
            }
        } else if command == "channel" {
            current_channel = clean_channel(Some(params.trim()));
        } else if command.starts_with("filter") {
            match parse_apo_filter(params) {
                Some(mut band) => {
                    band.channel = current_channel.clone();
                    bands.push(band);
                }
                None => ignored_lines += 1,
            }
        } else if command == "graphiceq" {
            let nodes = parse_graphic_eq_nodes(params);
            if nodes.is_empty() {
                ignored_lines += 1;
            } else {
                graphic_nodes.extend(nodes);
            }
        } else {
            ignored_lines += 1;
        }
    }
    let mut curve_mode = CurveMode::Biquad;
    if !graphic_nodes.is_empty() {
        for band in bands.iter().filter(|band| band.enabled) {
            graphic_nodes.push((band.frequency, band.gain));
        }
        bands = graphic_nodes_to_bands(graphic_nodes);
        curve_mode = CurveMode::Clamped;
    }
    let state = EqState {
        version: 1,
        preamp: clamp(preamp, -MAX_PREAMP, MAX_PREAMP),
        bypass: false,
        range: 12,
        bands,
        curve_mode,
        q_mode: QMode::Constant,
    };
    if state.bands.is_empty() && state.preamp.abs() < 1e-9 {
        return Err("No Equalizer APO filter, GraphicEQ, or Preamp data was found in the file.".to_string());
    }
    Ok(EqImportResult { state, ignored_lines })
}

fn looks_like_peace(text: &str) -> bool {
    text.lines().any(|line| {
        let trimmed = line.trim();
        if trimmed.len() < 2 || !trimmed.starts_with('[') || !trimmed.ends_with(']') {
            return false;
        }
        let name = trimmed[1..trimmed.len() - 1].trim().to_ascii_lowercase();
        matches!(name.as_str(), "general" | "frequencies" | "gains" | "qualities" | "filters" | "disabled")
            || name.starts_with("frequencies")
    })
}

fn peace_section_value(sections: &HashMap<String, Vec<(String, String)>>, section: &str, key: &str) -> Option<String> {
    sections
        .get(section)
        .and_then(|entries| entries.iter().rev().find(|(entry_key, _)| entry_key == key).map(|(_, value)| value.clone()))
}

fn parse_peace_text(text: &str) -> Result<EqImportResult, String> {
    let mut sections: HashMap<String, Vec<(String, String)>> = HashMap::new();
    let mut current = String::new();
    for raw_line in text.lines() {
        let mut line = raw_line.trim();
        if line.is_empty() || line.starts_with(';') || line.starts_with('#') {
            continue;
        }
        if let Some(comment) = line.find(';') {
            line = line[..comment].trim_end();
        }
        if line.is_empty() {
            continue;
        }
        if line.starts_with('[') && line.ends_with(']') {
            current = line[1..line.len() - 1].trim().to_ascii_lowercase();
            continue;
        }
        if current.is_empty() {
            continue;
        }
        if let Some((key, value)) = line.split_once('=') {
            sections
                .entry(current.clone())
                .or_default()
                .push((key.trim().to_ascii_lowercase(), value.trim().to_string()));
        }
    }
    let preamp = sections
        .get("general")
        .and_then(|entries| entries.iter().find(|(key, _)| key == "preamp"))
        .and_then(|(_, value)| parse_number_token(value))
        .unwrap_or(0.0);
    let graphic_eq = sections
        .get("general")
        .and_then(|entries| entries.iter().find(|(key, _)| key == "graphiceq"))
        .map(|(_, value)| parse_flag_token(value))
        .unwrap_or(false);
    let has_base_frequencies = sections
        .get("frequencies")
        .map(|entries| entries.iter().any(|(key, _)| key.starts_with("frequency")))
        .unwrap_or(false);
    let suffix = if has_base_frequencies {
        String::new()
    } else {
        sections
            .keys()
            .find_map(|name| {
                if let Some(rest) = name.strip_prefix("frequencies") {
                    if !rest.is_empty() && rest.chars().all(|c| c.is_ascii_digit()) {
                        return Some(rest.to_string());
                    }
                }
                None
            })
            .unwrap_or_default()
    };
    let frequencies_section = format!("frequencies{suffix}");
    let gains_section = format!("gains{suffix}");
    let qualities_section = format!("qualities{suffix}");
    let filters_section = format!("filters{suffix}");
    let disabled_section = format!("disabled{suffix}");
    let mut bands: Vec<Band> = Vec::new();
    let mut graphic_nodes: Vec<(f64, f64)> = Vec::new();
    for index in 1..=256 {
        let Some(frequency_text) = peace_section_value(&sections, &frequencies_section, &format!("frequency{}", index)) else {
            continue;
        };
        let Some(frequency) = parse_number_token(&frequency_text) else {
            continue;
        };
        let frequency = clamp(frequency, MIN_FREQUENCY, MAX_FREQUENCY);
        let gain = peace_section_value(&sections, &gains_section, &format!("gain{}", index))
            .and_then(|value| parse_number_token(&value))
            .unwrap_or(0.0);
        let gain = clamp(gain, -MAX_GAIN, MAX_GAIN);
        let q = peace_section_value(&sections, &qualities_section, &format!("quality{}", index))
            .and_then(|value| parse_number_token(&value))
            .unwrap_or(1.41);
        let q = clamp(q, MIN_Q, MAX_Q);
        let disabled = peace_section_value(&sections, &disabled_section, &format!("disabled{}", index))
            .map(|value| parse_flag_token(&value))
            .unwrap_or(false);
        if graphic_eq {
            if !disabled {
                graphic_nodes.push((frequency, gain));
            }
            continue;
        }
        let filter_id = peace_section_value(&sections, &filters_section, &format!("filter{}", index))
            .and_then(|value| parse_number_token(&value))
            .map(|value| value.round() as i32)
            .unwrap_or(0);
        let kind = peace_filter_kind(filter_id);
        let mut band = Band::new(kind, frequency, gain, q);
        band.enabled = !disabled;
        bands.push(band);
    }
    let curve_mode = if graphic_eq {
        bands = graphic_nodes_to_bands(graphic_nodes);
        CurveMode::Clamped
    } else {
        CurveMode::Biquad
    };
    let state = EqState {
        version: 1,
        preamp: clamp(preamp, -MAX_PREAMP, MAX_PREAMP),
        bypass: false,
        range: 12,
        bands,
        curve_mode,
        q_mode: QMode::Constant,
    };
    if state.bands.is_empty() && state.preamp.abs() < 1e-9 {
        return Err("No Peace Equalizer bands were found in the file.".to_string());
    }
    Ok(EqImportResult { state, ignored_lines: 0 })
}

pub fn import_eq_curve(text: &str) -> Result<EqImportResult, String> {
    let cleaned = text.trim_start_matches('\u{feff}');
    if looks_like_peace(cleaned) {
        parse_peace_text(cleaned)
    } else {
        parse_apo_text(cleaned)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn config_syntax_and_presets() {
        let state = EqState {
            version: 1,
            preamp: -3.0,
            bypass: false,
            range: 12,
            bands: vec![Band::new("PK", 1234.567, -4.25, 2.345)],
            curve_mode: CurveMode::Biquad,
            q_mode: QMode::Constant,
        };
        let config = generate_config(&state);
        assert!(config.contains("Preamp: -3\r\n"));
        assert!(config.contains("Filter 1: ON PK Fc 1234.57 Hz Gain -4.25 dB Q 2.345\r\n"));
        assert!(config.starts_with("# Lyra EQ\r\n"));
        let bypass = EqState { bypass: true, ..state.clone() };
        assert!(!generate_config(&bypass).contains("Filter:"));
        assert_eq!(preset_bands("flat").len(), 0);
        assert_eq!(preset_bands("bass").len(), 2);
    }

    #[test]
    fn gain_preserves_three_decimals_in_export_and_import() {
        let state = EqState {
            bands: vec![Band::new("PK", 1000.0, 1.234, 1.0)],
            ..EqState::default()
        };
        assert!(generate_config(&state).contains("Gain 1.234 dB"));
        let imported = import_eq_curve("Filter 1: ON PK Fc 1000 Hz Gain 1.234 dB Q 1\n").expect("import gain");
        assert!((imported.state.bands[0].gain - 1.234).abs() < 1e-9);
    }

    #[test]
    fn frequencies_below_20hz_are_accepted() {
        let raw = serde_json::json!({
            "bands": [
                {"type": "PK", "frequency": 10.0, "gain": 3.0, "q": 1.0}
            ]
        });
        let state = EqState::normalize_from_value(&raw);
        assert_eq!(state.bands[0].frequency, 10.0);

        let band = Band::new("PK", 5.0, 6.0, 2.0);
        assert!((response_at(&band, 5.0, 48000.0) - 6.0).abs() < 1e-6);
        let export_state = EqState {
            bands: vec![Band::new("PK", 10.0, 6.0, 1.0)],
            ..EqState::default()
        };
        assert!(generate_config(&export_state).contains("Filter 1: ON PK Fc 10 Hz Gain 6 dB Q 1\r\n"));
        let imported = import_eq_curve("Filter 1: ON PK Fc 10 Hz Gain 3 dB Q 1.0\n").expect("import low band");
        assert_eq!(imported.state.bands[0].frequency, 10.0);
        let curve = response_curve(&export_state, 48000.0, 600);
        assert!(curve.iter().all(|value| value.is_finite()));
    }

    #[test]
    fn q_modes_transform_effective_q_and_persist() {
        let boost = Band::new("PK", 1000.0, 12.0, 2.0);
        assert_eq!(effective_q(&boost, QMode::Constant), 2.0);
        assert_eq!(effective_q(&boost, QMode::Proportional), 4.0);
        assert_eq!(effective_q(&boost, QMode::Asymmetric), 2.0);

        let cut = Band::new("PK", 1000.0, -12.0, 2.0);
        assert_eq!(effective_q(&cut, QMode::Constant), 2.0);
        assert_eq!(effective_q(&cut, QMode::Proportional), 4.0);
        assert_eq!(effective_q(&cut, QMode::Asymmetric), 8.0);

        let shallow_cut = Band::new("PK", 1000.0, -1.0, 2.0);
        assert!((effective_q(&shallow_cut, QMode::Asymmetric) - 2.0 / 3.0).abs() < 1e-9);
        let low_gain = Band::new("PK", 1000.0, 1.0, 2.0);
        assert_eq!(effective_q(&low_gain, QMode::Proportional), 0.5);

        let lowpass = Band::new("LPQ", 1000.0, 12.0, 2.0);
        assert_eq!(effective_q(&lowpass, QMode::Proportional), 2.0);

        let state = EqState::normalize_from_value(&serde_json::json!({"qMode": "asymmetric"}));
        assert_eq!(state.q_mode, QMode::Asymmetric);
        let serialized = serde_json::to_string(&state).unwrap();
        assert!(serialized.contains("asymmetric"));
        assert_eq!(EqState::from_json_str(&serialized).q_mode, QMode::Asymmetric);
        let defaulted = EqState::normalize_from_value(&serde_json::json!({"bands": []}));
        assert_eq!(defaulted.q_mode, QMode::Constant);
    }

    #[test]
    fn q_mode_changes_exported_filter_q_and_response() {
        let constant = EqState {
            version: 1,
            preamp: 0.0,
            bypass: false,
            range: 12,
            bands: vec![Band::new("PK", 1000.0, 12.0, 2.0)],
            curve_mode: CurveMode::Biquad,
            q_mode: QMode::Constant,
        };
        let proportional = EqState {
            q_mode: QMode::Proportional,
            ..constant.clone()
        };
        let asymmetric = EqState {
            q_mode: QMode::Asymmetric,
            ..constant.clone()
        };
        assert!(generate_config(&constant).contains("Filter 1: ON PK Fc 1000 Hz Gain 12 dB Q 2\r\n"));
        assert!(generate_config(&proportional).contains("Filter 1: ON PK Fc 1000 Hz Gain 12 dB Q 4\r\n"));
        assert!(generate_config(&asymmetric).contains("Filter 1: ON PK Fc 1000 Hz Gain 12 dB Q 2\r\n"));
        let cut = EqState {
            bands: vec![Band::new("PK", 1000.0, -12.0, 2.0)],
            ..asymmetric
        };
        assert!(generate_config(&cut).contains("Filter 1: ON PK Fc 1000 Hz Gain -12 dB Q 8\r\n"));

        let constant_curve = response_curve(&constant, 48000.0, 512);
        let proportional_curve = response_curve(&proportional, 48000.0, 512);
        let difference = constant_curve
            .iter()
            .zip(proportional_curve.iter())
            .map(|(a, b)| (a - b).abs())
            .fold(0.0, f64::max);
        assert!(difference > 0.05, "expected Q mode to change response, got {difference}");
    }

    #[test]
    fn response_matches_rbj_prototypes() {
        let pk = Band::new("PK", 1000.0, 6.0, 2.0);
        assert!((response_at(&pk, 1000.0, 48000.0) - 6.0).abs() < 1e-9);
        let lp = Band::new("LPQ", 1000.0, 0.0, std::f64::consts::FRAC_1_SQRT_2);
        assert!((response_at(&lp, 1000.0, 48000.0) + 3.0102999566).abs() < 1e-6);
        let ap = Band::new("AP", 1000.0, 0.0, 0.707);
        assert!(response_at(&ap, 1000.0, 48000.0).abs() < 1e-9);
    }

    #[test]
    fn normalization_clamps_and_deduplicates() {
        let raw = serde_json::json!({
            "preamp": 500,
            "range": 99,
            "bands": [
                {"id": "dup", "type": "NOPE", "frequency": -1, "gain": 100, "q": 0},
                {"id": "dup", "type": "LSC", "frequency": "500", "gain": 3, "q": "0.7"}
            ]
        });
        let state = EqState::normalize_from_value(&raw);
        assert_eq!(state.preamp, 30.0);
        assert_eq!(state.range, 12);
        assert_eq!(state.bands[0].kind, "PK");
        assert_eq!(state.bands[0].frequency, 1.0);
        assert_eq!(state.bands[0].gain, 60.0);
        assert_eq!(state.bands[0].q, 0.01);
        assert_ne!(state.bands[0].id, state.bands[1].id);
        assert_eq!(state.bands[1].frequency, 500.0);
    }

    #[test]
    fn imports_equalizer_apo_configs_and_graphic_eq() {
        let text = "\u{feff}# exported curve\r\nPreamp: -6.5 dB\r\nFilter: ON PK Fc 100 Hz Gain 3.5 dB Q 1.41\r\nFilter: ON LSC Fc 80 Hz Gain 4 dB Q 0.7\r\nFilter 2: ON HPQ Fc 30 Hz Q 0.707\r\nFilter: OFF NO Fc 1000 Hz Q 8\r\nDevice: all\r\nInclude: other.txt\r\n";
        let imported = import_eq_curve(text).expect("import apo");
        assert_eq!(imported.state.preamp, -6.5);
        assert_eq!(imported.state.curve_mode, CurveMode::Biquad);
        assert_eq!(imported.state.bands.len(), 4);
        assert_eq!(imported.state.bands[0].kind, "PK");
        assert!((imported.state.bands[0].frequency - 100.0).abs() < 1e-9);
        assert_eq!(imported.state.bands[1].kind, "LSC");
        assert_eq!(imported.state.bands[2].kind, "HPQ");
        assert_eq!(imported.state.bands[2].frequency, 30.0);
        assert_eq!(imported.state.bands[3].kind, "NO");
        assert!(!imported.state.bands[3].enabled);
        assert_eq!(imported.ignored_lines, 2);

        let graphic = import_eq_curve("Preamp: -2 dB\nGraphicEQ: 20 -3; 100 2; 1000 -1.5; 20000 0\n").expect("graphic");
        assert_eq!(graphic.state.curve_mode, CurveMode::Clamped);
        assert_eq!(graphic.state.bands.len(), 4);
        assert_eq!(graphic.state.bands[1].frequency, 100.0);
        assert_eq!(graphic.state.bands[1].gain, 2.0);
        let config = generate_config(&graphic.state);
        assert!(config.contains("GraphicEQ: 1 0; 20 -3; 100 2; 1000 -1.5; 20000 0\r\n"));
    }

    #[test]
    fn imports_peace_presets_with_filter_types_and_disabled_bands() {
        let text = "[General]\nDescription=Test\nPreAmp=-4.5\n\n[Frequencies]\nFrequency1=100\nFrequency2=1000\nFrequency3=8000\n\n[Gains]\nGain1=5\nGain2=-2\nGain3=3\n\n[Qualities]\nQuality1=0.7\nQuality2=2.5\nQuality3=0.7\n\n[Filters]\nFilter2=6\nFilter3=5\n\n[Disabled]\nDisabled3=1\n";
        let imported = import_eq_curve(text).expect("peace");
        assert_eq!(imported.state.preamp, -4.5);
        assert_eq!(imported.state.curve_mode, CurveMode::Biquad);
        assert_eq!(imported.state.bands.len(), 3);
        assert_eq!(imported.state.bands[0].kind, "PK");
        assert_eq!(imported.state.bands[1].kind, "NO");
        assert_eq!(imported.state.bands[2].kind, "HSC");
        assert!(!imported.state.bands[2].enabled);

        let graphic = "[General]\nPreAmp=-1\nGraphicEQ=1\n[Frequencies]\nFrequency1=20\nFrequency2=100\nFrequency3=20000\n[Gains]\nGain1=1\nGain2=3\nGain3=-1\n";
        let imported = import_eq_curve(graphic).expect("peace graphic");
        assert_eq!(imported.state.curve_mode, CurveMode::Clamped);
        assert_eq!(imported.state.bands.len(), 3);
        assert_eq!(imported.state.bands[1].gain, 3.0);
    }

    #[test]
    fn imports_peq_curve_with_mixed_filter_types_and_channel_lines() {
        let text = "Preamp: -14.37\nFilter 1: ON LSC Fc 23 Hz Gain 2.66 dB Q 0.71\nFilter 2: ON LSC Fc 41 Hz Gain 2.67 dB Q 0.71\nFilter 3: ON LSC Fc 98 Hz Gain 4.33 dB Q 0.71\nFilter 4: ON PK Fc 500 Hz Gain 0.31 dB Q 1.82\nFilter 5: ON PK Fc 1000 Hz Gain -0.25 dB Q 4.75\nFilter 6: ON PK Fc 1210 Hz Gain -1 dB Q 1.54\nFilter 7: ON PK Fc 1600 Hz Gain 2.35 dB Q 1.4\nFilter 8: ON PK Fc 2325 Hz Gain 0.21 dB Q 9.25\nFilter 9: ON PK Fc 2729 Hz Gain -0.5 dB Q 1.6\nFilter 10: ON PK Fc 3250 Hz Gain -0.57 dB Q 6.75\nFilter 11: ON PK Fc 5339 Hz Gain -2.01 dB Q 7\nFilter 12: ON PK Fc 6350 Hz Gain 0.21 dB Q 9\nFilter 13: ON PK Fc 7425 Hz Gain -1 dB Q 12.68\nFilter 14: ON PK Fc 11600 Hz Gain -1.25 dB Q 12\nChannel: L\nFilter 15: ON PK Fc 20 Hz Gain -1.11 dB Q 5\nChannel: R\nFilter 16: ON LSC Fc 75 Hz Gain 2.03 dB Q 0.71\n";
        let imported = import_eq_curve(text).expect("paste example");
        assert_eq!(imported.state.preamp, -14.37);
        assert_eq!(imported.state.curve_mode, CurveMode::Biquad);
        assert_eq!(imported.state.bands.len(), 16);
        assert_eq!(imported.state.bands[0].kind, "LSC");
        assert!((imported.state.bands[0].frequency - 23.0).abs() < 1e-9);
        assert!((imported.state.bands[0].gain - 2.66).abs() < 1e-9);
        assert_eq!(imported.state.bands[3].kind, "PK");
        assert!((imported.state.bands[3].frequency - 500.0).abs() < 1e-9);
        assert!((imported.state.bands[3].q - 1.82).abs() < 1e-9);
        assert_eq!(imported.state.bands[15].kind, "LSC");
        assert_eq!(imported.state.bands[14].channel.as_deref(), Some("L"));
        assert_eq!(imported.state.bands[15].channel.as_deref(), Some("R"));
        assert_eq!(imported.ignored_lines, 0);
        let config = generate_curve_config(&imported.state);
        assert!(config.starts_with("Preamp: -14.37\r\n"));
        assert!(config.contains("Filter 1: ON LSC Fc 23 Hz Gain 2.66 dB Q 0.71\r\n"));
        assert!(config.contains("Filter 4: ON PK Fc 500 Hz Gain 0.31 dB Q 1.82\r\n"));
        assert!(config.contains("Channel: L\r\nFilter 15: ON PK Fc 20 Hz Gain -1.11 dB Q 5\r\n"));
        assert!(config.contains("Channel: R\r\nFilter 16: ON LSC Fc 75 Hz Gain 2.03 dB Q 0.71\r\n"));
        assert!(!config.contains("GraphicEQ:"));
    }

    #[test]
    fn clamped_curve_clamps_segments_between_adjacent_points() {
        let state = EqState {
            version: 1,
            preamp: 0.0,
            bypass: false,
            range: 12,
            curve_mode: CurveMode::Clamped,
            q_mode: QMode::Constant,
            bands: vec![
                Band::new("PK", 1000.0, 6.0, 1.0),
                Band::new("PK", 100.0, 2.0, 1.0),
                Band::new("PK", 10000.0, -3.0, 1.0),
            ],
        };
        let curve = response_curve(&state, 48000.0, 600);
        let at = |freq: f64| -> f64 {
            let ratio = MAX_FREQUENCY / MIN_FREQUENCY;
            let index = ((freq / MIN_FREQUENCY).ln() / ratio.ln() * 599.0).round() as usize;
            curve[index.min(599)]
        };
        assert!((at(100.0) - 2.0).abs() < 0.06);
        assert!((at(1000.0) - 6.0).abs() < 0.06);
        assert!((at(10000.0) + 3.0).abs() < 0.06);
        // Midpoint between 100 Hz (+2) and 1 kHz (+6) must stay inside the segment range.
        let mid_expected = 2.0 + 0.5 * (6.0 - 2.0);
        assert!((at(316.2277) - mid_expected).abs() < 0.06);
        // Graph edges return to 0 dB baseline; no bell overshoot.
        assert!(at(MIN_FREQUENCY).abs() < 0.06);
        assert!(at(20000.0).abs() < 0.06);
        assert!(curve.iter().all(|value| *value <= 6.06 && *value >= -3.06));
    }
}
