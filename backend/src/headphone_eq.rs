//! Headphone frequency-response catalog and correction profiles.
//!
//! Downloads the AutoEq result index and per-headphone FR/parametric correction
//! files, caching them under the active data directory.

use crate::dsp::{biquad_coefficients, import_eq_curve, Band, CurveMode, EqState, QMode};
use serde::{Deserialize, Serialize};
use std::fs;
use std::os::windows::process::CommandExt;
use std::path::{Path, PathBuf};
use std::process::Command;

const CATALOG_URL: &str =
    "https://raw.githubusercontent.com/jaakkopasanen/AutoEq/master/results/INDEX.md";
const RESULTS_BASE_URL: &str =
    "https://raw.githubusercontent.com/jaakkopasanen/AutoEq/master/results/";
const CREATE_NO_WINDOW: u32 = 0x0800_0000;

#[derive(Clone, Debug, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "camelCase")]
pub struct HeadphoneEntry {
    pub id: String,
    pub name: String,
    pub source: String,
    pub measurement: String,
    pub display_name: String,
}

fn default_correction_kind() -> String {
    "autoeq".to_string()
}

#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
#[serde(rename_all = "camelCase")]
pub struct WooferConfig {
    pub crossover_hz: f64,
    pub gain_db: f64,
}

#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
#[serde(rename_all = "camelCase")]
pub struct HeadphoneCorrection {
    pub id: String,
    pub name: String,
    pub source: String,
    pub preamp_db: f64,
    pub bands: Vec<Band>,
    #[serde(default = "default_correction_kind")]
    pub kind: String,
    #[serde(default)]
    pub target: String,
    #[serde(default)]
    pub target_id: String,
    #[serde(default)]
    pub room_signature: String,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub woofer: Option<WooferConfig>,
}

#[derive(Clone, Debug, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct HeadphoneCurve {
    pub entry: HeadphoneEntry,
    pub frequencies: Vec<f64>,
    pub raw_db: Vec<f64>,
    pub smoothed_db: Vec<f64>,
    pub target_db: Vec<f64>,
    pub equalization_db: Vec<f64>,
    pub correction: HeadphoneCorrection,
}

fn cache_dir(data_dir: &Path) -> PathBuf {
    data_dir.join("headphone-curves")
}

fn catalog_path(data_dir: &Path) -> PathBuf {
    cache_dir(data_dir).join("catalog.json")
}

pub(crate) fn fnv1a64(text: &str) -> u64 {
    let mut hash = 0xcbf29ce484222325u64;
    for byte in text.as_bytes() {
        hash ^= *byte as u64;
        hash = hash.wrapping_mul(0x100000001b3);
    }
    hash
}

fn curve_path(data_dir: &Path, id: &str) -> PathBuf {
    cache_dir(data_dir)
        .join("curves")
        .join(format!("{:016x}.json", fnv1a64(id)))
}

fn percent_decode(text: &str) -> String {
    let bytes = text.as_bytes();
    let mut decoded = Vec::with_capacity(bytes.len());
    let mut index = 0usize;
    while index < bytes.len() {
        if bytes[index] == b'%' && index + 2 < bytes.len() {
            let hi = (bytes[index + 1] as char).to_digit(16);
            let lo = (bytes[index + 2] as char).to_digit(16);
            if let (Some(hi), Some(lo)) = (hi, lo) {
                decoded.push(((hi << 4) | lo) as u8);
                index += 3;
                continue;
            }
        }
        decoded.push(bytes[index]);
        index += 1;
    }
    String::from_utf8_lossy(&decoded).to_string()
}

pub(crate) fn percent_encode_segment(text: &str) -> String {
    let mut encoded = String::with_capacity(text.len());
    for byte in text.bytes() {
        let keep = byte.is_ascii_alphanumeric() || matches!(byte, b'-' | b'_' | b'.' | b'~');
        if keep {
            encoded.push(byte as char);
        } else {
            encoded.push_str(&format!("%{:02X}", byte));
        }
    }
    encoded
}

fn percent_encode_path(path: &str) -> String {
    path.split('/')
        .map(percent_encode_segment)
        .collect::<Vec<_>>()
        .join("/")
}

pub(crate) fn http_get_text(url: &str) -> Result<String, String> {
    http_get_text_with_auth(url, None)
}

pub(crate) fn http_get_bytes_with_auth(
    url: &str,
    bearer_token: Option<&str>,
) -> Result<Vec<u8>, String> {
    let mut command = Command::new("curl.exe");
    command.args([
        "-fsSL",
        "--max-time",
        "45",
        "-A",
        "LyraEQ-HeadphoneCorrection/1.0",
    ]);
    if let Some(token) = bearer_token {
        command.arg("-H").arg(format!("Authorization: Bearer {}", token));
    }
    command.arg(url).creation_flags(CREATE_NO_WINDOW);
    let output = command
        .output()
        .map_err(|error| format!("could not start curl.exe: {}", error))?;
    if !output.status.success() {
        let stderr = String::from_utf8_lossy(&output.stderr);
        return Err(format!(
            "download failed ({}): {}",
            output.status.code().unwrap_or(-1),
            stderr.trim()
        ));
    }
    Ok(output.stdout)
}

pub(crate) fn http_get_text_with_auth(
    url: &str,
    bearer_token: Option<&str>,
) -> Result<String, String> {
    let bytes = http_get_bytes_with_auth(url, bearer_token)?;
    String::from_utf8(bytes).map_err(|_| "downloaded data was not valid UTF-8".to_string())
}

pub(crate) fn http_download_file(
    url: &str,
    destination: &Path,
    bearer_token: Option<&str>,
) -> Result<(), String> {
    let mut command = Command::new("curl.exe");
    command.args([
        "-fsSL",
        "--max-time",
        "90",
        "-A",
        "LyraEQ-HeadphoneCorrection/1.0",
    ]);
    if let Some(token) = bearer_token {
        command.arg("-H").arg(format!("Authorization: Bearer {}", token));
    }
    command
        .arg("-o")
        .arg(destination)
        .arg(url)
        .creation_flags(CREATE_NO_WINDOW);
    let output = command
        .output()
        .map_err(|error| format!("could not start curl.exe: {}", error))?;
    if !output.status.success() {
        let stderr = String::from_utf8_lossy(&output.stderr);
        return Err(format!(
            "download failed ({}): {}",
            output.status.code().unwrap_or(-1),
            stderr.trim()
        ));
    }
    Ok(())
}

pub fn parse_catalog(markdown: &str) -> Vec<HeadphoneEntry> {
    let mut entries: Vec<HeadphoneEntry> = Vec::new();
    for line in markdown.lines() {
        let line = line.trim();
        let Some(rest) = line.strip_prefix("- [") else {
            continue;
        };
        let Some((name, link_and_rest)) = rest.split_once("](") else {
            continue;
        };
        let Some((link, after)) = link_and_rest.split_once(')') else {
            continue;
        };
        let path = percent_decode(link.trim().trim_start_matches("./"));
        if path.is_empty() || path.starts_with("..") {
            continue;
        }
        let after = after.trim();
        let by = after.strip_prefix("by ").unwrap_or(after);
        let mut split = by.splitn(2, " on ");
        let source = split.next().unwrap_or("AutoEq").trim().to_string();
        let measurement = split.next().unwrap_or("").trim().to_string();
        let name = name.trim().to_string();
        let display_name = if measurement.is_empty() {
            format!("{} — {}", name, source)
        } else {
            format!("{} — {} ({})", name, source, measurement)
        };
        if entries.iter().any(|entry| entry.id == path) {
            continue;
        }
        entries.push(HeadphoneEntry {
            id: path,
            name,
            source,
            measurement,
            display_name,
        });
    }
    entries.sort_by(|left, right| {
        left.name
            .to_lowercase()
            .cmp(&right.name.to_lowercase())
            .then_with(|| left.source.to_lowercase().cmp(&right.source.to_lowercase()))
            .then_with(|| left.measurement.to_lowercase().cmp(&right.measurement.to_lowercase()))
    });
    entries
}

pub fn cached_catalog(data_dir: &Path) -> Vec<HeadphoneEntry> {
    fs::read_to_string(catalog_path(data_dir))
        .ok()
        .and_then(|text| serde_json::from_str::<Vec<HeadphoneEntry>>(&text).ok())
        .unwrap_or_default()
}

pub fn load_catalog(data_dir: &Path, refresh: bool) -> Result<Vec<HeadphoneEntry>, String> {
    if !refresh {
        let cached = cached_catalog(data_dir);
        if !cached.is_empty() {
            return Ok(cached);
        }
    }
    let text = http_get_text(CATALOG_URL)?;
    let entries = parse_catalog(&text);
    if entries.is_empty() {
        return Err("AutoEq headphone index was empty or could not be parsed.".to_string());
    }
    let dir = cache_dir(data_dir);
    fs::create_dir_all(&dir).map_err(|error| format!("create headphone cache: {}", error))?;
    let text = serde_json::to_string(&entries).map_err(|error| format!("serialize catalog: {}", error))?;
    fs::write(catalog_path(data_dir), text).map_err(|error| format!("write catalog cache: {}", error))?;
    Ok(entries)
}

struct ParsedCsv {
    frequencies: Vec<f64>,
    raw_db: Vec<f64>,
    smoothed_db: Vec<f64>,
    target_db: Vec<f64>,
    equalization_db: Vec<f64>,
}

fn parse_curve_csv(text: &str) -> Result<ParsedCsv, String> {
    let mut lines = text.lines();
    let header_line = lines.next().ok_or_else(|| "FR CSV is empty".to_string())?;
    let headers: Vec<String> = header_line
        .split(',')
        .map(|column| column.trim().trim_start_matches('\u{feff}').to_string())
        .collect();
    let find = |name: &str| headers.iter().position(|column| column == name);
    let frequency_index = find("frequency").ok_or_else(|| "FR CSV has no frequency column".to_string())?;
    let raw_index = find("raw").ok_or_else(|| "FR CSV has no raw column".to_string())?;
    let smoothed_index = find("smoothed").unwrap_or(raw_index);
    let target_index = find("target");
    let equalization_index = find("equalization");
    let mut frequencies = Vec::new();
    let mut raw_db = Vec::new();
    let mut smoothed_db = Vec::new();
    let mut target_db = Vec::new();
    let mut equalization_db = Vec::new();
    for line in lines {
        let line = line.trim();
        if line.is_empty() {
            continue;
        }
        let columns: Vec<&str> = line.split(',').collect();
        let read = |index: usize| -> Option<f64> {
            columns.get(index).and_then(|value| value.trim().parse::<f64>().ok())
        };
        let Some(frequency) = read(frequency_index) else {
            continue;
        };
        let Some(raw) = read(raw_index) else {
            continue;
        };
        if !frequency.is_finite() || !raw.is_finite() {
            continue;
        }
        let smoothed = read(smoothed_index).unwrap_or(raw);
        let target = target_index.and_then(read).unwrap_or(0.0);
        let equalization = equalization_index.and_then(read).unwrap_or(target - raw);
        frequencies.push(frequency);
        raw_db.push(raw);
        smoothed_db.push(smoothed);
        target_db.push(target);
        equalization_db.push(equalization);
    }
    if frequencies.len() < 2 {
        return Err("FR CSV contained fewer than two usable points.".to_string());
    }
    Ok(ParsedCsv {
        frequencies,
        raw_db,
        smoothed_db,
        target_db,
        equalization_db,
    })
}

pub fn cached_curve(data_dir: &Path, id: &str) -> Option<HeadphoneCurve> {
    fs::read_to_string(curve_path(data_dir, id))
        .ok()
        .and_then(|text| serde_json::from_str::<HeadphoneCurve>(&text).ok())
}

pub fn load_curve(
    data_dir: &Path,
    entry: &HeadphoneEntry,
    refresh: bool,
) -> Result<HeadphoneCurve, String> {
    if !refresh {
        if let Some(curve) = cached_curve(data_dir, &entry.id) {
            return Ok(curve);
        }
    }
    let segments: Vec<&str> = entry.id.split('/').collect();
    let file_base = segments
        .last()
        .copied()
        .ok_or_else(|| "headphone entry has no result folder".to_string())?;
    let folder_url = format!("{}{}", RESULTS_BASE_URL, percent_encode_path(&entry.id));
    let csv_url = format!(
        "{}/{}",
        folder_url,
        percent_encode_segment(&format!("{}.csv", file_base))
    );
    let peq_url = format!(
        "{}/{}",
        folder_url,
        percent_encode_segment(&format!("{} ParametricEQ.txt", file_base))
    );
    let csv_text = http_get_text(&csv_url)?;
    let parsed = parse_curve_csv(&csv_text)?;
    let peq_text = http_get_text(&peq_url)?;
    let imported = import_eq_curve(&peq_text)
        .map_err(|error| format!("could not parse AutoEq ParametricEQ: {}", error))?;
    let state = imported.state.normalized();
    if state.bands.is_empty() {
        return Err("AutoEq ParametricEQ contained no correction filters.".to_string());
    }
    let correction = HeadphoneCorrection {
        id: entry.id.clone(),
        name: entry.name.clone(),
        source: entry.source.clone(),
        preamp_db: state.preamp,
        bands: state.bands,
        kind: default_correction_kind(),
        target: String::new(),
        target_id: String::new(),
        room_signature: String::new(),
        woofer: None,
    };
    let curve = HeadphoneCurve {
        entry: entry.clone(),
        frequencies: parsed.frequencies,
        raw_db: parsed.raw_db,
        smoothed_db: parsed.smoothed_db,
        target_db: parsed.target_db,
        equalization_db: parsed.equalization_db,
        correction,
    };
    let dir = curve_path(data_dir, &entry.id);
    if let Some(parent) = dir.parent() {
        fs::create_dir_all(parent).map_err(|error| format!("create curve cache: {}", error))?;
    }
    let text = serde_json::to_string(&curve).map_err(|error| format!("serialize curve: {}", error))?;
    fs::write(&dir, text).map_err(|error| format!("write curve cache: {}", error))?;
    Ok(curve)
}

pub fn correction_eq_state(correction: &HeadphoneCorrection) -> EqState {
    EqState {
        version: 1,
        preamp: correction.preamp_db,
        bypass: false,
        range: 12,
        bands: correction.bands.clone(),
        curve_mode: CurveMode::Biquad,
        q_mode: QMode::Constant,
    }
}

pub fn apply_correction_to_stereo(
    left: &mut [f32],
    right: &mut [f32],
    sample_rate: f64,
    correction: &HeadphoneCorrection,
) {
    let sr = sample_rate.max(1.0);
    let preamp = 10.0f64.powf(correction.preamp_db / 20.0);
    let filters: Vec<_> = correction
        .bands
        .iter()
        .filter(|band| band.enabled)
        .map(|band| biquad_coefficients(band, sr))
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

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn catalog_parser_reads_autoeq_index_links() {
        let sample = "# Index\n- [Test Headphone](./oratory1990/over-ear/Test%20Headphone) by oratory1990 on GRAS\n- [Other](./crinacle/711%20in-ear/Other) by crinacle\n";
        let entries = parse_catalog(sample);
        assert_eq!(entries.len(), 2);
        let test = entries.iter().find(|entry| entry.name == "Test Headphone").unwrap();
        assert_eq!(test.id, "oratory1990/over-ear/Test Headphone");
        assert_eq!(test.source, "oratory1990");
        assert_eq!(test.measurement, "GRAS");
        assert!(test.display_name.contains("Test Headphone"));
        assert_eq!(
            percent_encode_path(&test.id),
            "oratory1990/over-ear/Test%20Headphone"
        );
    }

    #[test]
    fn curve_csv_parser_reads_fr_columns() {
        let csv = "frequency,raw,smoothed,error,error_smoothed,equalization,parametric_eq,fixed_band_eq,equalized_raw,equalized_smoothed,target\n20,2.32,2.32,1.09,1.09,-1.08,-0.77,-0.54,1.24,1.24,1.23\n1000,0.5,0.5,0.0,0.0,-0.5,-0.5,-0.5,0.0,0.0,0.5\n";
        let parsed = parse_curve_csv(csv).unwrap();
        assert_eq!(parsed.frequencies, vec![20.0, 1000.0]);
        assert_eq!(parsed.raw_db, vec![2.32, 0.5]);
        assert_eq!(parsed.target_db, vec![1.23, 0.5]);
        assert_eq!(parsed.equalization_db, vec![-1.08, -0.5]);
    }

    #[test]
    fn legacy_correction_json_defaults_to_autoeq_target() {
        let old = r#"{"id":"test","name":"Test","source":"test","preampDb":-1.0,"bands":[]}"#;
        let correction: HeadphoneCorrection = serde_json::from_str(old).unwrap();
        assert_eq!(correction.kind, "autoeq");
        assert!(correction.target.is_empty());
        assert!(correction.target_id.is_empty());
        assert!(correction.room_signature.is_empty());
        assert!(correction.woofer.is_none());
    }

    #[test]
    fn headphone_correction_filters_are_finite() {
        let correction = HeadphoneCorrection {
            id: "test".to_string(),
            name: "Test".to_string(),
            source: "test".to_string(),
            preamp_db: -3.0,
            bands: vec![Band::new("PK", 1000.0, -6.0, 1.0)],
            kind: default_correction_kind(),
            target: String::new(),
            target_id: String::new(),
            room_signature: String::new(),
            woofer: None,
        };
        let mut left = vec![0.25f32; 256];
        let mut right = vec![-0.25f32; 256];
        apply_correction_to_stereo(&mut left, &mut right, 48000.0, &correction);
        assert!(left.iter().chain(right.iter()).all(|value| value.is_finite()));
        assert!(left.iter().all(|value| value.abs() < 0.25));
    }
}
