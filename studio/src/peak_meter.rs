//! Live output peak meter.
//!
//! Reads the post-processing output tap published by Equalizer APO's post-mix
//! APO (after preamp, filters and room simulation) and falls back to WASAPI
//! loopback capture of the default render endpoint when the tap is unavailable.
//! Shows the current peak level and peak-hold marker, and latches a CLIP
//! indicator when any sample reaches full scale.

use crate::ui_theme::{border, danger, graph_bg, success, text_faint, text_soft, warning, with_alpha};
use eframe::egui;
use egui::{Align2, CornerRadius, FontId, Pos2, Rect, Sense, Stroke, StrokeKind, Vec2};
use std::ffi::c_void;
use std::ptr;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::thread::{self, JoinHandle};
use std::time::{Duration, Instant};
use windows::core::PCWSTR;
use windows::Win32::Foundation::{CloseHandle, HANDLE, RPC_E_CHANGED_MODE, WAIT_OBJECT_0};
use windows::Win32::Media::Audio::{
    IAudioCaptureClient, IAudioClient, IMMDeviceEnumerator, MMDeviceEnumerator,
    AUDCLNT_BUFFERFLAGS_SILENT, AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM,
    AUDCLNT_STREAMFLAGS_EVENTCALLBACK, AUDCLNT_STREAMFLAGS_LOOPBACK,
    AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY, EDataFlow, ERole, WAVEFORMATEX,
};
use windows::Win32::System::Com::{
    CoCreateInstance, CoInitializeEx, CoTaskMemFree, CoUninitialize, CLSCTX_ALL,
    COINIT_MULTITHREADED,
};
use windows::Win32::System::Memory::{
    MapViewOfFile, OpenFileMappingW, UnmapViewOfFile, FILE_MAP, FILE_MAP_READ, FILE_MAP_WRITE,
    MEMORY_MAPPED_VIEW_ADDRESS,
};
use windows::Win32::System::Threading::{CreateEventW, WaitForSingleObject};

const CAPTURE_RATE: u32 = 48_000;
const CAPTURE_BUFFER_HNS: i64 = 1_000_000;
const CAPTURE_EVENT_TIMEOUT_MS: u32 = 100;
const METER_FLOOR_DB: f32 = -60.0;
const METER_DECAY_DB_PER_SEC: f32 = 24.0;
const METER_HOLD_MS: u64 = 500;
const CLIP_THRESHOLD: f32 = 0.999;
const REPAINT_INTERVAL_MS: u64 = 50;
const METER_WIDTH: f32 = 246.0;
const SPLIT_METER_WIDTH: f32 = 336.0;
const METER_HEIGHT: f32 = 28.0;
const PEAK_RED_DB: f32 = -1.0;
const PEAK_WARNING_DB: f32 = -6.0;
const APO_METER_MAPPING_NAME: &str = "Global\\LyraEQPeakMeter_v1";
const APO_METER_VERSION: i32 = 1;
const APO_METER_SLOT_COUNT: usize = 16;
const APO_METER_GUID_CHARS: usize = 64;
const APO_METER_POLL_MS: u64 = 16;

#[repr(C)]
#[derive(Clone, Copy)]
struct ApoPeakSlot {
    claimed: i32,
    hold_left_bits: i32,
    hold_right_bits: i32,
    clip_left: i32,
    clip_right: i32,
    endpoint_guid: [u16; APO_METER_GUID_CHARS],
}

#[repr(C)]
struct ApoPeakShared {
    version: i32,
    reserved: [i32; 3],
    slots: [ApoPeakSlot; APO_METER_SLOT_COUNT],
}

struct ApoMapping {
    mapping: HANDLE,
    view: MEMORY_MAPPED_VIEW_ADDRESS,
}

unsafe impl Send for ApoMapping {}

impl ApoMapping {
    fn open() -> Option<Self> {
        let name: Vec<u16> = APO_METER_MAPPING_NAME
            .encode_utf16()
            .chain(std::iter::once(0))
            .collect();
        let mapping = unsafe {
            OpenFileMappingW(
                FILE_MAP_READ.0 | FILE_MAP_WRITE.0,
                false,
                PCWSTR(name.as_ptr()),
            )
        }
        .ok()?;
        let view = unsafe {
            MapViewOfFile(
                mapping,
                FILE_MAP(FILE_MAP_READ.0 | FILE_MAP_WRITE.0),
                0,
                0,
                std::mem::size_of::<ApoPeakShared>(),
            )
        };
        if view.Value.is_null() {
            unsafe {
                let _ = CloseHandle(mapping);
            }
            return None;
        }
        let version = unsafe {
            ptr::read_volatile(ptr::addr_of!((*(view.Value as *const ApoPeakShared)).version))
        };
        if version != APO_METER_VERSION {
            unsafe {
                let _ = UnmapViewOfFile(view);
                let _ = CloseHandle(mapping);
            }
            return None;
        }
        Some(Self { mapping, view })
    }

    fn shared_ptr(&self) -> *const ApoPeakShared {
        self.view.Value as *const ApoPeakShared
    }
}

impl Drop for ApoMapping {
    fn drop(&mut self) {
        unsafe {
            let _ = UnmapViewOfFile(self.view);
            let _ = CloseHandle(self.mapping);
        }
    }
}

struct OwnedHandle(HANDLE);
unsafe impl Send for OwnedHandle {}
unsafe impl Sync for OwnedHandle {}

impl OwnedHandle {
    fn event(manual_reset: bool) -> Result<Self, String> {
        let handle = unsafe { CreateEventW(None, manual_reset, false, PCWSTR::null()) }
            .map_err(|error| format!("create event: {error}"))?;
        Ok(Self(handle))
    }

    fn raw(&self) -> HANDLE {
        self.0
    }
}

impl Drop for OwnedHandle {
    fn drop(&mut self) {
        if !self.0.is_invalid() {
            unsafe {
                let _ = CloseHandle(self.0);
            }
        }
    }
}

struct ComGuard {
    uninit: bool,
}

impl ComGuard {
    fn enter() -> Result<Self, String> {
        let hr = unsafe { CoInitializeEx(None, COINIT_MULTITHREADED) };
        if hr.is_ok() {
            Ok(Self { uninit: true })
        } else if hr.0 == RPC_E_CHANGED_MODE.0 {
            Ok(Self { uninit: false })
        } else {
            Err(format!("COM initialization failed: 0x{:08X}", hr.0 as u32))
        }
    }
}

impl Drop for ComGuard {
    fn drop(&mut self) {
        if self.uninit {
            unsafe {
                CoUninitialize();
            }
        }
    }
}

#[derive(Default)]
struct CaptureState {
    peak_left_pending: f32,
    peak_right_pending: f32,
    clip_left_pending: bool,
    clip_right_pending: bool,
    error: Option<String>,
}

struct Shared {
    state: Mutex<CaptureState>,
    stop: AtomicBool,
    apo_active: AtomicBool,
    reset_requested: AtomicBool,
}

impl Shared {
    fn set_error(&self, message: String) {
        if let Ok(mut state) = self.state.lock() {
            state.error = Some(message);
        }
    }

    fn clear_error(&self) {
        if let Ok(mut state) = self.state.lock() {
            state.error = None;
        }
    }

    fn request_reset(&self) {
        self.reset_requested.store(true, Ordering::Release);
        if let Ok(mut state) = self.state.lock() {
            state.peak_left_pending = 0.0;
            state.peak_right_pending = 0.0;
            state.clip_left_pending = false;
            state.clip_right_pending = false;
        }
    }

    fn report(&self, left: f32, right: f32) {
        if let Ok(mut state) = self.state.lock() {
            if left > state.peak_left_pending {
                state.peak_left_pending = left;
            }
            if right > state.peak_right_pending {
                state.peak_right_pending = right;
            }
            if left >= CLIP_THRESHOLD {
                state.clip_left_pending = true;
            }
            if right >= CLIP_THRESHOLD {
                state.clip_right_pending = true;
            }
        }
    }

    fn report_peak(&self, left: f32, right: f32) {
        if left <= 0.0 && right <= 0.0 {
            return;
        }
        if let Ok(mut state) = self.state.lock() {
            if left > state.peak_left_pending {
                state.peak_left_pending = left;
            }
            if right > state.peak_right_pending {
                state.peak_right_pending = right;
            }
        }
    }

    fn report_clip(&self, left: bool, right: bool) {
        if !left && !right {
            return;
        }
        if let Ok(mut state) = self.state.lock() {
            if left {
                state.clip_left_pending = true;
            }
            if right {
                state.clip_right_pending = true;
            }
        }
    }
}

pub struct PeakMeter {
    shared: Arc<Shared>,
    joins: Vec<JoinHandle<()>>,
    display_peak: [f32; 2],
    peak_hold: [f32; 2],
    hold_updated: [Instant; 2],
    clip_hold: [bool; 2],
    error: Option<String>,
    last_update: Instant,
    split: bool,
    source_is_apo: bool,
}

impl PeakMeter {
    pub fn start() -> Self {
        let shared = Arc::new(Shared {
            state: Mutex::new(CaptureState::default()),
            stop: AtomicBool::new(false),
            apo_active: AtomicBool::new(false),
            reset_requested: AtomicBool::new(false),
        });
        let loopback_shared = Arc::clone(&shared);
        let loopback_join = thread::spawn(move || capture_thread(loopback_shared));
        let apo_shared = Arc::clone(&shared);
        let apo_join = thread::spawn(move || apo_meter_thread(apo_shared));
        let now = Instant::now();
        Self {
            shared,
            joins: vec![loopback_join, apo_join],
            display_peak: [0.0, 0.0],
            peak_hold: [0.0, 0.0],
            hold_updated: [now; 2],
            clip_hold: [false, false],
            error: None,
            last_update: now,
            split: false,
            source_is_apo: false,
        }
    }

    pub fn is_split(&self) -> bool {
        self.split
    }

    pub fn toggle_split(&mut self) {
        self.split = !self.split;
    }

    pub fn extra_width(&self) -> f32 {
        if self.split {
            SPLIT_METER_WIDTH - METER_WIDTH
        } else {
            0.0
        }
    }

    pub fn shutdown(&mut self) {
        self.shared.stop.store(true, Ordering::Release);
        for join in self.joins.drain(..) {
            let _ = join.join();
        }
    }

    fn reset_hold(&mut self) {
        self.peak_hold = [0.0, 0.0];
        self.hold_updated = [Instant::now(); 2];
        self.clip_hold = [false, false];
        self.shared.request_reset();
    }

    fn update(&mut self) {
        let now = Instant::now();
        let elapsed = now.duration_since(self.last_update).as_secs_f32();
        self.last_update = now;
        let (pending, clip, error) = match self.shared.state.lock() {
            Ok(mut state) => {
                let pending = [state.peak_left_pending, state.peak_right_pending];
                state.peak_left_pending = 0.0;
                state.peak_right_pending = 0.0;
                let clip = [state.clip_left_pending, state.clip_right_pending];
                state.clip_left_pending = false;
                state.clip_right_pending = false;
                (pending, clip, state.error.clone())
            }
            Err(_) => ([0.0, 0.0], [false, false], None),
        };
        let decay = 10.0f32.powf((-METER_DECAY_DB_PER_SEC * elapsed) / 20.0);
        for channel in 0..2 {
            let decayed = if linear_to_db(self.display_peak[channel]) <= METER_FLOOR_DB {
                0.0
            } else {
                self.display_peak[channel] * decay
            };
            self.display_peak[channel] = decayed.max(pending[channel]);
            let (hold, updated) = update_peak_hold(
                self.peak_hold[channel],
                pending[channel],
                self.hold_updated[channel],
                now,
                decay,
            );
            self.peak_hold[channel] = hold;
            self.hold_updated[channel] = updated;
            if clip[channel] {
                self.clip_hold[channel] = true;
            }
        }
        self.error = error;
        self.source_is_apo = self.shared.apo_active.load(Ordering::Acquire);
    }

    pub fn ui(&mut self, ui: &mut egui::Ui) {
        self.update();
        let width = if self.split { SPLIT_METER_WIDTH } else { METER_WIDTH };
        let (rect, response) =
            ui.allocate_exact_size(Vec2::new(width, METER_HEIGHT), Sense::click());
        let painter = ui.painter_at(rect);
        if self.split {
            let row_height = METER_HEIGHT / 2.0;
            for channel in 0..2 {
                let row = Rect::from_min_size(
                    Pos2::new(rect.left(), rect.top() + channel as f32 * row_height),
                    Vec2::new(rect.width(), row_height),
                );
                let center_y = row.center().y;
                let current = self.display_peak[channel];
                let hold = self.peak_hold[channel];
                let clipped = self.clip_hold[channel];
                let hot = clipped || linear_to_db(hold) >= PEAK_RED_DB;
                let label_color = if hot { danger() } else { text_faint() };
                painter.text(
                    Pos2::new(row.left() + 1.0, center_y),
                    Align2::LEFT_CENTER,
                    if channel == 0 { "L" } else { "R" },
                    FontId::proportional(9.5),
                    label_color,
                );
                let bar_rect = Rect::from_min_size(
                    Pos2::new(row.left() + 16.0, center_y - 3.0),
                    Vec2::new(196.0, 6.0),
                );
                draw_meter_bar(&painter, bar_rect, current, hold, clipped);
                let value_text = if self.error.is_some() && hold <= 0.0 {
                    "--".to_string()
                } else {
                    format_peak(hold)
                };
                let value_color = if hot {
                    danger()
                } else if linear_to_db(hold) >= PEAK_WARNING_DB {
                    warning()
                } else {
                    text_soft()
                };
                painter.text(
                    Pos2::new(row.right() - 1.0, center_y),
                    Align2::RIGHT_CENTER,
                    value_text,
                    FontId::proportional(10.0),
                    value_color,
                );
            }
        } else {
            let current = self.display_peak[0].max(self.display_peak[1]);
            let hold = self.peak_hold[0].max(self.peak_hold[1]);
            let clipped = self.clip_hold[0] || self.clip_hold[1];
            let hot = clipped || linear_to_db(hold) >= PEAK_RED_DB;
            let label_color = if hot { danger() } else { text_faint() };
            painter.text(
                Pos2::new(rect.left() + 1.0, rect.center().y),
                Align2::LEFT_CENTER,
                if clipped { "CLIP" } else { "PEAK" },
                FontId::proportional(9.5),
                label_color,
            );
            let bar_rect = Rect::from_min_size(
                Pos2::new(rect.left() + 34.0, rect.center().y - 5.0),
                Vec2::new(112.0, 10.0),
            );
            draw_meter_bar(&painter, bar_rect, current, hold, clipped);
            let value_text = if self.error.is_some() && hold <= 0.0 {
                "--".to_string()
            } else {
                format_peak(hold)
            };
            let value_color = if hot {
                danger()
            } else if linear_to_db(hold) >= PEAK_WARNING_DB {
                warning()
            } else {
                text_soft()
            };
            painter.text(
                Pos2::new(rect.right() - 1.0, rect.center().y),
                Align2::RIGHT_CENTER,
                value_text,
                FontId::proportional(10.5),
                value_color,
            );
        }
        let current_text = if self.split {
            format!(
                "L {} / R {}",
                format_peak(self.display_peak[0]),
                format_peak(self.display_peak[1])
            )
        } else {
            format_peak(self.display_peak[0].max(self.display_peak[1]))
        };
        let hold_text = if self.split {
            format!(
                "L {} / R {}",
                format_peak(self.peak_hold[0]),
                format_peak(self.peak_hold[1])
            )
        } else {
            format_peak(self.peak_hold[0].max(self.peak_hold[1]))
        };
        let clip_text = if self.clip_hold[0] && self.clip_hold[1] {
            " (L+R clipped)"
        } else if self.clip_hold[0] {
            " (L clipped)"
        } else if self.clip_hold[1] {
            " (R clipped)"
        } else {
            ""
        };
        let source_text = if self.source_is_apo {
            "Post-processing output tap (after Equalizer APO preamp, filters and room simulation)."
        } else {
            "Default-output peak via WASAPI loopback (post-Equalizer APO fallback)."
        };
        let mut tooltip = format!(
            "{} Current: {}. Held peak: {}{}. Click to reset peak hold and clip.",
            source_text, current_text, hold_text, clip_text
        );
        if let Some(error) = &self.error {
            tooltip.push_str(&format!(" Meter error: {error}"));
        }
        let response = response.on_hover_text(tooltip);
        if response.clicked() {
            self.reset_hold();
        }
        ui.ctx()
            .request_repaint_after(Duration::from_millis(REPAINT_INTERVAL_MS));
    }
}

fn draw_meter_bar(painter: &egui::Painter, bar_rect: Rect, current: f32, hold: f32, clipped: bool) {
    let hot = clipped || linear_to_db(hold.max(current)) >= PEAK_RED_DB;
    let background = if hot {
        with_alpha(danger(), 36)
    } else {
        graph_bg()
    };
    painter.rect_filled(bar_rect, CornerRadius::same(3), background);
    painter.rect_stroke(
        bar_rect,
        CornerRadius::same(3),
        Stroke::new(1.0, if hot { danger() } else { border() }),
        StrokeKind::Inside,
    );
    let current_fraction = peak_fraction(current);
    if current_fraction > 0.0 {
        let fill_rect = Rect::from_min_size(
            bar_rect.min,
            Vec2::new(bar_rect.width() * current_fraction, bar_rect.height()),
        );
        let db = linear_to_db(current);
        let color = if hot || db >= PEAK_RED_DB {
            danger()
        } else if db >= PEAK_WARNING_DB {
            warning()
        } else {
            success()
        };
        painter.rect_filled(fill_rect, CornerRadius::same(2), color);
    }
    let hold_fraction = peak_fraction(hold);
    if hold_fraction > 0.0 {
        let x = bar_rect.left() + bar_rect.width() * hold_fraction;
        let color = if hot { danger() } else { text_soft() };
        painter.line_segment(
            [
                Pos2::new(x, bar_rect.top() - 1.0),
                Pos2::new(x, bar_rect.bottom() + 1.0),
            ],
            Stroke::new(1.5, color),
        );
    }
}

impl Drop for PeakMeter {
    fn drop(&mut self) {
        self.shutdown();
    }
}

fn update_peak_hold(
    hold: f32,
    pending: f32,
    last_peak: Instant,
    now: Instant,
    decay: f32,
) -> (f32, Instant) {
    if pending > 0.0 && pending >= hold {
        return (pending, now);
    }
    if now.saturating_duration_since(last_peak) >= Duration::from_millis(METER_HOLD_MS) {
        let decayed = if linear_to_db(hold) <= METER_FLOOR_DB {
            0.0
        } else {
            hold * decay
        };
        return (decayed, last_peak);
    }
    (hold, last_peak)
}

fn linear_to_db(linear: f32) -> f32 {
    if linear <= 0.0 || !linear.is_finite() {
        f32::NEG_INFINITY
    } else {
        20.0 * linear.log10()
    }
}

fn peak_fraction(linear: f32) -> f32 {
    if linear <= 0.0 {
        0.0
    } else {
        let db = linear_to_db(linear);
        ((db - METER_FLOOR_DB) / (0.0 - METER_FLOOR_DB)).clamp(0.0, 1.0)
    }
}

fn format_peak(linear: f32) -> String {
    if linear <= 1e-7 || !linear.is_finite() {
        return "--".to_string();
    }
    let db = linear_to_db(linear);
    if db.abs() < 0.05 {
        "0.0 dBFS".to_string()
    } else if db > 0.0 {
        format!("+{:.1} dBFS", db)
    } else {
        format!("{:.1} dBFS", db)
    }
}

fn create_enumerator() -> Result<IMMDeviceEnumerator, String> {
    unsafe { CoCreateInstance(&MMDeviceEnumerator, None, CLSCTX_ALL) }
        .map_err(|error| format!("audio endpoint enumerator: {error}"))
}

fn normalize_guid(value: &str) -> String {
    value
        .trim()
        .trim_matches(|c| c == '{' || c == '}')
        .to_ascii_uppercase()
}

fn default_output_endpoint_guid() -> Option<String> {
    let enumerator = create_enumerator().ok()?;
    let device = unsafe { enumerator.GetDefaultAudioEndpoint(EDataFlow(0), ERole(0)) }.ok()?;
    let raw = unsafe { device.GetId() }.ok()?;
    if raw.0.is_null() {
        return None;
    }
    let mut len = 0usize;
    unsafe {
        while len < 512 && *raw.0.add(len) != 0 {
            len += 1;
        }
    }
    let text = if len == 0 {
        String::new()
    } else {
        String::from_utf16_lossy(unsafe { std::slice::from_raw_parts(raw.0, len) })
    };
    unsafe {
        CoTaskMemFree(Some(raw.0 as *const c_void));
    }
    let start = text.rfind('{')?;
    let end = text[start..].find('}')? + start;
    let guid = normalize_guid(&text[start..=end]);
    if guid.is_empty() {
        None
    } else {
        Some(guid)
    }
}

unsafe fn slot_ptr(shared: *const ApoPeakShared, index: usize) -> *const ApoPeakSlot {
    ptr::addr_of!((*shared).slots[index])
}

unsafe fn slot_ptr_mut(shared: *mut ApoPeakShared, index: usize) -> *mut ApoPeakSlot {
    ptr::addr_of_mut!((*shared).slots[index])
}

fn read_slot_guid(slot: *const ApoPeakSlot) -> Option<String> {
    let mut chars = Vec::with_capacity(APO_METER_GUID_CHARS);
    for index in 0..APO_METER_GUID_CHARS {
        let value = unsafe {
            ptr::read_volatile(ptr::addr_of!((*slot).endpoint_guid[index]))
        };
        if value == 0 {
            break;
        }
        chars.push(value);
    }
    if chars.is_empty() {
        None
    } else {
        Some(normalize_guid(&String::from_utf16_lossy(&chars)))
    }
}

fn apo_meter_thread(shared: Arc<Shared>) {
    let _com = match ComGuard::enter() {
        Ok(guard) => guard,
        Err(_) => return,
    };
    let mut mapping: Option<ApoMapping> = None;
    let mut endpoint_guid: Option<String> = None;
    let mut last_refresh = Instant::now() - Duration::from_secs(10);
    let mut last_hold = [0.0f32; 2];
    let mut last_clip = [false; 2];
    while !shared.stop.load(Ordering::Acquire) {
        if mapping.is_none() {
            mapping = ApoMapping::open();
            if mapping.is_none() {
                shared.apo_active.store(false, Ordering::Release);
                thread::sleep(Duration::from_millis(100));
                continue;
            }
            endpoint_guid = default_output_endpoint_guid();
            last_refresh = Instant::now();
            last_hold = [0.0; 2];
            last_clip = [false; 2];
        }
        if last_refresh.elapsed() >= Duration::from_secs(1) {
            endpoint_guid = default_output_endpoint_guid();
            last_refresh = Instant::now();
        }
        let Some(guid) = endpoint_guid.as_deref() else {
            shared.apo_active.store(false, Ordering::Release);
            thread::sleep(Duration::from_millis(50));
            continue;
        };
        let mapping_ref = mapping.as_ref().unwrap();
        let shared_ptr = mapping_ref.shared_ptr();
        let mut matched = [0usize; APO_METER_SLOT_COUNT];
        let mut matched_count = 0usize;
        for index in 0..APO_METER_SLOT_COUNT {
            let slot = unsafe { slot_ptr(shared_ptr, index) };
            let claimed = unsafe { ptr::read_volatile(ptr::addr_of!((*slot).claimed)) };
            if claimed != 1 {
                continue;
            }
            if read_slot_guid(slot).as_deref() == Some(guid) {
                matched[matched_count] = index;
                matched_count += 1;
            }
        }
        if matched_count == 0 {
            shared.apo_active.store(false, Ordering::Release);
            last_hold = [0.0; 2];
            last_clip = [false; 2];
            thread::sleep(Duration::from_millis(25));
            continue;
        }
        shared.apo_active.store(true, Ordering::Release);
        if shared.reset_requested.swap(false, Ordering::AcqRel) {
            for index in &matched[..matched_count] {
                let slot = unsafe { slot_ptr_mut(shared_ptr as *mut ApoPeakShared, *index) };
                unsafe {
                    ptr::write_volatile(ptr::addr_of_mut!((*slot).hold_left_bits), 0);
                    ptr::write_volatile(ptr::addr_of_mut!((*slot).hold_right_bits), 0);
                    ptr::write_volatile(ptr::addr_of_mut!((*slot).clip_left), 0);
                    ptr::write_volatile(ptr::addr_of_mut!((*slot).clip_right), 0);
                }
            }
            last_hold = [0.0; 2];
            last_clip = [false; 2];
        }
        let mut hold = [0.0f32; 2];
        let mut clip = [false; 2];
        for index in &matched[..matched_count] {
            let slot = unsafe { slot_ptr(shared_ptr, *index) };
            let left_bits = unsafe {
                ptr::read_volatile(ptr::addr_of!((*slot).hold_left_bits))
            };
            let right_bits = unsafe {
                ptr::read_volatile(ptr::addr_of!((*slot).hold_right_bits))
            };
            let left = f32::from_bits(left_bits as u32);
            let right = f32::from_bits(right_bits as u32);
            if left.is_finite() && left > hold[0] {
                hold[0] = left;
            }
            if right.is_finite() && right > hold[1] {
                hold[1] = right;
            }
            if unsafe { ptr::read_volatile(ptr::addr_of!((*slot).clip_left)) } != 0 {
                clip[0] = true;
            }
            if unsafe { ptr::read_volatile(ptr::addr_of!((*slot).clip_right)) } != 0 {
                clip[1] = true;
            }
        }
        let mut report_peak = [0.0f32; 2];
        let mut report_clip = [false; 2];
        for channel in 0..2 {
            if hold[channel] < last_hold[channel] {
                last_hold[channel] = hold[channel];
            }
            if hold[channel] > last_hold[channel] {
                report_peak[channel] = hold[channel];
                last_hold[channel] = hold[channel];
            }
            if clip[channel] && !last_clip[channel] {
                report_clip[channel] = true;
                last_clip[channel] = true;
            } else if !clip[channel] {
                last_clip[channel] = false;
            }
        }
        shared.report_peak(report_peak[0], report_peak[1]);
        shared.report_clip(report_clip[0], report_clip[1]);
        thread::sleep(Duration::from_millis(APO_METER_POLL_MS));
    }
}

fn capture_thread(shared: Arc<Shared>) {
    let _com = match ComGuard::enter() {
        Ok(guard) => guard,
        Err(error) => {
            shared.set_error(error);
            return;
        }
    };
    while !shared.stop.load(Ordering::Acquire) {
        if let Err(error) = capture_session(&shared) {
            if !shared.stop.load(Ordering::Acquire) {
                shared.set_error(error);
            }
        }
        let mut waited = 0u64;
        while waited < 250 && !shared.stop.load(Ordering::Acquire) {
            thread::sleep(Duration::from_millis(25));
            waited += 25;
        }
    }
}

fn capture_session(shared: &Shared) -> Result<(), String> {
    let enumerator = create_enumerator()?;
    let device = unsafe { enumerator.GetDefaultAudioEndpoint(EDataFlow(0), ERole(0)) }
        .map_err(|error| format!("default output endpoint: {error}"))?;
    let client: IAudioClient = unsafe { device.Activate(CLSCTX_ALL, None) }
        .map_err(|error| format!("activate output audio client: {error}"))?;
    let format = WAVEFORMATEX {
        wFormatTag: 3,
        nChannels: 2,
        nSamplesPerSec: CAPTURE_RATE,
        nAvgBytesPerSec: CAPTURE_RATE * 8,
        nBlockAlign: 8,
        wBitsPerSample: 32,
        cbSize: 0,
    };
    let flags = AUDCLNT_STREAMFLAGS_LOOPBACK
        | AUDCLNT_STREAMFLAGS_EVENTCALLBACK
        | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM
        | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
    unsafe {
        client
            .Initialize(
                AUDCLNT_SHAREMODE_SHARED,
                flags,
                CAPTURE_BUFFER_HNS,
                0,
                &format,
                None,
            )
            .map_err(|error| format!("initialize output loopback: {error}"))?;
    }
    let event = OwnedHandle::event(false)?;
    unsafe {
        client
            .SetEventHandle(event.raw())
            .map_err(|error| format!("output loopback event: {error}"))?;
    }
    let capture: IAudioCaptureClient = unsafe { client.GetService() }
        .map_err(|error| format!("output loopback capture service: {error}"))?;
    unsafe { client.Start() }.map_err(|error| format!("start output loopback: {error}"))?;
    shared.clear_error();
    while !shared.stop.load(Ordering::Acquire) {
        let wait = unsafe { WaitForSingleObject(event.raw(), CAPTURE_EVENT_TIMEOUT_MS) };
        if shared.stop.load(Ordering::Acquire) {
            break;
        }
        if wait != WAIT_OBJECT_0 {
            continue;
        }
        loop {
            let next = unsafe { capture.GetNextPacketSize() }
                .map_err(|error| format!("peak meter packet size: {error}"))?;
            if next == 0 {
                break;
            }
            let mut data: *mut u8 = ptr::null_mut();
            let mut frames = 0u32;
            let mut packet_flags = 0u32;
            unsafe {
                capture
                    .GetBuffer(&mut data, &mut frames, &mut packet_flags, None, None)
                    .map_err(|error| format!("peak meter buffer: {error}"))?;
            }
            let mut left_peak = 0.0f32;
            let mut right_peak = 0.0f32;
            if frames > 0
                && (packet_flags & AUDCLNT_BUFFERFLAGS_SILENT.0 as u32) == 0
                && !data.is_null()
            {
                let samples = unsafe {
                    std::slice::from_raw_parts(data as *const f32, frames as usize * 2)
                };
                for frame in samples.chunks_exact(2) {
                    let left = frame[0].abs();
                    let right = frame[1].abs();
                    if left.is_finite() && left > left_peak {
                        left_peak = left;
                    }
                    if right.is_finite() && right > right_peak {
                        right_peak = right;
                    }
                }
            }
            unsafe {
                capture
                    .ReleaseBuffer(frames)
                    .map_err(|error| format!("peak meter release: {error}"))?;
            }
            if left_peak > 0.0 || right_peak > 0.0 {
                shared.report(left_peak, right_peak);
            }
        }
    }
    unsafe {
        let _ = client.Stop();
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::room_audio::encode_pcm16_wav;

    #[test]
    fn meter_scale_and_clip_threshold() {
        assert_eq!(peak_fraction(0.0), 0.0);
        assert_eq!(peak_fraction(1.0), 1.0);
        assert_eq!(peak_fraction(2.0), 1.0);
        assert!(peak_fraction(0.001) < 0.02);
        assert!((linear_to_db(1.0) - 0.0).abs() < 1e-6);
        assert!((linear_to_db(0.5) + 6.0206).abs() < 0.01);
        assert_eq!(format_peak(0.0), "--");
        assert_eq!(format_peak(0.999), "0.0 dBFS");
        assert_eq!(format_peak(1.122), "+1.0 dBFS");
        let shared = Shared {
            state: Mutex::new(CaptureState::default()),
            stop: AtomicBool::new(false),
            apo_active: AtomicBool::new(false),
            reset_requested: AtomicBool::new(false),
        };
        shared.report(0.5, CLIP_THRESHOLD);
        let state = shared.state.lock().unwrap();
        assert!(!state.clip_left_pending);
        assert!(state.clip_right_pending);
        assert!((state.peak_left_pending - 0.5).abs() < 1e-6);
        assert!((state.peak_right_pending - CLIP_THRESHOLD).abs() < 1e-6);
    }

    #[test]
    fn apo_peak_shared_layout_matches_native_writer() {
        assert_eq!(std::mem::size_of::<ApoPeakSlot>(), 148);
        assert_eq!(std::mem::size_of::<ApoPeakShared>(), 2384);
        assert_eq!(normalize_guid("{ABC-123}"), "ABC-123");
    }

    #[test]
    fn peak_hold_decays_after_retention_time() {
        let now = Instant::now();
        let decay = 10.0f32.powf((-METER_DECAY_DB_PER_SEC * 0.05) / 20.0);
        let (hold, updated) = update_peak_hold(0.0, 0.8, now, now, decay);
        assert!((hold - 0.8).abs() < 1e-6);
        assert_eq!(updated, now);
        let at_400 = now + Duration::from_millis(400);
        let (held, same_updated) = update_peak_hold(hold, 0.1, updated, at_400, decay);
        assert_eq!(held, hold);
        assert_eq!(same_updated, now);
        let (refreshed, refreshed_at) = update_peak_hold(hold, 0.8, updated, at_400, decay);
        assert_eq!(refreshed, 0.8);
        assert_eq!(refreshed_at, at_400);
        let at_500 = now + Duration::from_millis(500);
        let (dropped, _) = update_peak_hold(hold, 0.1, same_updated, at_500, decay);
        assert!(dropped < hold && dropped > 0.1);
        let (floor, _) = update_peak_hold(0.0005, 0.0, now, now + Duration::from_millis(500), decay);
        assert_eq!(floor, 0.0);
    }

    #[test]
    fn meter_hold_drops_after_half_second() {
        let shared = Arc::new(Shared {
            state: Mutex::new(CaptureState::default()),
            stop: AtomicBool::new(false),
            apo_active: AtomicBool::new(false),
            reset_requested: AtomicBool::new(false),
        });
        let now = Instant::now();
        let mut meter = PeakMeter {
            shared: Arc::clone(&shared),
            joins: Vec::new(),
            display_peak: [0.0; 2],
            peak_hold: [0.0; 2],
            hold_updated: [now; 2],
            clip_hold: [false; 2],
            error: None,
            last_update: now,
            split: false,
            source_is_apo: false,
        };
        shared.report(0.8, 0.8);
        meter.update();
        assert!(meter.peak_hold[0] > 0.7);
        thread::sleep(Duration::from_millis(600));
        meter.update();
        assert!(meter.peak_hold[0] > 0.0 && meter.peak_hold[0] < 0.7);
    }

    #[test]
    #[ignore = "requires Equalizer APO installed and a Windows output endpoint"]
    fn live_meter_captures_post_apo_output_peak() {
        let sample_rate = 48000u32;
        let samples = vec![0.8f32; sample_rate as usize];
        let wav = encode_pcm16_wav(&samples, &samples, sample_rate);
        let dir = std::env::temp_dir().join(format!("lyra-meter-live-{}", std::process::id()));
        let _ = std::fs::create_dir_all(&dir);
        let wav_path = dir.join("tone.wav");
        std::fs::write(&wav_path, &wav).unwrap();
        let script = format!(
            "(New-Object Media.SoundPlayer '{}').PlaySync()",
            wav_path.display()
        );
        let mut child = std::process::Command::new(
            r"C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe",
        )
        .args(["-NoProfile", "-WindowStyle", "Hidden", "-Command", &script])
        .spawn()
        .unwrap();
        let mut meter = PeakMeter::start();
        let mut observed = 0.0f32;
        let mut used_apo = false;
        for _ in 0..30 {
            thread::sleep(Duration::from_millis(100));
            meter.update();
            observed = observed
                .max(meter.display_peak[0])
                .max(meter.display_peak[1])
                .max(meter.peak_hold[0])
                .max(meter.peak_hold[1]);
            used_apo |= meter.source_is_apo;
            if observed > 0.05 && used_apo {
                break;
            }
        }
        meter.shutdown();
        let _ = child.kill();
        let _ = child.wait();
        let _ = std::fs::remove_dir_all(&dir);
        assert!(used_apo, "meter did not attach to the Equalizer APO output tap");
        assert!(observed > 0.05, "post-APO meter observed peak {observed}");
    }
}
