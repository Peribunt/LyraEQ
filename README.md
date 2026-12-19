<p align="center">
  <img src="assets/lyra-eq.png" alt="Lyra EQ logo" width="128" height="128">
</p>

# LyraEQ

Lyra Desk is the DirectX 11 interface for Lyra EQ on Windows x64. It uses the original Lyra EQ backend and customized Equalizer APO 1.4.2 for live equalization and binaural room simulation.

## Quick start

- **Run:** open `LyraEQ.exe` or `launch-desk.cmd`. Both Studio launch scripts now open Desk.
- **Install:** run `LyraEQ-Setup.exe`, then choose a playback device at the bottom left of Desk.
- **Build the app and installer:** `tools\build_installer.cmd` refreshes the portable app, runtime files and installer in the repository root.
- **Rebuild the audio backend:** see [backend build and API](backend/README.md). Place `LyraEQBackend.dll` at the repository root before packaging.

## Repository layout

| Path | Purpose |
| --- | --- |
| `src/desk/` | Native interface, live routing and setup wizard |
| `src/engine/` | Desk build and room visualization geometry |
| `src/EqualizerAPO/` | Shared filters and Windows audio processing object (APO) |
| `installer/src/live/` | Elevated device setup helper |
| `tools/` | Build, install and removal scripts |
| `test/`, `src/desk/tests/` | Engine fixtures and tests |
| `build/headless/` | Local Desk build and test outputs |
| `build/bench-out/`, `build/baseline/`, `build/optimized/` | Reference audio, frozen baseline and the release APO bundled with Desk |
| `ui/data/` | Workspace session and previous Studio presets |
| `backend/`, `studio/Models/` | [Standalone Rust backend](backend/README.md) and Argus models |

## SIMD implementation summary

All sample-processing math paths now have runtime-dispatched SIMD fast paths with scalar fallbacks:

- AVX2+FMA / AVX-512F complex frequency-domain MAC and split/gather/clear for partitioned convolution, plus repaired tail-bin coverage.
- Adaptive `HConvDual` hybrid partitioning for long room impulse responses (3 s / 5 s room IRs): long block `M * S` is chosen from `M = sqrt(H / (2S))`, while short IRs and the 16384-tap Graphic EQ FIR use the single-stage SIMD path. Full blocks run directly in place; staging is only used for a trailing partial block.
- Cross-channel double-precision SIMD for biquads and arbitrary-order IIR; shared loudness-filter shelves with safe buffer-boundary coefficient updates.
- SIMD planar float kernels for Preamp, Copy mixes, stereo interleave/deinterleave, configuration crossfades, and silence detection.

Dispatch can be capped for testing with `EAPO_SIMD_LEVEL=scalar|sse2|avx2|avx512` (or `0..3`).

### Equalizer APO SIMD performance gains

![Equalizer APO SIMD performance gains](docs/equalizer-apo-simd-performance-gains.svg)

## Lyra Desk setup (Windows x64)

Run `LyraEQ-Setup.exe` to install for your account. Setup includes the original backend, models and required x64 runtime DLLs. It adds Lyra Desk to Start and offers a desktop shortcut. Installing the application does not change your playback devices. See [shipping](docs/shipping.md) for the portable and installed layouts.

Close Desk and run setup again to update. To remove it, choose **Lyra Desk → Uninstall** in Windows Settings → Apps → Installed apps, or run `%LOCALAPPDATA%\Programs\Lyra Desk\Uninstall.exe`. Presets in `Documents\Lyra EQ` and your audio files are kept.

If setup fails, press **Ctrl+C** in the error dialog to copy the report. In the installer, **View error details** reopens it. Review profile paths and device IDs before sharing the report.

## Standalone Equalizer APO build

```bat
cmd.exe /c tools\build_x64.cmd
```

`tools\build_x64.cmd` rebuilds Release x64 `Common.lib`, `Benchmark.exe` and `EqualizerAPO.dll` against workspace `deps\`. Dependencies are documented in `deps\README.md`; recorded benchmark results are in `docs/measurements.md` and `docs/measurements.json`.

## Lyra Desk controls

Run `launch-desk.cmd` to open Desk, or `tools\build_engine.cmd --desk` to rebuild `LyraEQ.exe`. Building Desk needs Visual Studio 2022 C++ tools, LLVM clang-cl, CMake/Ninja, the Windows SDK shader compiler and Rust with the `x86_64-pc-windows-msvc` target for the audio setup helper. Desk is a live controller, not a file player.

- The white line is the combined EQ response. Individual parametric bands are shaded in gray. Drag a numbered handle to edit it.
- If Desk shows **Room needs a driver update**, choose **Update audio…**. Older Desk drivers can apply EQ but cannot run the live room filter. The update keeps your outputs and settings, requires administrator approval and restarts Windows Audio.

- Click the device name at the bottom left and **Select** one or more Windows playback devices. **Set up…** attaches Equalizer APO where needed. It requires administrator approval and interrupts playback, calls and recording while Windows Audio restarts. A fresh APO install changes the machine-wide protected audio setting and makes the APO configuration editable by local users. This may affect protected media. The uninstaller offers to restore Desk-owned attachments; shared APO installations are retained.
- Processing is in the Windows audio service and continues when Desk closes. Applications must play to the selected outputs with audio enhancements enabled. Desk does not duplicate streams or change the Windows default. Exclusive or raw streams can bypass system effects. Selecting the name of an output only monitors it. Click **L / R peaks** to combine meters, or the bars to clear clipping. Post-APO peaks are preferred; loopback is a meter fallback, not a processing path.
- Selected outputs share one EQ and room. Other devices keep their previous APO config. Bypass passes selected outputs through; **Restore previous APO config** removes Desk routing and restores the saved file. Deselect before **Detach**. Do not edit the same config with another controller while Desk is connected.
- Double-click the graph to add a band. Drag a point to tune it, scroll over it to change Q, or double-click it to reset its gain. Click or drag a slider to set frequency, gain, Q or output. Scroll or click **− / +** for fine steps (1 Hz, 0.1 dB or 0.01 Q). The controls on the left select, mute, reshape or remove a band.
- Click **Parametric** to switch to **Graphic EQ**. Click the graph range to cycle ±12/24/48 dB. In parametric mode select the channel for each band. Click a slider value to enter a precise number. Preamp and band gain support ±60 dB; start at a low listening volume.
- Click the preset name to import APO / Peace curves, paste or copy a configuration, save numbered presets or **Save as…** with a name. **Saved presets** lists presets in `Documents\Lyra EQ` and the old Lyra EQ library. Desk reads the last Studio EQ and room on first use and stores its session separately in `ui\data` (repository) or `%LOCALAPPDATA%\Lyra EQ` (installed). EQ import reads curve parameters, not arbitrary APO commands or plugins.
- Select **Room** and turn on **Room simulation**. Drag the 3D cutaway to orbit, scroll to zoom, or drag L, R and the listener to reposition them. Select an object and drag its chevron to rotate it. **Plan** switches to an overhead view; **3D** resets the camera.
- Under **Left** or **Right**, choose **Open** or **Directional** to preview speaker coverage. **Aim L / R** and **Aim ↓ / ↑** are offsets from the listener’s ears. Drag either edge of the cone or adjust **Beam width** (30°–160°). Aim and beam width affect the visualization only; the release audio processor uses omnidirectional speakers.
- Drag a dimension label to resize, or click the label or its slider value and type metres to two decimal places. **Enter** applies the size; **Esc** cancels. Width and depth accept 1.50–20.00 m and height accepts 1.50–6.00 m.
- Click a wall or the floor and choose a material, or drag one of 12 swatches onto the surface. In 3D, the ceiling and two hidden walls appear at the upper right. Click a sample or drop a swatch onto it. The wall labels follow the camera. For playback, brick, cork and curtain use the processor’s concrete, wood and acoustic panel profiles respectively.
- For **Real** reflections, turn on Room and monitor a selected, processed stereo or front L/R output. Strong rises in output level trigger a single stereo pulse, not a continuous stream of rings. It travels roughly one room diagonal in 1.45 seconds. The 3D view highlights the direct wave and first wall returns. **Approx.** runs a continuous preview without playback. These display settings do not change audible reflection order or timing.
- **Plan** traces direct and first-order paths to the listener. **Sound** sets order, early limit and temperature and shows the selected surface’s first-arrival delay and level relative to direct sound. RT60 is the estimated time for a 60 dB decay at 1 kHz, not a measurement.
- **Room mix** blends dry EQ (0%) and binaural room sound (100%). Use headphones for the spatial effect. Switching views keeps both stages active. The room preset menu offers four starting layouts and **Save room** / **Open room** for `.lyraroom` files in `Documents\Lyra EQ`, independent of EQ presets and the on/off switch.
- **Sound → Mix original channels** keeps the room at 100% and adds the original post-EQ channels at −60 to +6 dB. Room convolution uses the front L/R pair at 8–192 kHz. Other channels and unsupported layouts receive EQ only.

## Legacy APO installation and rollback

These scripts target an existing standalone Equalizer APO installation, not Lyra Desk. For the original playback verification and hashes, see [install verification](docs/install-verification.md).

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

- Convolution accepts varying callback sizes. Multiples of the configured block size avoid the extra FFTs needed for partial blocks.
- Long hybrid convolution increases one-time filter initialization by a few milliseconds on the config-loader thread, not in `process`.
- SIMD fast paths target x64; ARM64 builds remain scalar.
- Equalizer APO is GPLv2; modifications distributed to others must include source.
