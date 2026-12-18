//! Runtime-dispatched SIMD kernels for room BRIR synthesis.
//!
//! Synthesis stays in f64. Vector lanes process independent taps, bands or
//! output samples in the same arithmetic order as the scalar reference so
//! every ISA level produces bit-identical output.

use std::cell::RefCell;
use std::collections::HashMap;
use std::rc::Rc;
use std::sync::LazyLock;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum SimdLevel {
    Scalar,
    Avx2,
    Avx512,
}

fn detect_level() -> SimdLevel {
    #[cfg(target_arch = "x86_64")]
    {
        if is_x86_feature_detected!("avx512f") {
            return SimdLevel::Avx512;
        }
        if is_x86_feature_detected!("avx2") {
            return SimdLevel::Avx2;
        }
    }
    SimdLevel::Scalar
}

static ACTIVE_LEVEL: LazyLock<SimdLevel> = LazyLock::new(detect_level);

pub fn active_level() -> SimdLevel {
    *ACTIVE_LEVEL
}

#[derive(Clone, Debug)]
pub struct TailBand {
    pub b0: f64,
    pub b2: f64,
    pub a1: f64,
    pub a2: f64,
    pub decay: f64,
    pub weight: f64,
}

// ---------------------------------------------------------------------------
// Zero-phase ear FIR
// ---------------------------------------------------------------------------

fn zero_phase_sample(input: &[f64], data: &[f64], half: usize, n: usize) -> f64 {
    let len = input.len() as isize;
    let n_i = n as isize;
    let half_i = half as isize;
    let o_lo = (-half_i).max(n_i - (len - 1));
    let o_hi = half_i.min(n_i);
    let mut acc = 0.0;
    let mut o = o_lo;
    while o <= o_hi {
        acc += data[(half_i + o) as usize] * input[(n_i - o) as usize];
        o += 1;
    }
    acc
}

fn zero_phase_fir_scalar(input: &[f64], half: usize, data: &[f64]) -> Vec<f64> {
    let length = input.len();
    let mut output = vec![0.0; length];
    if half == 0 {
        let scalar = data[0];
        for n in 0..length {
            output[n] = input[n] * scalar;
        }
        return output;
    }
    for n in 0..length {
        output[n] = zero_phase_sample(input, data, half, n);
    }
    output
}

#[cfg(target_arch = "x86_64")]
#[target_feature(enable = "avx2")]
unsafe fn zero_phase_fir_avx2(input: &[f64], half: usize, data: &[f64]) -> Vec<f64> {
    use std::arch::x86_64::*;

    if half == 0 {
        return zero_phase_fir_scalar(input, half, data);
    }
    let length = input.len();
    let mut output = vec![0.0; length];
    let half_i = half as isize;
    if length < half.saturating_mul(2) {
        for n in 0..length {
            output[n] = zero_phase_sample(input, data, half, n);
        }
        return output;
    }
    let interior_start = half;
    let interior_end = length - half;
    for n in 0..interior_start {
        output[n] = zero_phase_sample(input, data, half, n);
    }
    for n in interior_end..length {
        output[n] = zero_phase_sample(input, data, half, n);
    }
    let in_ptr = input.as_ptr();
    let out_ptr = output.as_mut_ptr();
    let data_ptr = data.as_ptr();
    let mut n = interior_start;
    while n + 4 <= interior_end {
        let mut acc = _mm256_setzero_pd();
        let mut o = -half_i;
        while o <= half_i {
            let k = _mm256_set1_pd(*data_ptr.offset((half_i + o) as isize));
            let x = _mm256_loadu_pd(in_ptr.offset(n as isize - o));
            acc = _mm256_add_pd(acc, _mm256_mul_pd(k, x));
            o += 1;
        }
        _mm256_storeu_pd(out_ptr.add(n), acc);
        n += 4;
    }
    while n < interior_end {
        output[n] = zero_phase_sample(input, data, half, n);
        n += 1;
    }
    output
}

#[cfg(target_arch = "x86_64")]
#[target_feature(enable = "avx512f")]
unsafe fn zero_phase_fir_avx512(input: &[f64], half: usize, data: &[f64]) -> Vec<f64> {
    use std::arch::x86_64::*;

    if half == 0 {
        return zero_phase_fir_scalar(input, half, data);
    }
    let length = input.len();
    let mut output = vec![0.0; length];
    let half_i = half as isize;
    if length < half.saturating_mul(2) {
        for n in 0..length {
            output[n] = zero_phase_sample(input, data, half, n);
        }
        return output;
    }
    let interior_start = half;
    let interior_end = length - half;
    for n in 0..interior_start {
        output[n] = zero_phase_sample(input, data, half, n);
    }
    for n in interior_end..length {
        output[n] = zero_phase_sample(input, data, half, n);
    }
    let in_ptr = input.as_ptr();
    let out_ptr = output.as_mut_ptr();
    let data_ptr = data.as_ptr();
    let mut n = interior_start;
    while n + 8 <= interior_end {
        let mut acc = _mm512_setzero_pd();
        let mut o = -half_i;
        while o <= half_i {
            let k = _mm512_set1_pd(*data_ptr.offset((half_i + o) as isize));
            let x = _mm512_loadu_pd(in_ptr.offset(n as isize - o));
            acc = _mm512_add_pd(acc, _mm512_mul_pd(k, x));
            o += 1;
        }
        _mm512_storeu_pd(out_ptr.add(n), acc);
        n += 8;
    }
    while n < interior_end {
        output[n] = zero_phase_sample(input, data, half, n);
        n += 1;
    }
    output
}

pub fn zero_phase_fir(input: &[f64], half: usize, data: &[f64]) -> Vec<f64> {
    zero_phase_fir_at(input, half, data, active_level())
}

fn zero_phase_fir_at(input: &[f64], half: usize, data: &[f64], level: SimdLevel) -> Vec<f64> {
    #[cfg(target_arch = "x86_64")]
    match level {
        SimdLevel::Avx512 => return unsafe { zero_phase_fir_avx512(input, half, data) },
        SimdLevel::Avx2 => return unsafe { zero_phase_fir_avx2(input, half, data) },
        SimdLevel::Scalar => {}
    }
    let _ = level;
    zero_phase_fir_scalar(input, half, data)
}

// ---------------------------------------------------------------------------
// Early path accumulation
// ---------------------------------------------------------------------------

fn add_scaled_slice_scalar(dst: &mut [f64], src: &[f64], scale: f64) {
    let len = dst.len().min(src.len());
    for i in 0..len {
        dst[i] += scale * src[i];
    }
}

#[cfg(target_arch = "x86_64")]
#[target_feature(enable = "avx2")]
unsafe fn add_scaled_slice_avx2(dst: &mut [f64], src: &[f64], scale: f64) {
    use std::arch::x86_64::*;

    let len = dst.len().min(src.len());
    let dp = dst.as_mut_ptr();
    let sp = src.as_ptr();
    let s = _mm256_set1_pd(scale);
    let mut i = 0usize;
    while i + 4 <= len {
        let d = _mm256_loadu_pd(dp.add(i));
        let x = _mm256_loadu_pd(sp.add(i));
        _mm256_storeu_pd(dp.add(i), _mm256_add_pd(d, _mm256_mul_pd(s, x)));
        i += 4;
    }
    while i < len {
        *dp.add(i) += scale * *sp.add(i);
        i += 1;
    }
}

#[cfg(target_arch = "x86_64")]
#[target_feature(enable = "avx512f")]
unsafe fn add_scaled_slice_avx512(dst: &mut [f64], src: &[f64], scale: f64) {
    use std::arch::x86_64::*;

    let len = dst.len().min(src.len());
    let dp = dst.as_mut_ptr();
    let sp = src.as_ptr();
    let s = _mm512_set1_pd(scale);
    let mut i = 0usize;
    while i + 8 <= len {
        let d = _mm512_loadu_pd(dp.add(i));
        let x = _mm512_loadu_pd(sp.add(i));
        _mm512_storeu_pd(dp.add(i), _mm512_add_pd(d, _mm512_mul_pd(s, x)));
        i += 8;
    }
    while i < len {
        *dp.add(i) += scale * *sp.add(i);
        i += 1;
    }
}

fn add_scaled_slice(dst: &mut [f64], src: &[f64], scale: f64, level: SimdLevel) {
    #[cfg(target_arch = "x86_64")]
    match level {
        SimdLevel::Avx512 => return unsafe { add_scaled_slice_avx512(dst, src, scale) },
        SimdLevel::Avx2 => return unsafe { add_scaled_slice_avx2(dst, src, scale) },
        SimdLevel::Scalar => {}
    }
    let _ = level;
    add_scaled_slice_scalar(dst, src, scale);
}

pub fn add_path_to_channel(
    target: &mut [f64],
    length_samples: usize,
    n0: usize,
    base_gain: f64,
    kernel_half: usize,
    kernel_data: &[f64],
    sinc_kernel: &[f64],
) {
    add_path_to_channel_at(
        target,
        length_samples,
        n0,
        base_gain,
        kernel_half,
        kernel_data,
        sinc_kernel,
        active_level(),
    );
}

fn add_path_to_channel_at(
    target: &mut [f64],
    length_samples: usize,
    n0: usize,
    base_gain: f64,
    kernel_half: usize,
    kernel_data: &[f64],
    sinc_kernel: &[f64],
    level: SimdLevel,
) {
    let kh = kernel_half as isize;
    let k_len = kernel_data.len() as isize;
    let length_i = length_samples as isize;
    let target_len_i = target.len() as isize;
    let n0_i = n0 as isize;
    let sinc_half = ((sinc_kernel.len().saturating_sub(1)) / 2) as isize;
    let mut ki = -sinc_half;
    while ki <= sinc_half {
        let sv = sinc_kernel[(ki + sinc_half) as usize];
        if sv == 0.0 {
            ki += 1;
            continue;
        }
        let weighted = base_gain * sv;
        let base = n0_i + ki - kh;
        let mut lo = 0isize;
        if base < 0 {
            lo = -base;
        }
        let mut hi = k_len;
        if base + hi > length_i {
            hi = length_i - base;
        }
        if base + hi > target_len_i {
            hi = target_len_i - base;
        }
        if hi > lo {
            let dst_start = (base + lo) as usize;
            let src_start = lo as usize;
            let count = (hi - lo) as usize;
            if dst_start + count <= target.len() && src_start + count <= kernel_data.len() {
                add_scaled_slice(
                    &mut target[dst_start..dst_start + count],
                    &kernel_data[src_start..src_start + count],
                    weighted,
                    level,
                );
            }
        }
        ki += 1;
    }
}

// ---------------------------------------------------------------------------
// Late-tail biquad bank
// ---------------------------------------------------------------------------

struct TailLane {
    b0: f64,
    b2: f64,
    a1: f64,
    a2: f64,
    decay: f64,
    weight: f64,
    x1: f64,
    x2: f64,
    y1: f64,
    y2: f64,
    env: f64,
}

fn tail_bank_scalar(white: &[f64], bands: &[TailBand]) -> Vec<f64> {
    let mut out = vec![0.0; white.len()];
    let mut lanes: Vec<TailLane> = bands
        .iter()
        .map(|band| TailLane {
            b0: band.b0,
            b2: band.b2,
            a1: band.a1,
            a2: band.a2,
            decay: band.decay,
            weight: band.weight,
            x1: 0.0,
            x2: 0.0,
            y1: 0.0,
            y2: 0.0,
            env: 1.0,
        })
        .collect();
    for n in 0..white.len() {
        let w = white[n];
        let mut sum = 0.0;
        for lane in &mut lanes {
            let y = lane.b0 * w + lane.b2 * lane.x2 - lane.a1 * lane.y1 - lane.a2 * lane.y2;
            sum += y * lane.env * lane.weight;
            lane.env *= lane.decay;
            lane.x2 = lane.x1;
            lane.x1 = w;
            lane.y2 = lane.y1;
            lane.y1 = y;
        }
        out[n] = sum;
    }
    out
}

#[cfg(target_arch = "x86_64")]
#[target_feature(enable = "avx2")]
unsafe fn tail_bank_avx2(white: &[f64], bands: &[TailBand], out: &mut [f64]) {
    use std::arch::x86_64::*;

    let band_count = bands.len();
    let count = white.len().min(out.len());
    let mut start = 0usize;
    while start < band_count {
        let group_len = (band_count - start).min(4);
        let mut b0 = [0.0f64; 4];
        let mut b2 = [0.0f64; 4];
        let mut a1 = [0.0f64; 4];
        let mut a2 = [0.0f64; 4];
        let mut decay = [1.0f64; 4];
        let mut weight = [0.0f64; 4];
        for i in 0..group_len {
            let band = &bands[start + i];
            b0[i] = band.b0;
            b2[i] = band.b2;
            a1[i] = band.a1;
            a2[i] = band.a2;
            decay[i] = band.decay;
            weight[i] = band.weight;
        }
        let b0v = _mm256_loadu_pd(b0.as_ptr());
        let b2v = _mm256_loadu_pd(b2.as_ptr());
        let a1v = _mm256_loadu_pd(a1.as_ptr());
        let a2v = _mm256_loadu_pd(a2.as_ptr());
        let decayv = _mm256_loadu_pd(decay.as_ptr());
        let weightv = _mm256_loadu_pd(weight.as_ptr());
        let mut envv = _mm256_set1_pd(1.0);
        let mut x1v = _mm256_setzero_pd();
        let mut x2v = _mm256_setzero_pd();
        let mut y1v = _mm256_setzero_pd();
        let mut y2v = _mm256_setzero_pd();
        let mut lanes = [0.0f64; 4];
        let out_ptr = out.as_mut_ptr();
        let white_ptr = white.as_ptr();
        let mut n = 0usize;
        while n < count {
            let w = *white_ptr.add(n);
            let wv = _mm256_set1_pd(w);
            let mut y = _mm256_add_pd(_mm256_mul_pd(b0v, wv), _mm256_mul_pd(b2v, x2v));
            y = _mm256_sub_pd(y, _mm256_mul_pd(a1v, y1v));
            y = _mm256_sub_pd(y, _mm256_mul_pd(a2v, y2v));
            let contrib = _mm256_mul_pd(_mm256_mul_pd(y, envv), weightv);
            _mm256_storeu_pd(lanes.as_mut_ptr(), contrib);
            let mut acc = if start == 0 { 0.0 } else { *out_ptr.add(n) };
            for lane in lanes.iter().take(group_len) {
                acc += *lane;
            }
            *out_ptr.add(n) = acc;
            envv = _mm256_mul_pd(envv, decayv);
            x2v = x1v;
            x1v = wv;
            y2v = y1v;
            y1v = y;
            n += 1;
        }
        start += 4;
    }
}

#[cfg(target_arch = "x86_64")]
#[target_feature(enable = "avx512f")]
unsafe fn tail_bank_avx512(white: &[f64], bands: &[TailBand], out: &mut [f64]) {
    use std::arch::x86_64::*;

    let band_count = bands.len();
    let count = white.len().min(out.len());
    let mut start = 0usize;
    while start < band_count {
        let group_len = (band_count - start).min(8);
        let mut b0 = [0.0f64; 8];
        let mut b2 = [0.0f64; 8];
        let mut a1 = [0.0f64; 8];
        let mut a2 = [0.0f64; 8];
        let mut decay = [1.0f64; 8];
        let mut weight = [0.0f64; 8];
        for i in 0..group_len {
            let band = &bands[start + i];
            b0[i] = band.b0;
            b2[i] = band.b2;
            a1[i] = band.a1;
            a2[i] = band.a2;
            decay[i] = band.decay;
            weight[i] = band.weight;
        }
        let b0v = _mm512_loadu_pd(b0.as_ptr());
        let b2v = _mm512_loadu_pd(b2.as_ptr());
        let a1v = _mm512_loadu_pd(a1.as_ptr());
        let a2v = _mm512_loadu_pd(a2.as_ptr());
        let decayv = _mm512_loadu_pd(decay.as_ptr());
        let weightv = _mm512_loadu_pd(weight.as_ptr());
        let mut envv = _mm512_set1_pd(1.0);
        let mut x1v = _mm512_setzero_pd();
        let mut x2v = _mm512_setzero_pd();
        let mut y1v = _mm512_setzero_pd();
        let mut y2v = _mm512_setzero_pd();
        let mut lanes = [0.0f64; 8];
        let out_ptr = out.as_mut_ptr();
        let white_ptr = white.as_ptr();
        let mut n = 0usize;
        while n < count {
            let w = *white_ptr.add(n);
            let wv = _mm512_set1_pd(w);
            let mut y = _mm512_add_pd(_mm512_mul_pd(b0v, wv), _mm512_mul_pd(b2v, x2v));
            y = _mm512_sub_pd(y, _mm512_mul_pd(a1v, y1v));
            y = _mm512_sub_pd(y, _mm512_mul_pd(a2v, y2v));
            let contrib = _mm512_mul_pd(_mm512_mul_pd(y, envv), weightv);
            _mm512_storeu_pd(lanes.as_mut_ptr(), contrib);
            let mut acc = if start == 0 { 0.0 } else { *out_ptr.add(n) };
            for lane in lanes.iter().take(group_len) {
                acc += *lane;
            }
            *out_ptr.add(n) = acc;
            envv = _mm512_mul_pd(envv, decayv);
            x2v = x1v;
            x1v = wv;
            y2v = y1v;
            y1v = y;
            n += 1;
        }
        start += 8;
    }
}

pub fn tail_bank_filter(white: &[f64], bands: &[TailBand]) -> Vec<f64> {
    tail_bank_filter_at(white, bands, active_level())
}

fn tail_bank_filter_at(white: &[f64], bands: &[TailBand], level: SimdLevel) -> Vec<f64> {
    #[cfg(target_arch = "x86_64")]
    match level {
        SimdLevel::Avx512 => {
            let mut out = vec![0.0; white.len()];
            unsafe { tail_bank_avx512(white, bands, &mut out) };
            return out;
        }
        SimdLevel::Avx2 => {
            let mut out = vec![0.0; white.len()];
            unsafe { tail_bank_avx2(white, bands, &mut out) };
            return out;
        }
        SimdLevel::Scalar => {}
    }
    let _ = level;
    tail_bank_scalar(white, bands)
}

// ---------------------------------------------------------------------------
// Complex FFT with cached twiddle tables
// ---------------------------------------------------------------------------

struct TwiddleTable {
    re: Vec<f64>,
    im: Vec<f64>,
}

thread_local! {
    static TWIDDLE_CACHE: RefCell<HashMap<usize, Rc<TwiddleTable>>> = RefCell::new(HashMap::new());
}

fn build_twiddle_table(size: usize) -> TwiddleTable {
    let len = size.saturating_sub(1);
    let mut re = vec![0.0; len];
    let mut im = vec![0.0; len];
    if size <= 1 {
        return TwiddleTable { re, im };
    }
    let half_max = size / 2;
    let base_off = half_max - 1;
    re[base_off] = 1.0;
    im[base_off] = 0.0;
    let angle_step = -2.0 * std::f64::consts::PI / size as f64;
    for j in 1..half_max {
        let (sin, cos) = (angle_step * j as f64).sin_cos();
        re[base_off + j] = cos;
        im[base_off + j] = sin;
    }
    let mut half = 1usize;
    while half < half_max {
        let off = half - 1;
        let step = size / (2 * half);
        let mut j = 0usize;
        while j < half {
            let source = base_off + j * step;
            re[off + j] = re[source];
            im[off + j] = im[source];
            j += 1;
        }
        half <<= 1;
    }
    TwiddleTable { re, im }
}

fn twiddle_table(size: usize) -> Rc<TwiddleTable> {
    TWIDDLE_CACHE.with(|cache| {
        let existing = cache.borrow().get(&size).cloned();
        if let Some(table) = existing {
            return table;
        }
        let table = Rc::new(build_twiddle_table(size));
        cache.borrow_mut().insert(size, table.clone());
        table
    })
}

fn fft_forward_scalar(real: &mut [f64], imag: &mut [f64], table: &TwiddleTable) {
    let n = real.len();
    let mut length = n;
    while length >= 2 {
        let half = length >> 1;
        let off = half - 1;
        let mut start = 0usize;
        while start < n {
            let mut k = 0usize;
            while k < half {
                let wr = table.re[off + k];
                let wi = table.im[off + k];
                let ur = real[start + k];
                let ui = imag[start + k];
                let vr = real[start + half + k];
                let vi = imag[start + half + k];
                let dif_re = ur - vr;
                let dif_im = ui - vi;
                real[start + k] = ur + vr;
                imag[start + k] = ui + vi;
                real[start + half + k] = dif_re * wr - dif_im * wi;
                imag[start + half + k] = dif_re * wi + dif_im * wr;
                k += 1;
            }
            start += length;
        }
        length >>= 1;
    }
}

fn fft_inverse_scalar(real: &mut [f64], imag: &mut [f64], table: &TwiddleTable) {
    let n = real.len();
    let mut length = 2usize;
    while length <= n {
        let half = length >> 1;
        let off = half - 1;
        let mut start = 0usize;
        while start < n {
            let mut k = 0usize;
            while k < half {
                let wr = table.re[off + k];
                let wi = -table.im[off + k];
                let ur = real[start + k];
                let ui = imag[start + k];
                let vr = real[start + half + k];
                let vi = imag[start + half + k];
                let v_re = vr * wr - vi * wi;
                let v_im = vr * wi + vi * wr;
                real[start + k] = ur + v_re;
                imag[start + k] = ui + v_im;
                real[start + half + k] = ur - v_re;
                imag[start + half + k] = ui - v_im;
                k += 1;
            }
            start += length;
        }
        length <<= 1;
    }
    let scale = 1.0 / n as f64;
    for i in 0..n {
        real[i] *= scale;
        imag[i] *= scale;
    }
}

#[cfg(target_arch = "x86_64")]
#[target_feature(enable = "avx2")]
unsafe fn fft_forward_avx2(real: &mut [f64], imag: &mut [f64], table: &TwiddleTable) {
    use std::arch::x86_64::*;

    let n = real.len();
    let rp = real.as_mut_ptr();
    let ip = imag.as_mut_ptr();
    let tre = table.re.as_ptr();
    let tim = table.im.as_ptr();
    let mut length = n;
    while length >= 2 {
        let half = length >> 1;
        let off = half - 1;
        let mut start = 0usize;
        while start < n {
            let mut k = 0usize;
            if half >= 4 {
                while k + 4 <= half {
                    let wr = _mm256_loadu_pd(tre.add(off + k));
                    let wi = _mm256_loadu_pd(tim.add(off + k));
                    let ur = _mm256_loadu_pd(rp.add(start + k));
                    let ui = _mm256_loadu_pd(ip.add(start + k));
                    let vr = _mm256_loadu_pd(rp.add(start + half + k));
                    let vi = _mm256_loadu_pd(ip.add(start + half + k));
                    let dif_re = _mm256_sub_pd(ur, vr);
                    let dif_im = _mm256_sub_pd(ui, vi);
                    _mm256_storeu_pd(rp.add(start + k), _mm256_add_pd(ur, vr));
                    _mm256_storeu_pd(ip.add(start + k), _mm256_add_pd(ui, vi));
                    _mm256_storeu_pd(
                        rp.add(start + half + k),
                        _mm256_sub_pd(_mm256_mul_pd(dif_re, wr), _mm256_mul_pd(dif_im, wi)),
                    );
                    _mm256_storeu_pd(
                        ip.add(start + half + k),
                        _mm256_add_pd(_mm256_mul_pd(dif_re, wi), _mm256_mul_pd(dif_im, wr)),
                    );
                    k += 4;
                }
            }
            while k < half {
                let wr = *tre.add(off + k);
                let wi = *tim.add(off + k);
                let ur = *rp.add(start + k);
                let ui = *ip.add(start + k);
                let vr = *rp.add(start + half + k);
                let vi = *ip.add(start + half + k);
                let dif_re = ur - vr;
                let dif_im = ui - vi;
                *rp.add(start + k) = ur + vr;
                *ip.add(start + k) = ui + vi;
                *rp.add(start + half + k) = dif_re * wr - dif_im * wi;
                *ip.add(start + half + k) = dif_re * wi + dif_im * wr;
                k += 1;
            }
            start += length;
        }
        length >>= 1;
    }
}

#[cfg(target_arch = "x86_64")]
#[target_feature(enable = "avx512f")]
unsafe fn fft_forward_avx512(real: &mut [f64], imag: &mut [f64], table: &TwiddleTable) {
    use std::arch::x86_64::*;

    let n = real.len();
    let rp = real.as_mut_ptr();
    let ip = imag.as_mut_ptr();
    let tre = table.re.as_ptr();
    let tim = table.im.as_ptr();
    let mut length = n;
    while length >= 2 {
        let half = length >> 1;
        let off = half - 1;
        let mut start = 0usize;
        while start < n {
            let mut k = 0usize;
            if half >= 8 {
                while k + 8 <= half {
                    let wr = _mm512_loadu_pd(tre.add(off + k));
                    let wi = _mm512_loadu_pd(tim.add(off + k));
                    let ur = _mm512_loadu_pd(rp.add(start + k));
                    let ui = _mm512_loadu_pd(ip.add(start + k));
                    let vr = _mm512_loadu_pd(rp.add(start + half + k));
                    let vi = _mm512_loadu_pd(ip.add(start + half + k));
                    let dif_re = _mm512_sub_pd(ur, vr);
                    let dif_im = _mm512_sub_pd(ui, vi);
                    _mm512_storeu_pd(rp.add(start + k), _mm512_add_pd(ur, vr));
                    _mm512_storeu_pd(ip.add(start + k), _mm512_add_pd(ui, vi));
                    _mm512_storeu_pd(
                        rp.add(start + half + k),
                        _mm512_sub_pd(_mm512_mul_pd(dif_re, wr), _mm512_mul_pd(dif_im, wi)),
                    );
                    _mm512_storeu_pd(
                        ip.add(start + half + k),
                        _mm512_add_pd(_mm512_mul_pd(dif_re, wi), _mm512_mul_pd(dif_im, wr)),
                    );
                    k += 8;
                }
            }
            while k < half {
                let wr = *tre.add(off + k);
                let wi = *tim.add(off + k);
                let ur = *rp.add(start + k);
                let ui = *ip.add(start + k);
                let vr = *rp.add(start + half + k);
                let vi = *ip.add(start + half + k);
                let dif_re = ur - vr;
                let dif_im = ui - vi;
                *rp.add(start + k) = ur + vr;
                *ip.add(start + k) = ui + vi;
                *rp.add(start + half + k) = dif_re * wr - dif_im * wi;
                *ip.add(start + half + k) = dif_re * wi + dif_im * wr;
                k += 1;
            }
            start += length;
        }
        length >>= 1;
    }
}

#[cfg(target_arch = "x86_64")]
#[target_feature(enable = "avx2")]
unsafe fn fft_inverse_avx2(real: &mut [f64], imag: &mut [f64], table: &TwiddleTable) {
    use std::arch::x86_64::*;

    let n = real.len();
    let rp = real.as_mut_ptr();
    let ip = imag.as_mut_ptr();
    let tre = table.re.as_ptr();
    let tim = table.im.as_ptr();
    let minus_one = _mm256_set1_pd(-1.0);
    let mut length = 2usize;
    while length <= n {
        let half = length >> 1;
        let off = half - 1;
        let mut start = 0usize;
        while start < n {
            let mut k = 0usize;
            if half >= 4 {
                while k + 4 <= half {
                    let wr = _mm256_loadu_pd(tre.add(off + k));
                    let wi = _mm256_mul_pd(_mm256_loadu_pd(tim.add(off + k)), minus_one);
                    let ur = _mm256_loadu_pd(rp.add(start + k));
                    let ui = _mm256_loadu_pd(ip.add(start + k));
                    let vr = _mm256_loadu_pd(rp.add(start + half + k));
                    let vi = _mm256_loadu_pd(ip.add(start + half + k));
                    let v_re = _mm256_sub_pd(_mm256_mul_pd(vr, wr), _mm256_mul_pd(vi, wi));
                    let v_im = _mm256_add_pd(_mm256_mul_pd(vr, wi), _mm256_mul_pd(vi, wr));
                    _mm256_storeu_pd(rp.add(start + k), _mm256_add_pd(ur, v_re));
                    _mm256_storeu_pd(ip.add(start + k), _mm256_add_pd(ui, v_im));
                    _mm256_storeu_pd(rp.add(start + half + k), _mm256_sub_pd(ur, v_re));
                    _mm256_storeu_pd(ip.add(start + half + k), _mm256_sub_pd(ui, v_im));
                    k += 4;
                }
            }
            while k < half {
                let wr = *tre.add(off + k);
                let wi = -*tim.add(off + k);
                let ur = *rp.add(start + k);
                let ui = *ip.add(start + k);
                let vr = *rp.add(start + half + k);
                let vi = *ip.add(start + half + k);
                let v_re = vr * wr - vi * wi;
                let v_im = vr * wi + vi * wr;
                *rp.add(start + k) = ur + v_re;
                *ip.add(start + k) = ui + v_im;
                *rp.add(start + half + k) = ur - v_re;
                *ip.add(start + half + k) = ui - v_im;
                k += 1;
            }
            start += length;
        }
        length <<= 1;
    }
    let scale = 1.0 / n as f64;
    let sv = _mm256_set1_pd(scale);
    let mut i = 0usize;
    while i + 4 <= n {
        _mm256_storeu_pd(rp.add(i), _mm256_mul_pd(_mm256_loadu_pd(rp.add(i)), sv));
        _mm256_storeu_pd(ip.add(i), _mm256_mul_pd(_mm256_loadu_pd(ip.add(i)), sv));
        i += 4;
    }
    while i < n {
        *rp.add(i) *= scale;
        *ip.add(i) *= scale;
        i += 1;
    }
}

#[cfg(target_arch = "x86_64")]
#[target_feature(enable = "avx512f")]
unsafe fn fft_inverse_avx512(real: &mut [f64], imag: &mut [f64], table: &TwiddleTable) {
    use std::arch::x86_64::*;

    let n = real.len();
    let rp = real.as_mut_ptr();
    let ip = imag.as_mut_ptr();
    let tre = table.re.as_ptr();
    let tim = table.im.as_ptr();
    let minus_one = _mm512_set1_pd(-1.0);
    let mut length = 2usize;
    while length <= n {
        let half = length >> 1;
        let off = half - 1;
        let mut start = 0usize;
        while start < n {
            let mut k = 0usize;
            if half >= 8 {
                while k + 8 <= half {
                    let wr = _mm512_loadu_pd(tre.add(off + k));
                    let wi = _mm512_mul_pd(_mm512_loadu_pd(tim.add(off + k)), minus_one);
                    let ur = _mm512_loadu_pd(rp.add(start + k));
                    let ui = _mm512_loadu_pd(ip.add(start + k));
                    let vr = _mm512_loadu_pd(rp.add(start + half + k));
                    let vi = _mm512_loadu_pd(ip.add(start + half + k));
                    let v_re = _mm512_sub_pd(_mm512_mul_pd(vr, wr), _mm512_mul_pd(vi, wi));
                    let v_im = _mm512_add_pd(_mm512_mul_pd(vr, wi), _mm512_mul_pd(vi, wr));
                    _mm512_storeu_pd(rp.add(start + k), _mm512_add_pd(ur, v_re));
                    _mm512_storeu_pd(ip.add(start + k), _mm512_add_pd(ui, v_im));
                    _mm512_storeu_pd(rp.add(start + half + k), _mm512_sub_pd(ur, v_re));
                    _mm512_storeu_pd(ip.add(start + half + k), _mm512_sub_pd(ui, v_im));
                    k += 8;
                }
            }
            while k < half {
                let wr = *tre.add(off + k);
                let wi = -*tim.add(off + k);
                let ur = *rp.add(start + k);
                let ui = *ip.add(start + k);
                let vr = *rp.add(start + half + k);
                let vi = *ip.add(start + half + k);
                let v_re = vr * wr - vi * wi;
                let v_im = vr * wi + vi * wr;
                *rp.add(start + k) = ur + v_re;
                *ip.add(start + k) = ui + v_im;
                *rp.add(start + half + k) = ur - v_re;
                *ip.add(start + half + k) = ui - v_im;
                k += 1;
            }
            start += length;
        }
        length <<= 1;
    }
    let scale = 1.0 / n as f64;
    let sv = _mm512_set1_pd(scale);
    let mut i = 0usize;
    while i + 8 <= n {
        _mm512_storeu_pd(rp.add(i), _mm512_mul_pd(_mm512_loadu_pd(rp.add(i)), sv));
        _mm512_storeu_pd(ip.add(i), _mm512_mul_pd(_mm512_loadu_pd(ip.add(i)), sv));
        i += 8;
    }
    while i < n {
        *rp.add(i) *= scale;
        *ip.add(i) *= scale;
        i += 1;
    }
}

pub fn fft_forward(real: &mut [f64], imag: &mut [f64]) {
    fft_forward_at(real, imag, active_level())
}

fn fft_forward_at(real: &mut [f64], imag: &mut [f64], level: SimdLevel) {
    let n = real.len().min(imag.len());
    if n <= 1 || n.next_power_of_two() != n {
        return;
    }
    let real = &mut real[..n];
    let imag = &mut imag[..n];
    let table = twiddle_table(n);
    #[cfg(target_arch = "x86_64")]
    match level {
        SimdLevel::Avx512 => {
            unsafe { fft_forward_avx512(real, imag, &table) };
            return;
        }
        SimdLevel::Avx2 => {
            unsafe { fft_forward_avx2(real, imag, &table) };
            return;
        }
        SimdLevel::Scalar => {}
    }
    let _ = level;
    fft_forward_scalar(real, imag, &table);
}

pub fn fft_inverse(real: &mut [f64], imag: &mut [f64]) {
    fft_inverse_at(real, imag, active_level())
}

fn fft_inverse_at(real: &mut [f64], imag: &mut [f64], level: SimdLevel) {
    let n = real.len().min(imag.len());
    if n <= 1 || n.next_power_of_two() != n {
        return;
    }
    let real = &mut real[..n];
    let imag = &mut imag[..n];
    let table = twiddle_table(n);
    #[cfg(target_arch = "x86_64")]
    match level {
        SimdLevel::Avx512 => {
            unsafe { fft_inverse_avx512(real, imag, &table) };
            return;
        }
        SimdLevel::Avx2 => {
            unsafe { fft_inverse_avx2(real, imag, &table) };
            return;
        }
        SimdLevel::Scalar => {}
    }
    let _ = level;
    fft_inverse_scalar(real, imag, &table);
}

pub fn complex_multiply_in_place(ar: &mut [f64], ai: &mut [f64], br: &[f64], bi: &[f64]) {
    complex_multiply_in_place_at(ar, ai, br, bi, active_level())
}

fn complex_multiply_in_place_at(
    ar: &mut [f64],
    ai: &mut [f64],
    br: &[f64],
    bi: &[f64],
    level: SimdLevel,
) {
    let len = ar.len().min(ai.len()).min(br.len()).min(bi.len());
    #[cfg(target_arch = "x86_64")]
    match level {
        SimdLevel::Avx512 => {
            unsafe { complex_multiply_avx512(ar, ai, br, bi, len) };
            return;
        }
        SimdLevel::Avx2 => {
            unsafe { complex_multiply_avx2(ar, ai, br, bi, len) };
            return;
        }
        SimdLevel::Scalar => {}
    }
    let _ = level;
    for i in 0..len {
        let xr = ar[i];
        let xi = ai[i];
        let yr = br[i];
        let yi = bi[i];
        ar[i] = xr * yr - xi * yi;
        ai[i] = xr * yi + xi * yr;
    }
}

#[cfg(target_arch = "x86_64")]
#[target_feature(enable = "avx2")]
unsafe fn complex_multiply_avx2(
    ar: &mut [f64],
    ai: &mut [f64],
    br: &[f64],
    bi: &[f64],
    len: usize,
) {
    use std::arch::x86_64::*;

    let ap_r = ar.as_mut_ptr();
    let ap_i = ai.as_mut_ptr();
    let bp_r = br.as_ptr();
    let bp_i = bi.as_ptr();
    let mut i = 0usize;
    while i + 4 <= len {
        let xr = _mm256_loadu_pd(ap_r.add(i));
        let xi = _mm256_loadu_pd(ap_i.add(i));
        let yr = _mm256_loadu_pd(bp_r.add(i));
        let yi = _mm256_loadu_pd(bp_i.add(i));
        let rr = _mm256_sub_pd(_mm256_mul_pd(xr, yr), _mm256_mul_pd(xi, yi));
        let ri = _mm256_add_pd(_mm256_mul_pd(xr, yi), _mm256_mul_pd(xi, yr));
        _mm256_storeu_pd(ap_r.add(i), rr);
        _mm256_storeu_pd(ap_i.add(i), ri);
        i += 4;
    }
    while i < len {
        let xr = *ap_r.add(i);
        let xi = *ap_i.add(i);
        let yr = *bp_r.add(i);
        let yi = *bp_i.add(i);
        *ap_r.add(i) = xr * yr - xi * yi;
        *ap_i.add(i) = xr * yi + xi * yr;
        i += 1;
    }
}

#[cfg(target_arch = "x86_64")]
#[target_feature(enable = "avx512f")]
unsafe fn complex_multiply_avx512(
    ar: &mut [f64],
    ai: &mut [f64],
    br: &[f64],
    bi: &[f64],
    len: usize,
) {
    use std::arch::x86_64::*;

    let ap_r = ar.as_mut_ptr();
    let ap_i = ai.as_mut_ptr();
    let bp_r = br.as_ptr();
    let bp_i = bi.as_ptr();
    let mut i = 0usize;
    while i + 8 <= len {
        let xr = _mm512_loadu_pd(ap_r.add(i));
        let xi = _mm512_loadu_pd(ap_i.add(i));
        let yr = _mm512_loadu_pd(bp_r.add(i));
        let yi = _mm512_loadu_pd(bp_i.add(i));
        let rr = _mm512_sub_pd(_mm512_mul_pd(xr, yr), _mm512_mul_pd(xi, yi));
        let ri = _mm512_add_pd(_mm512_mul_pd(xr, yi), _mm512_mul_pd(xi, yr));
        _mm512_storeu_pd(ap_r.add(i), rr);
        _mm512_storeu_pd(ap_i.add(i), ri);
        i += 8;
    }
    while i < len {
        let xr = *ap_r.add(i);
        let xi = *ap_i.add(i);
        let yr = *bp_r.add(i);
        let yi = *bp_i.add(i);
        *ap_r.add(i) = xr * yr - xi * yi;
        *ap_i.add(i) = xr * yi + xi * yr;
        i += 1;
    }
}

/// Magnitudes at the stride-2 DIF output positions. `result[q]` is the
/// magnitude of natural bin `bitrev(q)` for `q < n / 2`; `result[n / 2]` is
/// the Nyquist bin magnitude stored at output position `1`.
pub fn magnitudes_dif_order(real: &[f64], imag: &[f64]) -> Vec<f64> {
    #[cfg(target_arch = "x86_64")]
    if active_level() == SimdLevel::Avx512 {
        return unsafe { magnitudes_dif_order_avx512(real, imag) };
    }
    magnitudes_dif_order_scalar(real, imag)
}

fn magnitudes_dif_order_scalar(real: &[f64], imag: &[f64]) -> Vec<f64> {
    let n = real.len().min(imag.len());
    if n == 0 {
        return Vec::new();
    }
    if n == 1 {
        let re = real[0];
        let im = imag[0];
        return vec![(re * re + im * im).sqrt()];
    }
    let half = n >> 1;
    let mut out = vec![0.0; half + 1];
    for q in 0..half {
        let p = q << 1;
        let re = real[p];
        let im = imag[p];
        out[q] = (re * re + im * im).sqrt();
    }
    let re = real[1];
    let im = imag[1];
    out[half] = (re * re + im * im).sqrt();
    out
}

#[cfg(target_arch = "x86_64")]
#[target_feature(enable = "avx512f")]
unsafe fn magnitudes_dif_order_avx512(real: &[f64], imag: &[f64]) -> Vec<f64> {
    use std::arch::x86_64::*;

    let n = real.len().min(imag.len());
    if n <= 1 {
        return magnitudes_dif_order_scalar(real, imag);
    }
    let half = n >> 1;
    let mut out = vec![0.0; half + 1];
    let rp = real.as_ptr();
    let ip = imag.as_ptr();
    let op = out.as_mut_ptr();
    let idx = _mm512_setr_epi64(0, 2, 4, 6, 8, 10, 12, 14);
    let mut q = 0usize;
    while q + 8 <= half {
        let p = q << 1;
        let r0 = _mm512_loadu_pd(rp.add(p));
        let r1 = _mm512_loadu_pd(rp.add(p + 8));
        let re = _mm512_permutex2var_pd(r0, idx, r1);
        let i0 = _mm512_loadu_pd(ip.add(p));
        let i1 = _mm512_loadu_pd(ip.add(p + 8));
        let im = _mm512_permutex2var_pd(i0, idx, i1);
        let square = _mm512_add_pd(_mm512_mul_pd(re, re), _mm512_mul_pd(im, im));
        _mm512_storeu_pd(op.add(q), _mm512_sqrt_pd(square));
        q += 8;
    }
    while q < half {
        let p = q << 1;
        let re = *rp.add(p);
        let im = *ip.add(p);
        *op.add(q) = (re * re + im * im).sqrt();
        q += 1;
    }
    let re = *rp.add(1);
    let im = *ip.add(1);
    *op.add(half) = (re * re + im * im).sqrt();
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    fn available_levels() -> Vec<SimdLevel> {
        let mut levels = vec![SimdLevel::Scalar];
        #[cfg(target_arch = "x86_64")]
        {
            if is_x86_feature_detected!("avx2") {
                levels.push(SimdLevel::Avx2);
            }
            if is_x86_feature_detected!("avx512f") {
                levels.push(SimdLevel::Avx512);
            }
        }
        levels
    }

    struct Lcg(u64);

    impl Lcg {
        fn next(&mut self) -> f64 {
            self.0 = self.0.wrapping_mul(6364136223846793005).wrapping_add(1442695040888963407);
            ((self.0 >> 11) as f64) / ((1u64 << 53) as f64) * 2.0 - 1.0
        }
    }

    fn assert_same(label: &str, reference: &[f64], value: &[f64]) {
        assert_eq!(reference.len(), value.len(), "{} length", label);
        for (index, (a, b)) in reference.iter().zip(value.iter()).enumerate() {
            assert!(
                a.to_bits() == b.to_bits(),
                "{} mismatch at {}: {:?} vs {:?}",
                label,
                index,
                a,
                b
            );
        }
    }

    #[test]
    fn zero_phase_fir_levels_are_bit_identical() {
        let levels = available_levels();
        let mut rng = Lcg(0x1234_5678);
        for &len in &[0usize, 1, 5, 17, 63, 193, 1021] {
            for &half in &[0usize, 1, 3, 12, 32] {
                let input: Vec<f64> = (0..len).map(|_| rng.next()).collect();
                let data: Vec<f64> = (0..half * 2 + 1).map(|_| rng.next()).collect();
                let reference = zero_phase_fir_at(&input, half, &data, SimdLevel::Scalar);
                for &level in &levels {
                    let value = zero_phase_fir_at(&input, half, &data, level);
                    assert_same("zero_phase_fir", &reference, &value);
                }
            }
        }
    }

    #[test]
    fn early_path_accumulation_levels_are_bit_identical() {
        let levels = available_levels();
        let mut rng = Lcg(0x9abc_def0);
        let sinc: Vec<f64> = (0..11).map(|i| if i == 5 { 1.0 } else { rng.next() * 0.1 }).collect();
        for &(len, n0, kh) in &[
            (200usize, 0usize, 0usize),
            (200, 0, 4),
            (200, 1, 12),
            (200, 40, 12),
            (200, 193, 12),
            (17, 3, 8),
            (200, 250, 12),
        ] {
            let k_len = kh * 2 + 1;
            let kernel: Vec<f64> = (0..k_len).map(|_| rng.next()).collect();
            let initial: Vec<f64> = (0..len).map(|_| rng.next()).collect();
            let mut reference = initial.clone();
            add_path_to_channel_at(&mut reference, len, n0, 1.7, kh, &kernel, &sinc, SimdLevel::Scalar);
            for &level in &levels {
                let mut value = initial.clone();
                add_path_to_channel_at(&mut value, len, n0, 1.7, kh, &kernel, &sinc, level);
                assert_same("add_path_to_channel", &reference, &value);
            }
        }
    }

    #[test]
    fn tail_bank_levels_are_bit_identical() {
        let levels = available_levels();
        let mut rng = Lcg(0x55aa_1234);
        for _bands in [1usize, 7, 10] {
            let bands: Vec<TailBand> = (0.._bands)
                .map(|_| TailBand {
                    b0: rng.next() * 0.2,
                    b2: rng.next() * 0.2,
                    a1: rng.next() * 0.5,
                    a2: rng.next() * 0.2,
                    decay: 0.99 + rng.next() * 0.005,
                    weight: rng.next().abs() + 0.1,
                })
                .collect();
            let white: Vec<f64> = (0..257).map(|_| rng.next()).collect();
            let reference = tail_bank_filter_at(&white, &bands, SimdLevel::Scalar);
            for &level in &levels {
                let value = tail_bank_filter_at(&white, &bands, level);
                assert_same("tail_bank_filter", &reference, &value);
            }
        }
    }

    fn bitrev_index(index: usize, bits: u32) -> usize {
        if bits == 0 {
            0
        } else {
            ((index as u32).reverse_bits() >> (32 - bits)) as usize
        }
    }

    #[test]
    fn complex_multiply_levels_are_bit_identical() {
        let levels = available_levels();
        let mut rng = Lcg(0xcafe_1234);
        let len = 73usize;
        let ar: Vec<f64> = (0..len).map(|_| rng.next()).collect();
        let ai: Vec<f64> = (0..len).map(|_| rng.next()).collect();
        let br: Vec<f64> = (0..len).map(|_| rng.next()).collect();
        let bi: Vec<f64> = (0..len).map(|_| rng.next()).collect();
        let mut ref_real = ar.clone();
        let mut ref_imag = ai.clone();
        complex_multiply_in_place_at(&mut ref_real, &mut ref_imag, &br, &bi, SimdLevel::Scalar);
        for &level in &levels {
            let mut value_real = ar.clone();
            let mut value_imag = ai.clone();
            complex_multiply_in_place_at(&mut value_real, &mut value_imag, &br, &bi, level);
            assert_same("complex multiply real", &ref_real, &value_real);
            assert_same("complex multiply imag", &ref_imag, &value_imag);
        }
    }

    #[test]
    fn fft_levels_are_bit_identical_and_invertible() {
        let levels = available_levels();
        let mut rng = Lcg(0x1122_3344);
        for &size in &[2usize, 4, 8, 16, 64, 256, 1024] {
            let real: Vec<f64> = (0..size).map(|_| rng.next()).collect();
            let imag: Vec<f64> = (0..size).map(|_| rng.next()).collect();
            let mut ref_real = real.clone();
            let mut ref_imag = imag.clone();
            fft_forward_at(&mut ref_real, &mut ref_imag, SimdLevel::Scalar);
            for &level in &levels {
                let mut value_real = real.clone();
                let mut value_imag = imag.clone();
                fft_forward_at(&mut value_real, &mut value_imag, level);
                assert_same("fft forward real", &ref_real, &value_real);
                assert_same("fft forward imag", &ref_imag, &value_imag);
            }
            let mut inv_real = ref_real.clone();
            let mut inv_imag = ref_imag.clone();
            fft_inverse_at(&mut inv_real, &mut inv_imag, SimdLevel::Scalar);
            for &level in &levels {
                let mut value_real = ref_real.clone();
                let mut value_imag = ref_imag.clone();
                fft_inverse_at(&mut value_real, &mut value_imag, level);
                assert_same("fft inverse real", &inv_real, &value_real);
                assert_same("fft inverse imag", &inv_imag, &value_imag);
            }
            for (index, (a, b)) in real.iter().zip(inv_real.iter()).enumerate() {
                assert!((a - b).abs() < 1e-10, "round trip mismatch at {}: {:?} vs {:?}", index, a, b);
            }
            for (a, b) in imag.iter().zip(inv_imag.iter()) {
                assert!((a - b).abs() < 1e-10, "round trip imag mismatch: {:?} vs {:?}", a, b);
            }
        }
    }

    #[test]
    fn fft_matches_naive_dft_and_magnitudes() {
        let size = 16usize;
        let bits = size.trailing_zeros();
        let mut rng = Lcg(0xfeed_beef);
        let real: Vec<f64> = (0..size).map(|_| rng.next()).collect();
        let imag: Vec<f64> = (0..size).map(|_| rng.next()).collect();
        let mut fft_real = real.clone();
        let mut fft_imag = imag.clone();
        fft_forward(&mut fft_real, &mut fft_imag);
        let mut expected_real = vec![0.0; size];
        let mut expected_imag = vec![0.0; size];
        for k in 0..size {
            let mut sum_real = 0.0;
            let mut sum_imag = 0.0;
            for n in 0..size {
                let angle = -2.0 * std::f64::consts::PI * (k * n) as f64 / size as f64;
                let (sin, cos) = angle.sin_cos();
                sum_real += real[n] * cos - imag[n] * sin;
                sum_imag += real[n] * sin + imag[n] * cos;
            }
            expected_real[k] = sum_real;
            expected_imag[k] = sum_imag;
        }
        for p in 0..size {
            let k = bitrev_index(p, bits);
            assert!((fft_real[p] - expected_real[k]).abs() < 1e-10);
            assert!((fft_imag[p] - expected_imag[k]).abs() < 1e-10);
        }
        let mags = magnitudes_dif_order(&fft_real, &fft_imag);
        assert_eq!(mags.len(), size / 2 + 1);
        for q in 0..size / 2 {
            let k = bitrev_index(q, bits - 1);
            let expected = expected_real[k].hypot(expected_imag[k]);
            assert!((mags[q] - expected).abs() <= expected.max(1.0) * 1e-12);
        }
        let nyquist = expected_real[size / 2].hypot(expected_imag[size / 2]);
        assert!((mags[size / 2] - nyquist).abs() <= nyquist.max(1.0) * 1e-12);
    }

    #[test]
    fn fft_convolution_matches_direct_convolution() {
        let mut rng = Lcg(0x2468_ace0);
        let signal: Vec<f64> = (0..23).map(|_| rng.next()).collect();
        let impulse: Vec<f64> = (0..7).map(|_| rng.next()).collect();
        let out_len = signal.len() + impulse.len() - 1;
        let mut size = 1usize;
        while size < out_len {
            size <<= 1;
        }
        let mut sr = vec![0.0; size];
        let mut si = vec![0.0; size];
        let mut hr = vec![0.0; size];
        let mut hi = vec![0.0; size];
        sr[..signal.len()].copy_from_slice(&signal);
        hr[..impulse.len()].copy_from_slice(&impulse);
        fft_forward(&mut sr, &mut si);
        fft_forward(&mut hr, &mut hi);
        complex_multiply_in_place(&mut sr, &mut si, &hr, &hi);
        fft_inverse(&mut sr, &mut si);
        for n in 0..out_len {
            let mut expected = 0.0;
            for k in 0..impulse.len() {
                if n >= k && n - k < signal.len() {
                    expected += signal[n - k] * impulse[k];
                }
            }
            assert!((sr[n] - expected).abs() < 1e-10, "conv mismatch at {}: {} vs {}", n, sr[n], expected);
            assert!(si[n].abs() < 1e-10);
        }
    }

    #[test]
    fn magnitudes_dif_order_matches_scalar() {
        let mut rng = Lcg(0x7777_1234);
        for &size in &[1usize, 2, 4, 16, 128, 1032] {
            let real: Vec<f64> = (0..size).map(|_| rng.next() * 100.0).collect();
            let imag: Vec<f64> = (0..size).map(|_| rng.next() * 100.0).collect();
            let reference = magnitudes_dif_order_scalar(&real, &imag);
            let value = magnitudes_dif_order(&real, &imag);
            assert_same("magnitudes_dif_order", &reference, &value);
        }
    }
}
