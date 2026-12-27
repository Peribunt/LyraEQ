//! Lyra EQ room impulse response synthesis.
//! Deterministic simulation of discrete speaker/path/ear channels, fractional
//! delay, material absorption, head shadow, directional pinna cues, ear
//! resonance and a diffuse RT60-shaped late tail for the native Room Simulator.

use crate::room_acoustics::{ear_positions, enumerate_image_sources, EnumerateOptions};
use crate::room_data::{
    absorption_at_frequency, compute_room_metrics, ear_resonance_curve, reflection_filter_shape_index,
    speed_of_sound, EarCurve, RoomMetrics, RoomState, Speaker, WallSide, EAR_HEIGHT_M,
};
use crate::room_simd::{self, TailBand};
use std::collections::HashMap;
use std::f64::consts::PI;

const MIN_DURATION_SEC: f64 = 0.02;
const MAX_DURATION_SEC: f64 = 3.0;
const MIN_SAMPLE_RATE: u32 = 1000;
const MAX_SAMPLE_RATE: u32 = 192000;
const MAX_ORDER: i32 = 6;
const MAX_TIME_SEC: f64 = 3.0;
const PEAK_NORMALIZATION: f64 = 0.97;
const SINC_HALF: i32 = 5;
const ABSORPTION_HALF: i32 = 12;
const HEAD_HALF: i32 = 4;
const HEAD_LEVELS: i32 = 16;
const HEAD_BASE_ATTENUATION_DB: f64 = 1.5;
const HEAD_HF_ATTENUATION_DB: f64 = 11.0;
const EAR_HALF: i32 = 32;
const EAR_BASE_MIX: f64 = 0.12;
const PINNA_HALF: i32 = 16;
const PINNA_LEVELS: i32 = 8;
const PINNA_CUE_FRONT_HZ: f64 = 4800.0;
const PINNA_CUE_REAR_HZ: f64 = 9500.0;
const PINNA_FRONT_GAIN_DB: f64 = 1.5;
const PINNA_REAR_GAIN_DB: f64 = 1.2;
const SPEAKER_REFLECTION_DIRECTIVITY: f64 = 0.5;
const TAIL_ENERGY_RATIO: f64 = 0.25;
const TAIL_SEED_LEFT: u32 = 0x1a2b3c4d;
const TAIL_SEED_RIGHT: u32 = 0x5e6f7a8b;
const NOISE_SEED: u32 = 0x6c8e9cf5;

fn clamp(value: f64, min: f64, max: f64) -> f64 {
    if !value.is_finite() { min } else { value.min(max).max(min) }
}

fn finite_or(value: f64, fallback: f64) -> f64 {
    if value.is_finite() { value } else { fallback }
}

fn clamp_int(value: f64, min: i32, max: i32, fallback: i32) -> i32 {
    if !value.is_finite() {
        fallback
    } else {
        clamp(value.round(), min as f64, max as f64) as i32
    }
}

fn to_mono(value: f64) -> f32 {
    if value.is_finite() {
        let clean = if value == 0.0 { 0.0 } else { value };
        clean as f32
    } else {
        0.0
    }
}

struct Mulberry32 {
    state: u32,
}

impl Mulberry32 {
    fn new(seed: u32) -> Self {
        Mulberry32 { state: seed }
    }

    fn next_f64(&mut self) -> f64 {
        self.state = self.state.wrapping_add(0x6d2b79f5);
        let mut t = self.state;
        t = (t ^ (t >> 15)).wrapping_mul(t | 1);
        t ^= t.wrapping_add((t ^ (t >> 7)).wrapping_mul(61));
        ((t ^ (t >> 14)) as f64) / 4294967296.0
    }
}

fn sinc(x: f64) -> f64 {
    if x.abs() < 1e-9 {
        1.0
    } else {
        let px = PI * x;
        px.sin() / px
    }
}

fn fractional_sinc_kernel(frac: f64) -> Vec<f64> {
    let size = (SINC_HALF * 2 + 1) as usize;
    let mut kernel = vec![0.0; size];
    let radius = (SINC_HALF + 1) as f64;
    let mut sum = 0.0;
    for index in 0..size {
        let k = index as i32 - SINC_HALF;
        let x = k as f64 - frac;
        let window = if (x.abs() as f64) < radius {
            0.5 * (1.0 + (PI * x / radius).cos())
        } else {
            0.0
        };
        let value = sinc(x) * window;
        kernel[index] = value;
        sum += value;
    }
    if sum.abs() > 1e-12 {
        for value in &mut kernel {
            *value /= sum;
        }
    }
    kernel
}

#[derive(Clone, Debug)]
struct Kernel {
    half: usize,
    data: Vec<f64>,
}

fn delta_kernel() -> Kernel {
    Kernel { half: 0, data: vec![1.0] }
}

fn centered_delta_kernel(half: usize) -> Kernel {
    let mut data = vec![0.0; half * 2 + 1];
    data[half] = 1.0;
    Kernel { half, data }
}

fn scale_kernel(kernel: &Kernel, scale: f64) -> Kernel {
    if scale == 1.0 {
        return kernel.clone();
    }
    Kernel { half: kernel.half, data: kernel.data.iter().map(|v| v * scale).collect() }
}

fn convolve_kernels(a: &Kernel, b: &Kernel) -> Kernel {
    if a.half == 0 {
        return scale_kernel(b, a.data[0]);
    }
    if b.half == 0 {
        return scale_kernel(a, b.data[0]);
    }
    let half = a.half + b.half;
    let mut data = vec![0.0; half * 2 + 1];
    for (ia, av) in a.data.iter().enumerate() {
        if *av == 0.0 {
            continue;
        }
        for (ib, bv) in b.data.iter().enumerate() {
            data[ia + ib] += av * bv;
        }
    }
    Kernel { half, data }
}

fn design_symmetric_kernel<F: Fn(f64) -> f64>(
    response_fn: F,
    sample_rate: f64,
    half: usize,
    bins: usize,
) -> Kernel {
    let m = bins;
    let half_bins = m / 2;
    let mut magnitudes = vec![0.0; half_bins + 1];
    for (bin, value) in magnitudes.iter_mut().enumerate() {
        let frequency = (bin as f64 * sample_rate) / m as f64;
        *value = finite_or(response_fn(frequency), 1.0);
    }
    let mut data = vec![0.0; half * 2 + 1];
    let inv_m = 1.0 / m as f64;
    for offset in 0..=half {
        let mut acc = magnitudes[0];
        for bin in 1..half_bins {
            acc += 2.0 * magnitudes[bin] * (2.0 * PI * bin as f64 * offset as f64 / m as f64).cos();
        }
        acc += magnitudes[half_bins] * if offset % 2 == 0 { 1.0 } else { -1.0 };
        let mut value = acc * inv_m;
        if half > 0 {
            value *= 0.5 * (1.0 + (PI * offset as f64 / half as f64).cos());
        }
        data[half + offset] = value;
        if offset > 0 {
            data[half - offset] = value;
        }
    }
    let sum: f64 = data.iter().sum();
    let target_dc = magnitudes[0];
    if sum.abs() > 1e-12 && target_dc.abs() > 1e-12 {
        let scale = target_dc / sum;
        for value in &mut data {
            *value *= scale;
        }
    }
    Kernel { half, data }
}

fn interpolate_log(frequencies: &[f64], values: &[f64], frequency: f64) -> f64 {
    if frequencies.is_empty() || values.is_empty() {
        return 0.0;
    }
    let count = frequencies.len().min(values.len());
    if count == 1 {
        return finite_or(values[0], 0.0);
    }
    let f = finite_or(frequency, frequencies[0]).max(0.0);
    if f <= frequencies[0] {
        return finite_or(values[0], 0.0);
    }
    if f >= frequencies[count - 1] {
        return finite_or(values[count - 1], 0.0);
    }
    let mut lo = 0usize;
    let mut hi = count - 1;
    while hi - lo > 1 {
        let mid = (lo + hi) / 2;
        if frequencies[mid] <= f { lo = mid; } else { hi = mid; }
    }
    let f_lo = frequencies[lo];
    let f_hi = frequencies[hi];
    let span = (f_hi / f_lo).ln();
    let t = if span.abs() > 1e-12 { clamp((f / f_lo).ln() / span, 0.0, 1.0) } else { 0.0 };
    let v_lo = finite_or(values[lo], 0.0);
    let v_hi = finite_or(values[hi], 0.0);
    v_lo + (v_hi - v_lo) * t
}

fn scaled_half(base_half: i32, sample_rate: f64) -> usize {
    ((base_half as f64 * sample_rate) / 48000.0).round().max(base_half as f64) as usize
}

fn design_ear_kernel(curve: &EarCurve, sample_rate: f64, binaural_amount: f64) -> Kernel {
    let half = scaled_half(EAR_HALF, sample_rate);
    if binaural_amount <= 0.0 {
        return centered_delta_kernel(half);
    }
    let frequencies = &curve.frequencies;
    let gains = &curve.gain_db;
    let response_fn = |frequency: f64| {
        let gain_db = interpolate_log(frequencies, gains, frequency) * EAR_BASE_MIX * binaural_amount;
        10.0f64.powf(clamp(gain_db, -60.0, 40.0) / 20.0)
    };
    design_symmetric_kernel(response_fn, sample_rate, half, 512)
}

fn design_pinna_kernel(level: i32, sample_rate: f64, binaural_amount: f64, cache: &mut HashMap<i32, Kernel>) -> Kernel {
    let half = scaled_half(PINNA_HALF, sample_rate);
    let key = clamp(level as f64, -PINNA_LEVELS as f64, PINNA_LEVELS as f64) as i32;
    if key == 0 || binaural_amount <= 0.0 {
        return centered_delta_kernel(half);
    }
    if let Some(cached) = cache.get(&key) {
        return cached.clone();
    }
    let frontness = key as f64 / PINNA_LEVELS as f64;
    let response_fn = |frequency: f64| {
        let f = frequency.max(1.0);
        let front_cue = (-0.5 * ((f / PINNA_CUE_FRONT_HZ).ln() / 0.28).powi(2)).exp() * PINNA_FRONT_GAIN_DB;
        let pinna_cue = (-0.5 * ((f / PINNA_CUE_REAR_HZ).ln() / 0.24).powi(2)).exp() * PINNA_REAR_GAIN_DB;
        let directional_db = frontness * (front_cue + pinna_cue) * binaural_amount;
        10.0f64.powf(clamp(directional_db, -6.0, 6.0) / 20.0)
    };
    let kernel = design_symmetric_kernel(response_fn, sample_rate, half, 256);
    cache.insert(key, kernel.clone());
    kernel
}

fn beam_pressure(aim_deg: f64, aim_pitch_deg: f64, beam_width_deg: f64, dx: f64, dy: f64, dz: f64) -> f64 {
    if !(beam_width_deg > 0.0) {
        return 1.0;
    }
    let distance = (dx * dx + dy * dy + dz * dz).sqrt();
    if !(distance > 1e-12) {
        return 1.0;
    }
    let aim = aim_deg.to_radians();
    let pitch = aim_pitch_deg.to_radians();
    let bx = aim.sin() * pitch.cos();
    let by = -aim.cos() * pitch.cos();
    let bz = pitch.sin();
    let cosine = ((bx * dx + by * dy + bz * dz) / distance).clamp(-1.0, 1.0);
    let half = beam_width_deg.clamp(0.0, 160.0).to_radians() * 0.5;
    let edge = (0.5 + 0.5 * half.cos()).max(1e-6);
    let exponent = (3.0f64 / 7.0).ln() / edge.ln();
    0.125 + 0.875 * (0.5 + 0.5 * cosine).clamp(0.0, 1.0).powf(exponent)
}

fn reflection_biquad_magnitude(
    frequency: f64,
    center: f64,
    q: f64,
    rate: f64,
    shape: usize,
    sample_rate: f64,
) -> f64 {
    let omega = 2.0 * PI * center.clamp(20.0, sample_rate * 0.45) / sample_rate;
    let gain_shape = shape <= 2;
    let gain_db = if gain_shape {
        20.0 * (rate.max(0.001) / 100.0).log10()
    } else {
        0.0
    };
    let a = 10.0f64.powf(if gain_shape { gain_db / 40.0 } else { gain_db / 20.0 });
    let sn = omega.sin();
    let cs = omega.cos();
    let alpha = sn / (2.0 * q.clamp(0.1, 20.0));
    let beta = 2.0 * a.sqrt() * alpha;
    let (b0, b1, b2, a0, a1, a2) = match shape {
        1 => (
            a * ((a + 1.0) - (a - 1.0) * cs + beta),
            2.0 * a * ((a - 1.0) - (a + 1.0) * cs),
            a * ((a + 1.0) - (a - 1.0) * cs - beta),
            (a + 1.0) + (a - 1.0) * cs + beta,
            -2.0 * ((a - 1.0) + (a + 1.0) * cs),
            (a + 1.0) + (a - 1.0) * cs - beta,
        ),
        2 => (
            a * ((a + 1.0) + (a - 1.0) * cs + beta),
            -2.0 * a * ((a - 1.0) + (a + 1.0) * cs),
            a * ((a + 1.0) + (a - 1.0) * cs - beta),
            (a + 1.0) - (a - 1.0) * cs + beta,
            2.0 * ((a - 1.0) - (a + 1.0) * cs),
            (a + 1.0) - (a - 1.0) * cs - beta,
        ),
        3 => (
            (1.0 + cs) / 2.0,
            -(1.0 + cs),
            (1.0 + cs) / 2.0,
            1.0 + alpha,
            -2.0 * cs,
            1.0 - alpha,
        ),
        4 => (
            (1.0 - cs) / 2.0,
            1.0 - cs,
            (1.0 - cs) / 2.0,
            1.0 + alpha,
            -2.0 * cs,
            1.0 - alpha,
        ),
        5 => (1.0, -2.0 * cs, 1.0, 1.0 + alpha, -2.0 * cs, 1.0 - alpha),
        6 => (alpha, 0.0, -alpha, 1.0 + alpha, -2.0 * cs, 1.0 - alpha),
        7 => (1.0 - alpha, -2.0 * cs, 1.0 + alpha, 1.0 + alpha, -2.0 * cs, 1.0 - alpha),
        _ => (
            1.0 + alpha * a,
            -2.0 * cs,
            1.0 - alpha * a,
            1.0 + alpha / a,
            -2.0 * cs,
            1.0 - alpha / a,
        ),
    };
    let eval_omega = 2.0 * PI * clamp(frequency, 0.0, sample_rate * 0.5) / sample_rate;
    let sn2 = (eval_omega * 0.5).sin();
    let phi = sn2 * sn2;
    let num = (b0 + b1 + b2).powi(2)
        - 4.0 * (b0 * b1 + 4.0 * b0 * b2 + b1 * b2) * phi
        + 16.0 * b0 * b2 * phi * phi;
    let den = (a0 + a1 + a2).powi(2)
        - 4.0 * (a0 * a1 + 4.0 * a0 * a2 + a1 * a2) * phi
        + 16.0 * a0 * a2 * phi * phi;
    if num.is_finite() && den.is_finite() && den > 1e-20 && num >= 0.0 {
        (num / den).sqrt()
    } else {
        1.0
    }
}

fn reflection_rate_at(room: &RoomState, frequency: f64, sample_rate: f64) -> f64 {
    let mut product = 1.0f64;
    for filter in &room.reflection_filters {
        if !filter.on {
            continue;
        }
        let shape = reflection_filter_shape_index(&filter.shape);
        let rate = clamp(finite_or(filter.rate, 100.0), 0.0, 100.0);
        if shape <= 2 && rate >= 99.99 {
            continue;
        }
        product *= reflection_biquad_magnitude(
            frequency,
            finite_or(filter.hz, 2000.0),
            finite_or(filter.q, 1.0),
            rate,
            shape,
            sample_rate,
        );
    }
    clamp(product, 0.0, 1.0)
}

fn design_damping_kernel(damping_db: f64, sample_rate: f64) -> Kernel {
    if !(damping_db > 0.001) {
        return delta_kernel();
    }
    let response_fn = |frequency: f64| {
        let f = frequency.max(0.0);
        let hf = (f * f) / (f * f + 2500.0 * 2500.0);
        10.0f64.powf(-damping_db * hf / 20.0)
    };
    design_symmetric_kernel(response_fn, sample_rate, scaled_half(16, sample_rate), 128)
}

fn design_absorption_kernel(
    room: &RoomState,
    left_wall_bounces: i32,
    right_wall_bounces: i32,
    front_wall_bounces: i32,
    back_wall_bounces: i32,
    floor_bounces: i32,
    ceiling_bounces: i32,
    sample_rate: f64,
    cache: &mut HashMap<String, Kernel>,
) -> Kernel {
    let key = format!(
        "{}|{}|{}|{}|{}|{}",
        left_wall_bounces,
        right_wall_bounces,
        front_wall_bounces,
        back_wall_bounces,
        floor_bounces,
        ceiling_bounces
    );
    if let Some(cached) = cache.get(&key) {
        return cached.clone();
    }
    if left_wall_bounces + right_wall_bounces + front_wall_bounces + back_wall_bounces + floor_bounces + ceiling_bounces == 0 {
        let kernel = delta_kernel();
        cache.insert(key, kernel.clone());
        return kernel;
    }
    let response_fn = |frequency: f64| {
        let f = frequency.max(1.0);
        let left_r = (clamp(1.0 - absorption_at_frequency(room.wall_material(WallSide::Left), f), 0.0001, 1.0)).sqrt();
        let right_r = (clamp(1.0 - absorption_at_frequency(room.wall_material(WallSide::Right), f), 0.0001, 1.0)).sqrt();
        let front_r = (clamp(1.0 - absorption_at_frequency(room.wall_material(WallSide::Front), f), 0.0001, 1.0)).sqrt();
        let back_r = (clamp(1.0 - absorption_at_frequency(room.wall_material(WallSide::Back), f), 0.0001, 1.0)).sqrt();
        let floor_r = (clamp(1.0 - absorption_at_frequency(&room.floor_material, f), 0.0001, 1.0)).sqrt();
        let ceiling_r = (clamp(1.0 - absorption_at_frequency(&room.ceiling_material, f), 0.0001, 1.0)).sqrt();
        left_r.powi(left_wall_bounces)
            * right_r.powi(right_wall_bounces)
            * front_r.powi(front_wall_bounces)
            * back_r.powi(back_wall_bounces)
            * floor_r.powi(floor_bounces)
            * ceiling_r.powi(ceiling_bounces)
    };
    let kernel = design_symmetric_kernel(response_fn, sample_rate, scaled_half(ABSORPTION_HALF, sample_rate), 128);
    cache.insert(key, kernel.clone());
    kernel
}

fn design_head_kernel(level: i32, sample_rate: f64, binaural_amount: f64, cache: &mut HashMap<i32, Kernel>) -> Kernel {
    let half = scaled_half(HEAD_HALF, sample_rate);
    let key = clamp_int(level as f64, 0, HEAD_LEVELS, 0);
    if key == 0 || binaural_amount <= 0.0 {
        return centered_delta_kernel(half);
    }
    if let Some(cached) = cache.get(&key) {
        return cached.clone();
    }
    let strength = key as f64 / HEAD_LEVELS as f64 * binaural_amount;
    let response_fn = |frequency: f64| {
        let f = frequency.max(0.0);
        let hf = (f * f) / (f * f + 2500.0 * 2500.0);
        let attenuation_db = strength * (HEAD_BASE_ATTENUATION_DB + HEAD_HF_ATTENUATION_DB * hf);
        10.0f64.powf(-attenuation_db / 20.0)
    };
    let kernel = design_symmetric_kernel(response_fn, sample_rate, half, 64);
    cache.insert(key, kernel.clone());
    kernel
}

fn add_path_to_channel(
    target: &mut [f64],
    length_samples: usize,
    n0: usize,
    base_gain: f64,
    kernel: &Kernel,
    sinc_kernel: &[f64],
) {
    room_simd::add_path_to_channel(
        target,
        length_samples,
        n0,
        base_gain,
        kernel.half,
        &kernel.data,
        sinc_kernel,
    );
}

fn make_tail_ear(tail_len: usize, sample_rate: f64, metrics: &RoomMetrics, seed: u32) -> Vec<f64> {
    if tail_len == 0 || metrics.bands.is_empty() {
        return vec![0.0; tail_len];
    }
    let mut max_rt = 1e-9f64;
    for band in &metrics.bands {
        max_rt = max_rt.max(clamp(finite_or(band.rt60_sabine, 0.1), 0.02, 30.0));
    }
    let mut bands: Vec<TailBand> = Vec::with_capacity(metrics.bands.len());
    for band in &metrics.bands {
        let freq = clamp(band.frequency_hz, 20.0, sample_rate * 0.45);
        let w0 = (2.0 * PI * freq) / sample_rate;
        let q = 1.4;
        let alpha = w0.sin() / (2.0 * q);
        let a0 = 1.0 + alpha;
        let rt = clamp(finite_or(band.rt60_sabine, 0.1), 0.02, 30.0);
        let reflection = clamp(finite_or(band.reflection_coefficient, 0.5), 0.05, 1.0);
        let weight = reflection * (rt / max_rt).sqrt() / (freq.max(100.0) / 1000.0).sqrt();
        bands.push(TailBand {
            b0: alpha / a0,
            b2: -alpha / a0,
            a1: (-2.0 * w0.cos()) / a0,
            a2: (1.0 - alpha) / a0,
            decay: (-6.9078 / (rt * sample_rate)).exp(),
            weight,
        });
    }
    let mut rng = Mulberry32::new(seed);
    let mut white = Vec::with_capacity(tail_len);
    for _ in 0..tail_len {
        white.push(rng.next_f64() * 2.0 - 1.0);
    }
    let mut out = room_simd::tail_bank_filter(&white, &bands);
    let fade_samples = ((sample_rate * 0.01).round() as usize).min((tail_len / 4).max(1)).max(1);
    if fade_samples > 0 {
        let fade = fade_samples.min(tail_len);
        for n in 0..fade {
            out[n] *= n as f64 / fade as f64;
        }
        for n in 0..fade {
            out[tail_len - 1 - n] *= n as f64 / fade as f64;
        }
    }
    out
}

fn apply_zero_phase_kernel(input: &[f64], kernel: &Kernel) -> Vec<f64> {
    room_simd::zero_phase_fir(input, kernel.half, &kernel.data)
}

fn pick_default_duration(max_time_sec: f64, metrics: &RoomMetrics, include_late_tail: bool) -> f64 {
    let mut max_rt60 = 0.3f64;
    for band in &metrics.bands {
        max_rt60 = max_rt60.max(clamp(finite_or(band.rt60_sabine, 0.3), 0.05, 20.0));
    }
    if include_late_tail {
        clamp((max_time_sec + 0.1).max(max_rt60 * 1.05), 0.25, MAX_DURATION_SEC)
    } else {
        clamp(max_time_sec + 0.05, 0.1, MAX_DURATION_SEC)
    }
}

#[derive(Clone, Debug)]
pub struct SynthOptions {
    pub sample_rate: u32,
    pub max_order: Option<i32>,
    pub max_time_sec: Option<f64>,
    pub include_late_tail: bool,
    pub only_speaker: Option<usize>,
    pub tail_seed_salt: u32,
    pub normalize: bool,
    pub duration_sec: Option<f64>,
}

impl Default for SynthOptions {
    fn default() -> Self {
        SynthOptions {
            sample_rate: 48000,
            max_order: None,
            max_time_sec: None,
            include_late_tail: true,
            only_speaker: None,
            tail_seed_salt: 0,
            normalize: true,
            duration_sec: None,
        }
    }
}

#[derive(Clone, Debug)]
pub struct RoomResponse {
    pub sample_rate: u32,
    pub length_samples: usize,
    pub duration_sec: f64,
    pub left: Vec<f32>,
    pub right: Vec<f32>,
    pub peak_abs: f64,
    pub peak_time_ms_left: f64,
    pub peak_time_ms_right: f64,
    pub virtual_channels: usize,
    pub early_path_count: usize,
    pub reflection_order: i32,
    pub max_time_sec: f64,
    pub metrics: RoomMetrics,
    pub ear_curve: EarCurve,
}

fn woofer_lowpass_coefficients(cutoff_hz: f64, sample_rate: f64) -> (f64, f64, f64, f64, f64) {
    let sample_rate = sample_rate.max(1.0);
    let cutoff = clamp(cutoff_hz, 10.0, sample_rate * 0.45);
    let omega = 2.0 * PI * cutoff / sample_rate;
    let (sin, cos) = omega.sin_cos();
    let q = std::f64::consts::FRAC_1_SQRT_2;
    let alpha = sin / (2.0 * q);
    let a0 = 1.0 + alpha;
    (
        (1.0 - cos) * 0.5 / a0,
        (1.0 - cos) / a0,
        (1.0 - cos) * 0.5 / a0,
        -2.0 * cos / a0,
        (1.0 - alpha) / a0,
    )
}

fn apply_bass_lowpass(samples: &mut [f64], cutoff_hz: f64, sample_rate: f64) {
    if samples.is_empty() {
        return;
    }
    let (b0, b1, b2, a1, a2) = woofer_lowpass_coefficients(cutoff_hz, sample_rate);
    // Two cascaded second-order sections give a 24 dB/oct bass-only roll-off.
    for _ in 0..2 {
        let mut z1 = 0.0f64;
        let mut z2 = 0.0f64;
        for sample in samples.iter_mut() {
            let input = if sample.is_finite() { *sample } else { 0.0 };
            let output = b0 * input + z1;
            z1 = b1 * input - a1 * output + z2;
            z2 = b2 * input - a2 * output;
            *sample = if output.is_finite() { output } else { 0.0 };
        }
    }
}

pub fn synthesize_room_response(room_input: &RoomState, options: &SynthOptions) -> RoomResponse {
    synthesize_room_response_subset(room_input, options, true, true, true)
}

fn synthesize_room_response_subset(
    room_input: &RoomState,
    options: &SynthOptions,
    include_main_speakers: bool,
    include_woofers: bool,
    apply_woofer_lowpass: bool,
) -> RoomResponse {
    let room = room_input.normalized();
    let head_source = room.head_source();
    let head_direct = head_source
        && include_main_speakers
        && options.only_speaker.map_or(true, |only| only == 0);
    let mut sources: Vec<(Speaker, bool)> = Vec::new();
    if include_main_speakers {
        if head_source {
            sources.push((
                Speaker {
                    x: room.listener.x,
                    y: room.listener.y,
                    z: EAR_HEIGHT_M,
                    gain_db: 0.0,
                    polarity: 1,
                },
                false,
            ));
        } else {
            sources.extend(room.speakers.iter().cloned().map(|speaker| (speaker, false)));
        }
    }
    if include_woofers && !head_source {
        sources.extend(room.woofers.iter().cloned().map(|speaker| (speaker, true)));
    }
    let mut metrics = compute_room_metrics(&room);
    let decay_scale = clamp(finite_or(room.tail_decay_scale, 1.0), 0.5, 1.5);
    let decay_exponents = [1.2, 1.15, 1.05, 1.0, 0.9, 0.8, 0.7];
    for (index, band) in metrics.bands.iter_mut().enumerate() {
        let exponent = decay_exponents.get(index).copied().unwrap_or(1.0);
        let factor = decay_scale.powf(exponent);
        band.rt60_sabine = clamp(band.rt60_sabine * factor, 0.02, 30.0);
        band.rt60_eyring = clamp(band.rt60_eyring * factor, 0.02, 30.0);
        band.decay_db_per_sec = 60.0 / band.rt60_sabine;
    }
    let sound_speed = speed_of_sound(room.temperature_c);
    let sample_rate = options.sample_rate.clamp(MIN_SAMPLE_RATE, MAX_SAMPLE_RATE);
    let sr = sample_rate as f64;
    let reflection_order = match options.max_order {
        Some(order) => order.clamp(0, MAX_ORDER),
        None => room.reflection_order.clamp(0, MAX_ORDER),
    };
    let max_time_sec = clamp(
        match options.max_time_sec {
            Some(time) if time.is_finite() && time > 0.0 => time,
            _ => room.max_reflection_time_ms / 1000.0,
        },
        0.001,
        MAX_TIME_SEC,
    );
    let include_late_tail = options.include_late_tail;
    let only_speaker = options
        .only_speaker
        .map(|index| index.min(sources.len().saturating_sub(1)));
    let tail_seed_salt = options.tail_seed_salt & 0x7fff_ffff;

    let default_duration = pick_default_duration(max_time_sec, &metrics, include_late_tail);
    let duration_sec = clamp(
        match options.duration_sec {
            Some(duration) if duration.is_finite() && duration > 0.0 => duration,
            _ => default_duration,
        },
        MIN_DURATION_SEC,
        MAX_DURATION_SEC,
    );
    let length_samples = ((duration_sec * sr).round() as usize).max(1);
    let effective_duration_sec = length_samples as f64 / sr;

    let mut early_left = vec![0.0; length_samples];
    let mut early_right = vec![0.0; length_samples];
    let mut woofer_left = vec![0.0; length_samples];
    let mut woofer_right = vec![0.0; length_samples];
    let curve = ear_resonance_curve(96, room.temperature_c);
    let ears = ear_positions(&room);
    let listener_center = [room.listener.x, room.listener.y, EAR_HEIGHT_M];
    let facing_rad = ears.facing_rad;
    let right_vec = ears.right_vec;
    let front_vec = [facing_rad.sin(), -facing_rad.cos()];
    let ear_positions_list = [ears.left, ears.right];

    let mut absorption_cache: HashMap<String, Kernel> = HashMap::new();
    let mut head_cache: HashMap<i32, Kernel> = HashMap::new();
    let mut pinna_cache: HashMap<i32, Kernel> = HashMap::new();
    let mut combined_cache: HashMap<String, Kernel> = HashMap::new();
    let mut count_by_ear = [0usize; 2];
    let enumerate_options = EnumerateOptions {
        max_order: Some(reflection_order),
        max_time_sec: Some(max_time_sec),
        sound_speed: Some(sound_speed),
    };
    let speaker_gains: Vec<f64> = sources
        .iter()
        .map(|(speaker, _)| {
            if head_source {
                return 1.0;
            }
            let gain_db = clamp(finite_or(speaker.gain_db, 0.0), -24.0, 24.0);
            let polarity = if speaker.polarity == -1 { -1.0 } else { 1.0 };
            10.0f64.powf(gain_db / 20.0) * polarity
        })
        .collect();
    let clarity_amount = clamp(finite_or(room.clarity, 0.0), 0.0, 100.0) / 100.0;
    let binaural_amount = clamp(finite_or(room.binaural_amount, 1.0), 0.0, 1.0);
    let clarity_trim_db = -6.0 * clarity_amount;
    let early_gain_linear = 10.0f64.powf(
        (clamp(finite_or(room.early_gain_db, 0.0), -12.0, 6.0) + clarity_trim_db) / 20.0,
    );
    let tail_gain_linear = 10.0f64.powf(
        (clamp(finite_or(room.tail_gain_db, 0.0), -12.0, 6.0) + clarity_trim_db) / 20.0,
    );
    let effective_damping_db = clamp(finite_or(room.hf_damping_db, 0.0), 0.0, 12.0) + 6.0 * clarity_amount;
    let damping_kernel = design_damping_kernel(effective_damping_db, sr);
    let has_reflection_filters = room.reflection_filters.iter().any(|filter| {
        if !filter.on {
            return false;
        }
        let shape = reflection_filter_shape_index(&filter.shape);
        shape > 2 || clamp(finite_or(filter.rate, 100.0), 0.0, 100.0) < 99.99
    });
    let reflection_kernel = if has_reflection_filters {
        design_symmetric_kernel(
            |frequency| reflection_rate_at(&room, frequency, sr),
            sr,
            scaled_half(16, sr),
            128,
        )
    } else {
        delta_kernel()
    };

    for (speaker_index, (speaker, is_woofer)) in sources.iter().enumerate() {
        if !sources.is_empty() {
            if let Some(only) = only_speaker {
                if speaker_index != only {
                    continue;
                }
            }
        }
        let speaker_gain = speaker_gains[speaker_index];
        if !speaker_gain.is_finite() || speaker_gain == 0.0 {
            continue;
        }
        let source = [speaker.x, speaker.y, speaker.z];
        let aim_deg = room.aim_degrees.get(speaker_index).copied().unwrap_or(0.0);
        let aim_pitch = room.aim_pitch_deg.get(speaker_index).copied().unwrap_or(0.0);
        let beam_width = room.beam_width_deg.get(speaker_index).copied().unwrap_or(0.0);
        for (ear_index, ear_position) in ear_positions_list.iter().enumerate() {
            let paths = enumerate_image_sources(&room, source, *ear_position, &enumerate_options);
            for path in paths {
                let order = path.order.max(0);
                if head_source && order == 0 {
                    continue;
                }
                let image_x = finite_or(path.x, source[0]);
                let image_y = finite_or(path.y, source[1]);
                let mut distance_m = if path.distance_m.is_finite() && path.distance_m > 0.0 {
                    path.distance_m
                } else {
                    ((ear_position[0] - image_x).powi(2)
                        + (ear_position[1] - image_y).powi(2)
                        + (ear_position[2] - finite_or(path.z, source[2])).powi(2))
                    .sqrt()
                };
                if !distance_m.is_finite() || distance_m <= 0.0 {
                    distance_m = 0.05;
                }
                let delay_ms = if path.delay_ms.is_finite() {
                    path.delay_ms
                } else {
                    (distance_m / sound_speed) * 1000.0
                };
                if !delay_ms.is_finite() || delay_ms < 0.0 {
                    continue;
                }
                if order > 0 && delay_ms / 1000.0 > max_time_sec + 1e-9 {
                    continue;
                }
                let mut delay_samples = (delay_ms / 1000.0) * sr;
                if order > 0 {
                    delay_samples += clamp(finite_or(room.pre_delay_ms, 0.0), 0.0, 60.0) / 1000.0 * sr;
                }
                if !delay_samples.is_finite() || delay_samples >= length_samples as f64 {
                    continue;
                }
                count_by_ear[ear_index] += 1;

                let dx = image_x - listener_center[0];
                let dy = image_y - listener_center[1];
                let horizontal = (dx * dx + dy * dy).sqrt();
                let lateral = if horizontal > 1e-9 {
                    (dx * right_vec[0] + dy * right_vec[1]) / horizontal
                } else {
                    0.0
                };
                let same_side = if ear_index == 0 { -1.0 } else { 1.0 } * lateral;
                let shadow_strength = clamp(-same_side, 0.0, 1.0);
                let shadow_level = (shadow_strength * HEAD_LEVELS as f64).round() as i32;
                let frontness = if horizontal > 1e-9 {
                    clamp((dx * front_vec[0] + dy * front_vec[1]) / horizontal, -1.0, 1.0)
                } else {
                    0.0
                };
                let pinna_level = (frontness * PINNA_LEVELS as f64).round() as i32;
                let bounces_left = path.hits_left_wall.max(0);
                let bounces_right = path.hits_right_wall.max(0);
                let bounces_front = path.hits_front_wall.max(0);
                let bounces_back = path.hits_back_wall.max(0);
                let bounces_floor = path.hits_floor.max(0);
                let bounces_ceiling = path.hits_ceiling.max(0);
                let combined_key = format!(
                    "{}|{}|{}|{}|{}|{}|{}|{}",
                    bounces_left,
                    bounces_right,
                    bounces_front,
                    bounces_back,
                    bounces_floor,
                    bounces_ceiling,
                    shadow_level,
                    pinna_level
                );
                let kernel = if let Some(cached) = combined_cache.get(&combined_key) {
                    cached.clone()
                } else {
                    let absorption_kernel = design_absorption_kernel(
                        &room,
                        bounces_left,
                        bounces_right,
                        bounces_front,
                        bounces_back,
                        bounces_floor,
                        bounces_ceiling,
                        sr,
                        &mut absorption_cache,
                    );
                    let absorption_kernel = if order > 0 {
                        convolve_kernels(
                            &convolve_kernels(&absorption_kernel, &damping_kernel),
                            &reflection_kernel,
                        )
                    } else {
                        absorption_kernel
                    };
                    let head_kernel = design_head_kernel(shadow_level, sr, binaural_amount, &mut head_cache);
                    let pinna_kernel = design_pinna_kernel(pinna_level, sr, binaural_amount, &mut pinna_cache);
                    let combined = convolve_kernels(&convolve_kernels(&absorption_kernel, &head_kernel), &pinna_kernel);
                    combined_cache.insert(combined_key, combined.clone());
                    combined
                };
                let (beam_dx, beam_dy, beam_dz) = if order == 0 {
                    (ear_position[0] - image_x, ear_position[1] - image_y, ear_position[2] - finite_or(path.z, source[2]))
                } else {
                    (image_x - ear_position[0], image_y - ear_position[1], finite_or(path.z, source[2]) - ear_position[2])
                };
                let pressure = if head_source {
                    1.0
                } else {
                    beam_pressure(aim_deg, aim_pitch, beam_width, beam_dx, beam_dy, beam_dz)
                };
                let directivity = if head_source {
                    1.0
                } else {
                    SPEAKER_REFLECTION_DIRECTIVITY.powi(order) * pressure
                };
                let mut base_gain = (speaker_gain * directivity) / distance_m.max(0.05);
                if order > 0 {
                    base_gain *= early_gain_linear;
                }
                let n0 = delay_samples.floor() as usize;
                let frac = delay_samples - n0 as f64;
                let sinc_kernel = fractional_sinc_kernel(frac);
                let target = if *is_woofer {
                    if ear_index == 0 { &mut woofer_left } else { &mut woofer_right }
                } else if ear_index == 0 {
                    &mut early_left
                } else {
                    &mut early_right
                };
                add_path_to_channel(target, length_samples, n0, base_gain, &kernel, &sinc_kernel);
            }
        }
    }
    if include_woofers {
        if apply_woofer_lowpass {
            apply_bass_lowpass(&mut woofer_left, room.woofer_lowpass_hz, sr);
            apply_bass_lowpass(&mut woofer_right, room.woofer_lowpass_hz, sr);
        }
        for index in 0..length_samples {
            early_left[index] += woofer_left[index];
            early_right[index] += woofer_right[index];
        }
    }

    let virtual_channels = if head_source {
        2
    } else {
        count_by_ear[0] + count_by_ear[1]
    };
    let early_path_count = if head_source {
        1
    } else {
        ((count_by_ear[0] + count_by_ear[1]) as f64 / 2.0).round() as usize
    };

    if include_late_tail {
        let max_tail_start_sec = (max_time_sec * 0.1).min(0.01);
        let tail_start_sample = ((max_tail_start_sec * sr).floor() as usize).min(length_samples);
        let tail_len = length_samples.saturating_sub(tail_start_sample);
        if tail_len > 0 {
            let mut early_energy = 0.0;
            for n in 0..length_samples {
                if early_left[n].is_finite() { early_energy += early_left[n] * early_left[n]; }
                if early_right[n].is_finite() { early_energy += early_right[n] * early_right[n]; }
            }
            let tail_left = make_tail_ear(tail_len, sr, &metrics, TAIL_SEED_LEFT.wrapping_add(tail_seed_salt));
            let tail_right = make_tail_ear(tail_len, sr, &metrics, TAIL_SEED_RIGHT.wrapping_add(tail_seed_salt));
            let mut tail_energy = 0.0;
            let mut tail_peak = 0.0f64;
            for n in 0..tail_len {
                let lv = tail_left[n];
                let rv = tail_right[n];
                if lv.is_finite() {
                    tail_energy += lv * lv;
                    if lv.abs() > tail_peak { tail_peak = lv.abs(); }
                }
                if rv.is_finite() {
                    tail_energy += rv * rv;
                    if rv.abs() > tail_peak { tail_peak = rv.abs(); }
                }
            }
            let mut scale = 0.0;
            if tail_energy > 0.0 && tail_energy.is_finite() {
                scale = if early_energy > 0.0 && early_energy.is_finite() {
                    ((TAIL_ENERGY_RATIO * early_energy) / tail_energy).sqrt() * tail_gain_linear
                } else if tail_peak > 0.0 {
                    0.05 / tail_peak * tail_gain_linear
                } else {
                    0.0
                };
            }
            if scale > 0.0 {
                let tail_left = if has_reflection_filters {
                    apply_zero_phase_kernel(&tail_left, &reflection_kernel)
                } else {
                    tail_left
                };
                let tail_right = if has_reflection_filters {
                    apply_zero_phase_kernel(&tail_right, &reflection_kernel)
                } else {
                    tail_right
                };
                for n in 0..tail_len {
                    early_left[tail_start_sample + n] += tail_left[n] * scale;
                    early_right[tail_start_sample + n] += tail_right[n] * scale;
                }
            }
        }
    }

    let ear_kernel = design_ear_kernel(&curve, sr, binaural_amount);
    let mut shaped_left = apply_zero_phase_kernel(&early_left, &ear_kernel);
    let mut shaped_right = apply_zero_phase_kernel(&early_right, &ear_kernel);
    if head_direct && !shaped_left.is_empty() && !shaped_right.is_empty() {
        shaped_left[0] += 1.0;
        shaped_right[0] += 1.0;
    }
    let mut max_abs = 0.0f64;
    for n in 0..length_samples {
        let al = shaped_left[n].abs();
        let ar = shaped_right[n].abs();
        if al.is_finite() && al > max_abs { max_abs = al; }
        if ar.is_finite() && ar > max_abs { max_abs = ar; }
    }
    let normalize_gain = if max_abs > 0.0 && max_abs.is_finite() {
        if options.normalize { PEAK_NORMALIZATION / max_abs } else { 1.0 }
    } else {
        0.0
    };
    let mut left = vec![0.0f32; length_samples];
    let mut right = vec![0.0f32; length_samples];
    let mut peak_left = 0.0f64;
    let mut peak_right = 0.0f64;
    let mut peak_time_ms_left = 0.0;
    let mut peak_time_ms_right = 0.0;
    for n in 0..length_samples {
        let lv = to_mono(shaped_left[n] * normalize_gain);
        let rv = to_mono(shaped_right[n] * normalize_gain);
        left[n] = lv;
        right[n] = rv;
        let al = (lv as f64).abs();
        let ar = (rv as f64).abs();
        if al > peak_left {
            peak_left = al;
            peak_time_ms_left = (n as f64 / sr) * 1000.0;
        }
        if ar > peak_right {
            peak_right = ar;
            peak_time_ms_right = (n as f64 / sr) * 1000.0;
        }
    }

    RoomResponse {
        sample_rate,
        length_samples,
        duration_sec: effective_duration_sec,
        left,
        right,
        peak_abs: peak_left.max(peak_right),
        peak_time_ms_left: if peak_left > 0.0 { peak_time_ms_left } else { 0.0 },
        peak_time_ms_right: if peak_right > 0.0 { peak_time_ms_right } else { 0.0 },
        virtual_channels,
        early_path_count,
        reflection_order,
        max_time_sec,
        metrics,
        ear_curve: curve,
    }
}

fn next_power_of_two(mut value: usize) -> usize {
    let mut result = 1usize;
    while result < value {
        result <<= 1;
    }
    result = result.max(1);
    let _ = &mut value;
    result
}

fn forward_magnitudes(
    samples: &[f32],
    size: usize,
    real: &mut [f64],
    imag: &mut [f64],
) -> Vec<f64> {
    let count = samples.len().min(size);
    imag.fill(0.0);
    for n in 0..count {
        let v = samples[n] as f64;
        real[n] = if v.is_finite() { v } else { 0.0 };
    }
    if count < size {
        real[count..].fill(0.0);
    }
    room_simd::fft_forward(real, imag);
    room_simd::magnitudes_dif_order(real, imag)
}

/// Magnitude response of a synthesized binaural room response at the requested
/// log-spaced frequencies. The left/right channels are averaged in power and
/// normalized to 0 dB over 200 Hz..5 kHz so only the spectral shape is kept.
pub fn room_response_curve(response: &RoomResponse, frequencies: &[f64]) -> Vec<f64> {
    let count = frequencies.len();
    if count == 0 {
        return Vec::new();
    }
    let size = next_power_of_two(response.left.len().max(response.right.len()).max(1));
    let half = size >> 1;
    if half < 2 {
        return vec![0.0; count];
    }
    let mut real = vec![0.0; size];
    let mut imag = vec![0.0; size];
    let left = forward_magnitudes(&response.left, size, &mut real, &mut imag);
    let right = forward_magnitudes(&response.right, size, &mut real, &mut imag);
    let bits = half.trailing_zeros();
    let sample_rate = response.sample_rate.max(1) as f64;
    let mut bin_frequencies = Vec::with_capacity(half);
    let mut bin_levels = Vec::with_capacity(half);
    for q in 0..half {
        let k = if bits == 0 {
            0usize
        } else {
            ((q as u32).reverse_bits() >> (32 - bits)) as usize
        };
        if k == 0 {
            continue;
        }
        let lm = left.get(q).copied().unwrap_or(0.0);
        let rm = right.get(q).copied().unwrap_or(0.0);
        let power = 0.5 * (lm * lm + rm * rm);
        let db = 10.0 * power.max(1e-24).log10();
        bin_frequencies.push(k as f64 * sample_rate / size as f64);
        bin_levels.push(db);
    }
    if let (Some(lm), Some(rm)) = (left.get(half), right.get(half)) {
        let power = 0.5 * (lm * lm + rm * rm);
        let db = 10.0 * power.max(1e-24).log10();
        bin_frequencies.push(sample_rate * 0.5);
        bin_levels.push(db);
    }
    let mut order: Vec<usize> = (0..bin_frequencies.len()).collect();
    order.sort_by(|a, b| bin_frequencies[*a].total_cmp(&bin_frequencies[*b]));
    let sorted_frequencies: Vec<f64> = order.iter().map(|index| bin_frequencies[*index]).collect();
    let sorted_levels: Vec<f64> = order.iter().map(|index| bin_levels[*index]).collect();
    let mut curve: Vec<f64> = frequencies
        .iter()
        .map(|frequency| interpolate_log(&sorted_frequencies, &sorted_levels, *frequency))
        .collect();
    let mut sum = 0.0f64;
    let mut pairs = 0usize;
    for (frequency, level) in frequencies.iter().zip(curve.iter()) {
        if *frequency >= 200.0 && *frequency <= 5000.0 && level.is_finite() {
            sum += *level;
            pairs += 1;
        }
    }
    if pairs == 0 {
        for level in &curve {
            if level.is_finite() {
                sum += *level;
                pairs += 1;
            }
        }
    }
    let mean = if pairs > 0 { sum / pairs as f64 } else { 0.0 };
    for value in &mut curve {
        *value = if value.is_finite() {
            (*value - mean).clamp(-24.0, 24.0)
        } else {
            0.0
        };
    }
    curve
}

/// Synthesize the current room pair and return its normalized binaural
/// magnitude response at the requested frequencies. Includes any movable
/// room woofers merged with the main speakers.
pub fn room_pair_response_curve(room_input: &RoomState, frequencies: &[f64]) -> Vec<f64> {
    if frequencies.is_empty() {
        return Vec::new();
    }
    let room = room_input.normalized();
    let response = synthesize_room_response(&room, &SynthOptions::default());
    room_response_curve(&response, frequencies)
}

/// Synthesize only the main pair or only the room woofers and return the
/// normalized magnitude shape at the requested frequencies. Used by
/// room-aware speaker matching to apply a crossover between main speaker and
/// woofer groups.
pub fn room_source_group_curve(
    room_input: &RoomState,
    include_main_speakers: bool,
    include_woofers: bool,
    apply_woofer_lowpass: bool,
    frequencies: &[f64],
) -> Vec<f64> {
    if frequencies.is_empty() {
        return Vec::new();
    }
    let room = room_input.normalized();
    let has_sources = (include_main_speakers && !room.speakers.is_empty())
        || (include_woofers && !room.woofers.is_empty());
    if !has_sources {
        return vec![0.0; frequencies.len()];
    }
    let response = synthesize_room_response_subset(
        &room,
        &SynthOptions::default(),
        include_main_speakers,
        include_woofers,
        apply_woofer_lowpass,
    );
    room_response_curve(&response, frequencies)
}

/// Synthesize a virtual front-center floor woofer in the current room and
/// return its normalized binaural magnitude response. The subwoofer sits at
/// the average horizontal position of the current main speakers, 30 cm above
/// the floor, so room modes and material absorption match the constructed room.
pub fn virtual_woofer_room_curve(room_input: &RoomState, frequencies: &[f64]) -> Vec<f64> {
    if frequencies.is_empty() {
        return Vec::new();
    }
    let room = room_input.normalized();
    let mut sum_x = 0.0;
    let mut sum_y = 0.0;
    let mut count = 0usize;
    for speaker in &room.speakers {
        sum_x += speaker.x;
        sum_y += speaker.y;
        count += 1;
    }
    let x = if count > 0 {
        (sum_x / count as f64).clamp(0.0, room.width)
    } else {
        room.width * 0.5
    };
    let y = if count > 0 {
        (sum_y / count as f64).clamp(0.0, room.depth)
    } else {
        room.depth * 0.5
    };
    let woofer = Speaker {
        x,
        y,
        z: 0.3f64.min(room.height),
        gain_db: 0.0,
        polarity: 1,
    };
    let mut woofer_room = room;
    woofer_room.woofers.clear();
    woofer_room.speakers = vec![woofer.clone(), woofer];
    let response = synthesize_room_response(&woofer_room, &SynthOptions::default());
    room_response_curve(&response, frequencies)
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Normalization {
    Peak,
    Energy,
    Response,
    None,
}

impl Normalization {
    pub fn from_name(name: &str) -> Normalization {
        match name {
            "energy" => Normalization::Energy,
            "response" => Normalization::Response,
            "none" => Normalization::None,
            _ => Normalization::Peak,
        }
    }
}

#[derive(Clone, Debug)]
pub struct SpeakerResponse {
    pub left: Vec<f32>,
    pub right: Vec<f32>,
    pub peak_abs: f64,
    pub energy: f64,
}

#[derive(Clone, Debug)]
pub struct RoomSpeakerResponses {
    pub sample_rate: u32,
    pub length_samples: usize,
    pub duration_sec: f64,
    pub speakers: Vec<SpeakerResponse>,
    pub peak_abs: f64,
    pub normalization: Normalization,
    pub virtual_channels: usize,
    pub early_path_count: usize,
    pub reflection_order: i32,
    pub max_time_sec: f64,
    pub metrics: RoomMetrics,
    pub ear_curve: EarCurve,
}

pub fn synthesize_room_speaker_responses(
    room_input: &RoomState,
    options: &SynthOptions,
    normalization: Normalization,
) -> RoomSpeakerResponses {
    let room = room_input.normalized();
    let source_count = if room.head_source() { 1 } else { room.source_count() };
    let mut raw_speakers: Vec<RoomResponse> = Vec::new();
    for index in 0..source_count {
        let mut opts = options.clone();
        opts.only_speaker = Some(index);
        opts.normalize = false;
        opts.tail_seed_salt = (((index as u32 + 1).wrapping_mul(0x13579bdf)) & 0x7fff_ffff) as u32;
        raw_speakers.push(synthesize_room_response(&room, &opts));
    }
    let mut max_peak = 0.0f64;
    let mut max_energy = 0.0f64;
    let mut max_response = 0.0f64;
    for response in &raw_speakers {
        for channel in [&response.left, &response.right] {
            let mut energy = 0.0;
            for value in channel {
                let magnitude = (*value as f64).abs();
                if !magnitude.is_finite() {
                    continue;
                }
                if magnitude > max_peak {
                    max_peak = magnitude;
                }
                energy += magnitude * magnitude;
            }
            if energy > max_energy {
                max_energy = energy;
            }
        }
    }
    if normalization == Normalization::Response && !raw_speakers.is_empty() {
        let sample_rate = raw_speakers[0].sample_rate as f64;
        let size = next_power_of_two(raw_speakers[0].left.len().max(1));
        let min_bin = ((20.0 * size as f64) / sample_rate).ceil().max(1.0) as usize;
        let max_bin = (((20000.0f64.min(sample_rate * 0.45) * size as f64) / sample_rate).floor() as usize)
            .min(size >> 1);
        if min_bin <= max_bin {
            let half = size >> 1;
            let bits = half.trailing_zeros();
            let mut scratch_real = vec![0.0; size];
            let mut scratch_imag = vec![0.0; size];
            let mut left_sum = vec![0.0; half + 1];
            let mut right_sum = vec![0.0; half + 1];
            for response in &raw_speakers {
                let left = forward_magnitudes(&response.left, size, &mut scratch_real, &mut scratch_imag);
                for (sum, value) in left_sum.iter_mut().zip(left.iter()) {
                    *sum += *value;
                }
                let right = forward_magnitudes(&response.right, size, &mut scratch_real, &mut scratch_imag);
                for (sum, value) in right_sum.iter_mut().zip(right.iter()) {
                    *sum += *value;
                }
            }
            let mut best_left = 0.0f64;
            let mut best_right = 0.0f64;
            for q in 0..half {
                let k = if bits == 0 {
                    0
                } else {
                    ((q as u32).reverse_bits() >> (32 - bits)) as usize
                };
                if k >= min_bin && k <= max_bin {
                    if left_sum[q] > best_left {
                        best_left = left_sum[q];
                    }
                    if right_sum[q] > best_right {
                        best_right = right_sum[q];
                    }
                }
            }
            if min_bin <= half && half <= max_bin {
                if left_sum[half] > best_left {
                    best_left = left_sum[half];
                }
                if right_sum[half] > best_right {
                    best_right = right_sum[half];
                }
            }
            max_response = best_left.max(best_right);
        }
    }
    let mut scale = 0.0;
    if max_peak > 0.0 && max_peak.is_finite() {
        scale = match normalization {
            Normalization::Energy => if max_energy > 0.0 && max_energy.is_finite() { 1.0 / max_energy.sqrt() } else { 0.0 },
            Normalization::Response => if max_response > 0.0 && max_response.is_finite() { 0.95 / max_response } else { 0.0 },
            Normalization::Peak => PEAK_NORMALIZATION / max_peak,
            Normalization::None => 1.0,
        };
    }
    let speakers: Vec<SpeakerResponse> = raw_speakers
        .iter()
        .map(|response| {
            let mut left = vec![0.0f32; response.length_samples];
            let mut right = vec![0.0f32; response.length_samples];
            let mut peak_abs = 0.0f64;
            let mut energy = 0.0f64;
            for n in 0..response.length_samples {
                let lv = to_mono(response.left[n] as f64 * scale);
                let rv = to_mono(response.right[n] as f64 * scale);
                left[n] = lv;
                right[n] = rv;
                let al = (lv as f64).abs();
                let ar = (rv as f64).abs();
                if al > peak_abs { peak_abs = al; }
                if ar > peak_abs { peak_abs = ar; }
                energy += (lv as f64) * (lv as f64) + (rv as f64) * (rv as f64);
            }
            SpeakerResponse { left, right, peak_abs, energy }
        })
        .collect();
    let first = &raw_speakers[0];
    let peak_abs = speakers.iter().map(|speaker| speaker.peak_abs).fold(0.0, f64::max);
    RoomSpeakerResponses {
        sample_rate: first.sample_rate,
        length_samples: first.length_samples,
        duration_sec: first.duration_sec,
        speakers,
        peak_abs,
        normalization,
        virtual_channels: raw_speakers.iter().map(|r| r.virtual_channels).sum(),
        early_path_count: raw_speakers.iter().map(|r| r.early_path_count).sum(),
        reflection_order: first.reflection_order,
        max_time_sec: first.max_time_sec,
        metrics: first.metrics.clone(),
        ear_curve: first.ear_curve.clone(),
    }
}

fn write_u16_le(bytes: &mut [u8], offset: usize, value: u16) {
    bytes[offset..offset + 2].copy_from_slice(&value.to_le_bytes());
}

fn write_u32_le(bytes: &mut [u8], offset: usize, value: u32) {
    bytes[offset..offset + 4].copy_from_slice(&value.to_le_bytes());
}

fn write_f32_le(bytes: &mut [u8], offset: usize, value: f32) {
    bytes[offset..offset + 4].copy_from_slice(&value.to_le_bytes());
}

/// 32-bit IEEE float WAV (format tag 3), channels interleaved.
pub fn encode_float32_wav(channels: &[&[f32]], sample_rate: u32) -> Vec<u8> {
    let channel_count = channels.len().max(1);
    let mut frames = channels.first().map(|channel| channel.len()).unwrap_or(0);
    for channel in channels.iter().skip(1) {
        frames = frames.min(channel.len());
    }
    let rate = if sample_rate < 1 { 48000 } else { sample_rate };
    let block_align = (channel_count * 4) as u16;
    let data_bytes = (frames * channel_count * 4) as u32;
    let mut bytes = vec![0u8; 44 + data_bytes as usize];
    bytes[0..4].copy_from_slice(b"RIFF");
    write_u32_le(&mut bytes, 4, 36 + data_bytes);
    bytes[8..12].copy_from_slice(b"WAVE");
    bytes[12..16].copy_from_slice(b"fmt ");
    write_u32_le(&mut bytes, 16, 16);
    write_u16_le(&mut bytes, 20, 3);
    write_u16_le(&mut bytes, 22, channel_count as u16);
    write_u32_le(&mut bytes, 24, rate);
    write_u32_le(&mut bytes, 28, rate.wrapping_mul(block_align as u32));
    write_u16_le(&mut bytes, 32, block_align);
    write_u16_le(&mut bytes, 34, 32);
    bytes[36..40].copy_from_slice(b"data");
    write_u32_le(&mut bytes, 40, data_bytes);
    let mut offset = 44usize;
    for frame in 0..frames {
        for channel in channels.iter() {
            let value = channel.get(frame).copied().unwrap_or(0.0);
            write_f32_le(&mut bytes, offset, if value.is_finite() { value } else { 0.0 });
            offset += 4;
        }
    }
    bytes
}

pub fn encode_stereo_float32_wav(left: &[f32], right: &[f32], sample_rate: u32) -> Vec<u8> {
    encode_float32_wav(&[left, right], sample_rate)
}

/// 16-bit PCM stereo WAV used for native preview playback.
pub fn encode_pcm16_wav(left: &[f32], right: &[f32], sample_rate: u32) -> Vec<u8> {
    let frames = left.len().min(right.len());
    let rate = if sample_rate < 1 { 48000 } else { sample_rate };
    let block_align = 4u16;
    let data_bytes = (frames * 4) as u32;
    let mut bytes = vec![0u8; 44 + data_bytes as usize];
    bytes[0..4].copy_from_slice(b"RIFF");
    write_u32_le(&mut bytes, 4, 36 + data_bytes);
    bytes[8..12].copy_from_slice(b"WAVE");
    bytes[12..16].copy_from_slice(b"fmt ");
    write_u32_le(&mut bytes, 16, 16);
    write_u16_le(&mut bytes, 20, 1);
    write_u16_le(&mut bytes, 22, 2);
    write_u32_le(&mut bytes, 24, rate);
    write_u32_le(&mut bytes, 28, rate * block_align as u32);
    write_u16_le(&mut bytes, 32, block_align);
    write_u16_le(&mut bytes, 34, 16);
    bytes[36..40].copy_from_slice(b"data");
    write_u32_le(&mut bytes, 40, data_bytes);
    let mut offset = 44usize;
    for frame in 0..frames {
        for sample in [left[frame], right[frame]] {
            let value = if sample.is_finite() { sample } else { 0.0 };
            let scaled = (value.clamp(-1.0, 1.0) * 32767.0).round() as i16;
            bytes[offset..offset + 2].copy_from_slice(&scaled.to_le_bytes());
            offset += 2;
        }
    }
    bytes
}

fn normalize_mono_peak(values: &[f64], target_peak: f64) -> Vec<f32> {
    let mut out = vec![0.0f32; values.len()];
    let mut peak = 0.0f64;
    for value in values {
        let abs = value.abs();
        if abs.is_finite() && abs > peak {
            peak = abs;
        }
    }
    if peak <= 0.0 || !peak.is_finite() {
        for (index, value) in values.iter().enumerate() {
            out[index] = to_mono(*value);
        }
        return out;
    }
    let scale = target_peak / peak;
    for (index, value) in values.iter().enumerate() {
        out[index] = to_mono(value * scale);
    }
    out
}

fn render_click(sample_rate: f64) -> Vec<f32> {
    let cutoff_hz = 8000.0f64.min(sample_rate * 0.4).max(1.0);
    let normalized_cutoff = cutoff_hz / sample_rate;
    let half = 8usize.max((3.0 * sample_rate / cutoff_hz).ceil() as usize);
    let length = half * 2 + 1;
    let mut values = vec![0.0; length];
    for (n, value) in values.iter_mut().enumerate() {
        let x = n as f64 - half as f64;
        let window = 0.5 * (1.0 + (PI * x / half as f64).cos());
        *value = 2.0 * normalized_cutoff * sinc(2.0 * normalized_cutoff * x) * window;
    }
    normalize_mono_peak(&values, 0.9)
}

fn render_noise(sample_rate: f64) -> Vec<f32> {
    let length = ((sample_rate * 0.5).round() as usize).max(256);
    let mut values = vec![0.0; length];
    let mut rng = Mulberry32::new(NOISE_SEED);
    let fade = ((sample_rate * 0.01).round() as usize).max(1).min(length / 2).max(1);
    let (mut b0, mut b1, mut b2, mut b3, mut b4, mut b5, mut b6) = (0.0f64, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0);
    for n in 0..length {
        let white = rng.next_f64() * 2.0 - 1.0;
        b0 = 0.99886 * b0 + white * 0.0555179;
        b1 = 0.99332 * b1 + white * 0.0750759;
        b2 = 0.969 * b2 + white * 0.153852;
        b3 = 0.8665 * b3 + white * 0.3104856;
        b4 = 0.55 * b4 + white * 0.5329522;
        b5 = -0.7616 * b5 - white * 0.016898;
        let pink = b0 + b1 + b2 + b3 + b4 + b5 + b6 + white * 0.5362;
        b6 = white * 0.115926;
        let envelope = if n < fade {
            n as f64 / fade as f64
        } else if n >= length - fade {
            (length - 1 - n) as f64 / fade as f64
        } else {
            1.0
        };
        values[n] = pink * envelope;
    }
    normalize_mono_peak(&values, 0.9)
}

fn render_sweep(sample_rate: f64) -> Vec<f32> {
    let length = ((sample_rate).round() as usize).max(64);
    let mut values = vec![0.0; length];
    let f0: f64 = 20.0;
    let f1 = (f0 * 1.1).max(20000.0f64.min(sample_rate * 0.45));
    let ratio = f1 / f0;
    let duration = (length - 1) as f64 / sample_rate;
    let phase_scale = (2.0 * PI * f0 * duration) / ratio.ln();
    let step = ratio.powf(1.0 / (length as f64 - 1.0).max(1.0));
    let fade = ((sample_rate * 0.005).round() as usize).max(1).min(length / 4).max(1);
    let mut powered = 1.0f64;
    for n in 0..length {
        let envelope = if n < fade {
            n as f64 / fade as f64
        } else if n >= length - fade {
            (length - 1 - n) as f64 / fade as f64
        } else {
            1.0
        };
        values[n] = 0.85 * envelope * (phase_scale * (powered - 1.0)).sin();
        powered *= step;
    }
    normalize_mono_peak(&values, 0.9)
}

pub fn render_test_stimulus(kind: &str, sample_rate: u32) -> Vec<f32> {
    let normalized = kind.trim().to_ascii_lowercase();
    let rate = sample_rate.clamp(MIN_SAMPLE_RATE, MAX_SAMPLE_RATE) as f64;
    match normalized.as_str() {
        "noise" => render_noise(rate),
        "sweep" => render_sweep(rate),
        _ => render_click(rate),
    }
}

/// Mix the unedited mono stimulus into both stereo preview channels at the given linear gain.
pub fn mix_dry_into_stereo(left: &mut [f32], right: &mut [f32], dry: &[f32], dry_gain: f32) {
    if !dry_gain.is_finite() || dry_gain == 0.0 {
        return;
    }
    for (index, sample) in dry.iter().enumerate() {
        let value = if sample.is_finite() { *sample * dry_gain } else { 0.0 };
        if index < left.len() {
            left[index] += value;
        }
        if index < right.len() {
            right[index] += value;
        }
    }
}

/// Fast convolution of a mono stimulus with a BRIR channel (native Play preview).
pub fn convolve_fft(signal: &[f32], impulse: &[f32]) -> Vec<f32> {
    if signal.is_empty() || impulse.is_empty() {
        return Vec::new();
    }
    let out_len = signal.len() + impulse.len() - 1;
    let size = next_power_of_two(out_len);
    let mut sig_real = vec![0.0f64; size];
    let mut sig_imag = vec![0.0f64; size];
    let mut ir_real = vec![0.0f64; size];
    let mut ir_imag = vec![0.0f64; size];
    for (i, value) in signal.iter().enumerate() {
        sig_real[i] = *value as f64;
    }
    for (i, value) in impulse.iter().enumerate() {
        ir_real[i] = *value as f64;
    }
    room_simd::fft_forward(&mut sig_real, &mut sig_imag);
    room_simd::fft_forward(&mut ir_real, &mut ir_imag);
    room_simd::complex_multiply_in_place(&mut sig_real, &mut sig_imag, &ir_real, &ir_imag);
    room_simd::fft_inverse(&mut sig_real, &mut sig_imag);
    sig_real[..out_len].iter().map(|v| if v.is_finite() { *v as f32 } else { 0.0 }).collect()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn dry_mix_adds_unprocessed_signal_to_both_stereo_channels() {
        let mut left = vec![0.1f32, 0.0, 0.0];
        let mut right = vec![-0.1f32, 0.0, 0.0];
        let dry = vec![0.5f32, -0.25];
        mix_dry_into_stereo(&mut left, &mut right, &dry, 0.5);
        assert!((left[0] - 0.35).abs() < 1e-6);
        assert!((left[1] + 0.125).abs() < 1e-6);
        assert_eq!(left[2], 0.0);
        assert!((right[0] - 0.15).abs() < 1e-6);
        assert!((right[1] + 0.125).abs() < 1e-6);
        assert_eq!(right[2], 0.0);
        let mut untouched = vec![0.2f32];
        mix_dry_into_stereo(&mut untouched, &mut vec![0.2f32], &dry, 0.0);
        assert_eq!(untouched[0], 0.2);
    }

    #[test]
    fn wav_header_and_float_encoding_are_valid() {
        let left = vec![0.25f32, -0.5];
        let right = vec![0.5f32, -0.25];
        let bytes = encode_stereo_float32_wav(&left, &right, 48000);
        assert_eq!(&bytes[0..4], b"RIFF");
        assert_eq!(&bytes[8..12], b"WAVE");
        assert_eq!(u16::from_le_bytes([bytes[20], bytes[21]]), 3);
        assert_eq!(u16::from_le_bytes([bytes[22], bytes[23]]), 2);
        assert_eq!(bytes.len(), 44 + 2 * 2 * 4);
        assert_eq!(f32::from_le_bytes([bytes[44], bytes[45], bytes[46], bytes[47]]), 0.25);
        assert_eq!(f32::from_le_bytes([bytes[48], bytes[49], bytes[50], bytes[51]]), 0.5);
    }

    #[test]
    fn wall_specific_materials_affect_only_matching_wall_paths() {
        let dry = RoomState::default();
        let mut left_treated = dry.clone();
        left_treated.set_wall_material(WallSide::Left, "acousticPanel");
        let mut right_treated = dry.clone();
        right_treated.set_wall_material(WallSide::Right, "acousticPanel");
        let mut cache = HashMap::new();
        let dry_kernel = design_absorption_kernel(&dry, 1, 0, 0, 0, 0, 0, 48000.0, &mut cache);
        let left_kernel = design_absorption_kernel(&left_treated, 1, 0, 0, 0, 0, 0, 48000.0, &mut HashMap::new());
        let right_kernel = design_absorption_kernel(&right_treated, 1, 0, 0, 0, 0, 0, 48000.0, &mut HashMap::new());
        let energy = |kernel: &Kernel| kernel.data.iter().map(|value| value * value).sum::<f64>();
        assert!(energy(&left_kernel) < energy(&dry_kernel));
        assert!((energy(&right_kernel) - energy(&dry_kernel)).abs() < 1e-9);
    }

    #[test]
    fn synthesis_is_finite_and_normalized() {
        let room = RoomState::default();
        let options = SynthOptions { max_order: Some(1), duration_sec: Some(0.15), ..SynthOptions::default() };
        let response = synthesize_room_response(&room, &options);
        assert!(response.length_samples > 0);
        assert!(response.peak_abs > 0.0 && response.peak_abs <= 0.971);
        assert!(response.left.iter().all(|v| v.is_finite()));
        assert!(response.right.iter().all(|v| v.is_finite()));
        assert!(response.virtual_channels > 0);
    }

    #[test]
    fn woofer_lowpass_is_bass_only() {
        let sample_rate = 48000.0;
        let mut signal: Vec<f64> = (0..4800)
            .map(|index| {
                let t = index as f64 / sample_rate;
                (2.0 * PI * 40.0 * t).sin() * 0.5 + (2.0 * PI * 1000.0 * t).sin() * 0.5
            })
            .collect();
        apply_bass_lowpass(&mut signal, 80.0, sample_rate);
        let tail = &signal[2400..];
        let magnitude = |frequency: f64| -> f64 {
            let mut real = 0.0;
            let mut imag = 0.0;
            for (index, value) in tail.iter().enumerate() {
                let angle = 2.0 * PI * frequency * index as f64 / sample_rate;
                real += value * angle.cos();
                imag -= value * angle.sin();
            }
            (real * real + imag * imag).sqrt()
        };
        let bass = magnitude(40.0);
        let treble = magnitude(1000.0);
        assert!(bass > 500.0, "bass DFT magnitude was {}", bass);
        assert!(
            treble < bass * 0.05,
            "1 kHz should be strongly attenuated by the WF low-pass: 40 Hz {} vs 1 kHz {}",
            bass,
            treble
        );
    }

    #[test]
    fn woofer_sources_join_room_synthesis_and_group_curves() {
        let mut room = RoomState::default();
        let frequencies = [63.0, 125.0, 500.0, 2000.0, 8000.0];
        let baseline = room_pair_response_curve(&room, &frequencies);
        assert!(room.add_woofer());
        let with_woofer = room_pair_response_curve(&room, &frequencies);
        assert_ne!(baseline, with_woofer);
        let main_only = room_source_group_curve(&room, true, false, true, &frequencies);
        let woofers_only = room_source_group_curve(&room, false, true, true, &frequencies);
        let woofers_raw = room_source_group_curve(&room, false, true, false, &frequencies);
        assert_ne!(woofers_only, woofers_raw);
        assert!(main_only.iter().all(|value| value.is_finite()));
        assert!(woofers_only.iter().all(|value| value.is_finite()));
        assert_ne!(main_only, woofers_only);
        assert_ne!(main_only, with_woofer);
        assert_eq!(
            synthesize_room_speaker_responses(&room, &SynthOptions { max_order: Some(0), duration_sec: Some(0.05), ..SynthOptions::default() }, Normalization::None).speakers.len(),
            3
        );
    }

    #[test]
    fn room_response_curve_matches_direct_bin_spectrum() {
        let room = RoomState::default();
        let left: Vec<f32> = (0..256)
            .map(|index| (((index * 37) % 101) as f64 - 50.0) as f32 / 100.0)
            .collect();
        let right: Vec<f32> = (0..256)
            .map(|index| (((index * 53) % 97) as f64 - 48.0) as f32 / 100.0)
            .collect();
        let response = RoomResponse {
            sample_rate: 48000,
            length_samples: left.len(),
            duration_sec: left.len() as f64 / 48000.0,
            left,
            right,
            peak_abs: 1.0,
            peak_time_ms_left: 0.0,
            peak_time_ms_right: 0.0,
            virtual_channels: 1,
            early_path_count: 0,
            reflection_order: 0,
            max_time_sec: 0.0,
            metrics: compute_room_metrics(&room),
            ear_curve: ear_resonance_curve(96, room.temperature_c),
        };
        let frequencies = [187.5, 375.0, 750.0, 1500.0, 3000.0, 6000.0, 12000.0];
        let mut direct = Vec::new();
        for frequency in frequencies {
            let mut left_real = 0.0;
            let mut left_imag = 0.0;
            let mut right_real = 0.0;
            let mut right_imag = 0.0;
            for index in 0..response.length_samples {
                let angle = 2.0 * std::f64::consts::PI * frequency * index as f64 / 48000.0;
                let (sin, cos) = angle.sin_cos();
                let l = response.left[index] as f64;
                let r = response.right[index] as f64;
                left_real += l * cos;
                left_imag -= l * sin;
                right_real += r * cos;
                right_imag -= r * sin;
            }
            let power_left = left_real * left_real + left_imag * left_imag;
            let power_right = right_real * right_real + right_imag * right_imag;
            let power = 0.5 * (power_left + power_right);
            direct.push(10.0 * power.max(1e-24).log10());
        }
        let curve = room_response_curve(&response, &frequencies);
        let mean_direct = {
            let mut sum = 0.0;
            let mut count = 0;
            for (index, frequency) in frequencies.iter().enumerate() {
                if *frequency >= 200.0 && *frequency <= 5000.0 {
                    sum += direct[index];
                    count += 1;
                }
            }
            sum / count as f64
        };
        assert_eq!(curve.len(), frequencies.len());
        for (index, frequency) in frequencies.iter().enumerate() {
            let expected = (direct[index] - mean_direct).clamp(-24.0, 24.0);
            assert!(
                (curve[index] - expected).abs() < 1e-3,
                "curve mismatch at {} Hz: {} vs {}",
                frequency,
                curve[index],
                expected
            );
        }
    }

    #[test]
    fn reflection_rate_filters_shape_the_wet_spectrum() {
        let mut room = RoomState::default();
        room.reflection_filters = vec![crate::room_data::ReflectionFilter {
            hz: 2000.0,
            q: 2.0,
            rate: 40.0,
            on: true,
            shape: "PK".to_string(),
        }];
        let center = reflection_rate_at(&room, 2000.0, 48000.0);
        let far = reflection_rate_at(&room, 100.0, 48000.0);
        assert!((center - 0.4).abs() < 0.03, "center reflection rate {center}");
        assert!(far > 0.9, "far reflection rate {far}");
        room.reflection_filters[0].shape = "HPQ".to_string();
        let low_cut_low = reflection_rate_at(&room, 100.0, 48000.0);
        let low_cut_high = reflection_rate_at(&room, 12000.0, 48000.0);
        assert!(low_cut_low < 0.2, "low cut should remove low reflections: {low_cut_low}");
        assert!(low_cut_high > 0.9, "low cut should pass high reflections: {low_cut_high}");
        room.reflection_filters[0].on = false;
        assert!((reflection_rate_at(&room, 2000.0, 48000.0) - 1.0).abs() < 1e-6);
    }

    #[test]
    fn binaural_direct_path_avoids_cup_resonance() {
        let mut room = RoomState::default();
        room.speakers[0] = Speaker {
            x: room.listener.x,
            y: room.listener.y - 1.0,
            z: 1.2,
            gain_db: 0.0,
            polarity: 1,
        };
        room.binaural_amount = 1.0;
        let options = SynthOptions {
            sample_rate: 48000,
            max_order: Some(0),
            max_time_sec: Some(0.05),
            include_late_tail: false,
            only_speaker: Some(0),
            normalize: false,
            duration_sec: Some(0.05),
            ..SynthOptions::default()
        };
        let response = synthesize_room_response(&room, &options);
        let magnitude_at = |samples: &[f32], frequency: f64| -> f64 {
            let mut real = 0.0;
            let mut imag = 0.0;
            for (index, value) in samples.iter().enumerate() {
                let angle = 2.0 * PI * frequency * index as f64 / options.sample_rate as f64;
                real += *value as f64 * angle.cos();
                imag -= *value as f64 * angle.sin();
            }
            (real * real + imag * imag).sqrt()
        };
        let low = 0.5
            * (magnitude_at(&response.left, 1000.0) + magnitude_at(&response.right, 1000.0));
        let mid = 0.5
            * (magnitude_at(&response.left, 4000.0) + magnitude_at(&response.right, 4000.0));
        let mid_db = 20.0 * (mid / low).log10();
        assert!(
            mid_db < 2.5,
            "binaural direct path has a cup-like 4 kHz resonance: {mid_db:.2} dB"
        );
    }

    #[test]
    fn zero_reflection_rate_mutes_early_reflections_and_late_tail() {
        let mut room = RoomState::default();
        room.reflection_order = 2;
        room.max_reflection_time_ms = 100.0;
        room.reflection_filters = vec![
            crate::room_data::ReflectionFilter {
                hz: 20000.0,
                q: 1.0,
                rate: 0.0,
                on: true,
                shape: "LSC".to_string(),
            },
            crate::room_data::ReflectionFilter {
                hz: 20.0,
                q: 1.0,
                rate: 0.0,
                on: true,
                shape: "HSC".to_string(),
            },
        ];
        let options = SynthOptions {
            sample_rate: 48000,
            max_order: Some(2),
            max_time_sec: Some(0.1),
            include_late_tail: true,
            only_speaker: Some(0),
            normalize: false,
            duration_sec: Some(0.2),
            ..SynthOptions::default()
        };
        let muted = synthesize_room_response(&room, &options);
        let peak = muted
            .left
            .iter()
            .enumerate()
            .max_by(|(_, a), (_, b)| a.abs().total_cmp(&b.abs()))
            .map(|(index, _)| index)
            .unwrap_or(0);
        let direct_energy: f64 = muted.left[peak.saturating_sub(64)..peak + 192]
            .iter()
            .chain(&muted.right[peak.saturating_sub(64)..peak + 192])
            .map(|value| (*value as f64) * (*value as f64))
            .sum();
        let late_start = peak + 600;
        let late_energy: f64 = muted.left[late_start..]
            .iter()
            .chain(&muted.right[late_start..])
            .map(|value| (*value as f64) * (*value as f64))
            .sum();
        assert!(
            late_energy < direct_energy * 1e-6,
            "zero reflection rate left wet energy: late {late_energy:.3e}, direct {direct_energy:.3e}"
        );
    }

    #[test]
    fn head_source_passes_direct_stereo_and_adds_room_echoes() {
        let mut room = RoomState::default();
        room.source_mode = crate::room_data::SOURCE_MODE_HEAD.to_string();
        room.speakers[0].x = 0.2;
        room.speakers[0].y = 0.2;
        let direct_options = SynthOptions {
            sample_rate: 48000,
            max_order: Some(0),
            max_time_sec: Some(0.05),
            include_late_tail: false,
            normalize: false,
            duration_sec: Some(0.05),
            ..SynthOptions::default()
        };
        let direct = synthesize_room_response(&room, &direct_options);
        assert_eq!(direct.left[0], 1.0);
        assert_eq!(direct.right[0], 1.0);
        assert!(direct.left[1..].iter().all(|value| value.abs() < 1e-9));
        assert!(direct.right[1..].iter().all(|value| value.abs() < 1e-9));

        let echo_options = SynthOptions {
            sample_rate: 48000,
            max_order: Some(1),
            max_time_sec: Some(0.2),
            include_late_tail: false,
            normalize: false,
            duration_sec: Some(0.2),
            ..SynthOptions::default()
        };
        let echoed = synthesize_room_response(&room, &echo_options);
        assert_eq!(echoed.left[0], 1.0);
        assert_eq!(echoed.right[0], 1.0);
        let echo_energy: f64 = echoed.left[1..]
            .iter()
            .chain(&echoed.right[1..])
            .map(|value| (*value as f64) * (*value as f64))
            .sum();
        assert!(
            echo_energy > 1e-8,
            "head source produced no room echoes: {echo_energy:.3e}"
        );
        let per_source = synthesize_room_speaker_responses(&room, &direct_options, Normalization::None);
        assert_eq!(per_source.speakers.len(), 1);
    }

    #[test]
    fn stimuli_are_deterministic_and_bounded() {
        let click = render_test_stimulus("click", 48000);
        let noise = render_test_stimulus("noise", 48000);
        let sweep = render_test_stimulus("sweep", 48000);
        assert!(!click.is_empty());
        assert!(!noise.is_empty());
        assert!(!sweep.is_empty());
        assert!(click.iter().chain(noise.iter()).chain(sweep.iter()).all(|v| v.is_finite() && v.abs() <= 0.901));
    }
}
