//! Equalizer APO room circuit configuration generation (dynamic BRIR convolution).
//! Generates the static Equalizer APO circuit fed by the shared-memory room BRIR.

/// Generate the static virtual-room stereo convolution circuit for Equalizer APO.
/// The BRIR itself is provided at runtime through shared memory, so the circuit
/// text is constant for a given original-channel mix.
pub fn generate_room_brir_apo_config(original_mix_db: Option<f64>) -> String {
    let mix_db = original_mix_db.filter(|value| value.is_finite()).map(|value| value.clamp(-60.0, 6.0));
    let mut lines: Vec<String> = Vec::new();
    lines.push("# Lyra EQ dynamic room simulation circuit (shared-memory stereo binaural BRIR convolution)".to_string());
    lines.push("# Virtual room circuit for Equalizer APO (direct stereo binaural convolution)".to_string());
    if let Some(db) = mix_db {
        lines.push(format!(
            "# Original channel mix: dry L/R passed through alongside the room simulation at {:+.1} dB",
            db
        ));
    }
    match mix_db {
        Some(db) => lines.push(format!("DynamicConvolution: LyraEQRoom {:.1}", db)),
        None => lines.push("DynamicConvolution: LyraEQRoom".to_string()),
    }
    format!("{}\r\n", lines.join("\r\n"))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn active_lines(text: &str) -> Vec<&str> {
        text.lines()
            .filter(|line| {
                let trimmed = line.trim();
                !trimmed.is_empty() && !trimmed.starts_with('#')
            })
            .collect()
    }

    #[test]
    fn brir_snippet_uses_static_dynamic_convolution_circuit() {
        let text = generate_room_brir_apo_config(None);
        assert!(text.starts_with("# Lyra EQ dynamic room simulation circuit"));
        assert!(text.contains("# Virtual room circuit for Equalizer APO"));
        assert_eq!(active_lines(&text), vec!["DynamicConvolution: LyraEQRoom"]);
        assert!(text.ends_with("DynamicConvolution: LyraEQRoom\r\n"));
        assert!(!text.contains("Copy:"));
        assert!(!text.contains("Channel:"));
        assert!(!text.contains("If: sampleRate"));
        assert!(!text.contains("EndIf"));
        assert!(!text.contains("room-brir-"));
        assert!(!text.contains(".wav"));
        assert!(text.ends_with("\r\n"));
        assert_eq!(text, generate_room_brir_apo_config(None));
    }

    #[test]
    fn brir_snippet_mixes_dry_original_channels_at_requested_volume() {
        let text = generate_room_brir_apo_config(Some(-6.0));
        assert!(text.contains("dry L/R passed through alongside the room simulation at -6.0 dB"));
        assert_eq!(active_lines(&text), vec!["DynamicConvolution: LyraEQRoom -6.0"]);
        assert!(text.ends_with("DynamicConvolution: LyraEQRoom -6.0\r\n"));
        assert!(!text.contains("Copy:"));
        assert!(!text.contains("Channel:"));
        assert!(!text.contains("If: sampleRate"));
        assert!(!text.contains("EndIf"));
        assert!(!text.contains(".wav"));

        let unity = generate_room_brir_apo_config(Some(0.0));
        assert!(unity.contains("Original channel mix"));
        assert_eq!(active_lines(&unity), vec!["DynamicConvolution: LyraEQRoom 0.0"]);
        assert!(unity.ends_with("DynamicConvolution: LyraEQRoom 0.0\r\n"));

        let no_mix = generate_room_brir_apo_config(None);
        assert!(!no_mix.contains("Original channel mix"));
        assert_eq!(active_lines(&no_mix), vec!["DynamicConvolution: LyraEQRoom"]);
    }
}
