<p align="center">
  <img src="assets/lyra-eq.png" alt="Lyra EQ logo" width="128" height="128">
</p>

# LyraEQ

A SIMD-optimized EqualizerAPO 1.4.2, real-time lightning fast unlimited-band EQ tool.
With highly detailed directional audio, and speaker simulation.

## Features

### Lightning fast equalizer with saveable configurations

![Lightning fast equalizer with frequency response graph and saveable configurations](assets/features/equalizer.png)

### Room simulator with virtual speakers, custom dimensions, simulated resonance for materials of floors, walls, ceiling (wood, concrete, etc)

![Room simulator with virtual speakers, custom dimensions and material controls, and room plan view](assets/features/room-simulator.png)

![Room simulator 3D view with virtual speakers, resize handles and room orientation](assets/features/room-simulator-3d.png)

## SIMD implementation summary

All sample-processing math paths now have runtime-dispatched SIMD fast paths with scalar fallbacks:

- AVX2+FMA / AVX-512F complex frequency-domain MAC and split/gather/clear for partitioned convolution, plus repaired tail-bin coverage.
- Adaptive `HConvDual` hybrid partitioning for long room impulse responses (3 s / 5 s room IRs): long block `M * S` is chosen from `M = sqrt(H / (2S))`, while short IRs and the 16384-tap Graphic EQ FIR use the single-stage SIMD path. Full blocks run directly in place; staging is only used for a trailing partial block.
- Cross-channel double-precision SIMD for biquads and arbitrary-order IIR; shared loudness-filter shelves with safe buffer-boundary coefficient updates.
- SIMD planar float kernels for Preamp, Copy mixes, stereo interleave/deinterleave, configuration crossfades, and silence detection.

Dispatch can be capped for testing with `EAPO_SIMD_LEVEL=scalar|sse2|avx2|avx512` (or `0..3`).

### Equalizer APO SIMD performance gains

![Equalizer APO SIMD performance gains](docs/equalizer-apo-simd-performance-gains.svg)

## Build

Native Equalizer APO engine:

```bat
cmd.exe /c tools\build_x64.cmd
```

`tools\build_x64.cmd` rebuilds Release x64 `Common.lib`, `Benchmark.exe` and `EqualizerAPO.dll` against workspace `deps\`. Dependencies are documented in `deps\README.md`; recorded benchmark results are in `docs/measurements.md` and `docs/measurements.json`.

Lyra EQ backend DLL, desktop app and installer:

```bat
cmd.exe /c tools\build_installer.cmd
```

The backend lives in `backend/` and builds as `LyraEQBackend.dll` (with import library `LyraEQBackend.lib`, C ABI header `backend/include/LyraEQBackend.h`, and integration notes in `backend/README.md`). The native egui frontend lives in `studio/` and links the same backend crate; `tools\build_installer.cmd` builds the DLL first, then the frontend and `LyraEQ-Setup.exe` with the DLL embedded.

## Optimized APO DLL installation status

**Installed and verified live** in `C:\Program Files\EqualizerAPO` on 2026-12-16. New `audiodg.exe` (PID 1608) started after the copy and loaded the installed `EqualizerAPO.dll`, `fftw3f.dll`, `fftw3f_threads.dll`, and `sndfile.dll` during test-tone playback; no audio-service errors occurred. Originals are backed up under `C:\Program Files\EqualizerAPO\backup-eapo-enhanced\`. Details and hashes: `docs\install-verification.md`.

To reinstall from an elevated prompt (or approve UAC):

```bat
tools\install_optimized.cmd
```

Rollback from an elevated prompt:

```bat
tools\uninstall_optimized.cmd
```

Then restart the Windows Audio service or reboot. Program Files and the Windows Audio service require elevation; the verified one-shot elevated helper is `tools\elevated_install_verify.ps1`.

## Known limits

- The convolution filter keeps a fixed internal block schedule; trailing callbacks are handled via preallocated staging, but arbitrary continuous callback-size changes are not block-adaptive.
- Long hybrid convolution increases one-time filter initialization by a few milliseconds on the config-loader thread, not in `process`.
- SIMD fast paths target x64; ARM64 builds remain scalar.
- Equalizer APO is GPLv2; modifications distributed to others must include source.
