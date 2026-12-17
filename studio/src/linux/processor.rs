use crate::dsp::{self, Biquad, CurveMode, EqState, DEFAULT_SAMPLE_RATE};
use rustfft::{num_complex::Complex32 as C, Fft, FftPlanner};
use std::sync::Arc;

pub const BLOCK: usize = 512;
const N: usize = 2 * BLOCK;
type Stereo = [[f32; BLOCK]; 2];

struct Filter {
    b: Biquad,
    z1: f64,
    z2: f64,
}

pub struct Processor {
    gain: f64,
    filters: [Vec<Filter>; 2],
    stages: Vec<Convolution>,
}

impl Processor {
    pub fn new(eq: &EqState, room: Option<&[Vec<f32>; 4]>, mix: Option<f64>) -> Self {
        let mut result = Self {
            gain: 1.0,
            filters: Default::default(),
            stages: vec![],
        };
        if eq.bypass {
            return result;
        }
        result.gain = 10f64.powf(eq.preamp / 20.0);
        if eq.curve_mode == CurveMode::Clamped {
            if eq.bands.iter().any(|b| b.enabled) {
                let fir = graphic_fir(eq);
                result
                    .stages
                    .push(Convolution::new([&fir, &[], &[], &fir], 0.0));
            }
        } else {
            for band in eq.bands.iter().filter(|b| b.enabled) {
                let channels = band
                    .channel
                    .as_deref()
                    .unwrap_or("all")
                    .to_ascii_uppercase();
                for (index, filters) in result.filters.iter_mut().enumerate() {
                    if channels.split_whitespace().any(|v| {
                        v == "ALL"
                            || match index {
                                0 => matches!(v, "L" | "FL" | "1"),
                                _ => matches!(v, "R" | "FR" | "2"),
                            }
                    }) {
                        filters.push(Filter {
                            b: dsp::biquad_coefficients(band, DEFAULT_SAMPLE_RATE),
                            z1: 0.0,
                            z2: 0.0,
                        });
                    }
                }
            }
        }
        if let Some(ir) = room {
            let dry = mix.map_or(0.0, |db| 10f32.powf(db as f32 / 20.0));
            result
                .stages
                .push(Convolution::new(ir.each_ref().map(Vec::as_slice), dry));
        }
        result
    }

    pub fn process(&mut self, samples: &mut Stereo) {
        for (channel, filters) in samples.iter_mut().zip(&mut self.filters) {
            for sample in channel {
                let mut x = *sample as f64 * self.gain;
                for f in &mut *filters {
                    let y = f.b.b0 * x + f.z1;
                    f.z1 = f.b.b1 * x - f.b.a1 * y + f.z2;
                    f.z2 = f.b.b2 * x - f.b.a2 * y;
                    x = y;
                }
                *sample = x as f32;
            }
        }
        for stage in &mut self.stages {
            stage.process(samples);
        }
    }
}

// Sample the same log-frequency curve as the graph, then center the symmetric FIR.
fn graphic_fir(eq: &EqState) -> Vec<f32> {
    const SIZE: usize = 4096;
    let nodes = dsp::clamped_nodes(eq);
    let mut bins: Vec<_> = (0..SIZE)
        .map(|i| {
            let hz = i.min(SIZE - i) as f64 * DEFAULT_SAMPLE_RATE / SIZE as f64;
            C::from(10f32.powf(dsp::clamped_gain_at(&nodes, hz) as f32 / 20.0) / SIZE as f32)
        })
        .collect();
    FftPlanner::new().plan_fft_inverse(SIZE).process(&mut bins);
    bins.rotate_left(SIZE / 2);
    bins.iter().map(|v| v.re).collect()
}

// Uniform partitioned overlap-add. Reuse each input spectrum for both ears.
// Matrix order is L->L, L->R, R->L, R->R, matching the four-channel BRIR.
struct Convolution {
    forward: Arc<dyn Fft<f32>>,
    inverse: Arc<dyn Fft<f32>>,
    ir: [Vec<Vec<C>>; 4],
    history: [Vec<Vec<C>>; 2],
    pos: usize,
    tail: Stereo,
    dry: f32,
    sum: Vec<C>,
    scratch: Vec<C>,
}

impl Convolution {
    fn new(paths: [&[f32]; 4], dry: f32) -> Self {
        let mut planner = FftPlanner::new();
        let forward = planner.plan_fft_forward(N);
        let inverse = planner.plan_fft_inverse(N);
        let count = paths
            .iter()
            .map(|p| p.len())
            .max()
            .unwrap()
            .div_ceil(BLOCK)
            .max(1);
        let ir = paths.map(|path| {
            path.chunks(BLOCK)
                .map(|chunk| {
                    let mut block = vec![C::default(); N];
                    for (bin, x) in block.iter_mut().zip(chunk) {
                        bin.re = x / N as f32;
                    }
                    forward.process(&mut block);
                    block
                })
                .collect()
        });
        let scratch = vec![
            C::default();
            forward
                .get_inplace_scratch_len()
                .max(inverse.get_inplace_scratch_len())
        ];
        Self {
            forward,
            inverse,
            ir,
            history: std::array::from_fn(|_| vec![vec![C::default(); N]; count]),
            pos: 0,
            tail: [[0.0; BLOCK]; 2],
            dry,
            sum: vec![C::default(); N],
            scratch,
        }
    }

    fn process(&mut self, samples: &mut Stereo) {
        let count = self.history[0].len();
        for (history, input) in self.history.iter_mut().zip(&*samples) {
            let block = &mut history[self.pos];
            block.fill(C::default());
            for (bin, x) in block.iter_mut().zip(input) {
                bin.re = *x;
            }
            self.forward.process_with_scratch(block, &mut self.scratch);
        }
        for (ear, output) in samples.iter_mut().enumerate() {
            self.sum.fill(C::default());
            for (source, history) in self.history.iter().enumerate() {
                for (delay, kernel) in self.ir[2 * source + ear].iter().enumerate() {
                    let spectrum = &history[(self.pos + count - delay) % count];
                    for ((sum, h), x) in self.sum.iter_mut().zip(kernel).zip(spectrum) {
                        *sum += h * x;
                    }
                }
            }
            self.inverse
                .process_with_scratch(&mut self.sum, &mut self.scratch);
            for (i, y) in output.iter_mut().enumerate() {
                *y = *y * self.dry + self.sum[i].re + self.tail[ear][i];
                self.tail[ear][i] = self.sum[i + BLOCK].re;
            }
        }
        self.pos = (self.pos + 1) % count;
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::dsp::Band;

    #[test]
    fn stereo_gain_filter_and_bypass() {
        let mut band = Band::new("PK", 1000.0, 6.0, 1.0);
        band.channel = Some("L".into());
        let mut eq = EqState {
            preamp: -6.0,
            bands: vec![band],
            ..Default::default()
        };
        let sine = std::array::from_fn(|i| (i as f32 * std::f32::consts::TAU / 48.0).sin());
        let mut audio = [sine; 2];
        Processor::new(&eq, None, None).process(&mut audio);
        assert!((audio[0][492] - 1.0).abs() < 0.001);
        assert!((audio[1][492] - 0.5012).abs() < 0.001);
        eq.bypass = true;
        let original = audio;
        Processor::new(&eq, Some(&Default::default()), None).process(&mut audio);
        assert_eq!(audio, original);
    }

    #[test]
    fn brir_crossfeed_overlap_and_dry_mix() {
        let mut delayed = vec![0.0; BLOCK + 2];
        delayed[BLOCK + 1] = 0.25;
        let room = [vec![0.5], delayed, vec![0.2], vec![0.3]];
        let mut p = Processor::new(&EqState::default(), Some(&room), Some(0.0));
        let mut audio = [[0.0; BLOCK]; 2];
        audio[0][BLOCK - 1] = 1.0;
        audio[1][BLOCK - 1] = 0.5;
        p.process(&mut audio);
        assert!((audio[0][BLOCK - 1] - 1.6).abs() < 1e-5);
        assert!((audio[1][BLOCK - 1] - 0.65).abs() < 1e-5);
        for _ in 0..2 {
            audio = [[0.0; BLOCK]; 2];
            p.process(&mut audio);
        }
        assert!((audio[1][0] - 0.25).abs() < 1e-5);
    }

    #[test]
    fn graphic_eq_flat_gain() {
        let eq = EqState {
            curve_mode: CurveMode::Clamped,
            bands: vec![
                Band::new("PK", 20.0, -6.0, 1.0),
                Band::new("PK", 20000.0, -6.0, 1.0),
            ],
            ..Default::default()
        };
        let mut p = Processor::new(&eq, None, None);
        let mut audio = [[0.0; BLOCK]; 2];
        audio[1][0] = 1.0;
        p.process(&mut audio);
        for _ in 0..4 {
            audio = [[0.0; BLOCK]; 2];
            p.process(&mut audio);
        }
        assert!((audio[1][0] - 0.5012).abs() < 0.001);
    }
}
