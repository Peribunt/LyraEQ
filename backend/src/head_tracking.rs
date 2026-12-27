//! Argus webcam head-pose tracking for the Room Simulator listener facing.
//!
//! The Argus library is linked as a native static library (build.rs) and
//! wrapped behind a blocking camera thread. The UI only polls a small status
//! snapshot and never touches the camera or Argus context directly.

use serde::{Deserialize, Serialize};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::thread::JoinHandle;

pub const MIN_FOV_DEGREES: f32 = 10.0;
pub const MAX_FOV_DEGREES: f32 = 170.0;
pub const DEFAULT_FOV_DEGREES: f32 = 60.0;
pub const MIN_YAW_MULTIPLIER: f32 = 0.25;
pub const MAX_YAW_MULTIPLIER: f32 = 4.0;
pub const DEFAULT_YAW_MULTIPLIER: f32 = 2.0;
pub const MIN_CALIBRATION_TURN_DEGREES: f32 = 5.0;
pub const CALIBRATION_TARGET_DEGREES: f32 = 90.0;
pub const MAX_POSE_RMS_PIXELS: f32 = 15.0;
const MODEL_DETECTOR: &str = "argus_face_detector.agn";
const MODEL_MESH: &str = "argus_face_mesh.agn";
pub const ARGUS_LANDMARK_COUNT: usize = 468;

/// Latest face mesh in normalized source-image coordinates.
#[derive(Clone, Copy, Debug)]
pub struct FaceMesh {
    pub points: [[f32; 2]; ARGUS_LANDMARK_COUNT],
}

fn finite_or(value: f64, fallback: f64) -> f64 {
    if value.is_finite() { value } else { fallback }
}

pub fn normalize_facing(value: f64) -> f64 {
    let normalized = finite_or(value, 0.0).rem_euclid(360.0);
    if normalized >= 360.0 || normalized == 0.0 {
        0.0
    } else {
        normalized
    }
}

#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
#[serde(default, rename_all = "camelCase")]
pub struct HeadTrackingConfig {
    pub enabled: bool,
    pub camera_index: u32,
    pub horizontal_fov_deg: f32,
    pub invert_yaw: bool,
    /// Multiplier applied to centered head yaw to make room facing movement
    /// more or less pronounced.
    pub yaw_multiplier: f32,
    /// Raw Argus yaw treated as the centered 0° head pose.
    pub yaw_center_deg: f32,
    /// Room facing that corresponds to the centered head pose (yaw 0).
    pub base_facing_deg: f64,
}

impl Default for HeadTrackingConfig {
    fn default() -> Self {
        Self {
            enabled: false,
            camera_index: 0,
            horizontal_fov_deg: DEFAULT_FOV_DEGREES,
            invert_yaw: false,
            yaw_multiplier: DEFAULT_YAW_MULTIPLIER,
            yaw_center_deg: 0.0,
            base_facing_deg: 0.0,
        }
    }
}

impl HeadTrackingConfig {
    pub fn normalized(&self) -> Self {
        Self {
            enabled: self.enabled,
            camera_index: self.camera_index.min(15),
            horizontal_fov_deg: if self.horizontal_fov_deg.is_finite() {
                self.horizontal_fov_deg.clamp(MIN_FOV_DEGREES, MAX_FOV_DEGREES)
            } else {
                DEFAULT_FOV_DEGREES
            },
            invert_yaw: self.invert_yaw,
            yaw_multiplier: if self.yaw_multiplier.is_finite() {
                self.yaw_multiplier.clamp(MIN_YAW_MULTIPLIER, MAX_YAW_MULTIPLIER)
            } else {
                DEFAULT_YAW_MULTIPLIER
            },
            yaw_center_deg: if self.yaw_center_deg.is_finite() {
                self.yaw_center_deg
            } else {
                0.0
            },
            base_facing_deg: normalize_facing(self.base_facing_deg),
        }
    }
}

/// Positive room yaw step for a positive Argus yaw:
/// Argus positive yaw turns the nose toward subject-left (image right), which
/// is counter-clockwise from above and therefore decreases room facing.
pub fn yaw_direction(config: &HeadTrackingConfig) -> f64 {
    if config.invert_yaw { 1.0 } else { -1.0 }
}

/// Return the Argus yaw relative to the calibrated center (0° at center).
pub fn centered_yaw_deg(config: &HeadTrackingConfig, yaw_deg: f32) -> f64 {
    let config = config.normalized();
    if yaw_deg.is_finite() {
        yaw_deg as f64 - config.yaw_center_deg as f64
    } else {
        0.0
    }
}

/// Convert an Argus yaw angle to the Room Simulator listener facing.
pub fn facing_from_yaw(config: &HeadTrackingConfig, yaw_deg: f32) -> f64 {
    let config = config.normalized();
    let centered = centered_yaw_deg(&config, yaw_deg);
    normalize_facing(
        config.base_facing_deg
            + yaw_direction(&config) * config.yaw_multiplier as f64 * centered,
    )
}

/// Treat `yaw_deg` as the centered 0° head pose and zero Listener facing.
pub fn recenter_config(config: &HeadTrackingConfig, yaw_deg: f32) -> HeadTrackingConfig {
    let mut recentered = config.normalized();
    recentered.base_facing_deg = 0.0;
    recentered.yaw_center_deg = if yaw_deg.is_finite() {
        yaw_deg
    } else {
        recentered.yaw_center_deg
    };
    recentered
}

/// Apply one valid tracking pose to the listener facing. Returns
/// `(config_changed, facing_changed)`.
pub fn apply_tracking_pose(
    config: &mut HeadTrackingConfig,
    pose: HeadPose,
    needs_calibration: &mut bool,
    facing_deg: &mut f64,
) -> (bool, bool) {
    if !pose.yaw.is_finite() {
        return (false, false);
    }
    if *needs_calibration {
        const ZERO_EPSILON_DEG: f64 = 0.02;
        let previous_facing = normalize_facing(*facing_deg);
        *config = recenter_config(config, pose.yaw);
        *facing_deg = 0.0;
        *needs_calibration = false;
        let facing_changed = previous_facing > ZERO_EPSILON_DEG
            && previous_facing < 360.0 - ZERO_EPSILON_DEG;
        return (true, facing_changed);
    }
    let mapped = facing_from_yaw(config, pose.yaw);
    if (mapped - *facing_deg).abs() > 0.02 {
        *facing_deg = mapped;
        return (false, true);
    }
    (false, false)
}

#[derive(Clone, Copy, Debug, PartialEq)]
pub struct HeadPose {
    pub yaw: f32,
    pub pitch: f32,
    pub roll: f32,
    pub pose_rms: f32,
    pub detection_score: f32,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum CalibrationStep {
    Center,
    Left,
    Right,
}

impl CalibrationStep {
    pub fn number(self) -> u8 {
        match self {
            CalibrationStep::Center => 1,
            CalibrationStep::Left => 2,
            CalibrationStep::Right => 3,
        }
    }

    pub fn instruction(self) -> &'static str {
        match self {
            CalibrationStep::Center => "Center your head towards the camera",
            CalibrationStep::Left => "Turn your head left 90 degrees",
            CalibrationStep::Right => "Turn your head right 90 degrees",
        }
    }
}

#[derive(Clone, Copy, Debug, PartialEq)]
pub struct CalibrationResult {
    pub yaw_center_deg: f32,
    pub yaw_multiplier: f32,
    pub left_delta_deg: f32,
    pub right_delta_deg: f32,
}

#[derive(Clone, Copy, Debug, PartialEq)]
pub enum CalibrationCapture {
    Progress(CalibrationStep),
    Complete(CalibrationResult),
}

#[derive(Clone, Debug, PartialEq)]
pub struct HeadCalibration {
    step: CalibrationStep,
    center_yaw_deg: Option<f32>,
    left_delta_deg: Option<f32>,
}

impl HeadCalibration {
    /// Begin a calibration session; the confirmed center pose becomes 0° and
    /// listener facing is zeroed while calibration is active.
    pub fn start() -> Self {
        Self {
            step: CalibrationStep::Center,
            center_yaw_deg: None,
            left_delta_deg: None,
        }
    }

    pub fn step(&self) -> CalibrationStep {
        self.step
    }

    pub fn center_yaw_deg(&self) -> Option<f32> {
        self.center_yaw_deg
    }

    /// Return the pose yaw relative to the calibration center, where the
    /// captured center pose is 0°.
    pub fn centered_yaw_deg(&self, yaw_deg: f32) -> Option<f64> {
        let center = self.center_yaw_deg?;
        if yaw_deg.is_finite() {
            Some(yaw_deg as f64 - center as f64)
        } else {
            Some(0.0)
        }
    }

    pub fn left_delta_deg(&self) -> Option<f32> {
        self.left_delta_deg
    }

    /// Capture the current raw yaw for the active calibration objective.
    pub fn capture(&mut self, yaw_deg: f32) -> Result<CalibrationCapture, String> {
        if !yaw_deg.is_finite() {
            return Err(
                "No valid head pose detected. Face the camera and press Space again.".to_string(),
            );
        }
        match self.step {
            CalibrationStep::Center => {
                self.center_yaw_deg = Some(yaw_deg);
                self.step = CalibrationStep::Left;
                Ok(CalibrationCapture::Progress(CalibrationStep::Left))
            }
            CalibrationStep::Left => {
                let delta = self.centered_yaw_deg(yaw_deg).unwrap_or(0.0) as f32;
                if delta.abs() < MIN_CALIBRATION_TURN_DEGREES {
                    return Err(format!(
                        "Head turn too small ({:+.1}° measured). Turn your head left 90 degrees and press Space again.",
                        delta
                    ));
                }
                self.left_delta_deg = Some(delta);
                self.step = CalibrationStep::Right;
                Ok(CalibrationCapture::Progress(CalibrationStep::Right))
            }
            CalibrationStep::Right => {
                let center = self.center_yaw_deg.unwrap_or(0.0);
                let left_delta = self.left_delta_deg.unwrap_or(0.0);
                let right_delta = self.centered_yaw_deg(yaw_deg).unwrap_or(0.0) as f32;
                if right_delta.abs() < MIN_CALIBRATION_TURN_DEGREES {
                    return Err(format!(
                        "Head turn too small ({:+.1}° measured). Turn your head right 90 degrees and press Space again.",
                        right_delta
                    ));
                }
                if left_delta * right_delta >= 0.0 {
                    return Err(
                        "Left and right turns were detected in the same direction. Cancel and restart calibration, turning fully left for step 2 and fully right for step 3."
                            .to_string(),
                    );
                }
                let span = left_delta.abs() + right_delta.abs();
                let raw_multiplier = (CALIBRATION_TARGET_DEGREES * 2.0) / span;
                let yaw_multiplier = if raw_multiplier.is_finite() {
                    raw_multiplier.clamp(MIN_YAW_MULTIPLIER, MAX_YAW_MULTIPLIER)
                } else {
                    DEFAULT_YAW_MULTIPLIER
                };
                Ok(CalibrationCapture::Complete(CalibrationResult {
                    yaw_center_deg: center,
                    yaw_multiplier,
                    left_delta_deg: left_delta,
                    right_delta_deg: right_delta,
                }))
            }
        }
    }
}

/// Apply completed calibration with the confirmed center pose as 0° and
/// Listener facing zeroed.
pub fn apply_calibration(
    config: &HeadTrackingConfig,
    result: &CalibrationResult,
) -> HeadTrackingConfig {
    let mut calibrated = config.normalized();
    calibrated.base_facing_deg = 0.0;
    calibrated.yaw_center_deg = if result.yaw_center_deg.is_finite() {
        result.yaw_center_deg
    } else {
        calibrated.yaw_center_deg
    };
    calibrated.yaw_multiplier = if result.yaw_multiplier.is_finite() {
        result
            .yaw_multiplier
            .clamp(MIN_YAW_MULTIPLIER, MAX_YAW_MULTIPLIER)
    } else {
        calibrated.yaw_multiplier
    };
    calibrated
}

#[derive(Clone, Debug, PartialEq)]
pub enum HeadTrackingState {
    Disabled,
    Starting,
    WaitingForFace,
    Tracking,
    LowConfidence,
    NoCamera,
    Error(String),
}

#[derive(Clone, Debug)]
pub struct HeadTrackingStatus {
    pub state: HeadTrackingState,
    pub pose: Option<HeadPose>,
    pub camera_count: Option<u32>,
    pub frames_processed: u64,
    pub face_mesh: Option<FaceMesh>,
}

impl HeadTrackingStatus {
    fn new(state: HeadTrackingState) -> Self {
        Self {
            state,
            pose: None,
            camera_count: None,
            frames_processed: 0,
            face_mesh: None,
        }
    }
}

fn has_models(directory: &Path) -> bool {
    directory.join(MODEL_DETECTOR).is_file() && directory.join(MODEL_MESH).is_file()
}

/// Resolve the Argus Models directory relative to the executable, the repo
/// layout, an explicit environment override, or the build-time Argus path.
pub fn find_models_dir() -> Option<PathBuf> {
    if let Some(value) = std::env::var_os("LYRA_ARGUS_MODELS") {
        let candidate = PathBuf::from(value);
        if has_models(&candidate) {
            return Some(candidate);
        }
    }
    if let Ok(executable) = std::env::current_exe() {
        if let Some(directory) = executable.parent() {
            for ancestor in directory.ancestors().take(6) {
                for candidate in [ancestor.join("Models"), ancestor.join("studio").join("Models")] {
                    if has_models(&candidate) {
                        return Some(candidate);
                    }
                }
            }
        }
    }
    if let Some(default_models) = option_env!("LYRA_ARGUS_DEFAULT_MODELS") {
        let candidate = PathBuf::from(default_models);
        if has_models(&candidate) {
            return Some(candidate);
        }
    }
    None
}

struct WorkerHandle {
    stop: Arc<AtomicBool>,
    join: Option<JoinHandle<()>>,
    camera_index: u32,
    fov_bits: u32,
}

/// Owns the optional background Argus camera thread and latest pose.
pub struct HeadTracker {
    status: Arc<Mutex<HeadTrackingStatus>>,
    worker: Option<WorkerHandle>,
    last_pose: Option<HeadPose>,
    needs_calibration: bool,
}

impl HeadTracker {
    pub fn new() -> Self {
        Self {
            status: Arc::new(Mutex::new(HeadTrackingStatus::new(HeadTrackingState::Disabled))),
            worker: None,
            last_pose: None,
            needs_calibration: false,
        }
    }

    pub fn status_snapshot(&self) -> HeadTrackingStatus {
        self.status
            .lock()
            .map(|guard| guard.clone())
            .unwrap_or_else(|poisoned| poisoned.into_inner().clone())
    }

    pub fn poll_status(&mut self) -> HeadTrackingStatus {
        let status = self.status_snapshot();
        if status.state == HeadTrackingState::Tracking {
            if let Some(pose) = status.pose {
                if pose.yaw.is_finite() && pose.pitch.is_finite() && pose.roll.is_finite() {
                    self.last_pose = Some(pose);
                }
            }
        }
        status
    }

    pub fn last_pose(&self) -> Option<HeadPose> {
        self.last_pose
    }

    /// Copy the latest normalized face-mesh points as interleaved x,y pairs.
    pub fn copy_face_mesh(&self, out: &mut [f32]) -> usize {
        let Ok(guard) = self.status.lock() else {
            return 0;
        };
        let Some(mesh) = guard.face_mesh else {
            return 0;
        };
        let count = (out.len() / 2).min(ARGUS_LANDMARK_COUNT);
        for i in 0..count {
            out[i * 2] = mesh.points[i][0];
            out[i * 2 + 1] = mesh.points[i][1];
        }
        count
    }

    pub fn needs_calibration(&self) -> bool {
        self.needs_calibration
    }

    pub fn clear_calibration(&mut self) {
        self.needs_calibration = false;
    }

    pub fn is_running(&self) -> bool {
        self.worker.is_some()
    }

    /// Start, restart, or stop the worker to match the current config.
    pub fn sync(&mut self, config: &HeadTrackingConfig) {
        let config = config.normalized();
        if !config.enabled {
            if self.worker.is_some() {
                self.stop_worker();
            }
            return;
        }
        let same_worker = self
            .worker
            .as_ref()
            .map(|worker| {
                worker.camera_index == config.camera_index
                    && worker.fov_bits == config.horizontal_fov_deg.to_bits()
            })
            .unwrap_or(false);
        if !same_worker {
            self.stop_worker();
            self.start_worker(config.camera_index, config.horizontal_fov_deg);
        }
    }

    pub fn stop(&mut self) {
        self.stop_worker();
    }

    fn start_worker(&mut self, camera_index: u32, fov_degrees: f32) {
        self.last_pose = None;
        self.needs_calibration = true;
        if let Ok(mut guard) = self.status.lock() {
            *guard = HeadTrackingStatus::new(HeadTrackingState::Starting);
        }
        let status = Arc::clone(&self.status);
        let stop = Arc::new(AtomicBool::new(false));
        let stop_for_thread = Arc::clone(&stop);
        let join = std::thread::Builder::new()
            .name("lyra-head-tracking".to_string())
            .spawn(move || {
                run_worker(camera_index, fov_degrees, status, stop_for_thread);
            });
        match join {
            Ok(handle) => {
                self.worker = Some(WorkerHandle {
                    stop,
                    join: Some(handle),
                    camera_index,
                    fov_bits: fov_degrees.to_bits(),
                });
            }
            Err(error) => {
                if let Ok(mut guard) = self.status.lock() {
                    *guard = HeadTrackingStatus::new(HeadTrackingState::Error(format!(
                        "Could not start head tracking thread: {error}"
                    )));
                }
                self.needs_calibration = false;
            }
        }
    }

    fn stop_worker(&mut self) {
        let Some(mut worker) = self.worker.take() else {
            return;
        };
        worker.stop.store(true, Ordering::Release);
        if let Some(join) = worker.join.take() {
            let _ = join.join();
        }
        self.last_pose = None;
        if let Ok(mut guard) = self.status.lock() {
            *guard = HeadTrackingStatus::new(HeadTrackingState::Disabled);
        }
    }
}

impl Default for HeadTracker {
    fn default() -> Self {
        Self::new()
    }
}

impl Drop for HeadTracker {
    fn drop(&mut self) {
        self.stop_worker();
    }
}

#[cfg(target_os = "windows")]
mod ffi {
    use super::*;
    use std::ffi::c_void;

    pub const ARGUS_MAX_FACES: usize = 4;
    pub const ARGUS_KEYPOINT_COUNT: usize = 6;
    pub const ARGUS_PIXEL_BGRX8: u32 = 0;

    #[repr(C)]
    pub struct ArgusConfig {
        pub horizontal_fov_degrees: f32,
        pub enable_smoothing: u8,
        pub pad0: [u8; 3],
        pub filter_min_cutoff: f32,
        pub filter_beta: f32,
        pub filter_derivative_cutoff: f32,
        pub max_faces: u32,
        pub thread_count: u32,
    }

    impl ArgusConfig {
        pub fn for_camera(fov_degrees: f32) -> Self {
            Self {
                horizontal_fov_degrees: if fov_degrees.is_finite() {
                    fov_degrees.clamp(MIN_FOV_DEGREES, MAX_FOV_DEGREES)
                } else {
                    DEFAULT_FOV_DEGREES
                },
                enable_smoothing: 1,
                pad0: [0; 3],
                filter_min_cutoff: 0.0,
                filter_beta: 0.0,
                filter_derivative_cutoff: 0.0,
                max_faces: 1,
                thread_count: 0,
            }
        }
    }

    #[repr(C)]
    pub struct ArgusImage {
        pub data: *const u8,
        pub width: u32,
        pub height: u32,
        pub stride: u32,
        pub format: u32,
    }

    #[repr(C)]
    #[derive(Clone, Copy)]
    pub struct ArgusVector2 {
        pub x: f32,
        pub y: f32,
    }

    #[repr(C)]
    #[derive(Clone, Copy)]
    pub struct ArgusVector3 {
        pub x: f32,
        pub y: f32,
        pub z: f32,
    }

    #[repr(C)]
    #[derive(Clone, Copy)]
    pub struct ArgusRect {
        pub x_min: f32,
        pub y_min: f32,
        pub x_max: f32,
        pub y_max: f32,
    }

    #[repr(C)]
    #[derive(Clone, Copy)]
    pub struct ArgusFace {
        pub bounds: ArgusRect,
        pub keypoints: [ArgusVector2; ARGUS_KEYPOINT_COUNT],
        pub detection_score: f32,
        pub has_pose: u8,
        pub pad1: [u8; 3],
        pub yaw: f32,
        pub pitch: f32,
        pub roll: f32,
        pub pose_rms: f32,
        pub landmarks: [ArgusVector3; ARGUS_LANDMARK_COUNT],
    }

    #[repr(C)]
    pub struct ArgusResult {
        pub face_count: u32,
        pub faces: [ArgusFace; ARGUS_MAX_FACES],
        pub timestamp_microseconds: u64,
        pub detect_milliseconds: f32,
        pub mesh_milliseconds: f32,
        pub pose_milliseconds: f32,
    }

    unsafe extern "system" {
        #[link_name = "?ArgusCreate@@YAEPEBDPEBU_ARGUS_CONFIG@@PEAPEAU_ARGUS_CONTEXT@@@Z"]
        pub fn argus_create(
            model_directory: *const u8,
            config: *const ArgusConfig,
            context: *mut *mut c_void,
        ) -> u8;
        #[link_name = "?ArgusDestroy@@YAXPEAU_ARGUS_CONTEXT@@@Z"]
        pub fn argus_destroy(context: *mut c_void);
        #[link_name = "?ArgusProcessImage@@YAEPEAU_ARGUS_CONTEXT@@PEBU_ARGUS_IMAGE@@_KPEAU_ARGUS_RESULT@@@Z"]
        pub fn argus_process_image(
            context: *mut c_void,
            image: *const ArgusImage,
            timestamp_microseconds: u64,
            result: *mut ArgusResult,
        ) -> u8;
        #[link_name = "?ArgusCameraCount@@YAEPEAI@Z"]
        pub fn argus_camera_count(count: *mut u32) -> u8;
        #[link_name = "?ArgusCameraOpen@@YAEIIIPEAPEAU_ARGUS_CAMERA@@@Z"]
        pub fn argus_camera_open(
            index: u32,
            width: u32,
            height: u32,
            camera: *mut *mut c_void,
        ) -> u8;
        #[link_name = "?ArgusCameraGrab@@YAEPEAU_ARGUS_CAMERA@@PEAU_ARGUS_IMAGE@@PEA_K@Z"]
        pub fn argus_camera_grab(
            camera: *mut c_void,
            image: *mut ArgusImage,
            timestamp_microseconds: *mut u64,
        ) -> u8;
        #[link_name = "?ArgusCameraClose@@YAXPEAU_ARGUS_CAMERA@@@Z"]
        pub fn argus_camera_close(camera: *mut c_void);
        #[allow(dead_code)]
        #[link_name = "?ArgusImageLoad@@YAEPEBDPEAU_ARGUS_IMAGE@@PEAPEAX@Z"]
        pub fn argus_image_load(
            path: *const u8,
            image: *mut ArgusImage,
            allocation: *mut *mut c_void,
        ) -> u8;
        #[allow(dead_code)]
        #[link_name = "?ArgusImageFree@@YAXPEAX@Z"]
        pub fn argus_image_free(allocation: *mut c_void);
    }
}

#[cfg(target_os = "windows")]
fn set_worker_status(
    status: &Arc<Mutex<HeadTrackingStatus>>,
    state: HeadTrackingState,
    pose: Option<HeadPose>,
    camera_count: Option<u32>,
    frames_processed: u64,
) {
    if let Ok(mut guard) = status.lock() {
        guard.state = state;
        guard.pose = pose;
        guard.camera_count = camera_count;
        guard.frames_processed = frames_processed;
        guard.face_mesh = None;
    }
}

#[cfg(target_os = "windows")]
fn run_worker(
    camera_index: u32,
    fov_degrees: f32,
    status: Arc<Mutex<HeadTrackingStatus>>,
    stop: Arc<AtomicBool>,
) {
    use ffi::*;
    let Some(models_dir) = find_models_dir() else {
        set_worker_status(
            &status,
            HeadTrackingState::Error(
                "Argus models not found (expected Models/argus_face_detector.agn and argus_face_mesh.agn next to the app)"
                    .to_string(),
            ),
            None,
            None,
            0,
        );
        return;
    };
    let model_string = models_dir.to_string_lossy();
    let Ok(model_cpath) = std::ffi::CString::new(model_string.as_bytes()) else {
        set_worker_status(
            &status,
            HeadTrackingState::Error("Argus models path contains an invalid character".to_string()),
            None,
            None,
            0,
        );
        return;
    };

    let mut camera_count_value = 0u32;
    let camera_count_ok = unsafe { argus_camera_count(&mut camera_count_value) != 0 };
    let camera_count = if camera_count_ok { Some(camera_count_value) } else { None };

    if camera_count_ok && camera_count_value == 0 {
        set_worker_status(
            &status,
            HeadTrackingState::NoCamera,
            None,
            camera_count,
            0,
        );
        return;
    }

    let mut camera: *mut std::ffi::c_void = std::ptr::null_mut();
    let mut opened = unsafe { argus_camera_open(camera_index, 1280, 720, &mut camera) != 0 };
    if !opened {
        opened = unsafe { argus_camera_open(camera_index, 0, 0, &mut camera) != 0 };
    }
    if !opened || camera.is_null() {
        set_worker_status(
            &status,
            HeadTrackingState::NoCamera,
            None,
            camera_count,
            0,
        );
        return;
    }

    let config = ArgusConfig::for_camera(fov_degrees);
    let mut context: *mut std::ffi::c_void = std::ptr::null_mut();
    let created = unsafe { argus_create(model_cpath.as_ptr() as *const u8, &config, &mut context) != 0 };
    if !created || context.is_null() {
        unsafe { argus_camera_close(camera) };
        set_worker_status(
            &status,
            HeadTrackingState::Error(format!(
                "Could not load Argus models from {}",
                models_dir.display()
            )),
            None,
            camera_count,
            0,
        );
        return;
    }

    let mut result = Box::new(unsafe { std::mem::zeroed::<ArgusResult>() });
    let mut frames_processed = 0u64;
    let mut failed = false;

    while !stop.load(Ordering::Acquire) {
        let mut image = ArgusImage {
            data: std::ptr::null(),
            width: 0,
            height: 0,
            stride: 0,
            format: ARGUS_PIXEL_BGRX8,
        };
        let mut timestamp = 0u64;
        let grabbed = unsafe { argus_camera_grab(camera, &mut image, &mut timestamp) != 0 };
        if !grabbed {
            if !stop.load(Ordering::Acquire) {
                set_worker_status(
                    &status,
                    HeadTrackingState::Error("Camera capture stopped unexpectedly".to_string()),
                    None,
                    camera_count,
                    frames_processed,
                );
                failed = true;
            }
            break;
        }
        if stop.load(Ordering::Acquire) {
            break;
        }
        if image.data.is_null() || image.width == 0 || image.height == 0 {
            continue;
        }

        let processed = unsafe {
            argus_process_image(context, &image, timestamp, &mut *result) != 0
        };
        if !processed {
            set_worker_status(
                &status,
                HeadTrackingState::Error("Argus frame processing failed".to_string()),
                None,
                camera_count,
                frames_processed,
            );
            failed = true;
            break;
        }
        frames_processed = frames_processed.saturating_add(1);

        let mut next_state = HeadTrackingState::WaitingForFace;
        let mut next_pose = None;
        let mut next_mesh = None;
        if result.face_count > 0 {
            let face = &result.faces[0];
            if face.has_pose != 0 {
                let mut points = [[0.0f32; 2]; ARGUS_LANDMARK_COUNT];
                let mut mesh_valid = true;
                for (i, landmark) in face.landmarks.iter().enumerate() {
                    if !landmark.x.is_finite() || !landmark.y.is_finite() {
                        mesh_valid = false;
                        break;
                    }
                    points[i] = [
                        landmark.x / image.width as f32,
                        landmark.y / image.height as f32,
                    ];
                }
                if mesh_valid {
                    next_mesh = Some(FaceMesh { points });
                }
                let pose = HeadPose {
                    yaw: face.yaw,
                    pitch: face.pitch,
                    roll: face.roll,
                    pose_rms: face.pose_rms,
                    detection_score: face.detection_score,
                };
                let valid_angles = pose.yaw.is_finite()
                    && pose.pitch.is_finite()
                    && pose.roll.is_finite()
                    && pose.pose_rms.is_finite()
                    && pose.detection_score.is_finite();
                if valid_angles && pose.pose_rms <= MAX_POSE_RMS_PIXELS {
                    next_state = HeadTrackingState::Tracking;
                } else if valid_angles {
                    next_state = HeadTrackingState::LowConfidence;
                }
                next_pose = Some(pose);
            }
        }
        if let Ok(mut guard) = status.lock() {
            guard.state = next_state;
            guard.pose = next_pose;
            guard.camera_count = camera_count;
            guard.frames_processed = frames_processed;
            guard.face_mesh = next_mesh;
        }
    }

    unsafe {
        argus_destroy(context);
        argus_camera_close(camera);
    }
    if !failed && stop.load(Ordering::Acquire) {
        if let Ok(mut guard) = status.lock() {
            *guard = HeadTrackingStatus::new(HeadTrackingState::Disabled);
        }
    }
}

#[cfg(not(target_os = "windows"))]
fn run_worker(
    _camera_index: u32,
    _fov_degrees: f32,
    status: Arc<Mutex<HeadTrackingStatus>>,
    _stop: Arc<AtomicBool>,
) {
    if let Ok(mut guard) = status.lock() {
        *guard = HeadTrackingStatus::new(HeadTrackingState::Error(
            "Argus head tracking is only available on Windows".to_string(),
        ));
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn yaw_maps_to_listener_facing_with_expected_direction_and_wrap() {
        let config = HeadTrackingConfig::default();
        assert_eq!(config.yaw_multiplier, DEFAULT_YAW_MULTIPLIER);
        assert_eq!(facing_from_yaw(&config, 0.0), 0.0);
        assert!((facing_from_yaw(&config, 30.0) - 300.0).abs() < 1e-9);
        assert!((facing_from_yaw(&config, -90.0) - 180.0).abs() < 1e-9);

        let mut unit = config.clone();
        unit.yaw_multiplier = 1.0;
        assert!((facing_from_yaw(&unit, 30.0) - 330.0).abs() < 1e-9);
        assert!((facing_from_yaw(&unit, -90.0) - 90.0).abs() < 1e-9);

        let mut inverted = config.clone();
        inverted.invert_yaw = true;
        assert!((facing_from_yaw(&inverted, 30.0) - 60.0).abs() < 1e-9);

        let calibrated = recenter_config(&config, 45.0);
        assert_eq!(calibrated.base_facing_deg, 0.0);
        assert_eq!(calibrated.yaw_center_deg, 45.0);
        assert!((facing_from_yaw(&calibrated, 45.0) - 0.0).abs() < 1e-6);
        assert!((facing_from_yaw(&calibrated, 55.0) - 340.0).abs() < 1e-9);

        let rescaled = HeadTrackingConfig {
            yaw_multiplier: 4.0,
            ..calibrated.clone()
        };
        assert!((facing_from_yaw(&rescaled, 45.0) - 0.0).abs() < 1e-9);
        assert!((facing_from_yaw(&rescaled, 55.0) - 320.0).abs() < 1e-9);
    }

    #[test]
    fn recenter_sets_current_head_pose_as_zero_angle() {
        let config = HeadTrackingConfig::default();
        let recentered = recenter_config(&config, -12.5);
        assert!((recentered.yaw_center_deg - (-12.5)).abs() < 1e-6);
        assert_eq!(recentered.base_facing_deg, 0.0);
        assert_eq!(centered_yaw_deg(&recentered, -12.5), 0.0);
        assert!((facing_from_yaw(&recentered, -12.5) - 0.0).abs() < 1e-9);
        // A 10° head turn left from the new center moves by 20° with the
        // default 2x multiplier.
        assert!((facing_from_yaw(&recentered, -2.5) - 340.0).abs() < 1e-9);
    }

    #[test]
    fn guided_calibration_captures_center_left_right_and_derives_multiplier() {
        let mut calibration = HeadCalibration::start();
        assert_eq!(calibration.step(), CalibrationStep::Center);
        assert_eq!(calibration.step().number(), 1);
        assert_eq!(
            calibration.step().instruction(),
            "Center your head towards the camera"
        );

        assert_eq!(
            calibration.capture(10.0).unwrap(),
            CalibrationCapture::Progress(CalibrationStep::Left)
        );
        assert_eq!(calibration.centered_yaw_deg(10.0), Some(0.0));
        assert!((calibration.centered_yaw_deg(40.0).unwrap() - 30.0).abs() < 1e-9);
        assert!((calibration.centered_yaw_deg(-20.0).unwrap() - (-30.0)).abs() < 1e-9);
        assert_eq!(
            calibration.step().instruction(),
            "Turn your head left 90 degrees"
        );
        assert!(calibration.capture(11.0).unwrap_err().contains("too small"));
        assert_eq!(
            calibration.capture(40.0).unwrap(),
            CalibrationCapture::Progress(CalibrationStep::Right)
        );
        assert_eq!(
            calibration.step().instruction(),
            "Turn your head right 90 degrees"
        );
        assert!(calibration.capture(40.0).unwrap_err().contains("same direction"));

        let CalibrationCapture::Complete(result) = calibration.capture(-20.0).unwrap() else {
            panic!("expected calibration completion");
        };
        assert!((result.yaw_center_deg - 10.0).abs() < 1e-6);
        assert!((result.left_delta_deg - 30.0).abs() < 1e-6);
        assert!((result.right_delta_deg - (-30.0)).abs() < 1e-6);
        assert!((result.yaw_multiplier - 3.0).abs() < 1e-6);

        let calibrated = apply_calibration(&HeadTrackingConfig::default(), &result);
        assert_eq!(calibrated.base_facing_deg, 0.0);
        assert!((calibrated.yaw_center_deg - 10.0).abs() < 1e-6);
        assert!((calibrated.yaw_multiplier - 3.0).abs() < 1e-6);
        assert_eq!(centered_yaw_deg(&calibrated, 10.0), 0.0);
        assert!((facing_from_yaw(&calibrated, 10.0) - 0.0).abs() < 1e-9);
        assert!((facing_from_yaw(&calibrated, 40.0) - 270.0).abs() < 1e-9);
        assert!((facing_from_yaw(&calibrated, -20.0) - 90.0).abs() < 1e-9);
    }

    #[test]
    fn guided_calibration_validates_poses_and_clamps_multiplier() {
        let mut calibration = HeadCalibration::start();
        assert!(calibration.capture(f32::NAN).unwrap_err().contains("No valid head pose"));
        calibration.capture(0.0).unwrap();
        assert!(calibration.capture(4.0).unwrap_err().contains("too small"));
        calibration.capture(5.0).unwrap();
        let CalibrationCapture::Complete(result) = calibration.capture(-5.0).unwrap() else {
            panic!("expected calibration completion");
        };
        assert_eq!(result.yaw_multiplier, MAX_YAW_MULTIPLIER);

        let mut asymmetric = HeadCalibration::start();
        asymmetric.capture(5.0).unwrap();
        asymmetric.capture(35.0).unwrap();
        let CalibrationCapture::Complete(result) = asymmetric.capture(-20.0).unwrap() else {
            panic!("expected calibration completion");
        };
        assert!((result.yaw_multiplier - 180.0 / 55.0).abs() < 1e-5);
    }

    #[test]
    fn tracking_pose_calibrates_once_then_drives_listener_facing() {
        let mut config = HeadTrackingConfig::default();
        let mut needs_calibration = true;
        let mut facing = 45.0;
        let pose = HeadPose {
            yaw: 15.0,
            pitch: -10.0,
            roll: 0.0,
            pose_rms: 5.0,
            detection_score: 0.9,
        };
        let (config_changed, facing_changed) =
            apply_tracking_pose(&mut config, pose, &mut needs_calibration, &mut facing);
        assert!(config_changed);
        assert!(facing_changed);
        assert!(!needs_calibration);
        assert!(facing.abs() < 1e-9);
        assert_eq!(config.base_facing_deg, 0.0);
        assert_eq!(config.yaw_center_deg, 15.0);

        let moved = HeadPose { yaw: 35.0, ..pose };
        let (config_changed, facing_changed) =
            apply_tracking_pose(&mut config, moved, &mut needs_calibration, &mut facing);
        assert!(!config_changed);
        assert!(facing_changed);
        assert!((facing - 320.0).abs() < 1e-9);
        assert!(!needs_calibration);
    }

    #[test]
    fn config_normalization_clamps_fov_and_multiplier_and_wraps_facing() {
        let config = HeadTrackingConfig {
            enabled: true,
            camera_index: 99,
            horizontal_fov_deg: 5.0,
            invert_yaw: false,
            yaw_multiplier: 99.0,
            yaw_center_deg: f32::NAN,
            base_facing_deg: -90.0,
        }
        .normalized();
        assert_eq!(config.camera_index, 15);
        assert_eq!(config.horizontal_fov_deg, MIN_FOV_DEGREES);
        assert_eq!(config.yaw_multiplier, MAX_YAW_MULTIPLIER);
        assert_eq!(config.yaw_center_deg, 0.0);
        assert!((config.base_facing_deg - 270.0).abs() < 1e-9);
        let low = HeadTrackingConfig {
            yaw_multiplier: -2.0,
            ..HeadTrackingConfig::default()
        }
        .normalized();
        assert_eq!(low.yaw_multiplier, MIN_YAW_MULTIPLIER);
    }

    #[cfg(target_os = "windows")]
    #[test]
    fn ffi_layout_matches_argus_headers() {
        use ffi::*;
        assert_eq!(std::mem::size_of::<ArgusConfig>(), 28);
        assert_eq!(std::mem::offset_of!(ArgusConfig, enable_smoothing), 4);
        assert_eq!(std::mem::offset_of!(ArgusConfig, max_faces), 20);
        assert_eq!(std::mem::size_of::<ArgusImage>(), 24);
        assert_eq!(std::mem::offset_of!(ArgusImage, data), 0);
        assert_eq!(std::mem::offset_of!(ArgusImage, width), 8);
        assert_eq!(std::mem::offset_of!(ArgusImage, stride), 16);
        assert_eq!(std::mem::offset_of!(ArgusImage, format), 20);
        assert_eq!(std::mem::size_of::<ArgusFace>(), 5704);
        assert_eq!(std::mem::offset_of!(ArgusFace, detection_score), 64);
        assert_eq!(std::mem::offset_of!(ArgusFace, has_pose), 68);
        assert_eq!(std::mem::offset_of!(ArgusFace, yaw), 72);
        assert_eq!(std::mem::offset_of!(ArgusFace, pose_rms), 84);
        assert_eq!(std::mem::offset_of!(ArgusFace, landmarks), 88);
        assert_eq!(std::mem::size_of::<ArgusResult>(), 22848);
        assert_eq!(std::mem::offset_of!(ArgusResult, faces), 4);
        assert_eq!(std::mem::offset_of!(ArgusResult, timestamp_microseconds), 22824);
        assert_eq!(std::mem::offset_of!(ArgusResult, detect_milliseconds), 22832);
    }

    #[cfg(target_os = "windows")]
    #[test]
    #[ignore]
    fn tracker_worker_start_stop_smoke() {
        use std::time::{Duration, Instant};
        let mut tracker = HeadTracker::new();
        let config = HeadTrackingConfig {
            enabled: true,
            camera_index: 15,
            ..HeadTrackingConfig::default()
        };
        tracker.sync(&config);
        assert!(tracker.is_running());
        let deadline = Instant::now() + Duration::from_secs(3);
        let mut status = tracker.status_snapshot();
        while Instant::now() < deadline && matches!(status.state, HeadTrackingState::Starting) {
            std::thread::sleep(Duration::from_millis(20));
            status = tracker.status_snapshot();
        }
        assert!(
            matches!(status.state, HeadTrackingState::NoCamera | HeadTrackingState::Error(_)),
            "unexpected tracker status: {:?}",
            status.state
        );
        tracker.stop();
        assert!(!tracker.is_running());
        assert_eq!(tracker.status_snapshot().state, HeadTrackingState::Disabled);
    }

    #[cfg(target_os = "windows")]
    #[test]
    #[ignore]
    fn argus_still_image_pose_smoke() {
        use super::ffi::*;
        let image_path = std::env::var("LYRA_ARGUS_TEST_IMAGE").unwrap_or_else(|_| {
            r"C:\Users\ReaP\source\repos\Argus\Test\Images\portrait.jpg".to_string()
        });
        if !Path::new(&image_path).is_file() {
            eprintln!("skipping Argus image smoke test: {} not found", image_path);
            return;
        }
        let models = find_models_dir().expect("Argus models directory");
        let models_c = std::ffi::CString::new(models.to_string_lossy().as_bytes()).unwrap();
        let image_c = std::ffi::CString::new(image_path.as_bytes()).unwrap();
        unsafe {
            let mut image = std::mem::zeroed::<ArgusImage>();
            let mut allocation: *mut std::ffi::c_void = std::ptr::null_mut();
            assert_ne!(argus_image_load(image_c.as_ptr() as *const u8, &mut image, &mut allocation), 0);
            let config = ArgusConfig::for_camera(60.0);
            let mut context: *mut std::ffi::c_void = std::ptr::null_mut();
            assert_ne!(argus_create(models_c.as_ptr() as *const u8, &config, &mut context), 0);
            let mut result = Box::new(std::mem::zeroed::<ArgusResult>());
            assert_ne!(argus_process_image(context, &image, 0, &mut *result), 0);
            assert!(result.face_count > 0, "expected a face in the Argus smoke image");
            let face = &result.faces[0];
            assert_ne!(face.has_pose, 0, "expected a solved head pose");
            assert!(face.yaw.abs() < 45.0, "unexpected yaw {}", face.yaw);
            assert!(face.pose_rms < MAX_POSE_RMS_PIXELS, "unexpected pose rms {}", face.pose_rms);
            eprintln!(
                "argus smoke: yaw={:.2} pitch={:.2} roll={:.2} rms={:.2}",
                face.yaw, face.pitch, face.roll, face.pose_rms
            );
            argus_destroy(context);
            argus_image_free(allocation);
        }
    }

    #[test]
    fn face_mesh_copy_interleaves_normalized_points_and_handles_capacity() {
        let mut tracker = HeadTracker::new();
        let mut mesh = FaceMesh {
            points: [[0.0; 2]; ARGUS_LANDMARK_COUNT],
        };
        mesh.points[0] = [0.25, 0.5];
        mesh.points[ARGUS_LANDMARK_COUNT - 1] = [0.75, 0.125];
        tracker.status.lock().unwrap().face_mesh = Some(mesh);

        let mut out = [-1.0f32; ARGUS_LANDMARK_COUNT * 2];
        assert_eq!(tracker.copy_face_mesh(&mut out), ARGUS_LANDMARK_COUNT);
        assert_eq!(out[0], 0.25);
        assert_eq!(out[1], 0.5);
        assert_eq!(out[ARGUS_LANDMARK_COUNT * 2 - 2], 0.75);
        assert_eq!(out[ARGUS_LANDMARK_COUNT * 2 - 1], 0.125);

        let mut short = [0.0f32; 4];
        assert_eq!(tracker.copy_face_mesh(&mut short), 2);
        assert_eq!(short, [0.25, 0.5, 0.0, 0.0]);

        tracker.status.lock().unwrap().face_mesh = None;
        assert_eq!(tracker.copy_face_mesh(&mut out), 0);
    }
}
