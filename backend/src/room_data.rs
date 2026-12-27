//! Room data model, materials, anthropometry and room acoustic metrics.
//! Deterministic and finite for any input.

use crate::dsp::{clean_zero, value_f64};
use serde::{Deserialize, Serialize};
use serde_json::Value;

pub const MIN_ROOM_DIMENSION_M: f64 = 1.5;
pub const MAX_ROOM_DIMENSION_M: f64 = 50.0;
pub const MIN_ROOM_HEIGHT_M: f64 = 1.5;
pub const MAX_ROOM_HEIGHT_M: f64 = 25.0;
pub const MIN_TEMPERATURE_C: f64 = 0.0;
pub const MAX_TEMPERATURE_C: f64 = 40.0;
pub const MIN_REFLECTION_ORDER: i32 = 0;
pub const MAX_REFLECTION_ORDER: i32 = 6;
pub const MIN_REFLECTION_TIME_MS: f64 = 20.0;
pub const MAX_REFLECTION_TIME_MS: f64 = 1000.0;

pub const HEAD_WIDTH_M: f64 = 0.155;
pub const EAR_TO_EAR_M: f64 = 0.175;
pub const HEAD_RADIUS_M: f64 = 0.0875;
pub const EAR_CANAL_LENGTH_M: f64 = 0.025;
pub const EAR_HEIGHT_M: f64 = 1.2;
pub const SPEAKER_HEIGHT_M: f64 = 1.2;
pub const BAND_CENTERS_HZ: [f64; 7] = [125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0];

const FEET_PER_METER: f64 = 1.0 / 0.3048;
const MIN_ABSORPTION: f64 = 0.001;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum UnitSystem {
    Metric,
    Imperial,
}

impl Default for UnitSystem {
    fn default() -> Self {
        UnitSystem::Metric
    }
}

impl UnitSystem {
    pub fn label(self) -> &'static str {
        match self {
            UnitSystem::Metric => "Metric (m, °C)",
            UnitSystem::Imperial => "Imperial (ft, °F)",
        }
    }

    pub fn key(self) -> &'static str {
        match self {
            UnitSystem::Metric => "metric",
            UnitSystem::Imperial => "imperial",
        }
    }

    pub fn parse(raw: &str) -> Self {
        if raw.eq_ignore_ascii_case("imperial")
            || raw.eq_ignore_ascii_case("ft")
            || raw.eq_ignore_ascii_case("feet")
        {
            UnitSystem::Imperial
        } else {
            UnitSystem::Metric
        }
    }

    fn length_factor(self) -> f64 {
        match self {
            UnitSystem::Metric => 1.0,
            UnitSystem::Imperial => FEET_PER_METER,
        }
    }

    pub fn length_symbol(self) -> &'static str {
        match self {
            UnitSystem::Metric => "m",
            UnitSystem::Imperial => "ft",
        }
    }

    pub fn area_symbol(self) -> &'static str {
        match self {
            UnitSystem::Metric => "m^2",
            UnitSystem::Imperial => "ft^2",
        }
    }

    pub fn volume_symbol(self) -> &'static str {
        match self {
            UnitSystem::Metric => "m^3",
            UnitSystem::Imperial => "ft^3",
        }
    }

    pub fn speed_symbol(self) -> &'static str {
        match self {
            UnitSystem::Metric => "m/s",
            UnitSystem::Imperial => "ft/s",
        }
    }

    pub fn temperature_symbol(self) -> &'static str {
        match self {
            UnitSystem::Metric => "°C",
            UnitSystem::Imperial => "°F",
        }
    }

    pub fn length_from_meters(self, meters: f64) -> f64 {
        meters * self.length_factor()
    }

    pub fn length_to_meters(self, value: f64) -> f64 {
        value / self.length_factor()
    }

    pub fn area_from_square_meters(self, square_meters: f64) -> f64 {
        let factor = self.length_factor();
        square_meters * factor * factor
    }

    pub fn volume_from_cubic_meters(self, cubic_meters: f64) -> f64 {
        let factor = self.length_factor();
        cubic_meters * factor * factor * factor
    }

    pub fn speed_from_meters_per_second(self, meters_per_second: f64) -> f64 {
        meters_per_second * self.length_factor()
    }

    pub fn temperature_from_celsius(self, celsius: f64) -> f64 {
        match self {
            UnitSystem::Metric => celsius,
            UnitSystem::Imperial => celsius * 9.0 / 5.0 + 32.0,
        }
    }

    pub fn temperature_to_celsius(self, temperature: f64) -> f64 {
        match self {
            UnitSystem::Metric => temperature,
            UnitSystem::Imperial => (temperature - 32.0) * 5.0 / 9.0,
        }
    }
}

const MAX_ABSORPTION: f64 = 0.99;

#[derive(Clone, Copy, Debug)]
pub struct Material {
    pub id: &'static str,
    pub label: &'static str,
    pub absorption: [f64; 7],
}

pub const MATERIALS: &[Material] = &[
    Material { id: "drywall", label: "Drywall (gypsum board)", absorption: [0.29, 0.10, 0.05, 0.04, 0.07, 0.09, 0.09] },
    Material { id: "plaster", label: "Plaster on masonry", absorption: [0.02, 0.02, 0.03, 0.04, 0.05, 0.06, 0.07] },
    Material { id: "wood", label: "Wood paneling", absorption: [0.28, 0.22, 0.17, 0.09, 0.10, 0.11, 0.10] },
    Material { id: "glass", label: "Window glass", absorption: [0.35, 0.25, 0.18, 0.12, 0.07, 0.04, 0.03] },
    Material { id: "concrete", label: "Bare concrete", absorption: [0.01, 0.01, 0.02, 0.02, 0.02, 0.03, 0.03] },
    Material { id: "carpet", label: "Heavy carpet on concrete", absorption: [0.08, 0.24, 0.57, 0.69, 0.71, 0.73, 0.73] },
    Material { id: "hardwood", label: "Hardwood floor", absorption: [0.15, 0.11, 0.10, 0.07, 0.06, 0.07, 0.07] },
    Material { id: "tile", label: "Glazed ceramic tile", absorption: [0.01, 0.01, 0.01, 0.01, 0.02, 0.02, 0.02] },
    Material { id: "acousticPanel", label: "Acoustic panel (fibrous absorber)", absorption: [0.20, 0.55, 0.85, 0.95, 0.97, 0.95, 0.90] },
];

pub fn clamp(value: f64, min: f64, max: f64) -> f64 {
    if !value.is_finite() { min } else { value.min(max).max(min) }
}

pub fn clamp_value(value: f64, min: f64, max: f64, fallback: f64) -> f64 {
    clamp(if value.is_finite() { value } else { fallback }, min, max)
}

pub fn speed_of_sound(temp_c: f64) -> f64 {
    let temperature = clamp_value(temp_c, MIN_TEMPERATURE_C, MAX_TEMPERATURE_C, 20.0);
    331.3 * (1.0 + temperature / 273.15).sqrt()
}

pub fn speed_of_sound_20c() -> f64 {
    speed_of_sound(20.0)
}

pub fn resolve_material(material_id: &str) -> &'static Material {
    MATERIALS.iter().find(|material| material.id == material_id).unwrap_or(&MATERIALS[0])
}

pub fn absorption_at_frequency(material_id: &str, frequency_hz: f64) -> f64 {
    let coefficients = &resolve_material(material_id).absorption;
    let mut frequency = if frequency_hz.is_finite() && frequency_hz > 0.0 { frequency_hz } else { 1000.0 };
    let first = BAND_CENTERS_HZ[0];
    let last = BAND_CENTERS_HZ[BAND_CENTERS_HZ.len() - 1];
    let mut absorption;
    if let Some(index) = BAND_CENTERS_HZ.iter().position(|hz| *hz == frequency) {
        absorption = coefficients[index];
    } else if frequency <= first {
        absorption = coefficients[0];
    } else if frequency >= last {
        absorption = coefficients[coefficients.len() - 1];
    } else {
        absorption = coefficients[coefficients.len() - 1];
        for index in 0..BAND_CENTERS_HZ.len() - 1 {
            let low = BAND_CENTERS_HZ[index];
            let high = BAND_CENTERS_HZ[index + 1];
            if frequency <= high {
                let t = clamp((frequency / low).ln() / (high / low).ln(), 0.0, 1.0);
                absorption = coefficients[index] + (coefficients[index + 1] - coefficients[index]) * t;
                break;
            }
        }
    }
    if frequency <= 0.0 {
        frequency = 1000.0;
    }
    let _ = frequency;
    clamp(absorption, MIN_ABSORPTION, MAX_ABSORPTION)
}

fn modal_gain_db(frequency_hz: f64, center_hz: f64, q: f64, peak_gain_db: f64) -> f64 {
    let ratio = frequency_hz / center_hz - center_hz / frequency_hz;
    peak_gain_db / (1.0 + (q * ratio).powi(2))
}

#[derive(Clone, Debug)]
pub struct EarCurve {
    pub frequencies: Vec<f64>,
    pub gain_db: Vec<f64>,
    pub quarter_wave_hz: f64,
}

pub fn ear_resonance_curve(points: usize, temp_c: f64) -> EarCurve {
    let count = points.clamp(1, 4096);
    let c = speed_of_sound(temp_c);
    let quarter_wave_hz = c / (4.0 * EAR_CANAL_LENGTH_M);
    let peaks = [
        (quarter_wave_hz, 2.0, 10.5),
        (4800.0, 2.4, 4.5),
        (8200.0, 1.8, 2.5),
    ];
    let mut frequencies = Vec::with_capacity(count);
    let mut gain_db = Vec::with_capacity(count);
    for index in 0..count {
        let t = if count == 1 { 0.0 } else { index as f64 / (count - 1) as f64 };
        let frequency = 20.0 * (20000.0f64 / 20.0).powf(t);
        frequencies.push(frequency);
        let mut gain = 0.0;
        for (center, q, peak) in peaks {
            gain += modal_gain_db(frequency, center, q, peak);
        }
        if frequency > 12000.0 {
            gain -= 4.0 * (frequency / 12000.0).log2();
        }
        gain_db.push(clamp(gain, -24.0, 18.0));
    }
    EarCurve { frequencies, gain_db, quarter_wave_hz }
}

#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
#[serde(rename_all = "camelCase")]
pub struct Listener {
    pub x: f64,
    pub y: f64,
    pub facing_deg: f64,
}

#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
#[serde(rename_all = "camelCase")]
pub struct Speaker {
    pub x: f64,
    pub y: f64,
    pub z: f64,
    pub gain_db: f64,
    pub polarity: i32,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum WallSide {
    Left,
    Right,
    Front,
    Back,
}

impl WallSide {
    pub const ALL: [WallSide; 4] = [WallSide::Left, WallSide::Right, WallSide::Front, WallSide::Back];

    pub fn label(self) -> &'static str {
        match self {
            WallSide::Left => "Left wall",
            WallSide::Right => "Right wall",
            WallSide::Front => "Front wall",
            WallSide::Back => "Back wall",
        }
    }

    pub fn key(self) -> &'static str {
        match self {
            WallSide::Left => "left",
            WallSide::Right => "right",
            WallSide::Front => "front",
            WallSide::Back => "back",
        }
    }
}

pub const MAX_REFLECTION_FILTERS: usize = 6;
pub const MIN_REFLECTION_FILTER_HZ: f64 = 20.0;
pub const MAX_REFLECTION_FILTER_HZ: f64 = 20000.0;
pub const MIN_REFLECTION_FILTER_Q: f64 = 0.1;
pub const MAX_REFLECTION_FILTER_Q: f64 = 20.0;
pub const MIN_REFLECTION_FILTER_RATE: f64 = 0.0;
pub const MAX_REFLECTION_FILTER_RATE: f64 = 100.0;
pub const REFLECTION_FILTER_SHAPES: [&str; 8] = ["PK", "LSC", "HSC", "HPQ", "LPQ", "NO", "BP", "AP"];

pub fn reflection_filter_shape_index(shape: &str) -> usize {
    REFLECTION_FILTER_SHAPES
        .iter()
        .position(|candidate| candidate.eq_ignore_ascii_case(shape.trim()))
        .unwrap_or(0)
}

fn normalize_reflection_filter_shape(value: Option<&Value>) -> String {
    if let Some(code) = value.and_then(|value| value.as_str()) {
        let upper = code.trim().to_ascii_uppercase();
        let canonical = match upper.as_str() {
            "PK" | "PEAK" | "PEAKING" | "BELL" => "PK",
            "LSC" | "LOWSHELF" | "LOW_SHELF" | "LOW SHELF" => "LSC",
            "HSC" | "HIGHSHELF" | "HIGH_SHELF" | "HIGH SHELF" => "HSC",
            "HPQ" | "HIGHPASS" | "HIGH_PASS" | "LOWCUT" | "LOW_CUT" | "LOW CUT" => "HPQ",
            "LPQ" | "LOWPASS" | "LOW_PASS" | "HIGHCUT" | "HIGH_CUT" | "HIGH CUT" => "LPQ",
            "NO" | "NOTCH" => "NO",
            "BP" | "BANDPASS" | "BAND_PASS" | "BAND PASS" => "BP",
            "AP" | "ALLPASS" | "ALL_PASS" | "ALL PASS" => "AP",
            _ => "PK",
        };
        return canonical.to_string();
    }
    if let Some(index) = value.and_then(|value| value.as_i64()) {
        if (0..REFLECTION_FILTER_SHAPES.len() as i64).contains(&index) {
            return REFLECTION_FILTER_SHAPES[index as usize].to_string();
        }
    }
    "PK".to_string()
}

#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
#[serde(rename_all = "camelCase")]
pub struct ReflectionFilter {
    #[serde(default = "default_reflection_filter_hz")]
    pub hz: f64,
    #[serde(default = "default_reflection_filter_q")]
    pub q: f64,
    #[serde(default = "default_reflection_filter_rate")]
    pub rate: f64,
    #[serde(default = "default_true")]
    pub on: bool,
    #[serde(default = "default_reflection_filter_shape")]
    pub shape: String,
}

fn default_reflection_filter_hz() -> f64 { 2000.0 }
fn default_reflection_filter_q() -> f64 { 1.0 }
fn default_reflection_filter_rate() -> f64 { 70.0 }
fn default_reflection_filter_shape() -> String { "PK".to_string() }
fn default_true() -> bool { true }

#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
#[serde(rename_all = "camelCase")]
pub struct RoomState {
    pub version: u32,
    pub width: f64,
    pub depth: f64,
    pub height: f64,
    pub temperature_c: f64,
    pub wall_material: String,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub left_wall_material: Option<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub right_wall_material: Option<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub front_wall_material: Option<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub back_wall_material: Option<String>,
    pub floor_material: String,
    pub ceiling_material: String,
    pub reflection_order: i32,
    pub max_reflection_time_ms: f64,
    pub listener: Listener,
    #[serde(default = "default_source_mode")]
    pub source_mode: String,
    pub speakers: Vec<Speaker>,
    #[serde(default)]
    pub woofers: Vec<Speaker>,
    #[serde(default = "default_woofer_lowpass_hz")]
    pub woofer_lowpass_hz: f64,
    #[serde(default)]
    pub aim_degrees: Vec<f64>,
    #[serde(default)]
    pub aim_pitch_deg: Vec<f64>,
    #[serde(default)]
    pub beam_width_deg: Vec<f64>,
    #[serde(default)]
    pub pre_delay_ms: f64,
    #[serde(default)]
    pub early_gain_db: f64,
    #[serde(default)]
    pub tail_gain_db: f64,
    #[serde(default)]
    pub clarity: f64,
    #[serde(default)]
    pub hf_damping_db: f64,
    #[serde(default = "default_tail_decay_scale")]
    pub tail_decay_scale: f64,
    #[serde(default = "default_wet_width")]
    pub wet_width: f64,
    #[serde(default)]
    pub bass_mono_hz: f64,
    #[serde(default)]
    pub ducking_db: f64,
    #[serde(default)]
    pub presence_duck_db: f64,
    #[serde(default)]
    pub limiter: bool,
    #[serde(default = "default_binaural_amount")]
    pub binaural_amount: f64,
    #[serde(default)]
    pub reflection_filters: Vec<ReflectionFilter>,
}

pub const MIN_PRE_DELAY_MS: f64 = 0.0;
pub const MAX_PRE_DELAY_MS: f64 = 60.0;
pub const MIN_EARLY_GAIN_DB: f64 = -12.0;
pub const MAX_EARLY_GAIN_DB: f64 = 6.0;
pub const MIN_TAIL_GAIN_DB: f64 = -12.0;
pub const MAX_TAIL_GAIN_DB: f64 = 6.0;
pub const MIN_CLARITY: f64 = 0.0;
pub const MAX_CLARITY: f64 = 100.0;
pub const MIN_HF_DAMPING_DB: f64 = 0.0;
pub const MAX_HF_DAMPING_DB: f64 = 12.0;
pub const MIN_TAIL_DECAY_SCALE: f64 = 0.5;
pub const MAX_TAIL_DECAY_SCALE: f64 = 1.5;
pub const MIN_WET_WIDTH: f64 = 0.0;
pub const MAX_WET_WIDTH: f64 = 1.5;
pub const MIN_BASS_MONO_HZ: f64 = 0.0;
pub const MAX_BASS_MONO_HZ: f64 = 200.0;
pub const MIN_DUCKING_DB: f64 = 0.0;
pub const MAX_DUCKING_DB: f64 = 9.0;
pub const MIN_PRESENCE_DUCK_DB: f64 = 0.0;
pub const MAX_PRESENCE_DUCK_DB: f64 = 9.0;
pub const MIN_BINAURAL_AMOUNT: f64 = 0.0;
pub const MAX_BINAURAL_AMOUNT: f64 = 1.0;
pub const SOURCE_MODE_SPEAKERS: &str = "speakers";
pub const SOURCE_MODE_HEAD: &str = "head";

fn default_binaural_amount() -> f64 {
    1.0
}

fn default_source_mode() -> String {
    SOURCE_MODE_SPEAKERS.to_string()
}

fn normalize_source_mode(value: Option<&Value>) -> String {
    match value.and_then(|value| value.as_str()) {
        Some(mode) if mode.eq_ignore_ascii_case(SOURCE_MODE_HEAD) => SOURCE_MODE_HEAD.to_string(),
        _ => SOURCE_MODE_SPEAKERS.to_string(),
    }
}

pub const MAX_WOOFERS: usize = 4;
pub const MIN_WOOFER_LOWPASS_HZ: f64 = 40.0;
pub const MAX_WOOFER_LOWPASS_HZ: f64 = 200.0;

fn default_woofer_lowpass_hz() -> f64 {
    80.0
}

fn default_tail_decay_scale() -> f64 {
    1.0
}

fn default_wet_width() -> f64 {
    1.0
}

/// Display label for a room source: main speakers are A and B; movable
/// woofers are WF, WF2, WF3, WF4.
pub fn source_label(index: usize) -> String {
    match index {
        0 => "A".to_string(),
        1 => "B".to_string(),
        index if index >= 2 => {
            let woofer = index - 1;
            if woofer == 1 {
                "WF".to_string()
            } else {
                format!("WF{}", woofer)
            }
        }
        _ => "A".to_string(),
    }
}

impl Default for RoomState {
    fn default() -> Self {
        RoomState {
            version: 1,
            width: 5.0,
            depth: 4.0,
            height: 2.7,
            temperature_c: 20.0,
            wall_material: "drywall".to_string(),
            left_wall_material: None,
            right_wall_material: None,
            front_wall_material: None,
            back_wall_material: None,
            floor_material: "carpet".to_string(),
            ceiling_material: "plaster".to_string(),
            reflection_order: 4,
            max_reflection_time_ms: 250.0,
            listener: Listener { x: 2.5, y: 2.0, facing_deg: 0.0 },
            source_mode: default_source_mode(),
            speakers: vec![
                Speaker { x: 1.25, y: 1.0, z: SPEAKER_HEIGHT_M, gain_db: 0.0, polarity: 1 },
                Speaker { x: 3.75, y: 1.0, z: SPEAKER_HEIGHT_M, gain_db: 0.0, polarity: 1 },
            ],
            woofers: Vec::new(),
            woofer_lowpass_hz: default_woofer_lowpass_hz(),
            aim_degrees: Vec::new(),
            aim_pitch_deg: Vec::new(),
            beam_width_deg: Vec::new(),
            pre_delay_ms: 0.0,
            early_gain_db: 0.0,
            tail_gain_db: 0.0,
            clarity: 0.0,
            hf_damping_db: 0.0,
            tail_decay_scale: 1.0,
            wet_width: 1.0,
            bass_mono_hz: 0.0,
            ducking_db: 0.0,
            presence_duck_db: 0.0,
            limiter: false,
            binaural_amount: default_binaural_amount(),
            reflection_filters: Vec::new(),
        }
    }
}

pub fn default_woofer_position(width_input: f64, depth_input: f64, height_input: f64, index: usize) -> Speaker {
    let width = clamp_value(width_input, MIN_ROOM_DIMENSION_M, MAX_ROOM_DIMENSION_M, 5.0);
    let depth = clamp_value(depth_input, MIN_ROOM_DIMENSION_M, MAX_ROOM_DIMENSION_M, 4.0);
    let height = clamp_value(height_input, MIN_ROOM_HEIGHT_M, MAX_ROOM_HEIGHT_M, 2.7);
    let x_fraction = match index % MAX_WOOFERS {
        0 => 0.5,
        1 => 0.3,
        2 => 0.7,
        _ => 0.5,
    };
    let y_fraction = if index % MAX_WOOFERS == 3 { 0.15 } else { 0.25 };
    Speaker {
        x: width * x_fraction,
        y: depth * y_fraction,
        z: 0.3f64.min(height),
        gain_db: 0.0,
        polarity: 1,
    }
}

pub fn default_room_positions(width_input: f64, depth_input: f64) -> (Listener, [Speaker; 2]) {
    let width = clamp_value(width_input, MIN_ROOM_DIMENSION_M, MAX_ROOM_DIMENSION_M, 5.0);
    let depth = clamp_value(depth_input, MIN_ROOM_DIMENSION_M, MAX_ROOM_DIMENSION_M, 4.0);
    (
        Listener { x: width / 2.0, y: depth / 2.0, facing_deg: 0.0 },
        [
            Speaker { x: width * 0.25, y: depth * 0.25, z: SPEAKER_HEIGHT_M, gain_db: 0.0, polarity: 1 },
            Speaker { x: width * 0.75, y: depth * 0.25, z: SPEAKER_HEIGHT_M, gain_db: 0.0, polarity: 1 },
        ],
    )
}

fn normalize_material(value: Option<&Value>, fallback: &str) -> String {
    match value.and_then(|v| v.as_str()) {
        Some(id) if MATERIALS.iter().any(|material| material.id == id) => id.to_string(),
        _ => fallback.to_string(),
    }
}

fn normalize_wall_material(value: Option<&Value>) -> Option<String> {
    value
        .and_then(|v| v.as_str())
        .filter(|id| MATERIALS.iter().any(|material| material.id == *id))
        .map(str::to_string)
}

fn normalize_facing_deg(value: f64) -> f64 {
    let degrees = if value.is_finite() { value } else { 0.0 };
    let wrapped = ((degrees % 360.0) + 360.0) % 360.0;
    clean_zero(wrapped)
}

fn normalize_speaker(raw: Option<&Value>, index: usize, width: f64, depth: f64, height: f64) -> Speaker {
    let object = raw.and_then(|v| v.as_object());
    let (_, defaults) = default_room_positions(width, depth);
    let fallback = &defaults[index.min(1)];
    let polarity_value = value_f64(object.and_then(|o| o.get("polarity")), 1.0);
    let fallback_z = fallback.z.min(height);
    Speaker {
        x: clamp_value(value_f64(object.and_then(|o| o.get("x")), fallback.x), 0.0, width, fallback.x),
        y: clamp_value(value_f64(object.and_then(|o| o.get("y")), fallback.y), 0.0, depth, fallback.y),
        z: clean_zero(clamp_value(value_f64(object.and_then(|o| o.get("z")), fallback_z), 0.0, height, fallback_z)),
        gain_db: clean_zero(clamp_value(value_f64(object.and_then(|o| o.get("gainDb")), 0.0), -24.0, 24.0, 0.0)),
        polarity: if polarity_value == -1.0 { -1 } else { 1 },
    }
}

fn normalize_woofer(raw: Option<&Value>, index: usize, width: f64, depth: f64, height: f64) -> Speaker {
    let object = raw.and_then(|v| v.as_object());
    let fallback = default_woofer_position(width, depth, height, index);
    let polarity_value = value_f64(object.and_then(|o| o.get("polarity")), 1.0);
    Speaker {
        x: clamp_value(value_f64(object.and_then(|o| o.get("x")), fallback.x), 0.0, width, fallback.x),
        y: clamp_value(value_f64(object.and_then(|o| o.get("y")), fallback.y), 0.0, depth, fallback.y),
        z: clean_zero(clamp_value(value_f64(object.and_then(|o| o.get("z")), fallback.z), 0.0, height, fallback.z)),
        gain_db: clean_zero(clamp_value(value_f64(object.and_then(|o| o.get("gainDb")), 0.0), -24.0, 24.0, 0.0)),
        polarity: if polarity_value == -1.0 { -1 } else { 1 },
    }
}

pub fn normalize_room_value(raw: &Value) -> RoomState {
    let source = match raw.as_object() {
        Some(object) => object,
        None => return RoomState::default(),
    };
    let width = clamp_value(value_f64(source.get("width"), 5.0), MIN_ROOM_DIMENSION_M, MAX_ROOM_DIMENSION_M, 5.0);
    let depth = clamp_value(value_f64(source.get("depth"), 4.0), MIN_ROOM_DIMENSION_M, MAX_ROOM_DIMENSION_M, 4.0);
    let height = clamp_value(value_f64(source.get("height"), 2.7), MIN_ROOM_HEIGHT_M, MAX_ROOM_HEIGHT_M, 2.7);
    let temperature_c = clamp_value(value_f64(source.get("temperatureC"), 20.0), MIN_TEMPERATURE_C, MAX_TEMPERATURE_C, 20.0);
    let wall_material = normalize_material(source.get("wallMaterial"), "drywall");
    let left_wall_material = normalize_wall_material(source.get("leftWallMaterial"));
    let right_wall_material = normalize_wall_material(source.get("rightWallMaterial"));
    let front_wall_material = normalize_wall_material(source.get("frontWallMaterial"));
    let back_wall_material = normalize_wall_material(source.get("backWallMaterial"));
    let floor_material = normalize_material(source.get("floorMaterial"), "carpet");
    let ceiling_material = normalize_material(source.get("ceilingMaterial"), "plaster");
    let order_value = value_f64(source.get("reflectionOrder"), 4.0);
    let reflection_order = clamp(order_value.round(), MIN_REFLECTION_ORDER as f64, MAX_REFLECTION_ORDER as f64) as i32;
    let max_reflection_time_ms = clamp_value(
        value_f64(source.get("maxReflectionTimeMs"), 250.0),
        MIN_REFLECTION_TIME_MS,
        MAX_REFLECTION_TIME_MS,
        250.0,
    );
    let listener_source = source.get("listener").and_then(|v| v.as_object());
    let (default_listener, default_speakers) = default_room_positions(width, depth);
    let listener = Listener {
        x: clamp_value(value_f64(listener_source.and_then(|o| o.get("x")), default_listener.x), 0.0, width, width / 2.0),
        y: clamp_value(value_f64(listener_source.and_then(|o| o.get("y")), default_listener.y), 0.0, depth, depth / 2.0),
        facing_deg: normalize_facing_deg(listener_source.and_then(|o| o.get("facingDeg")).map(|v| value_f64(Some(v), 0.0)).unwrap_or(0.0)),
    };
    let source_mode = normalize_source_mode(source.get("sourceMode"));
    let speaker_list = source.get("speakers").and_then(|v| v.as_array());
    let speakers = vec![
        normalize_speaker(speaker_list.and_then(|list| list.get(0)), 0, width, depth, height),
        normalize_speaker(speaker_list.and_then(|list| list.get(1)), 1, width, depth, height),
    ];
    let mut woofers = Vec::new();
    if let Some(woofer_list) = source.get("woofers").and_then(|v| v.as_array()) {
        for (index, raw_woofer) in woofer_list.iter().take(MAX_WOOFERS).enumerate() {
            woofers.push(normalize_woofer(Some(raw_woofer), index, width, depth, height));
        }
    }
    let woofer_lowpass_hz = clamp_value(
        value_f64(source.get("wooferLowpassHz"), default_woofer_lowpass_hz()),
        MIN_WOOFER_LOWPASS_HZ,
        MAX_WOOFER_LOWPASS_HZ,
        default_woofer_lowpass_hz(),
    );
    let pre_delay_ms = clamp_value(value_f64(source.get("preDelayMs"), 0.0), MIN_PRE_DELAY_MS, MAX_PRE_DELAY_MS, 0.0);
    let early_gain_db = clamp_value(value_f64(source.get("earlyGainDb"), 0.0), MIN_EARLY_GAIN_DB, MAX_EARLY_GAIN_DB, 0.0);
    let tail_gain_db = clamp_value(value_f64(source.get("tailGainDb"), 0.0), MIN_TAIL_GAIN_DB, MAX_TAIL_GAIN_DB, 0.0);
    let clarity = clamp_value(value_f64(source.get("clarity"), 0.0), MIN_CLARITY, MAX_CLARITY, 0.0);
    let hf_damping_db = clamp_value(value_f64(source.get("hfDampingDb"), 0.0), MIN_HF_DAMPING_DB, MAX_HF_DAMPING_DB, 0.0);
    let tail_decay_scale = clamp_value(value_f64(source.get("tailDecayScale"), 1.0), MIN_TAIL_DECAY_SCALE, MAX_TAIL_DECAY_SCALE, 1.0);
    let wet_width = clamp_value(value_f64(source.get("wetWidth"), 1.0), MIN_WET_WIDTH, MAX_WET_WIDTH, 1.0);
    let bass_mono_hz = clamp_value(value_f64(source.get("bassMonoHz"), 0.0), MIN_BASS_MONO_HZ, MAX_BASS_MONO_HZ, 0.0);
    let ducking_db = clamp_value(value_f64(source.get("duckingDb"), 0.0), MIN_DUCKING_DB, MAX_DUCKING_DB, 0.0);
    let presence_duck_db = clamp_value(value_f64(source.get("presenceDuckDb"), 0.0), MIN_PRESENCE_DUCK_DB, MAX_PRESENCE_DUCK_DB, 0.0);
    let limiter = source.get("limiter").and_then(|value| value.as_bool()).unwrap_or(false);
    let binaural_amount = clamp_value(
        value_f64(source.get("binauralAmount"), default_binaural_amount()),
        MIN_BINAURAL_AMOUNT,
        MAX_BINAURAL_AMOUNT,
        default_binaural_amount(),
    );
    let mut reflection_filters = Vec::new();
    if let Some(filters) = source.get("reflectionFilters").and_then(|value| value.as_array()) {
        for raw_filter in filters.iter().take(MAX_REFLECTION_FILTERS) {
            let object = raw_filter.as_object();
            reflection_filters.push(ReflectionFilter {
                hz: clamp_value(value_f64(object.and_then(|o| o.get("hz")), 2000.0),
                                MIN_REFLECTION_FILTER_HZ, MAX_REFLECTION_FILTER_HZ, 2000.0),
                q: clamp_value(value_f64(object.and_then(|o| o.get("q")), 1.0),
                               MIN_REFLECTION_FILTER_Q, MAX_REFLECTION_FILTER_Q, 1.0),
                rate: clamp_value(value_f64(object.and_then(|o| o.get("rate")), 70.0),
                                  MIN_REFLECTION_FILTER_RATE, MAX_REFLECTION_FILTER_RATE, 70.0),
                on: object.and_then(|o| o.get("on")).and_then(|value| value.as_bool()).unwrap_or(true),
                shape: normalize_reflection_filter_shape(object.and_then(|o| o.get("shape"))),
            });
        }
    }
    let total_sources = speakers.len() + woofers.len();
    let raw_aim = source.get("aimDegrees").and_then(|value| value.as_array());
    let raw_pitch = source.get("aimPitchDeg").and_then(|value| value.as_array());
    let raw_beam = source.get("beamWidthDeg").and_then(|value| value.as_array());
    let default_aim = |speaker: &Speaker| -> (f64, f64) {
        let dx = listener.x - speaker.x;
        let dy = speaker.y - listener.y;
        let horizontal = (dx * dx + dy * dy).sqrt();
        let degrees = if horizontal > 1e-9 { dx.atan2(dy).to_degrees() } else { 0.0 };
        let pitch = if horizontal > 1e-9 || (EAR_HEIGHT_M - speaker.z).abs() > 1e-9 {
            (EAR_HEIGHT_M - speaker.z).atan2(horizontal).to_degrees()
        } else {
            0.0
        };
        (degrees, pitch)
    };
    let sources: Vec<&Speaker> = speakers.iter().chain(woofers.iter()).collect();
    let mut aim_degrees = Vec::with_capacity(total_sources);
    let mut aim_pitch_deg = Vec::with_capacity(total_sources);
    let mut beam_width_deg = Vec::with_capacity(total_sources);
    for (index, speaker) in sources.iter().enumerate() {
        let (default_degrees, default_pitch) = default_aim(speaker);
        let degrees = raw_aim
            .and_then(|values| values.get(index))
            .map(|value| value_f64(Some(value), default_degrees))
            .unwrap_or(default_degrees);
        let pitch = raw_pitch
            .and_then(|values| values.get(index))
            .map(|value| value_f64(Some(value), default_pitch))
            .unwrap_or(default_pitch);
        let beam = raw_beam
            .and_then(|values| values.get(index))
            .map(|value| value_f64(Some(value), 0.0))
            .unwrap_or(0.0);
        aim_degrees.push(clean_zero(clamp_value(degrees, -360.0, 360.0, default_degrees)));
        aim_pitch_deg.push(clean_zero(clamp_value(pitch, -90.0, 90.0, default_pitch)));
        beam_width_deg.push(if beam <= 0.0 { 0.0 } else { clamp_value(beam, 30.0, 160.0, 0.0) });
    }
    let _ = default_speakers;
    RoomState {
        version: 1,
        width,
        depth,
        height,
        temperature_c,
        wall_material,
        left_wall_material,
        right_wall_material,
        front_wall_material,
        back_wall_material,
        floor_material,
        ceiling_material,
        reflection_order,
        max_reflection_time_ms,
        listener,
        source_mode,
        speakers,
        woofers,
        woofer_lowpass_hz,
        aim_degrees,
        aim_pitch_deg,
        beam_width_deg,
        pre_delay_ms,
        early_gain_db,
        tail_gain_db,
        clarity,
        hf_damping_db,
        tail_decay_scale,
        wet_width,
        bass_mono_hz,
        ducking_db,
        presence_duck_db,
        limiter,
        binaural_amount,
        reflection_filters,
    }
}

impl RoomState {
    pub fn from_json_str(text: &str) -> RoomState {
        match serde_json::from_str::<Value>(text) {
            Ok(value) => normalize_room_value(&value),
            Err(_) => RoomState::default(),
        }
    }

    pub fn to_json_pretty(&self) -> String {
        serde_json::to_string_pretty(self).unwrap_or_else(|_| "{}".to_string())
    }

    pub fn normalized(&self) -> RoomState {
        normalize_room_value(&serde_json::to_value(self).unwrap_or(Value::Null))
    }

    /// True when the room uses the listener's head (normal headphone channels)
    /// as the sound source instead of the placed speakers.
    pub fn head_source(&self) -> bool {
        self.source_mode == SOURCE_MODE_HEAD
    }

    /// All acoustic sources in the room: the A/B main speakers followed by
    /// any movable WF woofers.
    pub fn all_sources(&self) -> Vec<Speaker> {
        let mut sources = self.speakers.clone();
        sources.extend(self.woofers.iter().cloned());
        sources
    }

    /// Sources that actually radiate into the room. In head mode a single
    /// virtual source sits at the listener head position.
    pub fn acoustic_sources(&self) -> Vec<Speaker> {
        if self.head_source() {
            vec![Speaker {
                x: self.listener.x,
                y: self.listener.y,
                z: EAR_HEIGHT_M,
                gain_db: 0.0,
                polarity: 1,
            }]
        } else {
            self.all_sources()
        }
    }

    pub fn source_count(&self) -> usize {
        self.speakers.len() + self.woofers.len()
    }

    pub fn source(&self, index: usize) -> Option<&Speaker> {
        if index < self.speakers.len() {
            self.speakers.get(index)
        } else {
            self.woofers.get(index - self.speakers.len())
        }
    }

    pub fn source_mut(&mut self, index: usize) -> Option<&mut Speaker> {
        if index < self.speakers.len() {
            self.speakers.get_mut(index)
        } else {
            self.woofers.get_mut(index - self.speakers.len())
        }
    }

    pub fn add_woofer(&mut self) -> bool {
        if self.woofers.len() >= MAX_WOOFERS {
            return false;
        }
        let index = self.woofers.len();
        self.woofers.push(default_woofer_position(self.width, self.depth, self.height, index));
        *self = self.normalized();
        true
    }

    pub fn remove_woofer(&mut self, index: usize) -> bool {
        if index >= self.woofers.len() {
            return false;
        }
        self.woofers.remove(index);
        *self = self.normalized();
        true
    }

    /// Apply a dimension change and restore the centered listener / symmetric
    /// equidistant speakers while preserving facing, gain and polarity. Woofers
    /// are repositioned to their default front-stage locations while preserving
    /// their gain and polarity.
    pub fn with_dimensions_reset_sources(&self, width: f64, depth: f64, height: f64) -> RoomState {
        let (defaults_listener, defaults_speakers) = default_room_positions(width, depth);
        let mut next = self.clone();
        next.width = width;
        next.depth = depth;
        next.height = height;
        next.listener.x = defaults_listener.x;
        next.listener.y = defaults_listener.y;
        for (index, speaker) in next.speakers.iter_mut().enumerate() {
            speaker.x = defaults_speakers[index.min(1)].x;
            speaker.y = defaults_speakers[index.min(1)].y;
            speaker.z = defaults_speakers[index.min(1)].z;
        }
        for (index, woofer) in next.woofers.iter_mut().enumerate() {
            let defaults = default_woofer_position(width, depth, height, index);
            woofer.x = defaults.x;
            woofer.y = defaults.y;
            woofer.z = defaults.z;
        }
        next.normalized()
    }

    pub fn default_with_reset(&self) -> RoomState {
        self.with_dimensions_reset_sources(self.width, self.depth, self.height)
    }

    pub fn wall_material(&self, wall: WallSide) -> &str {
        match wall {
            WallSide::Left => self.left_wall_material.as_deref().unwrap_or(&self.wall_material),
            WallSide::Right => self.right_wall_material.as_deref().unwrap_or(&self.wall_material),
            WallSide::Front => self.front_wall_material.as_deref().unwrap_or(&self.wall_material),
            WallSide::Back => self.back_wall_material.as_deref().unwrap_or(&self.wall_material),
        }
    }

    pub fn wall_material_override(&self, wall: WallSide) -> Option<&str> {
        match wall {
            WallSide::Left => self.left_wall_material.as_deref(),
            WallSide::Right => self.right_wall_material.as_deref(),
            WallSide::Front => self.front_wall_material.as_deref(),
            WallSide::Back => self.back_wall_material.as_deref(),
        }
    }

    pub fn set_wall_material(&mut self, wall: WallSide, material: &str) {
        let valid = MATERIALS
            .iter()
            .find(|entry| entry.id == material)
            .map(|entry| entry.id.to_string())
            .unwrap_or_else(|| "drywall".to_string());
        let slot = match wall {
            WallSide::Left => &mut self.left_wall_material,
            WallSide::Right => &mut self.right_wall_material,
            WallSide::Front => &mut self.front_wall_material,
            WallSide::Back => &mut self.back_wall_material,
        };
        *slot = Some(valid);
    }

    pub fn clear_wall_material_override(&mut self, wall: WallSide) {
        match wall {
            WallSide::Left => self.left_wall_material = None,
            WallSide::Right => self.right_wall_material = None,
            WallSide::Front => self.front_wall_material = None,
            WallSide::Back => self.back_wall_material = None,
        }
    }

    pub fn set_all_wall_materials(&mut self, material: &str) {
        let valid = MATERIALS
            .iter()
            .find(|entry| entry.id == material)
            .map(|entry| entry.id.to_string())
            .unwrap_or_else(|| "drywall".to_string());
        self.wall_material = valid;
        self.left_wall_material = None;
        self.right_wall_material = None;
        self.front_wall_material = None;
        self.back_wall_material = None;
    }

    pub fn dimension(&self, axis: &str) -> f64 {
        match axis {
            "width" => self.width,
            "depth" => self.depth,
            _ => self.height,
        }
    }

    pub fn room_block(&self) -> String {
        format!(
            "# Room {:.2} x {:.2} x {:.2} m, temp {:.1} C, order {}, max time {:.0} ms",
            self.width, self.depth, self.height, self.temperature_c, self.reflection_order, self.max_reflection_time_ms
        )
    }
}

#[derive(Clone, Debug)]
pub struct BandMetric {
    pub frequency_hz: f64,
    pub absorption: f64,
    pub reflection_coefficient: f64,
    pub rt60_sabine: f64,
    pub rt60_eyring: f64,
    pub decay_db_per_sec: f64,
    pub reflection_rate_per_sec: f64,
    pub reflections_before_60_db: f64,
}

#[derive(Clone, Debug)]
pub struct RoomMetrics {
    pub sound_speed: f64,
    pub temperature_c: f64,
    pub head_width_m: f64,
    pub ear_to_ear_m: f64,
    pub ear_canal_length_m: f64,
    pub volume_m3: f64,
    pub surface_area_m2: f64,
    pub mean_free_path_m: f64,
    pub bands: Vec<BandMetric>,
    pub reflection_rate_per_sec: f64,
    pub schroeder_hz: f64,
    pub wall_area_m2: f64,
    pub floor_area_m2: f64,
    pub ceiling_area_m2: f64,
}

pub fn compute_room_metrics(room_input: &RoomState) -> RoomMetrics {
    let room = room_input.normalized();
    let sound_speed = speed_of_sound(room.temperature_c);
    let volume_m3 = room.width * room.depth * room.height;
    let left_wall_area_m2 = room.depth * room.height;
    let right_wall_area_m2 = room.depth * room.height;
    let front_wall_area_m2 = room.width * room.height;
    let back_wall_area_m2 = room.width * room.height;
    let wall_area_m2 = left_wall_area_m2 + right_wall_area_m2 + front_wall_area_m2 + back_wall_area_m2;
    let floor_area_m2 = room.width * room.depth;
    let ceiling_area_m2 = floor_area_m2;
    let surface_area_m2 = wall_area_m2 + floor_area_m2 + ceiling_area_m2;
    let mean_free_path_m = 4.0 * volume_m3 / surface_area_m2;
    let reflection_rate_per_sec = sound_speed / mean_free_path_m;
    let sabine_numerator = 24.0 * std::f64::consts::LN_10 * volume_m3;
    let bands: Vec<BandMetric> = BAND_CENTERS_HZ
        .iter()
        .map(|frequency_hz| {
            let left_absorption = absorption_at_frequency(room.wall_material(WallSide::Left), *frequency_hz);
            let right_absorption = absorption_at_frequency(room.wall_material(WallSide::Right), *frequency_hz);
            let front_absorption = absorption_at_frequency(room.wall_material(WallSide::Front), *frequency_hz);
            let back_absorption = absorption_at_frequency(room.wall_material(WallSide::Back), *frequency_hz);
            let floor_absorption = absorption_at_frequency(&room.floor_material, *frequency_hz);
            let ceiling_absorption = absorption_at_frequency(&room.ceiling_material, *frequency_hz);
            let weighted = (left_wall_area_m2 * left_absorption
                + right_wall_area_m2 * right_absorption
                + front_wall_area_m2 * front_absorption
                + back_wall_area_m2 * back_absorption
                + floor_area_m2 * floor_absorption
                + ceiling_area_m2 * ceiling_absorption)
                / surface_area_m2;
            let absorption = clamp(weighted, MIN_ABSORPTION, MAX_ABSORPTION);
            let reflection_coefficient = (1.0 - absorption).max(0.0).sqrt();
            let rt60_sabine = sabine_numerator / (sound_speed * surface_area_m2 * absorption);
            let eyring_denominator = -sound_speed * surface_area_m2 * (1.0 - absorption).ln();
            let rt60_eyring = sabine_numerator / eyring_denominator;
            let decay_db_per_sec = 60.0 / rt60_sabine;
            let reflections_before_60_db = reflection_rate_per_sec * rt60_sabine;
            BandMetric {
                frequency_hz: *frequency_hz,
                absorption,
                reflection_coefficient,
                rt60_sabine,
                rt60_eyring,
                decay_db_per_sec,
                reflection_rate_per_sec,
                reflections_before_60_db,
            }
        })
        .collect();
    let mid_band = bands
        .iter()
        .find(|band| band.frequency_hz == 1000.0)
        .unwrap_or(&bands[bands.len() / 2]);
    let schroeder_hz = 2000.0 * (mid_band.rt60_sabine / volume_m3).max(0.0).sqrt();
    RoomMetrics {
        sound_speed,
        temperature_c: room.temperature_c,
        head_width_m: HEAD_WIDTH_M,
        ear_to_ear_m: EAR_TO_EAR_M,
        ear_canal_length_m: EAR_CANAL_LENGTH_M,
        volume_m3,
        surface_area_m2,
        mean_free_path_m,
        bands,
        reflection_rate_per_sec,
        schroeder_hz,
        wall_area_m2,
        floor_area_m2,
        ceiling_area_m2,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn defaults_are_centered_and_equidistant() {
        let room = RoomState::default();
        assert_eq!(room.listener.x, room.width / 2.0);
        assert_eq!(room.listener.y, room.depth / 2.0);
        for width in [5.0, 9.5, 20.0] {
            let depth = 7.2;
            let (listener, speakers) = default_room_positions(width, depth);
            let d0 = ((speakers[0].x - listener.x).powi(2) + (speakers[0].y - listener.y).powi(2)).sqrt();
            let d1 = ((speakers[1].x - listener.x).powi(2) + (speakers[1].y - listener.y).powi(2)).sqrt();
            assert!((d0 - d1).abs() < 1e-12);
        }
    }

    #[test]
    fn normalization_clamps_malformed_inputs() {
        let raw = serde_json::json!({
            "width": -10, "depth": 999, "height": 0.2,
            "temperatureC": 80, "wallMaterial": "unobtainium",
            "reflectionOrder": 100, "maxReflectionTimeMs": 99999,
            "listener": {"x": 999, "y": -5, "facingDeg": 725},
            "speakers": [{"x": -4, "y": 999, "gainDb": 999, "polarity": 0}, {"x": "2.5", "y": "bad", "gainDb": "4.5", "polarity": -1}]
        });
        let room = normalize_room_value(&raw);
        assert_eq!(room.width, 1.5);
        assert_eq!(room.depth, 50.0);
        assert_eq!(room.height, 1.5);
        assert_eq!(room.temperature_c, 40.0);
        assert_eq!(room.wall_material, "drywall");
        assert_eq!(room.reflection_order, 6);
        assert_eq!(room.max_reflection_time_ms, 1000.0);
        assert_eq!(room.listener.x, 1.5);
        assert_eq!(room.listener.y, 0.0);
        assert_eq!(room.listener.facing_deg, 5.0);
        assert_eq!(room.speakers[0].polarity, 1);
        assert_eq!(room.speakers[1].x, 1.5);
        assert_eq!(room.speakers[1].y, 12.5);
        assert_eq!(room.speakers[1].gain_db, 4.5);
        assert_eq!(room.speakers[1].polarity, -1);
    }

    #[test]
    fn dimension_resize_restores_centered_sources_and_keeps_metadata() {
        let mut room = RoomState::default();
        room.listener.x = 0.4;
        room.listener.y = 3.2;
        room.listener.facing_deg = 45.0;
        room.speakers[0].x = 0.5;
        room.speakers[0].gain_db = 3.5;
        room.speakers[0].polarity = -1;
        let resized = room.with_dimensions_reset_sources(8.0, 6.0, 2.2);
        assert_eq!(resized.width, 8.0);
        assert_eq!(resized.depth, 6.0);
        assert_eq!(resized.height, 2.2);
        assert_eq!(resized.listener.x, 4.0);
        assert_eq!(resized.listener.y, 3.0);
        assert_eq!(resized.listener.facing_deg, 45.0);
        assert_eq!(resized.speakers[0].x, 2.0);
        assert_eq!(resized.speakers[0].y, 1.5);
        assert_eq!(resized.speakers[1].x, 6.0);
        assert_eq!(resized.speakers[0].gain_db, 3.5);
        assert_eq!(resized.speakers[0].polarity, -1);
    }

    #[test]
    fn woofers_are_optional_bounded_and_resettable() {
        let legacy = normalize_room_value(&serde_json::json!({
            "width": 5, "depth": 4, "height": 2.7,
            "speakers": [{"x": 1, "y": 1}, {"x": 4, "y": 1}]
        }));
        assert!(legacy.woofers.is_empty());
        assert_eq!(legacy.woofer_lowpass_hz, 80.0);

        let mut room = RoomState::default();
        assert_eq!(room.add_woofer(), true);
        assert_eq!(room.woofers.len(), 1);
        assert!((room.woofers[0].x - room.width * 0.5).abs() < 1e-9);
        assert!((room.woofers[0].y - room.depth * 0.25).abs() < 1e-9);
        assert!((room.woofers[0].z - 0.3).abs() < 1e-9);
        for _ in 1..MAX_WOOFERS {
            assert!(room.add_woofer());
        }
        for index in 1..MAX_WOOFERS {
            assert_ne!(
                (room.woofers[index].x, room.woofers[index].y),
                (room.woofers[0].x, room.woofers[0].y)
            );
        }
        assert_eq!(room.add_woofer(), false);
        assert_eq!(room.woofers.len(), MAX_WOOFERS);
        room.woofers[0].gain_db = 3.0;
        room.woofers[0].polarity = -1;
        let mut resized = room.with_dimensions_reset_sources(8.0, 6.0, 2.2);
        assert_eq!(resized.woofers.len(), MAX_WOOFERS);
        assert!((resized.woofers[0].x - 4.0).abs() < 1e-9);
        assert!((resized.woofers[0].y - 1.5).abs() < 1e-9);
        assert!((resized.woofers[0].z - 0.3).abs() < 1e-9);
        assert_eq!(resized.woofers[0].gain_db, 3.0);
        assert_eq!(resized.woofers[0].polarity, -1);
        assert_eq!(resized.remove_woofer(1), true);
        assert_eq!(resized.woofers.len(), MAX_WOOFERS - 1);

        let raw = serde_json::json!({
            "width": 5, "depth": 4, "height": 2.7,
            "wooferLowpassHz": 999,
            "woofers": [
                {"x": 99, "y": -5, "z": 99, "gainDb": 99, "polarity": -1},
                {"x": 1, "y": 2, "z": 0.5, "gainDb": -99, "polarity": 0},
                {}, {}, {}, {}
            ]
        });
        let clamped = normalize_room_value(&raw);
        assert_eq!(clamped.woofer_lowpass_hz, MAX_WOOFER_LOWPASS_HZ);
        assert_eq!(clamped.woofers.len(), MAX_WOOFERS);
        assert_eq!(clamped.woofers[0].x, 5.0);
        assert_eq!(clamped.woofers[0].y, 0.0);
        assert_eq!(clamped.woofers[0].z, 2.7);
        assert_eq!(clamped.woofers[0].gain_db, 24.0);
        assert_eq!(clamped.woofers[0].polarity, -1);
        assert_eq!(clamped.woofers[1].gain_db, -24.0);
        assert_eq!(clamped.woofers[1].polarity, 1);
    }

    #[test]
    fn speaker_vertical_axis_is_normalized_and_reset_with_defaults() {
        let raw = serde_json::json!({
            "width": 5, "depth": 4, "height": 3,
            "speakers": [
                {"x": 1, "y": 1, "z": 99, "gainDb": 0, "polarity": 1},
                {"x": 4, "y": 1, "z": "0.6", "gainDb": 0, "polarity": 1}
            ]
        });
        let room = normalize_room_value(&raw);
        assert_eq!(room.speakers[0].z, 3.0);
        assert_eq!(room.speakers[1].z, 0.6);

        let legacy = normalize_room_value(&serde_json::json!({
            "width": 5, "depth": 4, "height": 2.7,
            "speakers": [{"x": 1, "y": 1}, {"x": 4, "y": 1}]
        }));
        assert_eq!(legacy.speakers[0].z, SPEAKER_HEIGHT_M);
        assert_eq!(legacy.speakers[1].z, SPEAKER_HEIGHT_M);

        let mut moved = room.clone();
        moved.speakers[0].z = 2.4;
        let resized = moved.with_dimensions_reset_sources(5.0, 4.0, 3.0);
        assert_eq!(resized.speakers[0].z, SPEAKER_HEIGHT_M);
    }

    #[test]
    fn room_dimensions_allow_50m_width_depth_and_25m_height() {
        let raw = serde_json::json!({
            "width": 500, "depth": 500, "height": 500,
            "listener": {"x": 500, "y": 500, "facingDeg": 0},
            "speakers": [
                {"x": 500, "y": 500, "z": 500, "gainDb": 0, "polarity": 1},
                {"x": 500, "y": 500, "z": 500, "gainDb": 0, "polarity": 1}
            ]
        });
        let room = normalize_room_value(&raw);
        assert_eq!(room.width, 50.0);
        assert_eq!(room.depth, 50.0);
        assert_eq!(room.height, 25.0);
        assert_eq!(room.listener.x, 50.0);
        assert_eq!(room.speakers[0].z, 25.0);
    }

    #[test]
    fn per_wall_materials_normalize_override_and_change_metrics() {
        let raw = serde_json::json!({
            "wallMaterial": "glass",
            "leftWallMaterial": "acousticPanel",
            "backWallMaterial": "not-a-material"
        });
        let room = normalize_room_value(&raw);
        assert_eq!(room.wall_material(WallSide::Left), "acousticPanel");
        assert_eq!(room.wall_material(WallSide::Right), "glass");
        assert_eq!(room.wall_material(WallSide::Front), "glass");
        assert_eq!(room.wall_material(WallSide::Back), "glass");
        assert_eq!(room.wall_material_override(WallSide::Back), None);

        let mut mutated = RoomState::default();
        mutated.set_wall_material(WallSide::Right, "concrete");
        let normalized = mutated.normalized();
        assert_eq!(normalized.wall_material(WallSide::Right), "concrete");
        assert_eq!(normalized.wall_material(WallSide::Left), "drywall");
        let serialized = serde_json::to_string(&normalized).unwrap();
        assert!(serialized.contains("rightWallMaterial"));
        assert_eq!(RoomState::from_json_str(&serialized).wall_material(WallSide::Right), "concrete");

        mutated.set_all_wall_materials("wood");
        assert_eq!(mutated.wall_material(WallSide::Right), "wood");
        assert!(mutated.wall_material_override(WallSide::Right).is_none());

        let baseline = compute_room_metrics(&RoomState::default());
        let mut treated = RoomState::default();
        treated.set_wall_material(WallSide::Left, "acousticPanel");
        let treated_metrics = compute_room_metrics(&treated.normalized());
        let baseline_mid = baseline.bands.iter().find(|band| band.frequency_hz == 1000.0).unwrap();
        let treated_mid = treated_metrics.bands.iter().find(|band| band.frequency_hz == 1000.0).unwrap();
        assert!(treated_mid.absorption > baseline_mid.absorption);
    }

    #[test]
    fn source_mode_defaults_to_speakers_and_accepts_head() {
        let default = normalize_room_value(&serde_json::json!({}));
        assert_eq!(default.source_mode, SOURCE_MODE_SPEAKERS);
        assert!(!default.head_source());
        let head = normalize_room_value(&serde_json::json!({ "sourceMode": "HEAD" }));
        assert_eq!(head.source_mode, SOURCE_MODE_HEAD);
        assert!(head.head_source());
        assert_eq!(head.acoustic_sources().len(), 1);
        assert_eq!(head.acoustic_sources()[0].x, head.listener.x);
        assert_eq!(head.acoustic_sources()[0].y, head.listener.y);
        let invalid = normalize_room_value(&serde_json::json!({ "sourceMode": "speaker" }));
        assert_eq!(invalid.source_mode, SOURCE_MODE_SPEAKERS);
    }

    #[test]
    fn unit_system_converts_and_round_trips() {
        assert_eq!(UnitSystem::Metric.length_from_meters(5.0), 5.0);
        let feet = UnitSystem::Imperial.length_from_meters(50.0);
        assert!((feet - 164.04199475065616).abs() < 1e-9);
        assert!((UnitSystem::Imperial.length_to_meters(feet) - 50.0).abs() < 1e-9);
        assert!((UnitSystem::Imperial.temperature_from_celsius(20.0) - 68.0).abs() < 1e-9);
        assert!((UnitSystem::Imperial.temperature_to_celsius(68.0) - 20.0).abs() < 1e-9);
        assert!((UnitSystem::Imperial.area_from_square_meters(1.0) - feet * feet / 50.0 / 50.0).abs() < 1e-9);
        assert!((UnitSystem::Imperial.volume_from_cubic_meters(1.0) - (feet / 50.0).powi(3)).abs() < 1e-9);
        assert_eq!(UnitSystem::parse("imperial"), UnitSystem::Imperial);
        assert_eq!(UnitSystem::parse("metric"), UnitSystem::Metric);
        assert_eq!(UnitSystem::parse("unknown"), UnitSystem::Metric);
    }

    #[test]
    fn sound_adjustments_and_speaker_aim_are_normalized() {
        let raw = serde_json::json!({
            "preDelayMs": 999,
            "earlyGainDb": -99,
            "tailGainDb": 99,
            "clarity": 150,
            "hfDampingDb": -4,
            "tailDecayScale": 0.1,
            "wetWidth": 4,
            "bassMonoHz": 999,
            "duckingDb": 99,
            "presenceDuckDb": 99,
            "limiter": true,
            "binauralAmount": 99,
            "aimDegrees": [90, 999],
            "aimPitchDeg": [999, -999],
            "beamWidthDeg": [10, 999]
        });
        let room = normalize_room_value(&raw);
        assert_eq!(room.pre_delay_ms, MAX_PRE_DELAY_MS);
        assert_eq!(room.early_gain_db, MIN_EARLY_GAIN_DB);
        assert_eq!(room.tail_gain_db, MAX_TAIL_GAIN_DB);
        assert_eq!(room.clarity, MAX_CLARITY);
        assert_eq!(room.hf_damping_db, MIN_HF_DAMPING_DB);
        assert_eq!(room.tail_decay_scale, MIN_TAIL_DECAY_SCALE);
        assert_eq!(room.wet_width, MAX_WET_WIDTH);
        assert_eq!(room.bass_mono_hz, MAX_BASS_MONO_HZ);
        assert_eq!(room.ducking_db, MAX_DUCKING_DB);
        assert_eq!(room.presence_duck_db, MAX_PRESENCE_DUCK_DB);
        assert!(room.limiter);
        assert_eq!(room.binaural_amount, MAX_BINAURAL_AMOUNT);
        assert_eq!(room.aim_degrees.len(), 2);
        assert_eq!(room.aim_degrees[0], 90.0);
        assert_eq!(room.aim_degrees[1], 360.0);
        assert_eq!(room.aim_pitch_deg[0], 90.0);
        assert_eq!(room.aim_pitch_deg[1], -90.0);
        assert_eq!(room.beam_width_deg[0], 30.0);
        assert_eq!(room.beam_width_deg[1], 160.0);
        let round_trip = RoomState::from_json_str(&room.to_json_pretty());
        assert_eq!(round_trip.pre_delay_ms, room.pre_delay_ms);
        assert_eq!(round_trip.tail_decay_scale, room.tail_decay_scale);
        assert_eq!(round_trip.beam_width_deg, room.beam_width_deg);
        assert!(round_trip.limiter);
    }

    #[test]
    fn reflection_filters_are_normalized_and_bounded() {
        let raw = serde_json::json!({
            "reflectionFilters": [
                {"hz": 99999, "q": 99, "rate": 150, "on": false, "shape": "HPQ"},
                {"hz": 1, "q": 0, "rate": -5, "on": true, "shape": 3},
                {"hz": 1000, "shape": "low shelf"},
                {"hz": 2000, "shape": "unknown"},
                {"hz": 3000, "shape": "BP"},
                {"hz": 4000, "shape": "AP"},
                {"hz": 5000, "shape": "PK"}
            ]
        });
        let room = normalize_room_value(&raw);
        assert_eq!(room.reflection_filters.len(), MAX_REFLECTION_FILTERS);
        assert_eq!(room.reflection_filters[0].hz, MAX_REFLECTION_FILTER_HZ);
        assert_eq!(room.reflection_filters[0].q, MAX_REFLECTION_FILTER_Q);
        assert_eq!(room.reflection_filters[0].rate, MAX_REFLECTION_FILTER_RATE);
        assert!(!room.reflection_filters[0].on);
        assert_eq!(room.reflection_filters[0].shape, "HPQ");
        assert_eq!(room.reflection_filters[1].hz, MIN_REFLECTION_FILTER_HZ);
        assert_eq!(room.reflection_filters[1].q, MIN_REFLECTION_FILTER_Q);
        assert_eq!(room.reflection_filters[1].rate, MIN_REFLECTION_FILTER_RATE);
        assert!(room.reflection_filters[1].on);
        assert_eq!(room.reflection_filters[1].shape, "HPQ");
        assert_eq!(room.reflection_filters[2].shape, "LSC");
        assert_eq!(room.reflection_filters[3].shape, "PK");
        assert_eq!(room.reflection_filters[4].shape, "BP");
        assert_eq!(room.reflection_filters[5].shape, "AP");
        assert_eq!(reflection_filter_shape_index("ap"), 7);
        let round_trip = RoomState::from_json_str(&room.to_json_pretty());
        assert_eq!(round_trip.reflection_filters, room.reflection_filters);
    }

    #[test]
    fn metrics_are_consistent() {
        let room = RoomState::default();
        let metrics = compute_room_metrics(&room);
        assert_eq!(metrics.bands.len(), 7);
        assert!((metrics.volume_m3 - 5.0 * 4.0 * 2.7).abs() < 1e-9);
        assert!((metrics.sound_speed - speed_of_sound(20.0)).abs() < 1e-9);
        assert!(metrics.bands.iter().all(|band| band.rt60_sabine.is_finite() && band.rt60_sabine > 0.0));
    }
}
