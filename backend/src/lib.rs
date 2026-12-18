//! Lyra EQ backend: EQ DSP, room simulation, persistence, live updates and C ABI.

pub mod audio_devices;
pub mod audio_endpoint;
pub mod dsp;
pub mod ffi;
pub mod head_tracking;
pub mod headphone_eq;
pub mod peak_meter;
pub mod room_acoustics;
pub mod room_audio;
pub mod room_config;
pub mod room_data;
pub mod room_shared;
pub mod room_simd;
pub mod speaker_eq;
pub mod studio;
pub mod update;
