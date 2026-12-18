//! Embedded shipping payload for the Lyra EQ installer.

pub const APP_VERSION: &str = "0.3.5b";
pub const PRODUCT_NAME: &str = "Lyra EQ";
pub const PUBLISHER: &str = "Lyra EQ";
pub const ENGINE_MARKER_FILE: &str = "LyraEqualizerAPO.version";
pub const ENGINE_MARKER_PREFIX: &str = "Lyra Equalizer APO ";
pub const OUTDATED_ENGINE_NOTICE: &str = "Outdated Version of Lyra Equalizer APO detected.";
pub const ENGINE_FILES: &[&str] = &[
    "EqualizerAPO.dll",
    "fftw3f.dll",
    "fftw3f_threads.dll",
    "sndfile.dll",
];

pub const LICENSE_TEXT: &str = include_str!("../../src/EqualizerAPO/License.txt");

pub const DEFAULT_CONFIG: &[u8] = b"# Lyra EQ\r\nPreamp: 0\r\n";

pub struct PayloadFile {
    pub relative_path: &'static str,
    pub bytes: &'static [u8],
    pub overwrite: bool,
}

pub const PAYLOAD: &[PayloadFile] = &[
    PayloadFile {
        relative_path: "LyraEQ.exe",
        bytes: include_bytes!("../../LyraEQ.exe"),
        overwrite: true,
    },
    PayloadFile {
        relative_path: "LyraEQBackend.dll",
        bytes: include_bytes!("../../LyraEQBackend.dll"),
        overwrite: true,
    },
    PayloadFile {
        relative_path: "EqualizerAPO.dll",
        bytes: include_bytes!("../../build/optimized/EqualizerAPO.dll"),
        overwrite: true,
    },
    PayloadFile {
        relative_path: "fftw3f.dll",
        bytes: include_bytes!("../../build/optimized/fftw3f.dll"),
        overwrite: true,
    },
    PayloadFile {
        relative_path: "fftw3f_threads.dll",
        bytes: include_bytes!("../../build/optimized/fftw3f_threads.dll"),
        overwrite: true,
    },
    PayloadFile {
        relative_path: "sndfile.dll",
        bytes: include_bytes!("../../build/optimized/sndfile.dll"),
        overwrite: true,
    },
    PayloadFile {
        relative_path: "License.txt",
        bytes: LICENSE_TEXT.as_bytes(),
        overwrite: true,
    },
    PayloadFile {
        relative_path: "Models/argus_face_detector.agn",
        bytes: include_bytes!("../../studio/Models/argus_face_detector.agn"),
        overwrite: true,
    },
    PayloadFile {
        relative_path: "Models/argus_face_mesh.agn",
        bytes: include_bytes!("../../studio/Models/argus_face_mesh.agn"),
        overwrite: true,
    },
    PayloadFile {
        relative_path: "config/example.txt",
        bytes: include_bytes!("../../src/EqualizerAPO/Setup/config/example.txt"),
        overwrite: false,
    },
    PayloadFile {
        relative_path: "config/demo.txt",
        bytes: include_bytes!("../../src/EqualizerAPO/Setup/config/demo.txt"),
        overwrite: false,
    },
    PayloadFile {
        relative_path: "config/multichannel.txt",
        bytes: include_bytes!("../../src/EqualizerAPO/Setup/config/multichannel.txt"),
        overwrite: false,
    },
    PayloadFile {
        relative_path: "config/iir_lowpass.txt",
        bytes: include_bytes!("../../src/EqualizerAPO/Setup/config/iir_lowpass.txt"),
        overwrite: false,
    },
    PayloadFile {
        relative_path: "config/selective_delay.txt",
        bytes: include_bytes!("../../src/EqualizerAPO/Setup/config/selective_delay.txt"),
        overwrite: false,
    },
];

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn shipping_payload_contains_required_runtime_files() {
        for required in [
            "LyraEQ.exe",
            "LyraEQBackend.dll",
            "EqualizerAPO.dll",
            "fftw3f.dll",
            "fftw3f_threads.dll",
            "sndfile.dll",
            "License.txt",
        ] {
            let file = PAYLOAD
                .iter()
                .find(|entry| entry.relative_path == required)
                .unwrap_or_else(|| panic!("missing payload file {}", required));
            assert!(!file.bytes.is_empty(), "empty payload {}", required);
        }
        assert!(PAYLOAD.iter().any(|entry| entry.relative_path == "config/example.txt"));
        assert!(PAYLOAD.iter().any(|entry| entry.relative_path == "Models/argus_face_detector.agn"));
        assert!(PAYLOAD.iter().any(|entry| entry.relative_path == "Models/argus_face_mesh.agn"));
        for engine_file in ENGINE_FILES {
            let entry = PAYLOAD
                .iter()
                .find(|entry| entry.relative_path == *engine_file)
                .unwrap_or_else(|| panic!("missing engine payload file {}", engine_file));
            assert!(entry.overwrite, "engine payload {} must overwrite older files", engine_file);
            assert!(!entry.bytes.is_empty(), "empty engine payload {}", engine_file);
        }
        assert!(!LICENSE_TEXT.is_empty());
    }
}


