//! Shared-memory room-parameter transport between Lyra EQ and Equalizer APO.
//!
//! The publisher writes a compact 512-byte room snapshot into a file-backed
//! memory mapping under `%PUBLIC%\LyraEQ\room-params-v2.bin` that the APO's
//! room simulation filter polls using a seqlock protocol.

use crate::room_data::{
    absorption_at_frequency, default_room_positions, reflection_filter_shape_index, RoomState,
    WallSide, BAND_CENTERS_HZ,
};
use std::path::PathBuf;

pub const ROOM_PARAMS_TOTAL_BYTES: usize = 512;

const OFF_VERSION: usize = 0;
const OFF_SEQUENCE: usize = 4;
const OFF_READY: usize = 8;
const OFF_ROOM_PREAMP_DB: usize = 12;
const OFF_WIDTH: usize = 16;
const OFF_DEPTH: usize = 20;
const OFF_HEIGHT: usize = 24;
const OFF_TEMPERATURE_C: usize = 28;
const OFF_REFLECTION_ORDER: usize = 32;
const OFF_MAX_REFLECTION_TIME_MS: usize = 36;
const OFF_LISTENER_X: usize = 40;
const OFF_LISTENER_Y: usize = 44;
const OFF_LISTENER_FACING_DEG: usize = 48;
const OFF_SPEAKER0_X: usize = 52;
const OFF_SPEAKER0_Y: usize = 56;
const OFF_SPEAKER0_Z: usize = 60;
const OFF_SPEAKER0_GAIN_DB: usize = 64;
const OFF_SPEAKER0_POLARITY: usize = 68;
const OFF_SPEAKER1_X: usize = 72;
const OFF_SPEAKER1_Y: usize = 76;
const OFF_SPEAKER1_Z: usize = 80;
const OFF_SPEAKER1_GAIN_DB: usize = 84;
const OFF_SPEAKER1_POLARITY: usize = 88;
const OFF_LEFT_WALL_ABSORPTION: usize = 92;
const OFF_FLOOR_ABSORPTION: usize = 120;
const OFF_CEILING_ABSORPTION: usize = 148;
const OFF_RIGHT_WALL_ABSORPTION: usize = 176;
const OFF_FRONT_WALL_ABSORPTION: usize = 204;
const OFF_BACK_WALL_ABSORPTION: usize = 232;
const EXTRA_SPEAKER_CAPACITY: usize = 4;
const EXTRA_SPEAKER_BYTES: usize = 20;
const OFF_EXTRA_SPEAKERS: usize = 260;
const OFF_EXTRA_SPEAKER_COUNT: usize = OFF_EXTRA_SPEAKERS + EXTRA_SPEAKER_CAPACITY * EXTRA_SPEAKER_BYTES;
const OFF_WOOFER_LOWPASS_HZ: usize = OFF_EXTRA_SPEAKER_COUNT + 4;
const OFF_PRE_DELAY_MS: usize = OFF_WOOFER_LOWPASS_HZ + 4;
const OFF_EARLY_GAIN_DB: usize = OFF_PRE_DELAY_MS + 4;
const OFF_TAIL_GAIN_DB: usize = OFF_EARLY_GAIN_DB + 4;
const OFF_CLARITY: usize = OFF_TAIL_GAIN_DB + 4;
const OFF_HF_DAMPING_DB: usize = OFF_CLARITY + 4;
const OFF_TAIL_DECAY_SCALE: usize = OFF_HF_DAMPING_DB + 4;
const OFF_WET_WIDTH: usize = OFF_TAIL_DECAY_SCALE + 4;
const OFF_BASS_MONO_HZ: usize = OFF_WET_WIDTH + 4;
const OFF_DUCKING_DB: usize = OFF_BASS_MONO_HZ + 4;
const OFF_PRESENCE_DUCK_DB: usize = OFF_DUCKING_DB + 4;
const OFF_LIMITER: usize = OFF_PRESENCE_DUCK_DB + 4;
const OFF_SPEAKER_AIM_DEG: usize = OFF_LIMITER + 4;
const OFF_SPEAKER_AIM_PITCH_DEG: usize = OFF_SPEAKER_AIM_DEG + 6 * 4;
const OFF_SPEAKER_BEAM_WIDTH_DEG: usize = OFF_SPEAKER_AIM_PITCH_DEG + 6 * 4;
const OFF_REFLECTION_BAND_HZ: usize = OFF_SPEAKER_BEAM_WIDTH_DEG + 6 * 4;
const OFF_REFLECTION_BAND_Q_RATE: usize = OFF_REFLECTION_BAND_HZ + 6 * 4;
const OFF_RESERVED: usize = OFF_REFLECTION_BAND_Q_RATE + 6 * 4;

const _: [(); ROOM_PARAMS_TOTAL_BYTES] = [(); 512];
const _: [(); 0] = [(); (ROOM_PARAMS_TOTAL_BYTES - OFF_RESERVED) / 4];

#[cfg(test)]
pub(crate) static SHARED_TEST_LOCK: std::sync::Mutex<()> = std::sync::Mutex::new(());

// Serializes writers inside this process so multiple Studio instances (or
// parallel tests) cannot interleave seqlock updates on the same mapping.
static PUBLISH_LOCK: std::sync::Mutex<()> = std::sync::Mutex::new(());

fn shared_room_dir() -> PathBuf {
    let base = std::env::var_os("PUBLIC")
        .filter(|value| !value.is_empty())
        .map(PathBuf::from)
        .unwrap_or_else(|| PathBuf::from(r"C:\Users\Public"));
    base.join("LyraEQ")
}

fn shared_room_file() -> PathBuf {
    shared_room_dir().join("room-params-v2.bin")
}

#[derive(Clone, Copy, Debug, PartialEq)]
pub struct PublishedSpeaker {
    pub x: f32,
    pub y: f32,
    pub z: f32,
    pub gain_db: f32,
    pub polarity: i32,
}

impl Default for PublishedSpeaker {
    fn default() -> Self {
        PublishedSpeaker {
            x: 0.0,
            y: 0.0,
            z: 0.0,
            gain_db: 0.0,
            polarity: 1,
        }
    }
}

#[derive(Clone, Debug, PartialEq)]
pub struct PublishedRoomParams {
    pub sequence: i32,
    pub width: f32,
    pub depth: f32,
    pub height: f32,
    pub temperature_c: f32,
    pub reflection_order: i32,
    pub max_reflection_time_ms: f32,
    pub listener_x: f32,
    pub listener_y: f32,
    pub listener_facing_deg: f32,
    pub speaker0_x: f32,
    pub speaker0_y: f32,
    pub speaker0_z: f32,
    pub speaker0_gain_db: f32,
    pub speaker0_polarity: i32,
    pub speaker1_x: f32,
    pub speaker1_y: f32,
    pub speaker1_z: f32,
    pub speaker1_gain_db: f32,
    pub speaker1_polarity: i32,
    pub left_wall_absorption: [f32; 7],
    pub right_wall_absorption: [f32; 7],
    pub front_wall_absorption: [f32; 7],
    pub back_wall_absorption: [f32; 7],
    pub floor_absorption: [f32; 7],
    pub ceiling_absorption: [f32; 7],
    pub room_preamp_db: f32,
    pub extra_speakers: [PublishedSpeaker; EXTRA_SPEAKER_CAPACITY],
    pub extra_speaker_count: i32,
    pub woofer_lowpass_hz: f32,
    pub pre_delay_ms: f32,
    pub early_gain_db: f32,
    pub tail_gain_db: f32,
    pub clarity: f32,
    pub hf_damping_db: f32,
    pub tail_decay_scale: f32,
    pub wet_width: f32,
    pub bass_mono_hz: f32,
    pub ducking_db: f32,
    pub presence_duck_db: f32,
    pub limiter: i32,
    pub source_mode: i32,
    pub speaker_aim_deg: [f32; 6],
    pub speaker_aim_pitch_deg: [f32; 6],
    pub speaker_beam_width_deg: [f32; 6],
    pub reflection_band_hz: [f32; 6],
    pub reflection_band_q_rate: [i32; 6],
}

fn finite_f32(value: f64) -> f32 {
    if !value.is_finite() {
        return 0.0;
    }
    let narrowed = value as f32;
    if narrowed.is_finite() {
        narrowed
    } else {
        0.0
    }
}

fn absorption_curve(material: &str) -> [f32; 7] {
    std::array::from_fn(|index| {
        let value = absorption_at_frequency(material, BAND_CENTERS_HZ[index]);
        if value.is_finite() {
            value as f32
        } else {
            0.0
        }
    })
}

fn snapshot_from_room(room: &RoomState, room_preamp_db: f64) -> PublishedRoomParams {
    let room = room.normalized();
    let preamp_db = if room_preamp_db.is_finite() {
        room_preamp_db.clamp(-60.0, 0.0)
    } else {
        0.0
    };
    let (_, default_speakers) = default_room_positions(room.width, room.depth);
    let speaker0 = room
        .speakers
        .first()
        .cloned()
        .unwrap_or_else(|| default_speakers[0].clone());
    let speaker1 = room
        .speakers
        .get(1)
        .cloned()
        .unwrap_or_else(|| default_speakers[1].clone());
    let mut reflection_band_hz = [0.0f32; 6];
    let mut reflection_band_q_rate = [0i32; 6];
    for (index, filter) in room.reflection_filters.iter().take(6).enumerate() {
        // Bits 0..10: Q*100, bits 11..24: rate*100, bits 25..27: filter shape
        // index, bit 31: disabled. The remaining bits stay zero.
        let q11 = ((filter.q.clamp(0.1, 20.0) * 100.0).round() as i32) & 0x7FF;
        let rate14 = ((filter.rate.clamp(0.0, 100.0) * 100.0).round() as i32) & 0x3FFF;
        let shape3 = reflection_filter_shape_index(&filter.shape) as i32 & 0x7;
        let disabled = if filter.on { 0 } else { i32::MIN };
        reflection_band_hz[index] = finite_f32(filter.hz);
        reflection_band_q_rate[index] = q11 | (rate14 << 11) | (shape3 << 25) | disabled;
    }
    // Store binaural amount in the unused bits 28..30 of the first four
    // reflection slots: 10 bits, with 0 reserved for legacy snapshots (100%).
    let amount_raw = ((room.binaural_amount.clamp(0.0, 1.0) * 1000.0).round() as i32 + 1).clamp(1, 1001);
    for (slot, packed) in reflection_band_q_rate.iter_mut().take(4).enumerate() {
        *packed |= ((amount_raw >> (slot * 3)) & 0x7) << 28;
    }
    let mut extra_speakers = [PublishedSpeaker::default(); EXTRA_SPEAKER_CAPACITY];
    let extra_speaker_count = room.woofers.len().min(EXTRA_SPEAKER_CAPACITY);
    for (slot, woofer) in extra_speakers.iter_mut().zip(room.woofers.iter()) {
        *slot = PublishedSpeaker {
            x: finite_f32(woofer.x),
            y: finite_f32(woofer.y),
            z: finite_f32(woofer.z),
            gain_db: finite_f32(woofer.gain_db),
            polarity: if woofer.polarity == -1 { -1 } else { 1 },
        };
    }
    PublishedRoomParams {
        sequence: 0,
        width: finite_f32(room.width),
        depth: finite_f32(room.depth),
        height: finite_f32(room.height),
        temperature_c: finite_f32(room.temperature_c),
        reflection_order: room.reflection_order,
        max_reflection_time_ms: finite_f32(room.max_reflection_time_ms),
        listener_x: finite_f32(room.listener.x),
        listener_y: finite_f32(room.listener.y),
        listener_facing_deg: finite_f32(room.listener.facing_deg),
        speaker0_x: finite_f32(speaker0.x),
        speaker0_y: finite_f32(speaker0.y),
        speaker0_z: finite_f32(speaker0.z),
        speaker0_gain_db: finite_f32(speaker0.gain_db),
        speaker0_polarity: if speaker0.polarity == -1 { -1 } else { 1 },
        speaker1_x: finite_f32(speaker1.x),
        speaker1_y: finite_f32(speaker1.y),
        speaker1_z: finite_f32(speaker1.z),
        speaker1_gain_db: finite_f32(speaker1.gain_db),
        speaker1_polarity: if speaker1.polarity == -1 { -1 } else { 1 },
        left_wall_absorption: absorption_curve(room.wall_material(WallSide::Left)),
        right_wall_absorption: absorption_curve(room.wall_material(WallSide::Right)),
        front_wall_absorption: absorption_curve(room.wall_material(WallSide::Front)),
        back_wall_absorption: absorption_curve(room.wall_material(WallSide::Back)),
        floor_absorption: absorption_curve(&room.floor_material),
        ceiling_absorption: absorption_curve(&room.ceiling_material),
        room_preamp_db: finite_f32(preamp_db),
        extra_speakers,
        extra_speaker_count: extra_speaker_count as i32,
        woofer_lowpass_hz: finite_f32(room.woofer_lowpass_hz),
        pre_delay_ms: finite_f32(room.pre_delay_ms),
        early_gain_db: finite_f32(room.early_gain_db),
        tail_gain_db: finite_f32(room.tail_gain_db),
        clarity: finite_f32(room.clarity),
        hf_damping_db: finite_f32(room.hf_damping_db),
        tail_decay_scale: finite_f32(room.tail_decay_scale),
        wet_width: finite_f32(room.wet_width),
        bass_mono_hz: finite_f32(room.bass_mono_hz),
        ducking_db: finite_f32(room.ducking_db),
        presence_duck_db: finite_f32(room.presence_duck_db),
        limiter: if room.limiter { 1 } else { 0 },
        source_mode: if room.head_source() { 1 } else { 0 },
        speaker_aim_deg: std::array::from_fn(|index| finite_f32(*room.aim_degrees.get(index).unwrap_or(&0.0))),
        speaker_aim_pitch_deg: std::array::from_fn(|index| finite_f32(*room.aim_pitch_deg.get(index).unwrap_or(&0.0))),
        speaker_beam_width_deg: std::array::from_fn(|index| finite_f32(*room.beam_width_deg.get(index).unwrap_or(&0.0))),
        reflection_band_hz,
        reflection_band_q_rate,
    }
}

pub struct RoomParamsPublisher {
    inner: platform::Publisher,
}

impl RoomParamsPublisher {
    pub fn new() -> Self {
        Self {
            inner: platform::Publisher::new(),
        }
    }

    pub fn publish_room(&mut self, room: &RoomState, room_preamp_db: f64) -> Result<(), String> {
        let params = snapshot_from_room(room, room_preamp_db);
        let _guard = PUBLISH_LOCK.lock().unwrap_or_else(|poisoned| poisoned.into_inner());
        self.inner.publish(&params)
    }
}

impl Default for RoomParamsPublisher {
    fn default() -> Self {
        Self::new()
    }
}

impl Drop for RoomParamsPublisher {
    fn drop(&mut self) {
        self.inner.release();
    }
}

#[cfg(target_os = "windows")]
mod platform {
    use super::*;
    use std::ffi::c_void;
    use std::os::windows::ffi::OsStrExt;
    use std::path::Path;
    use std::ptr;
    use std::sync::atomic::{fence, AtomicI32, Ordering};
    use std::thread;
    use std::time::Duration;
    use windows::core::PCWSTR;
    use windows::Win32::Foundation::{CloseHandle, GetLastError, HANDLE, INVALID_HANDLE_VALUE};
    use windows::Win32::Security::{
        InitializeSecurityDescriptor, SetSecurityDescriptorDacl, PSECURITY_DESCRIPTOR,
        SECURITY_ATTRIBUTES, SECURITY_DESCRIPTOR,
    };
    use windows::Win32::System::Memory::{
        CreateFileMappingW, MapViewOfFile, UnmapViewOfFile, FILE_MAP, FILE_MAP_READ,
        FILE_MAP_WRITE, MEMORY_MAPPED_VIEW_ADDRESS, PAGE_READONLY, PAGE_READWRITE,
    };

    const GENERIC_READ: u32 = 0x8000_0000;
    const GENERIC_WRITE: u32 = 0x4000_0000;
    const FILE_SHARE_READ: u32 = 0x0000_0001;
    const FILE_SHARE_WRITE: u32 = 0x0000_0002;
    const FILE_SHARE_DELETE: u32 = 0x0000_0004;
    const OPEN_EXISTING: u32 = 3;
    const OPEN_ALWAYS: u32 = 4;
    const FILE_ATTRIBUTE_NORMAL: u32 = 0x0000_0080;
    const ERROR_ALREADY_EXISTS_CODE: u32 = 183;

    #[link(name = "kernel32")]
    extern "system" {
        #[link_name = "CreateDirectoryW"]
        fn create_directory_w(
            lp_path_name: *const u16,
            lp_security_attributes: *const SECURITY_ATTRIBUTES,
        ) -> i32;
        #[link_name = "CreateFileW"]
        fn create_file_w(
            lp_file_name: *const u16,
            dw_desired_access: u32,
            dw_share_mode: u32,
            lp_security_attributes: *const SECURITY_ATTRIBUTES,
            dw_creation_disposition: u32,
            dw_flags_and_attributes: u32,
            h_template_file: HANDLE,
        ) -> HANDLE;
    }

    fn wide_path(path: &Path) -> Vec<u16> {
        path.as_os_str()
            .encode_wide()
            .chain(std::iter::once(0))
            .collect()
    }

    unsafe fn null_dacl_attributes(
        descriptor: &mut SECURITY_DESCRIPTOR,
        target: &Path,
    ) -> Result<SECURITY_ATTRIBUTES, String> {
        let security = PSECURITY_DESCRIPTOR(ptr::addr_of_mut!(*descriptor).cast::<c_void>());
        InitializeSecurityDescriptor(security, 1).map_err(|error| {
            format!(
                "InitializeSecurityDescriptor failed for {}: {error}",
                target.display()
            )
        })?;
        SetSecurityDescriptorDacl(security, true, None, false).map_err(|error| {
            format!(
                "SetSecurityDescriptorDacl failed for {}: {error}",
                target.display()
            )
        })?;
        Ok(SECURITY_ATTRIBUTES {
            nLength: std::mem::size_of::<SECURITY_ATTRIBUTES>() as u32,
            lpSecurityDescriptor: ptr::addr_of_mut!(*descriptor).cast::<c_void>(),
            bInheritHandle: false.into(),
        })
    }

    fn ensure_shared_dir() -> Result<(), String> {
        let dir = shared_room_dir();
        if dir.is_dir() {
            return Ok(());
        }
        let mut descriptor = SECURITY_DESCRIPTOR::default();
        let attributes = unsafe { null_dacl_attributes(&mut descriptor, &dir)? };
        let wide = wide_path(&dir);
        let created = unsafe { create_directory_w(wide.as_ptr(), &attributes) };
        if created == 0 {
            let error = unsafe { GetLastError() }.0;
            if error != ERROR_ALREADY_EXISTS_CODE && !dir.is_dir() {
                return Err(format!(
                    "CreateDirectoryW failed for {}: {}",
                    dir.display(),
                    std::io::Error::from_raw_os_error(error as i32)
                ));
            }
        }
        Ok(())
    }

    fn open_shared_file(path: &Path) -> Result<HANDLE, String> {
        let mut descriptor = SECURITY_DESCRIPTOR::default();
        let attributes = unsafe { null_dacl_attributes(&mut descriptor, path)? };
        let wide = wide_path(path);
        let handle = unsafe {
            create_file_w(
                wide.as_ptr(),
                GENERIC_READ | GENERIC_WRITE,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                &attributes,
                OPEN_ALWAYS,
                FILE_ATTRIBUTE_NORMAL,
                HANDLE(ptr::null_mut()),
            )
        };
        if handle == INVALID_HANDLE_VALUE || handle.0.is_null() {
            let error = std::io::Error::last_os_error();
            return Err(format!(
                "CreateFileW failed for room params file {}: {error}",
                path.display()
            ));
        }
        Ok(handle)
    }

    fn open_existing_shared_file(path: &Path) -> Result<HANDLE, String> {
        let mut descriptor = SECURITY_DESCRIPTOR::default();
        let attributes = unsafe { null_dacl_attributes(&mut descriptor, path)? };
        let wide = wide_path(path);
        let handle = unsafe {
            create_file_w(
                wide.as_ptr(),
                GENERIC_READ,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                &attributes,
                OPEN_EXISTING,
                FILE_ATTRIBUTE_NORMAL,
                HANDLE(ptr::null_mut()),
            )
        };
        if handle == INVALID_HANDLE_VALUE || handle.0.is_null() {
            let error = std::io::Error::last_os_error();
            return Err(format!(
                "CreateFileW failed for room params file {}: {error}",
                path.display()
            ));
        }
        Ok(handle)
    }

    unsafe fn atomic_at(base: *const u8, offset: usize) -> *const AtomicI32 {
        base.add(offset) as *const AtomicI32
    }

    unsafe fn load_atomic(base: *const u8, offset: usize, order: Ordering) -> i32 {
        (*atomic_at(base, offset)).load(order)
    }

    unsafe fn store_atomic(base: *const u8, offset: usize, value: i32, order: Ordering) {
        (*atomic_at(base, offset)).store(value, order);
    }

    unsafe fn write_i32_at(base: *mut u8, offset: usize, value: i32) {
        ptr::write_volatile(base.add(offset) as *mut i32, value);
    }

    unsafe fn write_f32_at(base: *mut u8, offset: usize, value: f32) {
        ptr::write_volatile(base.add(offset) as *mut f32, value);
    }

    unsafe fn read_i32_at(base: *const u8, offset: usize) -> i32 {
        ptr::read_volatile(base.add(offset) as *const i32)
    }

    unsafe fn read_f32_at(base: *const u8, offset: usize) -> f32 {
        ptr::read_volatile(base.add(offset) as *const f32)
    }

    unsafe fn read_f32_array(base: *const u8, offset: usize) -> [f32; 7] {
        std::array::from_fn(|index| read_f32_at(base, offset + index * 4))
    }

    struct WinMapping {
        file: HANDLE,
        mapping: HANDLE,
        view: MEMORY_MAPPED_VIEW_ADDRESS,
    }

    unsafe impl Send for WinMapping {}

    impl WinMapping {
        fn open_or_create() -> Result<Self, String> {
            ensure_shared_dir()?;
            let path = shared_room_file();
            let file = open_shared_file(&path)?;
            let mapping = match unsafe {
                CreateFileMappingW(
                    file,
                    None,
                    PAGE_READWRITE,
                    0,
                    ROOM_PARAMS_TOTAL_BYTES as u32,
                    PCWSTR::null(),
                )
            } {
                Ok(mapping) => mapping,
                Err(error) => {
                    unsafe {
                        let _ = CloseHandle(file);
                    }
                    return Err(format!(
                        "CreateFileMappingW failed for room params file {}: {error}",
                        path.display()
                    ));
                }
            };

            let view = unsafe {
                MapViewOfFile(
                    mapping,
                    FILE_MAP(FILE_MAP_READ.0 | FILE_MAP_WRITE.0),
                    0,
                    0,
                    ROOM_PARAMS_TOTAL_BYTES,
                )
            };
            if view.Value.is_null() {
                let error = std::io::Error::last_os_error();
                unsafe {
                    let _ = CloseHandle(mapping);
                    let _ = CloseHandle(file);
                }
                return Err(format!(
                    "MapViewOfFile failed for room params file {}: {error}",
                    path.display()
                ));
            }

            let shared = Self {
                file,
                mapping,
                view,
            };
            if let Err(error) = unsafe { shared.initialize_version() } {
                drop(shared);
                return Err(error);
            }
            Ok(shared)
        }

        fn base(&self) -> *const u8 {
            self.view.Value as *const u8
        }

        fn base_mut(&self) -> *mut u8 {
            self.view.Value as *mut u8
        }

        unsafe fn initialize_version(&self) -> Result<(), String> {
            let base = self.base_mut();
            let version = &*atomic_at(base, OFF_VERSION);
            let mut current = version.load(Ordering::Acquire);
            if current == 0 {
                match version.compare_exchange(0, -1, Ordering::AcqRel, Ordering::Acquire) {
                    Ok(_) => {
                        for offset in (4..ROOM_PARAMS_TOTAL_BYTES).step_by(4) {
                            write_i32_at(base, offset, 0);
                        }
                        fence(Ordering::SeqCst);
                        version.store(2, Ordering::Release);
                        current = 2;
                    }
                    Err(actual) => current = actual,
                }
            }
            if current != 2 {
                for _ in 0..200 {
                    if current == 2 {
                        break;
                    }
                    thread::sleep(Duration::from_millis(1));
                    current = version.load(Ordering::Acquire);
                }
            }
            if current != 2 {
                return Err(format!(
                    "room params mapping has version {current}, expected 2"
                ));
            }
            Ok(())
        }

        fn publish(&self, params: &PublishedRoomParams) -> Result<(), String> {
            let base = self.base_mut();
            let sequence = unsafe { load_atomic(base, OFF_SEQUENCE, Ordering::SeqCst) };
            let updating = sequence.wrapping_add(1);
            unsafe {
                store_atomic(base, OFF_SEQUENCE, updating, Ordering::SeqCst);
                write_i32_at(base, OFF_READY, 1);
                write_f32_at(base, OFF_ROOM_PREAMP_DB, params.room_preamp_db);
                write_f32_at(base, OFF_WIDTH, params.width);
                write_f32_at(base, OFF_DEPTH, params.depth);
                write_f32_at(base, OFF_HEIGHT, params.height);
                write_f32_at(base, OFF_TEMPERATURE_C, params.temperature_c);
                write_i32_at(base, OFF_REFLECTION_ORDER, params.reflection_order);
                write_f32_at(base, OFF_MAX_REFLECTION_TIME_MS, params.max_reflection_time_ms);
                write_f32_at(base, OFF_LISTENER_X, params.listener_x);
                write_f32_at(base, OFF_LISTENER_Y, params.listener_y);
                write_f32_at(base, OFF_LISTENER_FACING_DEG, params.listener_facing_deg);
                write_f32_at(base, OFF_SPEAKER0_X, params.speaker0_x);
                write_f32_at(base, OFF_SPEAKER0_Y, params.speaker0_y);
                write_f32_at(base, OFF_SPEAKER0_Z, params.speaker0_z);
                write_f32_at(base, OFF_SPEAKER0_GAIN_DB, params.speaker0_gain_db);
                write_i32_at(base, OFF_SPEAKER0_POLARITY, params.speaker0_polarity);
                write_f32_at(base, OFF_SPEAKER1_X, params.speaker1_x);
                write_f32_at(base, OFF_SPEAKER1_Y, params.speaker1_y);
                write_f32_at(base, OFF_SPEAKER1_Z, params.speaker1_z);
                write_f32_at(base, OFF_SPEAKER1_GAIN_DB, params.speaker1_gain_db);
                write_i32_at(base, OFF_SPEAKER1_POLARITY, params.speaker1_polarity);
                for index in 0..7 {
                    write_f32_at(
                        base,
                        OFF_LEFT_WALL_ABSORPTION + index * 4,
                        params.left_wall_absorption[index],
                    );
                    write_f32_at(
                        base,
                        OFF_FLOOR_ABSORPTION + index * 4,
                        params.floor_absorption[index],
                    );
                    write_f32_at(
                        base,
                        OFF_CEILING_ABSORPTION + index * 4,
                        params.ceiling_absorption[index],
                    );
                    write_f32_at(
                        base,
                        OFF_RIGHT_WALL_ABSORPTION + index * 4,
                        params.right_wall_absorption[index],
                    );
                    write_f32_at(
                        base,
                        OFF_FRONT_WALL_ABSORPTION + index * 4,
                        params.front_wall_absorption[index],
                    );
                    write_f32_at(
                        base,
                        OFF_BACK_WALL_ABSORPTION + index * 4,
                        params.back_wall_absorption[index],
                    );
                }
                for (index, speaker) in params.extra_speakers.iter().enumerate() {
                    let offset = OFF_EXTRA_SPEAKERS + index * EXTRA_SPEAKER_BYTES;
                    write_f32_at(base, offset, speaker.x);
                    write_f32_at(base, offset + 4, speaker.y);
                    write_f32_at(base, offset + 8, speaker.z);
                    write_f32_at(base, offset + 12, speaker.gain_db);
                    write_i32_at(base, offset + 16, speaker.polarity);
                }
                write_i32_at(base, OFF_EXTRA_SPEAKER_COUNT, params.extra_speaker_count);
                write_f32_at(base, OFF_WOOFER_LOWPASS_HZ, params.woofer_lowpass_hz);
                write_f32_at(base, OFF_PRE_DELAY_MS, params.pre_delay_ms);
                write_f32_at(base, OFF_EARLY_GAIN_DB, params.early_gain_db);
                write_f32_at(base, OFF_TAIL_GAIN_DB, params.tail_gain_db);
                write_f32_at(base, OFF_CLARITY, params.clarity);
                write_f32_at(base, OFF_HF_DAMPING_DB, params.hf_damping_db);
                write_f32_at(base, OFF_TAIL_DECAY_SCALE, params.tail_decay_scale);
                write_f32_at(base, OFF_WET_WIDTH, params.wet_width);
                write_f32_at(base, OFF_BASS_MONO_HZ, params.bass_mono_hz);
                write_f32_at(base, OFF_DUCKING_DB, params.ducking_db);
                write_f32_at(base, OFF_PRESENCE_DUCK_DB, params.presence_duck_db);
                // Bit 0: wet limiter. Bit 1: head source mode (0 speakers, 1 head).
                write_i32_at(
                    base,
                    OFF_LIMITER,
                    (params.limiter & 1) | ((params.source_mode & 1) << 1),
                );
                for index in 0..6 {
                    write_f32_at(base, OFF_SPEAKER_AIM_DEG + index * 4, params.speaker_aim_deg[index]);
                    write_f32_at(base, OFF_SPEAKER_AIM_PITCH_DEG + index * 4, params.speaker_aim_pitch_deg[index]);
                    write_f32_at(base, OFF_SPEAKER_BEAM_WIDTH_DEG + index * 4, params.speaker_beam_width_deg[index]);
                    write_f32_at(base, OFF_REFLECTION_BAND_HZ + index * 4, params.reflection_band_hz[index]);
                    write_i32_at(base, OFF_REFLECTION_BAND_Q_RATE + index * 4, params.reflection_band_q_rate[index]);
                }
                for offset in (OFF_RESERVED..ROOM_PARAMS_TOTAL_BYTES).step_by(4) {
                    write_i32_at(base, offset, 0);
                }
                fence(Ordering::SeqCst);
                store_atomic(
                    base,
                    OFF_SEQUENCE,
                    updating.wrapping_add(1),
                    Ordering::Release,
                );
            }
            let _ = base;
            Ok(())
        }
    }

    impl Drop for WinMapping {
        fn drop(&mut self) {
            unsafe {
                let _ = UnmapViewOfFile(self.view);
                let _ = CloseHandle(self.mapping);
                let _ = CloseHandle(self.file);
            }
        }
    }

    pub struct Publisher {
        mapping: Option<WinMapping>,
    }

    impl Publisher {
        pub fn new() -> Self {
            Self { mapping: None }
        }

        pub fn publish(&mut self, params: &PublishedRoomParams) -> Result<(), String> {
            if self.mapping.is_none() {
                self.mapping = Some(WinMapping::open_or_create()?);
            }
            match self.mapping.as_ref() {
                Some(mapping) => mapping.publish(params),
                None => Err("room params mapping is not open".to_string()),
            }
        }

        pub fn release(&mut self) {
            self.mapping = None;
        }
    }

    pub fn read_published_room() -> Option<PublishedRoomParams> {
        let path = shared_room_file();
        let file = open_existing_shared_file(&path).ok()?;
        let mapping = match unsafe {
            CreateFileMappingW(
                file,
                None,
                PAGE_READONLY,
                0,
                ROOM_PARAMS_TOTAL_BYTES as u32,
                PCWSTR::null(),
            )
        } {
            Ok(mapping) => mapping,
            Err(_) => {
                unsafe {
                    let _ = CloseHandle(file);
                }
                return None;
            }
        };
        let view = unsafe {
            MapViewOfFile(
                mapping,
                FILE_MAP_READ,
                0,
                0,
                ROOM_PARAMS_TOTAL_BYTES,
            )
        };
        if view.Value.is_null() {
            unsafe {
                let _ = CloseHandle(mapping);
                let _ = CloseHandle(file);
            }
            return None;
        }
        let result = unsafe { snapshot_view(view.Value as *const u8) };
        unsafe {
            let _ = UnmapViewOfFile(view);
            let _ = CloseHandle(mapping);
            let _ = CloseHandle(file);
        }
        result
    }

    unsafe fn snapshot_view(base: *const u8) -> Option<PublishedRoomParams> {
        if load_atomic(base, OFF_VERSION, Ordering::Acquire) != 2 {
            return None;
        }
        for attempt in 0..64 {
            let seq1 = load_atomic(base, OFF_SEQUENCE, Ordering::Acquire);
            if seq1 & 1 != 0 {
                if attempt + 1 < 64 {
                    thread::yield_now();
                }
                continue;
            }
            let ready = read_i32_at(base, OFF_READY);
            let params = PublishedRoomParams {
                sequence: seq1,
                width: read_f32_at(base, OFF_WIDTH),
                depth: read_f32_at(base, OFF_DEPTH),
                height: read_f32_at(base, OFF_HEIGHT),
                temperature_c: read_f32_at(base, OFF_TEMPERATURE_C),
                reflection_order: read_i32_at(base, OFF_REFLECTION_ORDER),
                max_reflection_time_ms: read_f32_at(base, OFF_MAX_REFLECTION_TIME_MS),
                listener_x: read_f32_at(base, OFF_LISTENER_X),
                listener_y: read_f32_at(base, OFF_LISTENER_Y),
                listener_facing_deg: read_f32_at(base, OFF_LISTENER_FACING_DEG),
                speaker0_x: read_f32_at(base, OFF_SPEAKER0_X),
                speaker0_y: read_f32_at(base, OFF_SPEAKER0_Y),
                speaker0_z: read_f32_at(base, OFF_SPEAKER0_Z),
                speaker0_gain_db: read_f32_at(base, OFF_SPEAKER0_GAIN_DB),
                speaker0_polarity: read_i32_at(base, OFF_SPEAKER0_POLARITY),
                speaker1_x: read_f32_at(base, OFF_SPEAKER1_X),
                speaker1_y: read_f32_at(base, OFF_SPEAKER1_Y),
                speaker1_z: read_f32_at(base, OFF_SPEAKER1_Z),
                speaker1_gain_db: read_f32_at(base, OFF_SPEAKER1_GAIN_DB),
                speaker1_polarity: read_i32_at(base, OFF_SPEAKER1_POLARITY),
                left_wall_absorption: read_f32_array(base, OFF_LEFT_WALL_ABSORPTION),
                right_wall_absorption: read_f32_array(base, OFF_RIGHT_WALL_ABSORPTION),
                front_wall_absorption: read_f32_array(base, OFF_FRONT_WALL_ABSORPTION),
                back_wall_absorption: read_f32_array(base, OFF_BACK_WALL_ABSORPTION),
                floor_absorption: read_f32_array(base, OFF_FLOOR_ABSORPTION),
                ceiling_absorption: read_f32_array(base, OFF_CEILING_ABSORPTION),
                room_preamp_db: read_f32_at(base, OFF_ROOM_PREAMP_DB),
                extra_speakers: std::array::from_fn(|index| {
                    let offset = OFF_EXTRA_SPEAKERS + index * EXTRA_SPEAKER_BYTES;
                    PublishedSpeaker {
                        x: read_f32_at(base, offset),
                        y: read_f32_at(base, offset + 4),
                        z: read_f32_at(base, offset + 8),
                        gain_db: read_f32_at(base, offset + 12),
                        polarity: read_i32_at(base, offset + 16),
                    }
                }),
                extra_speaker_count: read_i32_at(base, OFF_EXTRA_SPEAKER_COUNT),
                woofer_lowpass_hz: read_f32_at(base, OFF_WOOFER_LOWPASS_HZ),
                pre_delay_ms: read_f32_at(base, OFF_PRE_DELAY_MS),
                early_gain_db: read_f32_at(base, OFF_EARLY_GAIN_DB),
                tail_gain_db: read_f32_at(base, OFF_TAIL_GAIN_DB),
                clarity: read_f32_at(base, OFF_CLARITY),
                hf_damping_db: read_f32_at(base, OFF_HF_DAMPING_DB),
                tail_decay_scale: read_f32_at(base, OFF_TAIL_DECAY_SCALE),
                wet_width: read_f32_at(base, OFF_WET_WIDTH),
                bass_mono_hz: read_f32_at(base, OFF_BASS_MONO_HZ),
                ducking_db: read_f32_at(base, OFF_DUCKING_DB),
                presence_duck_db: read_f32_at(base, OFF_PRESENCE_DUCK_DB),
                limiter: read_i32_at(base, OFF_LIMITER) & 1,
                source_mode: (read_i32_at(base, OFF_LIMITER) >> 1) & 1,
                speaker_aim_deg: std::array::from_fn(|index| read_f32_at(base, OFF_SPEAKER_AIM_DEG + index * 4)),
                speaker_aim_pitch_deg: std::array::from_fn(|index| read_f32_at(base, OFF_SPEAKER_AIM_PITCH_DEG + index * 4)),
                speaker_beam_width_deg: std::array::from_fn(|index| read_f32_at(base, OFF_SPEAKER_BEAM_WIDTH_DEG + index * 4)),
                reflection_band_hz: std::array::from_fn(|index| read_f32_at(base, OFF_REFLECTION_BAND_HZ + index * 4)),
                reflection_band_q_rate: std::array::from_fn(|index| read_i32_at(base, OFF_REFLECTION_BAND_Q_RATE + index * 4)),
            };
            fence(Ordering::Acquire);
            let seq2 = load_atomic(base, OFF_SEQUENCE, Ordering::Acquire);
            if seq1 == seq2 && ready == 1 {
                return Some(params);
            }
            if attempt + 1 < 64 {
                thread::yield_now();
            }
        }
        None
    }
}

#[cfg(not(target_os = "windows"))]
mod platform {
    use super::*;
    use std::sync::{LazyLock, Mutex};

    static STORE: LazyLock<Mutex<Option<PublishedRoomParams>>> =
        LazyLock::new(|| Mutex::new(None));

    pub struct Publisher {
        published: bool,
    }

    impl Publisher {
        pub fn new() -> Self {
            Self { published: false }
        }

        pub fn publish(&mut self, params: &PublishedRoomParams) -> Result<(), String> {
            let mut guard = STORE
                .lock()
                .map_err(|_| "room params fallback store is poisoned".to_string())?;
            *guard = Some(params.clone());
            drop(guard);
            self.published = true;
            Ok(())
        }

        pub fn release(&mut self) {
            if self.published {
                if let Ok(mut guard) = STORE.lock() {
                    *guard = None;
                }
                self.published = false;
            }
        }
    }

    pub fn read_published_room() -> Option<PublishedRoomParams> {
        let guard = STORE.lock().ok()?;
        guard.clone()
    }
}

pub use platform::read_published_room;

#[cfg(test)]
mod tests {
    use super::*;
    use crate::room_data::{absorption_at_frequency, RoomState};
    use std::ffi::OsString;
    use std::fs;

    struct TestPublic {
        previous: Option<OsString>,
        root: PathBuf,
    }

    impl TestPublic {
        fn new(tag: &str) -> Self {
            let stamp = std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .map(|d| d.as_nanos())
                .unwrap_or(0);
            let root = std::env::temp_dir().join(format!(
                "lyra-room-params-{}-{}-{}",
                tag,
                std::process::id(),
                stamp
            ));
            fs::create_dir_all(&root).expect("create temp PUBLIC");
            let previous = std::env::var_os("PUBLIC");
            std::env::set_var("PUBLIC", &root);
            Self { previous, root }
        }
    }

    impl Drop for TestPublic {
        fn drop(&mut self) {
            match self.previous.take() {
                Some(value) => std::env::set_var("PUBLIC", value),
                None => std::env::remove_var("PUBLIC"),
            }
            let _ = fs::remove_dir_all(&self.root);
        }
    }

    fn lock() -> std::sync::MutexGuard<'static, ()> {
        SHARED_TEST_LOCK
            .lock()
            .unwrap_or_else(|poisoned| poisoned.into_inner())
    }

    fn expected_absorption(material: &str) -> [f32; 7] {
        std::array::from_fn(|index| {
            absorption_at_frequency(material, BAND_CENTERS_HZ[index]) as f32
        })
    }

    fn sample_room() -> RoomState {
        let mut room = RoomState::default();
        room.width = 3.5;
        room.depth = 4.5;
        room.height = 2.4;
        room.temperature_c = 23.5;
        room.reflection_order = 2;
        room.max_reflection_time_ms = 180.0;
        room.listener.x = 1.75;
        room.listener.y = 2.25;
        room.listener.facing_deg = 33.0;
        room.speakers[0].x = 0.8;
        room.speakers[0].y = 0.9;
        room.speakers[0].z = 1.1;
        room.speakers[0].gain_db = -2.5;
        room.speakers[0].polarity = -1;
        room.speakers[1].x = 2.7;
        room.speakers[1].y = 1.2;
        room.speakers[1].z = 1.3;
        room.speakers[1].gain_db = 1.5;
        room.speakers[1].polarity = 1;
        room.woofers = vec![
            crate::room_data::Speaker { x: 1.7, y: 1.0, z: 0.3, gain_db: -2.0, polarity: 1 },
            crate::room_data::Speaker { x: 0.9, y: 0.8, z: 0.35, gain_db: 1.0, polarity: -1 },
        ];
        room.woofer_lowpass_hz = 110.0;
        room.aim_degrees = vec![35.0, -35.0, 0.0, 0.0];
        room.aim_pitch_deg = vec![-10.0, -10.0, 0.0, 0.0];
        room.beam_width_deg = vec![90.0, 90.0, 0.0, 0.0];
        room.pre_delay_ms = 18.0;
        room.early_gain_db = -3.5;
        room.tail_gain_db = -2.0;
        room.clarity = 42.0;
        room.hf_damping_db = 4.5;
        room.tail_decay_scale = 0.8;
        room.wet_width = 0.85;
        room.bass_mono_hz = 120.0;
        room.ducking_db = 5.0;
        room.presence_duck_db = 3.0;
        room.limiter = true;
        room.source_mode = "head".to_string();
        room.binaural_amount = 0.35;
        room.reflection_filters = vec![
            crate::room_data::ReflectionFilter {
                hz: 1800.0,
                q: 1.5,
                rate: 45.0,
                on: true,
                shape: "PK".to_string(),
            },
            crate::room_data::ReflectionFilter {
                hz: 5000.0,
                q: 2.0,
                rate: 20.0,
                on: false,
                shape: "LSC".to_string(),
            },
        ];
        room.wall_material = "glass".to_string();
        room.set_wall_material(WallSide::Left, "wood");
        room.set_wall_material(WallSide::Front, "concrete");
        room.floor_material = "carpet".to_string();
        room.ceiling_material = "plaster".to_string();
        room.normalized()
    }

    fn assert_matches(
        actual: &PublishedRoomParams,
        room: &RoomState,
        room_preamp_db: f32,
        sequence: i32,
    ) {
        let room = room.normalized();
        assert_eq!(actual.sequence, sequence);
        assert!((actual.room_preamp_db - room_preamp_db).abs() < 1e-4);
        assert!((actual.width - room.width as f32).abs() < 1e-4);
        assert!((actual.depth - room.depth as f32).abs() < 1e-4);
        assert!((actual.height - room.height as f32).abs() < 1e-4);
        assert!((actual.temperature_c - room.temperature_c as f32).abs() < 1e-4);
        assert_eq!(actual.reflection_order, room.reflection_order);
        assert!((actual.max_reflection_time_ms - room.max_reflection_time_ms as f32).abs() < 1e-4);
        assert!((actual.listener_x - room.listener.x as f32).abs() < 1e-4);
        assert!((actual.listener_y - room.listener.y as f32).abs() < 1e-4);
        assert!((actual.listener_facing_deg - room.listener.facing_deg as f32).abs() < 1e-4);
        assert!((actual.speaker0_x - room.speakers[0].x as f32).abs() < 1e-4);
        assert!((actual.speaker0_y - room.speakers[0].y as f32).abs() < 1e-4);
        assert!((actual.speaker0_z - room.speakers[0].z as f32).abs() < 1e-4);
        assert!((actual.speaker0_gain_db - room.speakers[0].gain_db as f32).abs() < 1e-4);
        assert_eq!(actual.speaker0_polarity, room.speakers[0].polarity);
        assert!((actual.speaker1_x - room.speakers[1].x as f32).abs() < 1e-4);
        assert!((actual.speaker1_y - room.speakers[1].y as f32).abs() < 1e-4);
        assert!((actual.speaker1_z - room.speakers[1].z as f32).abs() < 1e-4);
        assert!((actual.speaker1_gain_db - room.speakers[1].gain_db as f32).abs() < 1e-4);
        assert_eq!(actual.speaker1_polarity, room.speakers[1].polarity);
        assert_eq!(actual.left_wall_absorption, expected_absorption(room.wall_material(WallSide::Left)));
        assert_eq!(actual.right_wall_absorption, expected_absorption(room.wall_material(WallSide::Right)));
        assert_eq!(actual.front_wall_absorption, expected_absorption(room.wall_material(WallSide::Front)));
        assert_eq!(actual.back_wall_absorption, expected_absorption(room.wall_material(WallSide::Back)));
        assert_eq!(actual.floor_absorption, expected_absorption(&room.floor_material));
        assert_eq!(actual.ceiling_absorption, expected_absorption(&room.ceiling_material));
        assert_eq!(actual.extra_speaker_count, room.woofers.len() as i32);
        assert!((actual.woofer_lowpass_hz - room.woofer_lowpass_hz as f32).abs() < 1e-4);
        assert!((actual.pre_delay_ms - room.pre_delay_ms as f32).abs() < 1e-4);
        assert!((actual.early_gain_db - room.early_gain_db as f32).abs() < 1e-4);
        assert!((actual.tail_gain_db - room.tail_gain_db as f32).abs() < 1e-4);
        assert!((actual.clarity - room.clarity as f32).abs() < 1e-4);
        assert!((actual.hf_damping_db - room.hf_damping_db as f32).abs() < 1e-4);
        assert!((actual.tail_decay_scale - room.tail_decay_scale as f32).abs() < 1e-4);
        assert!((actual.wet_width - room.wet_width as f32).abs() < 1e-4);
        assert!((actual.bass_mono_hz - room.bass_mono_hz as f32).abs() < 1e-4);
        assert!((actual.ducking_db - room.ducking_db as f32).abs() < 1e-4);
        assert!((actual.presence_duck_db - room.presence_duck_db as f32).abs() < 1e-4);
        assert_eq!(actual.limiter, if room.limiter { 1 } else { 0 });
        assert_eq!(actual.source_mode, if room.head_source() { 1 } else { 0 });
        for index in 0..4 {
            assert!((actual.speaker_aim_deg[index] - room.aim_degrees[index] as f32).abs() < 1e-4);
            assert!((actual.speaker_aim_pitch_deg[index] - room.aim_pitch_deg[index] as f32).abs() < 1e-4);
            assert!((actual.speaker_beam_width_deg[index] - room.beam_width_deg[index] as f32).abs() < 1e-4);
        }
        for index in 0..6 {
            if index < room.reflection_filters.len() {
                let filter = &room.reflection_filters[index];
                assert!((actual.reflection_band_hz[index] - filter.hz as f32).abs() < 1e-4);
                let packed = actual.reflection_band_q_rate[index];
                let q = (packed & 0x7FF) as f32 / 100.0;
                let rate = ((packed >> 11) & 0x3FFF) as f32 / 100.0;
                let shape = (packed >> 25) & 0x7;
                let on = packed >= 0;
                assert!((q - filter.q as f32).abs() < 1e-3);
                assert!((rate - filter.rate as f32).abs() < 1e-3);
                assert_eq!(shape, crate::room_data::reflection_filter_shape_index(&filter.shape) as i32);
                assert_eq!(on, filter.on);
            } else {
                assert_eq!(actual.reflection_band_hz[index], 0.0);
                assert_eq!(actual.reflection_band_q_rate[index] & 0x0FFF_FFFF, 0);
            }
        }
        let amount_raw: i32 = (0..4)
            .map(|slot| ((actual.reflection_band_q_rate[slot] >> 28) & 0x7) << (slot * 3))
            .sum();
        assert!(amount_raw > 0);
        assert!((((amount_raw - 1) as f32) / 1000.0 - room.binaural_amount as f32).abs() < 1e-3);
        for (index, woofer) in room.woofers.iter().enumerate() {
            let published = &actual.extra_speakers[index];
            assert!((published.x - woofer.x as f32).abs() < 1e-4);
            assert!((published.y - woofer.y as f32).abs() < 1e-4);
            assert!((published.z - woofer.z as f32).abs() < 1e-4);
            assert!((published.gain_db - woofer.gain_db as f32).abs() < 1e-4);
            assert_eq!(published.polarity, woofer.polarity);
        }
    }

    #[test]
    fn shared_layout_matches_contract() {
        assert_eq!(ROOM_PARAMS_TOTAL_BYTES, 512);
        assert_eq!(OFF_VERSION, 0);
        assert_eq!(OFF_SEQUENCE, 4);
        assert_eq!(OFF_READY, 8);
        assert_eq!(OFF_ROOM_PREAMP_DB, 12);
        assert_eq!(OFF_WIDTH, 16);
        assert_eq!(OFF_REFLECTION_ORDER, 32);
        assert_eq!(OFF_LISTENER_X, 40);
        assert_eq!(OFF_SPEAKER0_X, 52);
        assert_eq!(OFF_SPEAKER0_POLARITY, 68);
        assert_eq!(OFF_SPEAKER1_X, 72);
        assert_eq!(OFF_SPEAKER1_POLARITY, 88);
        assert_eq!(OFF_LEFT_WALL_ABSORPTION, 92);
        assert_eq!(OFF_FLOOR_ABSORPTION, 120);
        assert_eq!(OFF_CEILING_ABSORPTION, 148);
        assert_eq!(OFF_RIGHT_WALL_ABSORPTION, 176);
        assert_eq!(OFF_FRONT_WALL_ABSORPTION, 204);
        assert_eq!(OFF_BACK_WALL_ABSORPTION, 232);
        assert_eq!(OFF_EXTRA_SPEAKERS, 260);
        assert_eq!(OFF_EXTRA_SPEAKER_COUNT, 340);
        assert_eq!(OFF_WOOFER_LOWPASS_HZ, 344);
        assert_eq!(OFF_PRE_DELAY_MS, 348);
        assert_eq!(OFF_EARLY_GAIN_DB, 352);
        assert_eq!(OFF_TAIL_GAIN_DB, 356);
        assert_eq!(OFF_CLARITY, 360);
        assert_eq!(OFF_HF_DAMPING_DB, 364);
        assert_eq!(OFF_TAIL_DECAY_SCALE, 368);
        assert_eq!(OFF_WET_WIDTH, 372);
        assert_eq!(OFF_BASS_MONO_HZ, 376);
        assert_eq!(OFF_DUCKING_DB, 380);
        assert_eq!(OFF_PRESENCE_DUCK_DB, 384);
        assert_eq!(OFF_LIMITER, 388);
        assert_eq!(OFF_SPEAKER_AIM_DEG, 392);
        assert_eq!(OFF_SPEAKER_AIM_PITCH_DEG, 416);
        assert_eq!(OFF_SPEAKER_BEAM_WIDTH_DEG, 440);
        assert_eq!(OFF_REFLECTION_BAND_HZ, 464);
        assert_eq!(OFF_REFLECTION_BAND_Q_RATE, 488);
        assert_eq!(OFF_RESERVED, 512);
    }

    #[test]
    fn publish_room_round_trip_and_sequence_increment() {
        let _lock = lock();
        let _public = TestPublic::new("roundtrip");
        let mut publisher = RoomParamsPublisher::new();
        let first = sample_room();
        publisher.publish_room(&first, -12.0).expect("first publish");
        let got = read_published_room().expect("published params should be readable");
        assert_matches(&got, &first, -12.0, 2);

        let mut second = first.clone();
        second.width = 4.25;
        second.listener.facing_deg = 121.0;
        second.speakers[0].x = 1.5;
        second.set_wall_material(WallSide::Right, "acousticPanel");
        second = second.normalized();
        publisher.publish_room(&second, -3.5).expect("second publish");
        let got_second = read_published_room().expect("updated params should be readable");
        assert_matches(&got_second, &second, -3.5, 4);
        assert_ne!(got_second.right_wall_absorption, got.right_wall_absorption);
        assert_eq!(got_second.left_wall_absorption, got.left_wall_absorption);
        assert_eq!(got_second.sequence, got.sequence + 2);

        drop(publisher);
        let _ = fs::remove_file(shared_room_file());
        assert!(read_published_room().is_none());
        assert!(!shared_room_file().exists());
    }
}
