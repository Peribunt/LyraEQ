<p align="center">
  <img src="assets/lyra-eq.png" alt="Lyra EQ logo" width="132" height="132">
</p>

<h1 align="center">Lyra EQ — Experimental Desk</h1>

<p align="center"><b>Native DirectX 11 equalizer, binaural room simulator and Windows audio engine.</b></p>

<p align="center">
  <img src="https://img.shields.io/badge/branch-experimental--beta-20201f?style=flat-square&labelColor=151514" alt="Branch: experimental-beta">
  <img src="https://img.shields.io/badge/version-1.0.0b-30302e?style=flat-square&labelColor=151514" alt="Version 1.0.0b">
  <img src="https://img.shields.io/badge/platform-Windows%20x64-20201f?style=flat-square&labelColor=151514" alt="Windows x64">
  <img src="https://img.shields.io/badge/UI-DirectX%2011-30302e?style=flat-square&labelColor=151514" alt="DirectX 11">
  <img src="https://img.shields.io/badge/engine-Equalizer%20APO%201.4.2-20201f?style=flat-square&labelColor=151514" alt="Equalizer APO 1.4.2">
  <img src="https://img.shields.io/badge/license-GPLv2-30302e?style=flat-square&labelColor=151514" alt="GPLv2">
</p>

<p align="center">
  Lyra Desk is a native Windows application for live system EQ, binaural room simulation and measured headphone correction.
  It pairs a custom DirectX 11 interface with the Lyra EQ 1.0.0b backend and a customized Equalizer APO 1.4.2 engine.
</p>

<p align="center">
  <img src="assets/features/desk-glass.png" alt="Lyra Desk Glass room with 3D cutaway, reflection paths and material swatches" width="920">
</p>

## Feature previews

<table>
<tr>
<td width="50%" valign="top">
  <img src="assets/features/desk-room.png" alt="Lyra Desk 3D room simulator with a selected rear woofer and room controls" width="100%">
  <br><b>3D room simulator</b> — move speakers, woofers and the listener in a draggable cutaway; aim sources, compare 24 materials and inspect reflections.
</td>
<td width="50%" valign="top">
  <img src="assets/features/desk-speakers.png" alt="Lyra Desk Plan view showing direct and reflected paths from a rear woofer" width="100%">
  <br><b>Plan view &amp; All speakers</b> — inspect direct and reflected paths, sync every speaker from the All tab, auto-face the listener, reset placement or mirror speakers while dragging.
</td>
</tr>
<tr>
<td width="50%" valign="top">
  <img src="assets/features/desk-equalizer.png" alt="Lyra Desk parametric equalizer with editable bands and response curve" width="100%">
  <br><b>Parametric &amp; graphic EQ</b> — 1 Hz–20 kHz, Constant / Proportional / Asymmetric Q, ±30 dB preamp, ±60 dB band gain, precise entry and APO/Peace import.
</td>
<td width="50%" valign="top">
  <img src="assets/features/desk-correction.png" alt="Lyra Desk headphone correction panel with measured target and search results" width="100%">
  <br><b>Measured correction</b> — AutoEq headphone targets and 601 Spinorama measured speakers, including room-aware speaker matching with WF woofers.
</td>
</tr>
<tr>
<td width="50%" valign="top">
  <img src="assets/features/desk-analysis.png" alt="Lyra Desk room analysis with ear resonance, octave decay and impulse response" width="100%">
  <br><b>Room analysis</b> — compute a binaural room impulse response, inspect ear resonance and decay, and export stereo float32 WAV.
</td>
<td width="50%" valign="top">
  <img src="assets/features/desk-tracking.png" alt="Lyra Desk Argus head tracking controls" width="100%">
  <br><b>Head tracking</b> — optional Argus webcam tracking with a 468-point face mesh, PnP head pose, calibration and live listener facing.
</td>
</tr>
</table>

## Performance

<p align="center">
  <img src="docs/lyra-desk-performance.svg" alt="Measured Lyra EQ performance: Equalizer APO SIMD CPU speedups, room synthesis latency improvements and verification results" width="100%">
</p>

- **Up to 7.78×** lower CPU load on Equalizer APO convolution workloads; all 15 measured cases improved **1.78×–7.78×**.
- **3.0×** faster 4-rate BRIR synthesis (**657 → 218 ms**) and **4.3×** faster preview convolution (**52.5 → 12.3 ms**).
- **17/17** float null tests and **12/12** forced-ISA checks passed; worst null residual **−129.6 dB**.

## Highlights

- **Native DirectX 11 UI** built on the standalone C++ Lyra UI framework — no Electron, WebView or browser runtime.
- **[Application mixer](#application-mixer)** separates music players from calls, games and browsers, with independent Music and Media profiles and native Windows volume controls.
- **Six-source room simulation** in the live Windows audio service: mains plus up to four movable bass-only WF woofers with a 24 dB/oct low-pass, 13 room presets, 24 materials and a Glass room 2.2 layout.
- **Room-scoped EQ bypass** keeps the main EQ and preamp on original channels when mixed in; headphone correction follows the final mix.
- **System-level integration** with per-output APO setup, post-APO meters, atomic config writes, backup/restore and a per-user installer that installs or updates the bundled Equalizer APO engine.
- **Built for accuracy** with runtime AVX-512F / AVX2+FMA / SSE2 / scalar dispatch, adaptive hybrid partitioned convolution and bit-exact verification.

## Download & quick start

**[Download LyraEQ-Setup.exe](https://github.com/Peribunt/LyraEQ/releases/download/1.0.0b/LyraEQ-Setup.exe)** · [1.0.0b release notes](https://github.com/Peribunt/LyraEQ/releases/tag/1.0.0b)

**Portable:** run `LyraEQ.exe` or `launch-desk.cmd` from the repository root.

1. Install with `LyraEQ-Setup.exe`, or run the portable build.
2. Open the lower-left device menu and choose **Select** for an existing APO output or **Set up…** to attach one.
3. Play music through that output, start at low volume, then turn on **Room simulation** in **Room**. Use headphones for the binaural effect.

```bat
LyraEQ.exe --no-sync --no-update --data-dir "%TEMP%\LyraDeskPreview"
```

`--no-sync` disables live routing and device setup, `--no-update` skips the startup update check, and `--data-dir` selects an isolated settings and cache folder.

> **Audio changes interrupt playback.** Installing or updating Equalizer APO and attaching or removing devices require administrator approval and restart Windows Audio and its running dependent services. Finish calls and recordings first. Desk setup does not attach devices.

## Application mixer

In the current branch build, open **Mixer** to see which apps are playing. **Music** starts with your existing EQ and room. **Media** starts flat, with room simulation and head tracking off. Use the **Music / Media** dropdown beside headphone correction in the bottom bar to choose which profile to edit. Each has its own EQ, preamp and room, and can enable head tracking and the shared headphone correction separately.

- **Volume and mute** control the same sessions as Windows Volume Mixer, even with **App routing** off. The EQ preamp is separate. `--no-sync` disables changes to Windows volume and routing.
- **Automatic:** Spotify, Apple Music, TIDAL, foobar2000, MusicBee and other recognized music players go to Music. Discord, games, browsers, VLC and unknown apps go to Media. Browser tabs sharing an app identity share one assignment.
- **Manual:** play something so the app appears, then drag it between columns or click its arrow. **Reset to auto** removes the saved override.

With **App routing** off, all selected outputs use Music. **To hear both profiles at once:**

1. Choose two different Windows playback outputs. For one headset, use two installed virtual cables. In Windows **More sound settings → Recording**, open each cable’s recording end and choose **Properties → Listen → Listen to this device**. Send both to the physical headset, never back to a cable. Leave the headset out of Lyra processing to avoid applying effects twice. Cables are not bundled and forwarding can add latency.
2. Use the lower-left playback menu to set up Equalizer APO on both outputs. In **Mixer**, choose one for **Music** and one for **Media**. Use the Windows default for Media so system sounds and new apps start there.
3. Turn on **App routing**. Keep Desk running to recognize new sessions. Some apps require a restart or select a device directly. For those, choose the corresponding output in the app itself.
4. Turn routing off to restore your previous Desk output selection. Windows can remember per-app outputs after Desk exits. Before removing a cable or uninstalling, turn routing off while your apps are running. Use **Windows mixer** to return any remaining per-app output to **Default**.

<details>
<summary><b>Technical details</b></summary>

### Architecture

| Layer | Technology | Role |
| --- | --- | --- |
| **Desk UI** | C++17/20 + DirectX 11 | Native window, Direct2D/Direct3D rendering, custom Lyra UI widgets, 3D room scene and live controls |
| **Backend** | Rust 1.0.0b DLL | DSP, EQ state, room synthesis, persistence and C ABI (`LyraEQBackend.dll`) |
| **Audio engine** | Equalizer APO 1.4.2 | Customized APO with dynamic room convolution, SIMD kernels, shared-memory room parameters and device setup helper |
| **Installer** | C++ per-user setup | Installs Desk and runtime, installs/updates the bundled Equalizer APO engine, backs up non-Lyra installs and preserves settings |

### Installer and shipping

- Setup checks the system-wide Equalizer APO and its three audio libraries. It installs the bundled engine if missing, backs up a non-Lyra installation before upgrading in place, and replaces only missing or changed DLLs. A matching registered engine is left running; existing EQ settings and device choices are preserved.
- Install location: `%LOCALAPPDATA%\Programs\Lyra Desk`. Uninstall from Windows Settings → Apps → Installed apps → **Lyra Desk**, or run `%LOCALAPPDATA%\Programs\Lyra Desk\Uninstall.exe`. Presets in `Documents\Lyra EQ` and the session in `%LOCALAPPDATA%\Lyra EQ` are retained.
- Setup is per-user and does not remove an older system-wide Studio installation or attach devices. Close Studio before switching to Desk and do not let both applications write the same Equalizer APO configuration.
- See [shipping](docs/shipping.md) for portable and installed layouts.

### Build from source

Use Visual Studio 2022 C++ x64 tools, LLVM clang-cl, CMake/Ninja, the Windows SDK shader compiler and Rust with the `x86_64-pc-windows-msvc` target. From the repository root:

```bat
tools\build_engine.cmd --desk
tools\build_installer.cmd
```

The first command builds and tests Desk with the driver in `build\optimized`; the second rebuilds the optimized APO, stages its audio libraries and packages the installer. Both use the root `LyraEQBackend.dll`; for backend changes follow the [backend build instructions](backend/README.md) and replace the root DLL before packaging.

Standalone Equalizer APO engine:

```bat
cmd.exe /c tools\build_x64.cmd
```

This rebuilds Release x64 `Common.lib`, `Benchmark.exe` and `EqualizerAPO.dll` against workspace `deps\`. Dependencies are documented in `deps\README.md`; benchmark tables are in [docs/measurements.md](docs/measurements.md) and [docs/measurements.json](docs/measurements.json).

[Lyra UI](src/ui/) is a standalone C++17 Win32 UI library used by Desk. Build it from an x64 Developer Command Prompt with:

```bat
cmake -S src/ui -B build/ui -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/ui
ctest --test-dir build/ui --output-on-failure
build\ui\LyraUIGallery.exe
```

See [ui.h](src/ui/include/ui/ui.h) and the [interactive gallery](src/ui/examples/gallery.cpp) for embedding instructions.

### Room controls reference

- **Room → Speakers:** **+** adds a main, **+ WF** adds a woofer and **−** or **Delete** removes the selected source. Keep at least one main; combine up to six virtual sources including up to four woofers. One main plays mono; multiple mains alternate left/right. Extra mains start at −6 dB.
- **WF** sources sum left and right, with a shared 40–200 Hz low-pass at 24 dB/octave (80 Hz by default). They are simulated sources, not additional Windows outputs.
- **Speakers → All** syncs height, aim, gain, pattern, beam width and polarity. **Auto-face all speakers** keeps every source aimed at the listener; **Reset placement** snaps to a symmetric front-main / rear-woofer layout; **Mirror placing** in the room footer mirrors a dragged speaker across the room center (L↔R, L2↔R2, WF↔WF2, WF3↔WF4).
- **Aim L / R**, **Aim ↓ / ↑** and **Beam width** (30°–160°) affect the visualization only; the release audio processor uses omnidirectional speakers.
- **Room → Sound:** **Room trim** attenuates only the simulated output (−60 to 0 dB). **Bypass EQ for room only** sends the unfiltered signal to the room while keeping main EQ on original channels. **Mix original channels** keeps the room at 100% and adds original post-EQ channels at −60 to +6 dB. Headphone correction follows the mix.
- **Room → Listener:** headphone model selection changes the rendered head, not the acoustic model or EQ. The listener uses a cropped, simplified version of [SMK’s public-domain 3D scan of the head of *David*](https://commons.wikimedia.org/wiki/File:Michelangelo_Buonarroti,_Hoved_fra_statuen_af_David,_,_KAS2232,_Statens_Museum_for_Kunst,_3D_model.stl) (Statens Museum for Kunst, KAS2232).
- **Advanced:** **Analysis** computes a binaural room impulse response and exports stereo 48 kHz float32 WAV; **Tracking** provides Argus webcam yaw tracking with recenter, calibration, flip preview and invert yaw. **Preferences** controls accent, units and update checks. Desk never runs downloaded installers automatically.

### Repository layout

| Path | Purpose |
| --- | --- |
| `src/desk/` | Native interface, live routing and setup wizard |
| `src/ui/` | Independent Lyra UI library, gallery and framework tests |
| `src/engine/` | Desk build and room visualization geometry |
| `src/EqualizerAPO/` | Shared filters and Windows audio processing object (APO) |
| `installer/src/live/` | Elevated device setup helper |
| `tools/` | Build, install and removal scripts |
| `test/`, `src/desk/tests/` | Engine fixtures and tests |
| `build/headless/` | Local Desk build and test outputs |
| `build/bench-out/`, `build/baseline/`, `build/optimized/` | Reference audio, frozen baseline and the release APO bundled with Desk |
| `ui/data/` | Workspace session and previous Studio presets |
| `backend/`, `studio/Models/` | [Standalone Rust backend](backend/README.md) and Argus models |

### Verification and limits

- Desk has 8 CTest suites (`live_engine_setup`, `live_routing`, `live_curves`, `live_waves`, `live_mixer`, `ui_input`, `ui_layout`, `ui_text`); the backend suite has 84 passing tests.
- SIMD dispatch supports AVX-512F, AVX2+FMA, SSE2 and scalar fallbacks (`EAPO_SIMD_LEVEL` can cap dispatch for testing). Implementation notes are in [docs/simd-implementation.md](docs/simd-implementation.md).
- Convolution accepts varying callback sizes; multiples of the configured block size avoid extra FFTs for partial blocks. Long hybrid convolution adds a few milliseconds of one-time filter initialization on the config-loader thread, not in `process`.
- SIMD fast paths target x64; ARM64 builds remain scalar. Equalizer APO is GPLv2; distributed modifications must include source.
- Legacy standalone APO install and rollback helpers: `tools\install_optimized.cmd` / `tools\uninstall_optimized.cmd`. See [install verification](docs/install-verification.md) for hashes and playback checks.

### Documentation

[Room simulation model](docs/room-simulation.md) · [Shipping](docs/shipping.md) · [SIMD implementation](docs/simd-implementation.md) · [Benchmarks](docs/measurements.md) · [Backend ABI](backend/README.md) · [Lyra UI header](src/ui/include/ui/ui.h)

</details>
