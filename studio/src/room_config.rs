//! Equalizer APO room circuit configuration generation (BRIR convolution).
//! Generates Equalizer APO room-convolution snippets for the native Room Simulator.

use crate::dsp::format_fixed;
use crate::room_data::RoomState;

pub const DEFAULT_MAX_PATHS_PER_EAR: i32 = 12;
pub const MIN_PATHS_PER_EAR: i32 = 1;
pub const MAX_PATHS_PER_EAR: i32 = 24;

pub fn normalize_brir_files(files: &[(u32, String)]) -> Vec<(u32, String)> {
    let mut sorted: Vec<(u32, String)> = files
        .iter()
        .filter(|(rate, path)| *rate > 0 && !path.is_empty())
        .cloned()
        .collect();
    sorted.sort_by_key(|(rate, _)| *rate);
    sorted
}

/// Generate the virtual-room stereo convolution circuit for Equalizer APO.
/// `brir_files_by_rate` contains (sample_rate, file_path) pairs.
pub fn generate_room_brir_apo_config(
    room_input: &RoomState,
    brir_files_by_rate: &[(u32, String)],
    max_paths_per_ear: Option<i32>,
    original_mix_db: Option<f64>,
) -> Result<String, String> {
    let room = room_input.normalized();
    let files = normalize_brir_files(brir_files_by_rate);
    if files.is_empty() {
        return Err("generate_room_brir_apo_config requires at least one sample-rate BRIR WAV path".to_string());
    }
    let max_paths = max_paths_per_ear
        .unwrap_or(DEFAULT_MAX_PATHS_PER_EAR)
        .clamp(MIN_PATHS_PER_EAR, MAX_PATHS_PER_EAR);
    let mix_db = original_mix_db.filter(|value| value.is_finite()).map(|value| value.clamp(-60.0, 6.0));
    let mix_gain = mix_db.map(|db| 10.0f64.powf(db / 20.0)).filter(|gain| *gain > 0.0);
    let mut lines: Vec<String> = Vec::new();
    lines.push("# Virtual room circuit for Equalizer APO (discrete speaker/path/ear BRIR convolution)".to_string());
    lines.push(format!(
        "# Room {} x {} x {} m, temp {} C, order {}, max time {} ms",
        format_fixed(room.width, 2),
        format_fixed(room.depth, 2),
        format_fixed(room.height, 2),
        format_fixed(room.temperature_c, 1),
        room.reflection_order,
        format_fixed(room.max_reflection_time_ms, 0)
    ));
    lines.push(format!(
        "# Surfaces: wall {}, floor {}, ceiling {}",
        room.wall_material, room.floor_material, room.ceiling_material
    ));
    lines.push(format!(
        "# BRIR: 4-channel float WAV (A->L ear, A->R ear, B->L ear, B->R ear); up to {} early paths/ear plus per-band RT60 diffuse tail",
        max_paths
    ));
    lines.push("# Stereo input L drives virtual speaker A; R drives virtual speaker B.".to_string());
    lines.push("# Channel order: virtual speaker path -> ear convolution -> binaural L/R mix.".to_string());
    if let Some(db) = mix_db {
        lines.push(format!(
            "# Original channel mix: dry L/R passed through alongside the BRIR output at {:+.1} dB",
            db
        ));
    }
    let (dry_left, dry_right) = if let Some(gain) = mix_gain {
        let factor = format_linear_gain(gain);
        if factor == "1" {
            ("+L".to_string(), "+R".to_string())
        } else {
            (format!("+{}*L", factor), format!("+{}*R", factor))
        }
    } else {
        (String::new(), String::new())
    };
    for (index, (rate, file_path)) in files.iter().enumerate() {
        let base = format!("R{}", index);
        let prefix = if index == 0 { "If:" } else { "ElseIf:" };
        lines.push(format!("{} sampleRate == {}", prefix, (*rate as f64).round() as u32));
        lines.push(format!(
            "Copy: {base}A1L=L {base}A1R=L {base}B2L=R {base}B2R=R"
        ));
        lines.push(format!(
            "Channel: {base}A1L {base}A1R {base}B2L {base}B2R"
        ));
        lines.push(format!("Convolution: {}", file_path));
        lines.push(format!(
            "Copy: L={base}A1L+{base}B2L{} R={base}A1R+{base}B2R{}",
            dry_left, dry_right
        ));
    }
    lines.push("EndIf:".to_string());
    Ok(format!("{}\r\n", lines.join("\r\n")))
}

fn format_linear_gain(gain: f64) -> String {
    if (gain - 1.0).abs() < 1e-6 {
        return "1".to_string();
    }
    let text = format!("{:.6}", gain);
    text.trim_end_matches('0').trim_end_matches('.').to_string()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn brir_snippet_has_sample_rate_branches() {
        let room = RoomState::default();
        let files = vec![(48000, "room-brir-48000.wav".to_string()), (44100, "room-brir-44100.wav".to_string())];
        let text = generate_room_brir_apo_config(&room, &files, None, None).unwrap();
        assert!(text.starts_with("# Virtual room circuit"));
        assert!(text.contains("If: sampleRate == 44100\r\n"));
        assert!(text.contains("ElseIf: sampleRate == 48000\r\n"));
        assert!(text.contains("Convolution: room-brir-48000.wav\r\n"));
        assert!(text.contains("Copy: L=R0A1L+R0B2L R=R0A1R+R0B2R\r\n"));
        assert!(text.ends_with("EndIf:\r\n"));
    }

    #[test]
    fn brir_snippet_mixes_dry_original_channels_at_requested_volume() {
        let room = RoomState::default();
        let files = vec![(48000, "room-brir-48000.wav".to_string())];
        let text = generate_room_brir_apo_config(&room, &files, None, Some(-6.0)).unwrap();
        let factor = format_linear_gain(10.0f64.powf(-6.0 / 20.0));
        assert_eq!(factor, "0.501187");
        assert!(text.contains("dry L/R passed through alongside the BRIR output at -6.0 dB"));
        assert!(text.contains(&format!(
            "Copy: L=R0A1L+R0B2L+{}*L R=R0A1R+R0B2R+{}*R\r\n",
            factor, factor
        )));

        let unity = generate_room_brir_apo_config(&room, &files, None, Some(0.0)).unwrap();
        assert!(unity.contains("Copy: L=R0A1L+R0B2L+L R=R0A1R+R0B2R+R\r\n"));
    }
}
