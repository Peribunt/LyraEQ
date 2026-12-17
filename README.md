<p align="center">
  <img src="assets/lyra-eq.png" alt="Lyra EQ logo" width="128" height="128">
</p>

# LyraEQ

Self-contained workspace with a SIMD-optimized EqualizerAPO 1.4.2 source tree, measured Release x64 builds, and a real-time unlimited-band EQ UI.

## Linux

Build the native Studio app with a current stable Rust toolchain, a C linker and
pkg-config. The GUI supports Wayland and X11 with OpenGL. Install your desktop's
xdg-desktop-portal backend for native file dialogs.

```sh
cd studio
cargo build --locked --release
./target/release/lyra-eq
```

### Live audio

Use PipeWire with WirePlumber and the commands `pw-cat`, `wpctl` and GNU
`stdbuf`. On Arch these come from `pipewire-audio` / `pipewire`, `wireplumber`
and `coreutils`. PulseAudio clients can use `pipewire-pulse`. A standalone
PulseAudio or ALSA setup can still run the editor and export configs.

1. Select your speakers or headphones as the default output.
2. Click **Start PipeWire EQ** in the menu bar.
3. Route individual apps to **Lyra EQ** in sound settings or select it as the
   default output. Start at low volume and reduce preamp gain for boosted bands.
4. Keep Studio open. **Bypass** passes the stereo signal through. **Stop PipeWire EQ**
   removes the virtual output. Stop and restart EQ to change the playback device.

The Linux engine processes stereo at 48 kHz. PipeWire handles device sample-rate
conversion. It uses Studio's parametric filters, a 4096-tap FIR for graphic EQ,
and four-path room convolution with optional dry mix. Changes take effect after
the editor saves. Processing adds latency, especially in graphic EQ mode.
Only audio routed to Lyra EQ is processed. Room preview uses `pw-cat` and goes
directly to the selected playback device while live EQ is running.

The Windows APO, installer and automatic updater are Windows-only. Linux uses
Studio settings directly and keeps exporting APO text and BRIR WAVs for
interchange. It does not execute arbitrary APO directives or plug-ins.
The default export is `~/.config/lyra-eq/config.txt` and the state directory is
`~/.local/share/lyra-eq/`. These respect `XDG_CONFIG_HOME` and `XDG_DATA_HOME`
or the explicit `--config` and `--data-dir` options.

Run `cargo test --locked` in `studio` for unit tests. From the repository root,
`bash tools/test_linux_audio.sh` tests signal levels, live updates and preview
in a separate PipeWire session with a null output. It requires `dbus-run-session`,
`pw-cli` and WirePlumber with the policy profile.

## Deliverables

| Path | Contents |
| --- | --- |
| `src/EqualizerAPO/` | EqualizerAPO tag 1.4.2 source with SIMD DSP kernels and hybrid convolution commits |
| `build/baseline/` | Frozen unmodified 1.4.2 x64 `Benchmark.exe`, `EqualizerAPO.dll`, dependencies |
| `build/optimized/` | Optimized x64 `Benchmark.exe`, `EqualizerAPO.dll`, runtime DLLs |
| `studio/` | Native Rust/egui Lyra EQ (no HTTP server or browser UI) |
| `LyraEQ.exe` | Prebuilt native Rust Lyra EQ executable |
| `LyraEQ-Setup.exe` | Prebuilt shipping installation wizard (Lyra EQ + optimized Equalizer APO engine + audio-device selection) |
| `installer/` | Native Rust/egui Lyra EQ setup wizard source |
| `ui/` | Lyra EQ runtime state data (`ui\data\*.json`) and native launcher |
| `tools/` | Build/install scripts and elevation verification helper |
| `docs/shipping.md` | Installer flow, payload, installed layout, uninstall behavior and build instructions |
| `docs/measurements.md` | Full baseline-vs-optimized benchmark and null/dispatch verification report |
| `docs/simd-implementation.md` | Implementation details, commits, verification notes and limits |
| `docs/room-simulation.md` | Room Simulator physics model, native implementation, workflow, persistence, and limits |
| `deps/` | Self-contained build dependencies (FFTW, libsndfile, muParserX 3.0.1, TCLAP) |

## Lyra EQ (native Rust)

```bat
launch-studio-native.cmd
```

or `LyraEQ.exe [--config <config.txt>] [--data-dir <dir>] [--no-sync] [--no-update]`. The native app uses Rust + eframe/egui and writes the Equalizer APO config, state JSON and BRIR WAV files directly — **no HTTP server, Node.js, Edge, HTML, CSS or JavaScript** is involved. Installed builds automatically check the latest GitHub release on startup and, when a newer version exists, prompt with "A new version of LyraEQ was detected. Would you like to update to the latest version?" before running the downloaded installer in silent-update mode (`--no-update` skips the check). Build/test with `cd studio && cargo test && cargo build --release`; see `studio/README.md`.

For shipping, run `LyraEQ-Setup.exe` (built by `tools\build_installer.cmd`). It is a self-contained Lyra EQ installation wizard with UAC elevation, license, install-folder and Start Menu pages, **audio-device selection** for playback and capture endpoints, optional **desktop and Start Menu shortcuts**, registry/APO registration, audio-service restart and an uninstaller. Existing legacy Equalizer APO installations are detected, upgraded to the refined engine bundled with Lyra EQ, and fully backed up (files plus registry export) to a sibling `*-legacy-backup-<timestamp>` folder before replacement; already-refined installs skip the backup. The installer preserves legacy `Uninstall.exe`/registry values and leaves the shared Equalizer APO engine available to other Equalizer APO-compatible applications, restoring legacy files on uninstall when an upgrade backup exists. See `docs/shipping.md`. The repository contains no JavaScript, CSS, or HTML UI.

Capabilities:

- Drag band handles on the 20 Hz–20 kHz graph; vertical drag changes gain, horizontal drag changes logarithmic frequency, scroll over a handle adjusts Q in PEQ mode. Multi-select filter types per band (`PK`, `LSC`, `HSC`, `LPQ`, `HPQ`, `BP`, `NO`, `AP`) with per-band Q; GEQ clamped-curve mode joins points and clamps each segment to the next point.
- Equalizer APO / Peace Equalizer curve import/export in APO notation (file or pasted text), including `Preamp`, numbered `Filter N:` lines, `Channel:` directives, `GraphicEQ`, `Include:` resolution and Peace `.peace` presets; Lossless JSON state persistence and undo/redo.
- Write history, one-click **Flatten**, saved EQ configurations dropdown, configurable graph range (±12/±24/±48 dB), presets, generated-config copy, one-time backup/restore of an existing target config.
- Ctrl+Z undoes the last EQ setting change (drag/wheel gestures and continuous edits are grouped).
- Config writer coalesces changes (~120 ms), writes atomically with retry, and Equalizer APO reloads automatically with its ~10 ms crossfade.
- Default target resolves Equalizer APO's installed `ConfigPath\config.txt`; pass `--config <file>` to target a sandbox. On first overwrite of a non-Studio file, the original is copied to `<target>.eapo-studio-backup`.
- **Room simulator:** model a rectangular room (dimensions, temperature, wall/floor/ceiling materials, reflection order/time), drag room edges/corners directly or use the 3D perspective viewport (orbit/zoom camera, rigid yaw/pitch/roll room orientation, W/D/H resize handles, and view-frustum inset) plus top-down speaker/listener dragging, inspect Sabine/Eyring RT60, absorption, reflection counts and a simplified ear-resonance curve, synthesize a stereo BRIR for native preview/WAV export (light base ear resonance plus directional front/back pinna cue, head shadow, ITD, and frequency-dependent RT60 echo tail), copy the BRIR convolution circuit snippet, or tick **Apply room circuit to all Equalizer APO audio devices** to write 4-channel per-speaker BRIR convolution (44.1/48/96/192 kHz sample-rate branches) into the active Studio config (EQ edits preserve it, room edits regenerate it, Studio bypass mutes it). State persists in `ui/data/room-state.json` and `ui/data/room-applied.json`; the applied BRIR WAVs live beside the active config (`C:\Program Files\EqualizerAPO\config\room-brir-<rate>.wav`) and are referenced relatively so audiodg/LocalService can read them. Details and limits: `docs/room-simulation.md`.

The UI's preview math mirrors `BiQuad.cpp` / `BiQuadFilterFactory.cpp`; shelf filters are emitted as `LSC`/`HSC` so the preview and the APO use identical Q semantics. Native Rust tests: `cd studio && cargo test`.

## SIMD implementation summary

All sample-processing math paths now have runtime-dispatched SIMD fast paths with scalar fallbacks:

- AVX2+FMA / AVX-512F complex frequency-domain MAC and split/gather/clear for partitioned convolution, plus repaired tail-bin coverage.
- Adaptive `HConvDual` hybrid partitioning for long room impulse responses (3 s / 5 s room IRs): long block `M * S` is chosen from `M = sqrt(H / (2S))`, while short IRs and the 16384-tap Graphic EQ FIR use the single-stage SIMD path. Full blocks run directly in place; staging is only used for a trailing partial block.
- Cross-channel double-precision SIMD for biquads and arbitrary-order IIR; shared loudness-filter shelves with safe buffer-boundary coefficient updates.
- SIMD planar float kernels for Preamp, Copy mixes, stereo interleave/deinterleave, configuration crossfades, and silence detection.

Dispatch can be capped for testing with `EAPO_SIMD_LEVEL=scalar|sse2|avx2|avx512` (or `0..3`).

### Equalizer APO SIMD performance gains

![Equalizer APO SIMD performance gains](docs/equalizer-apo-simd-performance-gains.svg)

All 17 baseline-vs-optimized float null tests passed (worst max absolute difference `4.47e-8`; PK/IIR bit-exact) and all 12 forced-ISA dispatch checks passed. Full table and details: `docs/measurements.md`.

## Build

```bat
cmd.exe /c tools\build_x64.cmd
```

`tools\build_x64.cmd` rebuilds Release x64 `Common.lib`, `Benchmark.exe` and `EqualizerAPO.dll` against workspace `deps\`. Dependencies are documented in `deps\README.md`; recorded benchmark results are in `docs/measurements.md` and `docs/measurements.json`.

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
