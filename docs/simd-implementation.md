# EqualizerAPO SIMD implementation and verification

Date: 2026-12-16

## Source and artifacts

- Base source: EqualizerAPO tag `1.4.2`, commit `ca41d38cd09fe3cd9f29e40df51bbe408df65822` in `src/EqualizerAPO`.
- Implementation commits:
  - `c39b054` — runtime SIMD DSP kernels, hybrid convolution, partial-frame staging.
  - `c94188a` — loudness shelf coefficient corrections after review.
  - `5d00bd9` — Benchmark `--config` / `--float-output` flags and workspace dependency paths.
  - `058a126` — adaptive convolution partition selection, in-place full-block processing, and alias-safe `HConvDual`.
- Optimized Release x64 artifacts are staged in `build/optimized/`; frozen baseline artifacts are in `build/baseline/`. The optimized runtime is installed and verified live in `C:\Program Files\EqualizerAPO`; see `docs/install-verification.md`.

Final optimized artifact SHA-256 values:

| File | SHA-256 |
| --- | --- |
| `Benchmark.exe` | `1babb18e0ca253287c2e43efc33f514c13464741f69dd6a2725466ea7a243cf3` |
| `EqualizerAPO.dll` | `be260bb7ff4c679a1434663e313c832653eba78a2aed3f9c60ab0cb96f89c625` |
| `Common.lib` | `e9fb6b9925d8938c1ac78d0f3d4adc94889068c06b560a0fae003c4b5275cd5e` |
| `fftw3f.dll` | `90f5067dfb0642d1d1386cb9e8f4d1eead4e5fb586307c160e7f64dc6169d901` |
| `fftw3f_threads.dll` | `010e2d06fc07e86525f5c9b89a0a4e0d11a481d224f9d8514168662f7db8d762` |
| `sndfile.dll` | `4e3bd2de8e1485110eaebef8e1239471f73d608773831c323bf528e05645655e` |

## Runtime dispatch

`helpers/Simd.h` and `helpers/Simd.cpp` provide the shared runtime-dispatched kernels. `Simd.cpp` is compiled into `Common.lib` via `Common.vcxproj`.

- Cached CPUID/XGETBV detection checks OSXSAVE/XCR0 state as well as AVX2, FMA and AVX-512F CPUID bits. x86/x64 builds select SSE2, AVX2+FMA or AVX-512F; ARM64 and unsupported CPUs use scalar code.
- `EAPO_SIMD_LEVEL=scalar|sse2|avx2|avx512` (or `0..3`) caps the detected level for differential verification. Unsupported requested levels cannot exceed hardware/OS capability.
- Detection runs once; no per-sample detection, allocation or locking was added to the real-time path.
- Intrinsics are compiled by MSVC 14.44 in default x64 TUs without global `/arch` flags. Every AVX/AVX-512 kernel is called only after runtime dispatch, and scalar/portable paths remain available.

## SIMD kernels and integration

Planar float kernels use unaligned AVX-512/AVX2/SSE2 loads/stores with scalar tails:

- `scaleFloat`, `scaleCopyFloat`, `fillFloat`, `addFloat`, `addConstantFloat`, `addScaledFloat`.
- `anyAbsGreaterThanFloat`: NaN is treated as inaudible, infinity as audible, threshold comparison remains `> 1e-10` with early exit.
- `deinterleave2Float` / `interleave2Float`: contiguous-load shuffle AVX2/SSE2 kernels for stereo planar conversion; generic scalar path for other channel counts.

Filter/pipeline integration:

- `PreampFilter`: `scaleFloat`.
- `CopyFilter`: `fillFloat`, `scaleCopyFloat`, `addFloat`, `addConstantFloat`, `addScaledFloat`; assignment order and first-summand overwrite semantics preserved; `memcpy` fast paths retained.
- `BiQuadFilter`: cross-channel double-precision recursion (AVX2 4-lane, SSE2 2-lane, scalar tails), coefficients/states stay double, end-of-buffer denormal cleanup.
- `IIRFilter`: tap-major/channel-contiguous history layout and cross-channel double recursion (AVX2 4-lane, SSE2 2-lane, scalar tails), preserving tap/coefficient order and denormal cleanup.
- `LoudnessCorrectionFilter`: reuses the biquad kernel for both shelves, scales between stages, copies per channel when disabled, and publishes coefficients/attenuation/neutral flag as a complete buffer-boundary snapshot under the update critical section. `LeaveCriticalSection` is only called after a successful `TryEnterCriticalSection`; the background writer holds the lock while updating all fields.
- `FilterConfiguration`: stereo SIMD read/write; transition crossfade computes the original raised-cosine factors in 64-frame stack chunks and SIMD-blends each channel across time; counter/completion semantics unchanged.
- `EqualizerAPO::APOProcess`: silence detection uses `anyAbsGreaterThanFloat`.
- `DelayFilter`: unchanged CRT `memcpy` ring-buffer path (no arithmetic loop to vectorize).

## Convolution and large-room simulation

`libHybridConv-0.1.1/libHybridConv_eapo.cpp`:

- Fixed the `hcProcessSingle` missing-tail bug (previous SSE loop skipped `flen % 4` bins before Nyquist). All bins `0..flen` now use vector fast paths plus scalar tails.
- Complex MAC dispatch: AVX-512F (`fmsub/mul/fmadd`), AVX2+FMA, SSE2, scalar.
- Complex split/gather/clear and time-domain history/output adds use the shared planar float kernels.

`filters/ConvolutionFilter.{h,cpp}` and `filters/GraphicEQFilter.cpp`:

- Adaptive hybrid partitioned convolution using existing `HConvDual`. For frame count `F` and impulse response length `H`, the long/short block ratio is `M = round(sqrt(H / (2 * F)))`, giving long block `M * F` that minimizes the per-block complex MAC cost `2*M*F + (H - 2*M*F)/M`.
- The single-stage `HConvSingle` remains selected below a SIMD-dependent threshold (22 short frames for scalar, 28 for SSE2, 60 for AVX2/AVX-512), because it runs only one FFT stage per callback. The 0.25 s room IR and 16384-tap Graphic EQ FIR now take this fast path; 3 s/5 s room IRs use `HConvDual`.
- IR channel modulo mapping and independent per-channel filter state are preserved.
- Graphic EQ routes its fixed 16384-tap minimum-phase FIR through the same initialization helper.
- Full blocks are processed directly in place with no staging copy. Only a trailing partial block is copied through preallocated zero-padded input/output staging buffers, and only valid output frames are copied back. `HConvDual` copies the current input frame into the long input buffer before writing output, so `hcProcessDual`/`hcProcessAddDual` are safe when input and output alias.
- Touched `delete`/`delete[]` mismatches and sample-rate-mismatch file handle leak were fixed.

## Review corrections

During independent review after the initial implementation commit:

- Restored the missing factor `A` in the high-shelf `_a0HS` update numerator.
- Restored the minus sign on the `(A - 1) * cs` term in the low-shelf `_aLS[1]` update numerator.
- Added IIR, multichannel biquad, 1000-band, forced-ISA and loudness checks to the harness.
- The upstream 1.4.2 `LoudnessCorrectionFilter` baseline shows run-to-run nondeterminism around its coefficient-update lock; the optimized implementation is deterministic across repeated runs (all optimized ISA levels are bit-exact with each other). Baseline-vs-optimized loudness comparison is therefore covered via optimized forced-ISA consistency rather than strict baseline parity.

## Build

```bat
cmd.exe /c C:\Users\ReaP\EqualizerAPO-Enhanced\tools\build_x64.cmd
```

The helper builds `Common.vcxproj`, `Benchmark.vcxproj` and `EqualizerAPO.vcxproj` Release x64 into `src\EqualizerAPO\x64\Release`. Dependencies live in `deps\` and are documented in `deps\README.md`; no system-wide dependency installation is needed.

## Verification

Full report: `docs/measurements.md` / `docs/measurements.json`.

Command:

```bat
node tools\bench_compare.mjs --repeats 3 --out docs\measurements.json
```

- All 17 baseline-vs-optimized float null tests passed. PK and IIR cases were bit-exact; convolution/Graphic EQ/mix cases differed by at most `4.47e-8` absolute (worst residual `-129.6 dB`).
- All 12 forced-ISA dispatch checks passed: SSE2/AVX2/AVX-512 against the optimized scalar path. Biquad, IIR and loudness were bit-exact; 3-second convolution differed by `1.49e-8`.
- Trailing partial convolution batches (480 and 960, 123 trailing frames) for both the 0.25 s single-stage and 3 s dual-stage configurations exited cleanly, produced finite output, and matched zero-padded full-batch output bit-exactly over all valid frames.
- The Studio UI was exercised live in Chromium against `test/ui-sandbox/config.txt`: band add/numeric edit/shelf type, graph double-click/drag/wheel-Q, preamp, bypass, and preset all updated the config through the HTTP writer with no console errors; `node --test ui\tests\backend.test.mjs` is 7/7 passing.
- UI-generated 2-band and 1000-band configurations were bit-exact through baseline vs optimized Benchmark; 1000-band processing dropped from 10.99% to 5.92% one-core equivalent (1.86×), config load 30.9 ms → 20.8 ms; UI preview computes 600 points for 1000 bands in ~21 ms.

Median single-core equivalent CPU results (3 repeats, 48 kHz):

| Case | Baseline | Optimized | Speedup |
| --- | ---: | ---: | ---: |
| Default installed config, stereo 480 | 0.160% | 0.090% | 1.78× |
| 10 PK bands, stereo 480 | 0.110% | 0.060% | 1.83× |
| 100 PK bands, stereo 480 | 1.150% | 0.590% | 1.95× |
| 1000 PK bands, stereo 480 | 10.840% | 5.860% | 1.85× |
| Graphic EQ 64 points, stereo 480 | 0.140% | 0.070% | 2.00× |
| Mixed chain (PK + Copy + Delay + Convolution), stereo 480 | 0.210% | 0.110% | 1.91× |
| 0.25 s room IR, stereo 480 | 0.120% | 0.060% | 2.00× |
| 3 s room IR, stereo 480 | 0.890% | 0.140% | 6.36× |
| 5 s room IR, stereo 480 | 1.390% | 0.180% | 7.72× |
| 3 s room IR, stereo 960 | 0.510% | 0.130% | 3.92× |
| 5 s room IR, stereo 960 | 0.800% | 0.160% | 5.00× |
| 3 s room IR, 8 channels, 480 | 6.300% | 0.810% | 7.78× |
| 10 PK bands, 8 channels, 480 | 0.450% | 0.160% | 2.81× |
| IIR cascade, stereo 480 | 0.090% | 0.040% | 2.25× |
| IIR cascade, 8 channels, 480 | 0.350% | 0.120% | 2.92× |

## Notes and remaining limits

- `ConvolutionFilter` still assumes a fixed internal block for its partitioned schedule. Trailing partial callbacks are safe via zero-padded staging; arbitrary continuous changes in callback size are not sample-exact block-size adaptive.
- Hybrid long partitioning increases filter initialization time modestly (one-time FFT plan/filter precompute on the config-loader thread; ~3–5 ms extra in the measured 3 s/5 s convolution cases). This does not affect the audio callback hot path.
- The SIMD code is x64-focused for this deliverable. ARM64 paths fall back to scalar; Win32/ARM64 project configurations were not rebuilt here.
- GPLv2 applies to distributed modifications of EqualizerAPO.
