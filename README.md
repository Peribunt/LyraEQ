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
  This branch runs <b>Desk</b> instead of the Rust Studio interface on <a href="https://github.com/Peribunt/LyraEQ/tree/main">main</a>.
  Desk pairs a custom native DirectX 11 interface with the Lyra EQ 1.0.0b backend and a customized
  Equalizer APO 1.4.2 audio engine for live system EQ, binaural room simulation and headphone correction.
</p>

<p align="center">
  <img src="assets/features/desk-glass.png" alt="Lyra Desk Glass room with 3D cutaway, reflection paths and material swatches" width="920">
</p>

## Why Lyra Desk

| | |
| --- | --- |
| **Native DirectX 11 interface** | Built on the standalone C++ Lyra UI framework. No Electron, no WebView and no browser runtime: immediate-mode input, DPI-aware layout, animated controls, custom graphs and a 3D room cutaway drawn natively. |
| **A room simulator inside the audio engine** | The live binaural room convolution runs inside the Windows audio service. Up to six virtual sources — including four movable bass-only WF woofers with a 24 dB/oct low-pass — are rendered with image-source early reflections and an RT60-shaped late tail. |
| **A serious equalizer** | 1 Hz–20 kHz parametric and graphic EQ, Constant / Proportional / Asymmetric Q, ±30 dB preamp, ±60 dB band gain, APO and Peace curve import, saved presets and 1,000+ band operation. |
| **Measured headphone correction** | AutoEq headphone targets and the 601-entry Spinorama measured-speaker catalog in one workflow, including room-aware speaker matching that uses the current room pair and WF woofers. |
| **Head tracking and room analysis** | Optional Argus webcam tracking (468-point face mesh + PnP head pose, calibration and live listener facing), computed BRIR analysis and stereo float32 WAV export. |
| **System-level polish** | Per-output APO setup, post-APO meters, room-scoped EQ bypass with original-channel mix, atomic configuration writes, backup/restore, and a per-user installer that can install or update the bundled Equalizer APO engine. |

## Measured performance

All measured work is summarized below. The Equalizer APO chart covers all 15 benchmarked workloads (baseline vs. optimized CPU load at 48 kHz, median of 3 runs); the lower panel shows the room-simulation synthesis and interactive latency improvements.

<p align="center">
  <img src="docs/lyra-desk-performance.svg" alt="Measured Lyra EQ performance: Equalizer APO SIMD CPU speedups, room synthesis latency improvements and verification results" width="100%">
</p>

**Highlights**

- **7.78×** peak CPU-load speedup on 3 s 8-channel convolution: **6.30% → 0.81%** one-core load.
- **7.72×** on 5 s stereo convolution: **1.39% → 0.18%** CPU load; **6.36×** on 3 s stereo convolution.
- **2.81×–2.92×** on multichannel PK/IIR chains and **1.78×–2.00×** across default, mixed, graphic EQ and high-band-count workloads.
- **3.0×** faster 4-rate BRIR synthesis (**657 → 218 ms**) and **4.3×** faster preview convolution (**52.5 → 12.3 ms**).
- **17/17** float null tests and **12/12** forced-ISA dispatch checks passed; worst sample difference **4.47e-8** (**−129.6 dB** null residual); room BRIR matches within **7.3e-12** (bit-exact at 48 kHz).

Runtime dispatch selects **AVX-512F**, **AVX2+FMA**, **SSE2** or scalar fallbacks per CPU, with adaptive hybrid partitioned convolution for long room impulse responses. Raw tables live in [docs/measurements.md](docs/measurements.md) / [docs/measurements.json](docs/measurements.json); implementation and verification notes are in [docs/simd-implementation.md](docs/simd-implementation.md).

## Room Simulator

<table>
<tr>
<td width="50%"><img src="assets/features/desk-room.png" alt="Glass room with a rear WF woofer selected and room controls visible" width="100%"></td>
<td width="50%"><img src="assets/features/desk-speakers.png" alt="Plan view showing direct and reflected paths from a rear woofer" width="100%"></td>
</tr>
</table>

- **13 room presets** including the 4 × 4 × 3 m **Glass room** 2.2 layout, **24 materials** with frequency-dependent absorption and scattering, and room dimensions from 1.50 to 50.00 m.
- **Six virtual sources** in one room: alternating L/R mains plus up to four movable **WF** woofers. Woofers are mono `(L + R) / 2`, bass-only with a shared **40–200 Hz** low-pass at **24 dB/oct**, and merge into synthesis, reflection summaries, speaker matching and the live C++ engine.
- **3D cutaway and Plan views** with draggable sources, listener and dimensions. **Speakers → All** syncs height, aim, gain, pattern, beam width and polarity; **Auto-face all speakers** keeps every source aimed at the listener; **Reset placement** snaps to a symmetric front-main / rear-woofer layout; **Mirror placing** mirrors a dragged speaker across the room center.
- **Room-scoped EQ bypass** removes EQ from the room path only. When original channels are mixed in, the main EQ curve and preamp stay on those channels; headphone correction follows the final mix.
- **Analysis and tracking:** compute a binaural room impulse response, inspect ear resonance/octave decay/reflection counts, export stereo float32 WAV, and optionally drive listener facing with Argus head tracking.

## Equalizer & correction

<p align="center">
  <img src="assets/features/desk-equalizer.png" alt="Lyra Desk parametric equalizer with editable bands and response curve" width="920">
</p>

- **Parametric EQ:** 1 Hz–20 kHz, up to 1,000+ bands tested, Constant / Proportional / Asymmetric Q, ±30 dB preamp, ±60 dB band gain, per-band channel selection, enable/bypass, precise numeric entry and 0.1 dB / 0.01 Q / 1 Hz steps.
- **Graphic EQ:** smooth 64+ point response editing with ±12 / ±24 / ±48 dB graph ranges.
- **Import & presets:** APO `.txt`, Peace `.peace`/`.peq`, clipboard copy/paste, numbered presets and named saved presets in `Documents\Lyra EQ`.
- **Headphone correction:** AutoEq catalog with live search, saved profiles, and **Spinorama + room** matching across 601 measured speakers using measured curves, the current room pair and room woofers.

<p align="center">
  <img src="assets/features/desk-correction.png" alt="Lyra Desk headphone correction panel with measured target and search results" width="920">
</p>

## Native architecture

| Layer | Technology | Role |
| --- | --- | --- |
| **Desk UI** | C++17/20 + DirectX 11 | Native window, Direct2D/Direct3D rendering, custom Lyra UI widgets, 3D room scene and live controls |
| **Backend** | Rust 1.0.0b DLL | DSP, EQ state, room synthesis, persistence and C ABI (`LyraEQBackend.dll`) |
| **Audio engine** | Equalizer APO 1.4.2 | Customized APO with dynamic room convolution, SIMD kernels, shared-memory room parameters and device setup helper |
| **Installer** | C++ per-user setup | Installs Desk and runtime, installs/updates the bundled Equalizer APO engine, backs up non-Lyra installs and preserves settings |

The repository also ships **Lyra UI**, a standalone C++17 Win32 UI library (`src/ui/`) used by Desk and the gallery; it builds independently of the audio engine. Desk has 7 CTest suites (`live_engine_setup`, `live_routing`, `live_curves`, `live_waves`, `ui_input`, `ui_layout`, `ui_text`) and the backend suite has 84 passing tests.

## Install & quick start

**Installer:** download `LyraEQ-Setup.exe` from the [1.0.0b beta release](https://github.com/Peribunt/LyraEQ/releases/tag/1.0.0b). Setup installs for the current user and checks the active Equalizer APO engine, installing or updating the bundled engine when needed.

**Portable:** run `LyraEQ.exe` or `launch-desk.cmd` from the repository root. Keep `LyraEQ.exe`, `LyraEQBackend.dll`, `LyraLive.exe` and `studio/Models` together.

1. **Explore without touching audio:** run the isolated preview below with live routing disabled.
2. **Listen:** open the lower-left device menu, choose **Select** for an existing APO output or **Set up…** to attach one, play music through that output, start at low volume, then enable **Room simulation**.
3. **Tune:** use **Room** for the 3D room and speakers, **Equalizer** for EQ, and **Advanced → Correction** for headphone/speaker correction.

```bat
LyraEQ.exe --no-sync --no-update --data-dir "%TEMP%\LyraDeskPreview"
```

`--data-dir` selects the settings and measurement cache. `--no-sync` disables live routing and device setup, not session saves or manually requested previews. `--no-update` skips the installed build’s startup update check. `--config "D:\Audio\config.txt"` changes only the APO text target; use `--no-sync` to isolate live room parameters.

> **Audio changes interrupt playback.** Installing or updating Equalizer APO and attaching or removing devices require administrator approval and restart Windows Audio and its running dependent services. Finish calls and recordings first. Desk setup does not attach devices.

<details>
<summary><b>Full Desk controls reference</b></summary>

### Devices and levels

- If Desk shows **Room needs a driver update**, choose **Update audio…**. Older Desk drivers can apply EQ but cannot run the current room filter. The update keeps your outputs and settings, requires administrator approval and restarts Windows Audio.
- Click the device name at the bottom left and **Select** one or more Windows playback devices. **Set up…** attaches Equalizer APO where needed. It requires administrator approval and interrupts playback, calls and recording while Windows Audio restarts. A fresh APO install changes the machine-wide protected audio setting and makes the APO configuration editable by local users. This may affect protected media. The uninstaller offers to restore Desk-owned attachments; shared APO installations are retained.
- Processing is in the Windows audio service and continues when Desk closes. Applications must play to the selected outputs with audio enhancements enabled. Desk does not duplicate streams or change the Windows default. Exclusive or raw streams can bypass system effects. Selecting the name of an output only monitors it. Click **L / R peaks** to combine meters, or the bars to clear clipping. Post-APO peaks are preferred; loopback is a meter fallback, not a processing path.
- Selected outputs share one EQ and room. Other devices keep their previous APO config. Bypass passes selected outputs through; **Restore previous APO config** removes Desk routing and restores the saved file. Deselect before **Detach**. Do not edit the same config with another controller while Desk is connected.
- Hover over the meter for current and held levels in dBFS. Red warns at −1 dBFS. Leave headroom for boosts and summed sources.
- Click anywhere on the **Headphones** selector beside the playback device to switch saved corrections. Choose **Find headphones** to open **Advanced → Correction**. With no saved profiles, the selector opens setup directly. **Clear** leaves the last profile visible, marked **Off**.
- **Playback → Inputs** lists recording devices. To hear your microphone through the same filters as your music, select and monitor a playback output with EQ on, then choose **Inputs → Listen**. Use headphones to avoid feedback. Listening stops on **Stop input**, bypass, changing the monitored output, disconnection or exit. It never starts automatically. **Set up…** attaches the APO for recording apps separately and is not needed for listening.
- **Input gain** adjusts only the monitored input, not music or Windows recording volume. Drag the slider or use the wheel or **− / +** before or during listening. Desk remembers the level across inputs and restarts. **Reset** restores −12 dB. The range is −60 to +12 dB; start low, as boosting can cause clipping or feedback.

### Equalizer

- The accent line shows the combined response. Select the band count to jump to a band in the list. The graph spans 1 Hz–20 kHz.
- Cycle **Constant Q**, **Proportional Q** or **Asymmetric Q**. Proportional Q scales with gain magnitude; asymmetric Q scales cuts only. The editor shows the effective Q and exports it to APO while retaining the entered Q for editing.
- Double-click the graph to add a band. Drag a point to tune it, scroll over it to change Q, or double-click it to reset its gain. Click or drag a slider to set frequency, gain, Q or output. Scroll or click **− / +** for fine steps (1 Hz, 0.1 dB or 0.01 Q). The controls on the left select, mute, reshape or remove a band.
- Click **Parametric** to switch to **Graphic EQ**. Click the graph range to cycle ±12/24/48 dB. In parametric mode select the channel for each band. Click a slider value to enter a precise number. Preamp supports ±30 dB and band gain supports ±60 dB; start at a low listening volume.
- Click the preset name to import APO / Peace curves, paste or copy a configuration, save numbered presets or **Save as…** with a name. **Saved presets** lists presets in `Documents\Lyra EQ` and the old Lyra EQ library. Desk reads the last Studio EQ and room on first use and stores its session separately in `ui\data` (repository) or `%LOCALAPPDATA%\Lyra EQ` (installed). EQ import reads curve parameters, not arbitrary APO commands or plugins.
- The trash icon in **Saved presets** deletes a Desk preset file after confirmation. Imported Studio library entries stay read-only.

### Listening rooms

- Select **Room** and turn on **Room simulation**. Drag the 3D cutaway to orbit, scroll to zoom, or drag the speakers and listener to reposition them. **Shift + drag** a speaker vertically in 3D to adjust its height. Drag the chevron to rotate a main speaker or the listener. **Plan** switches to an overhead view; **3D** resets the camera.
- **Listener → Headphones** defaults to **Automatic**. Desk looks for the form factor in the applied headphone profile, or the monitored device name if no profile is active. Unknown models use over-ear. Override it with over-ear, open-back, on-ear, in-ear, earbuds or no headphones. This changes the anti-aliased marble head, not the acoustic model or EQ.
- The listener uses a cropped, simplified version of [SMK’s public-domain 3D scan of the head of *David*](https://commons.wikimedia.org/wiki/File:Michelangelo_Buonarroti,_Hoved_fra_statuen_af_David,_,_KAS2232,_Statens_Museum_for_Kunst,_3D_model.stl) (Statens Museum for Kunst, KAS2232).
- **Room → Speakers**: **+** adds a main, **+ WF** adds a woofer and **−** or **Delete** removes the selected source. Keep at least one main. Combine up to six virtual sources total, including up to four woofers. One main plays mono; multiple mains alternate left/right. Extra mains start at −6 dB. With three or more sources, select one to isolate its **Real** waves or choose **Listener** to see them all.
- **WF** sources sum left and right, with a shared 40–200 Hz low-pass at 24 dB/octave (80 Hz by default). Set position, height, gain and polarity separately for each. These are simulated sources, not additional Windows outputs.
- Choose **Open** or **Directional** to preview speaker coverage. **Aim L / R** and **Aim ↓ / ↑** are offsets from the listener’s ears. Drag either edge of the cone or adjust **Beam width** (30°–160°). In **Speakers → All**, enable **Auto-face all speakers** to keep every speaker aimed at the listener automatically as the listener or speakers move; manual aim is locked while enabled. The **All** tab also syncs height, aim, gain, pattern, beam width and polarity across every speaker, and **Reset placement** snaps every source to a symmetric ideal layout for the current room (front mains, rear woofers). Enable **Mirror placing** in the room footer to mirror a dragged speaker to the opposite side of the room (L↔R, L2↔R2, WF↔WF2, WF3↔WF4), matching depth and height. Aim and beam width affect the visualization only; the release audio processor uses omnidirectional speakers.
- Drag a dimension label to resize, or click its value and type. **Enter** applies; **Esc** cancels. Width and depth accept 1.50–50.00 m and height accepts 1.50–25.00 m. Click **m / ft** to switch lengths, temperatures and analysis units.
- Right-click a wall or its edge in Plan to change its finish. **Apply current finish to all walls** leaves the ceiling and floor alone.
- Click a surface or drag one of 24 material swatches onto it. In 3D, the ceiling and two hidden walls appear at the upper right. Try **Brick loft → Ceiling** for rounded corrugated steel (**Metal roof**), or **Mix room → Back wall** for a **Diffuser**.
- Hover over a swatch to see the estimated shares of incoming sound absorbed and scattered at 1 kHz. The rest reflects in the mirror direction. The ideal **Diffuser** absorbs nothing: 20% returns in the first reflection and 80% spreads into later arrivals. **Slats**, **Bookshelf**, **Slate** and **Metal roof** both absorb and scatter. In **Plan**, select a scattering surface to see the spread. The model approximates scattering with short, different delays at each ear, not individual rays from each ridge.
- **Real** reflections follow the monitored output, even with simulation off. Pulse brightness follows the level relative to its rolling average. Desk estimates BPM from repeated attacks, favoring bass over rapid treble hits. Above about 150 BPM the animation uses every other beat. If loopback is unavailable, Desk can follow post-APO peaks without bass separation. **Approx.** runs a continuous preview without playback. Neither mode changes playback volume or audible reflection timing.
- **Plan** traces direct and first-order paths to the listener. **Sound** sets order, early limit and temperature and shows the selected surface’s first-arrival delay and level relative to direct sound. RT60 is the estimated time for a 60 dB decay at 1 kHz, not a measurement.
- **Room mix** blends dry EQ (0%) and binaural room sound (100%). Switching views keeps both stages active. The room menu offers 13 layouts and **Save room** / **Open room** for `.lyraroom` files in `Documents\Lyra EQ`, independent of EQ presets and the on/off switch.
- **Sound → Room trim** attenuates only the simulated output (−60 to 0 dB). **Bypass EQ for room only** sends the unfiltered signal to the room while keeping main EQ on the original channels. Headphone correction follows the mix. The header power switch bypasses all three stages.
- **Sound → Mix original channels** keeps the room at 100% and adds the original post-EQ channels at −60 to +6 dB. Room convolution uses the front L/R pair at 8–192 kHz. Other channels and unsupported layouts receive EQ only.

### Advanced

- **Correction** automatically loads the AutoEq catalog and puts likely matches for the monitored Windows output first. If Windows only reports a DAC or a generic name, type the headphone model. Spaces and hyphens are optional. Search by source too, use **↑ / ↓** and **Enter** to preview, or click a result. **Apply AutoEq** changes the sound; **Clear** switches correction off. Catalogs and measurements are cached locally.
- **Saved** lists applied corrections, most recent first. Select one to restore its filters without downloading anything. Applying the same headphone and target updates its saved entry. **Clear** turns correction off without deleting it. To remove an old entry, choose **Delete** and confirm. Switch to another profile or clear the active one before deleting it.
- **Spinorama + room** also uses a measured speaker pair, listener position and room woofers. The WF buttons and crossover edit the room; WF trim adjusts just the correction target. Reapply after changing the room.
- **Analysis:** inspect the overview, octave bands and reflection counts. Choose **All** or one source, then **Compute** a binaural room impulse response (BRIR). **Save WAV** writes stereo 48 kHz float32 audio with active headphone correction but without main EQ or dry mix. Click, noise and sweep previews play on the default output. **Stop** ends playback. While tracking is on, charts, previews and WAV exports hold one listener angle. Select **Update pose** to measure at your current angle. Live room audio still follows your head.
- **Model differences:** offline analysis, matching and WAV rendering use Studio’s standard material profiles. The live Desk driver uses the extended materials and scattering. The response is a simulation, not a microphone measurement.
- **Tracking:** choose a camera by name and select **Start camera** for a live preview and Argus yaw tracking (x64 AVX2/FMA). The list refreshes automatically without opening a camera. **Recenter** sets forward. **Calibrate** guides you through three poses; press **Space** to capture each. Tracking stays active across tabs until you stop it or close Desk. Preview runs only while Tracking is visible and requires a shareable camera. Desk does not save video or start the camera automatically. **Flip preview** reverses only the picture. **Invert yaw** reverses only the listener’s turn and defaults to off. Calibration learns the direction from your left and right turns. Both settings are saved. If camera detection, startup or preview fails, select **Copy error** to copy the full message, including any text that does not fit on screen.
- **Preferences:** choose an accent and units, or check stable and beta releases. Update checks can download newer upstream **Studio** installers. Desk never runs them automatically. Use this branch’s installer to stay on experimental Desk.

</details>

<details>
<summary><b>Build from source</b></summary>

### Build Desk and installer

Use Visual Studio 2022 C++ x64 tools, LLVM clang-cl, CMake/Ninja, the Windows SDK shader compiler and Rust with the `x86_64-pc-windows-msvc` target. From the repository root:

```bat
tools\build_engine.cmd --desk
tools\build_installer.cmd
```

The first command builds and tests Desk with the driver in `build\optimized`. The second rebuilds the optimized APO from this branch, stages its audio libraries and packages the installer. Both use the root `LyraEQBackend.dll`. For backend changes, follow the [backend build instructions](backend/README.md) and replace the root DLL before packaging.

### Build a UI without Desk

[Lyra UI](src/ui/) is a standalone C++17 Win32 library. It needs the Windows SDK (including `fxc`) and Visual Studio C++ tools, not the audio engine, Rust, or an installed driver. From an x64 Developer Command Prompt:

```bat
cmake -S src/ui -B build/ui -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/ui
ctest --test-dir build/ui --output-on-failure
build\ui\LyraUIGallery.exe
```

The [interactive gallery](src/ui/examples/gallery.cpp) shows how to build a window, filter commands, resize a docked panel and draw a custom plot. To embed it in another CMake project, use `add_subdirectory(path/to/src/ui lyra-ui)` and `target_link_libraries(MyApp PRIVATE Lyra::UI)`. Include `<ui/ui.h>`.

- **State:** keep values in the window, not in the drawing code. Give each control a stable nonzero ID and repeated items a stable index. `compose()` paints in order; the last region wins. `activate()` receives a click or keyboard activation. Call `refresh()` after external changes.
- **Layout:** coordinates are device-independent pixels. Use `Layout` for strips, `cell` for grids, `stack` for fixed and weighted tracks, `list` for virtual scrolling and `Workspace` for tabbed split panes. `clipped` limits both painting and pointer hits. Draw popups last, after `beginOverlay()`.
- **Custom controls:** combine `zone()` with `canvas` drawing, or reuse `ui::draw` painters. `editorFor()` connects a field to a `TextEditor`. Override `move()` for dragging and delegate to the base first. Change colors per window with `setTheme()`; use `canvas.setFontFamily()` and `canvas.setBackground()` for typography and surface.
- **Desk extensions:** start at [Desk::compose](src/desk/view.cpp), add a `Control` in [desk.h](src/desk/desk.h) and handle it in [Desk::activate](src/desk/interaction.cpp). Keep audio and room code outside `src/ui`.

### Standalone Equalizer APO build

```bat
cmd.exe /c tools\build_x64.cmd
```

`tools\build_x64.cmd` rebuilds Release x64 `Common.lib`, `Benchmark.exe` and `EqualizerAPO.dll` against workspace `deps\`. Dependencies are documented in `deps\README.md`; recorded benchmark results are in [docs/measurements.md](docs/measurements.md) and [docs/measurements.json](docs/measurements.json).

</details>

<details>
<summary><b>Shipping, repository layout and limits</b></summary>

### Lyra Desk setup

Run `LyraEQ-Setup.exe` to install Desk for your account. Setup checks the system-wide Equalizer APO and its three audio libraries. It installs the bundled engine if missing, backs up a non-Lyra installation before upgrading it in place, and replaces only missing or changed DLLs. A matching, registered engine is left running. Existing EQ settings and device choices are preserved. See [shipping](docs/shipping.md) for the portable and installed layouts.

Close Desk and run setup again to update. To remove it, choose **Lyra Desk → Uninstall** in Windows Settings → Apps → Installed apps, or run `%LOCALAPPDATA%\Programs\Lyra Desk\Uninstall.exe`. Confirming **Uninstall** closes the installed app automatically. Portable copies stay open. Presets in `Documents\Lyra EQ` and your audio files are kept.

If setup fails, press **Ctrl+C** in the error dialog to copy the report. In the installer, **View error details** reopens it. Review profile paths and device IDs before sharing the report.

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

### Legacy APO installation and rollback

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

### Known limits

- Convolution accepts varying callback sizes. Multiples of the configured block size avoid the extra FFTs needed for partial blocks.
- Long hybrid convolution increases one-time filter initialization by a few milliseconds on the config-loader thread, not in `process`.
- SIMD fast paths target x64; ARM64 builds remain scalar.
- Equalizer APO is GPLv2; modifications distributed to others must include source.

</details>
