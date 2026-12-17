# EqualizerAPO SIMD benchmark report

Generated: 2026-12-16T21:48:19.300Z
Baseline: `C:\Users\ReaP\EqualizerAPO-Enhanced\build\baseline\Benchmark.exe`
Optimized: `C:\Users\ReaP\EqualizerAPO-Enhanced\build\optimized\Benchmark.exe`
Repeats: 3 (median CPU load shown, one core equivalent)

| Case | Baseline CPU % | Optimized CPU % | Speedup | Baseline load ms | Optimized load ms | Max output diff |
|---|---:|---:|---:|---:|---:|---:|
| default_install_480 | 0.160 | 0.090 | 1.78x | 7.39 | 7.26 | 0.00e+0 |
| pk10_stereo_480 | 0.110 | 0.060 | 1.83x | 0.95 | 0.85 | 0.00e+0 |
| pk100_stereo_480 | 1.150 | 0.590 | 1.95x | 3.12 | 3.00 | 0.00e+0 |
| pk1000_stereo_480 | 10.840 | 5.860 | 1.85x | 22.03 | 25.19 | 0.00e+0 |
| graphic64_stereo_480 | 0.140 | 0.070 | 2.00x | 7.21 | 6.95 | 0.00e+0 |
| mix_all_stereo_480 | 0.210 | 0.110 | 1.91x | 6.75 | 6.67 | 0.00e+0 |
| conv_short_stereo_480 | 0.120 | 0.060 | 2.00x | 6.18 | 6.10 | 0.00e+0 |
| conv_3s_stereo_480 | 0.890 | 0.140 | 6.36x | 9.15 | 12.37 | 0.00e+0 |
| conv_5s_stereo_480 | 1.390 | 0.180 | 7.72x | 10.30 | 14.60 | 0.00e+0 |
| conv_3s_stereo_960 | 0.510 | 0.130 | 3.92x | 8.66 | 13.47 | 0.00e+0 |
| conv_5s_stereo_960 | 0.800 | 0.160 | 5.00x | 10.42 | 16.17 | 0.00e+0 |
| conv_3s_8ch_480 | 6.300 | 0.810 | 7.78x | 15.22 | 22.06 | 0.00e+0 |
| pk10_8ch_480 | 0.450 | 0.160 | 2.81x | 1.16 | 1.09 | 0.00e+0 |
| iir_stereo_480 | 0.090 | 0.040 | 2.25x | 0.90 | 0.78 | 0.00e+0 |
| iir_8ch_480 | 0.350 | 0.120 | 2.92x | 1.17 | 0.88 | 0.00e+0 |

## Forced-ISA dispatch consistency (vs scalar path of optimized build)

| Case | Level | Pass | Max abs diff | Null residual dB |
|---|---|---|---:|---:|
| pk10_dispatch | sse2 | PASS | 0 | -inf (bit-exact) |
| pk10_dispatch | avx2 | PASS | 0 | -inf (bit-exact) |
| pk10_dispatch | avx512 | PASS | 0 | -inf (bit-exact) |
| iir_dispatch | sse2 | PASS | 0 | -inf (bit-exact) |
| iir_dispatch | avx2 | PASS | 0 | -inf (bit-exact) |
| iir_dispatch | avx512 | PASS | 0 | -inf (bit-exact) |
| conv3s_dispatch | sse2 | PASS | 0 | -inf (bit-exact) |
| conv3s_dispatch | avx2 | PASS | 1.4901161193847656e-8 | -136.17177505366345 |
| conv3s_dispatch | avx512 | PASS | 1.4901161193847656e-8 | -136.17177505366345 |
| loudness_dispatch | sse2 | PASS | 0 | -inf (bit-exact) |
| loudness_dispatch | avx2 | PASS | 0 | -inf (bit-exact) |
| loudness_dispatch | avx512 | PASS | 0 | -inf (bit-exact) |

## Float null tests

| Case | Input | Batch | Pass | Max abs diff | Null residual dB |
|---|---|---:|---|---:|---:|
| pk10_noise | noise_stereo_2s.wav | 480 | PASS | 0 | -inf (bit-exact) |
| pk100_noise | noise_stereo_2s.wav | 480 | PASS | 0 | -inf (bit-exact) |
| pk1000_noise | noise_stereo_2s.wav | 480 | PASS | 0 | -inf (bit-exact) |
| graphic64_noise | noise_stereo_2s.wav | 480 | PASS | 2.9802322387695312e-8 | -137.75770989508058 |
| mix_all_noise | noise_stereo_2s.wav | 480 | PASS | 3.725290298461914e-9 | -150.65240430744018 |
| conv_short_impulse | impulse_stereo_2s.wav | 480 | PASS | 0 | -inf (bit-exact) |
| conv_short_noise | noise_stereo_2s.wav | 480 | PASS | 1.1175870895385742e-8 | -137.48436443770981 |
| conv_3s_impulse | impulse_stereo_2s.wav | 480 | PASS | 1.4901161193847656e-8 | -135.9308560003741 |
| conv_3s_noise | noise_stereo_2s.wav | 480 | PASS | 2.9802322387695312e-8 | -132.0060701983206 |
| conv_5s_noise | noise_stereo_2s.wav | 480 | PASS | 1.4901161193847656e-8 | -134.90995838852035 |
| conv_3s_8ch_noise | noise_8ch_2s.wav | 480 | PASS | 4.470348358154297e-8 | -129.64604688395784 |
| pk10_noise_960 | noise_stereo_2s.wav | 960 | PASS | 0 | -inf (bit-exact) |
| conv_3s_noise_960 | noise_stereo_2s.wav | 960 | PASS | 2.9802322387695312e-8 | -132.76849845610624 |
| pk10_8ch_noise | noise_8ch_2s.wav | 480 | PASS | 0 | -inf (bit-exact) |
| pk100_8ch_noise | noise_8ch_2s.wav | 480 | PASS | 0 | -inf (bit-exact) |
| iir_stereo_noise | noise_stereo_2s.wav | 480 | PASS | 0 | -inf (bit-exact) |
| iir_8ch_noise | noise_8ch_2s.wav | 480 | PASS | 0 | -inf (bit-exact) |
