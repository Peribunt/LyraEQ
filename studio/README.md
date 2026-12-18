# Lyra EQ — Native Rust

Native desktop audio configuration console and room simulator (formerly Equalizer APO Studio). It uses **Rust + eframe/egui** for GPU-rendered native controls, graphs and 2D/3D canvases. There is **no HTTP server, Node.js runtime, browser, HTML, CSS or JavaScript** on the native path: the app reads/writes the Equalizer APO config, JSON state and BRIR WAV files directly.

## Run

From the repository root:

```bat
launch-studio-native.cmd
```

or `ui\launch-studio.cmd` (now launches the native executable). The prebuilt binary is copied to `LyraEQ.exe` at the repository root.

Command line:

```bat
LyraEQ.exe [--config <config.txt>] [--data-dir <dir>] [--no-sync] [--no-update]
```

- Default target: `ConfigPath\config.txt` from `HKLM\SOFTWARE\EqualizerAPO`, falling back to `C:\Program Files\EqualizerAPO\config\config.txt`.
- Default data directory: the existing workspace `ui\data` when running from a repository; when installed outside the repository, Lyra EQ falls back to `%LOCALAPPDATA%\Lyra EQ` for writable state (`state.json`, room state/applied, saved configs/rooms, theme).
- `--config` / `--data-dir` select a sandbox target and state directory.
- `--no-update` skips the installed-build automatic update check. Installed builds check the latest `Peribunt/LyraEQ` GitHub release at startup, download `LyraEQ-Setup.exe` when a newer version exists, and prompt "A new version of LyraEQ was detected. Would you like to update to the latest version?"; choosing **Update now** launches it with `--silent-update --relaunch` via UAC before exiting.
- Help menu updates: the top bar **Help** dropdown next to Import/Export offers **Look for release updates** (latest stable GitHub release) and **Look for beta updates** (newest non-draft release including prereleases). Manual checks download `LyraEQ-Setup.exe` and show the update prompt when newer, or report in an in-app notice when already up to date or when the check fails.

Shipped installs use `LyraEQ-Setup.exe` (source in `installer/`, details in `docs/shipping.md`). The wizard elevates via UAC, lets the user select playback/capture audio devices for Equalizer APO support, offers optional desktop and Start Menu shortcuts, installs the optimizer runtime and Lyra EQ, and creates `LyraEQ-Uninstall.exe` while preserving legacy Equalizer APO files and keeping the shared engine usable by other Equalizer APO-compatible applications.

## Build and test

The backend lives in its own crate (`../backend`) and builds as `LyraEQBackend.dll` with a C ABI header at `backend/include/LyraEQBackend.h`; see `backend/README.md` for connecting another UI.

```bat
cd backend
cargo test
cargo build --release

cd ..\studio
cargo test
cargo build --release
```

`tools\build_installer.cmd` builds the backend DLL, copies `LyraEQBackend.dll` / `LyraEQBackend.lib` to the repository root, rebuilds `LyraEQ.exe`, and embeds `LyraEQBackend.dll` in `LyraEQ-Setup.exe`. Requires the stable Rust MSVC toolchain (`x86_64-pc-windows-msvc`). Release output: `studio\target\release\lyra-eq.exe`.

## Architecture

Frontend modules (`studio/src`, compiled into `LyraEQ.exe`; the same backend crate is also linked as an rlib for direct Rust use while other UIs connect through `LyraEQBackend.dll`):

| Module | Role |
| --- | --- |
| `src/main.rs` | eframe native window entry point and CLI |
| `src/app.rs` | Studio shell, EQ graph/table/editor, undo, presets, import/export, backups, shortcuts |
| `src/peak_meter_ui.rs` | egui peak meter rendering over backend `PeakMeter` snapshots |
| `src/room_topdown.rs` | Top-down plan layout and edge/corner/icon hit testing |
| `src/room_view3d.rs` | Perspective camera/view-frustum projection, 3D handles and hit testing |
| `src/room_ui.rs` | Native Room Simulator tab: top-down canvas, 3D viewport, charts, BRIR export/apply |

Backend crate (`backend/src`, compiled into `LyraEQBackend.dll` and exposed through `backend/include/LyraEQBackend.h`):

| Module | Role |
| --- | --- |
| `src/lib.rs` | Backend crate root and C ABI module exports |
| `src/ffi.rs` | JSON-RPC C ABI (`lyra_backend_call`, `lyra_studio_call`, room synthesis, peak meter, head tracker) |
| `src/dsp.rs` | EQ state normalization, Equalizer APO config generation, RBJ biquad arithmetic |
| `src/studio.rs` | Direct target/config writer, atomic writes, one-time backup, state persistence, compact room-parameter publishing, winmm preview playback |
| `src/audio_endpoint.rs` | Default output endpoint WASAPI sample-rate detection and rate prioritization |
| `src/room_data.rs` | Room model, materials, ear resonance, Sabine/Eyring metrics, default source placement |
| `src/room_acoustics.rs` | 3D shoebox image-source enumeration and reflection summaries |
| `src/room_shared.rs` | Compact shared-memory room parameter publisher/reader (`room-params-v2.bin`) for the direct C++ room engine |
| `src/head_tracking.rs` | Argus webcam face/head-pose worker and yaw-to-listener-facing mapping (Windows x64, AVX2) |
| `src/room_audio.rs` | Deterministic BRIR synthesis, per-speaker responses, FFT convolution, WAV encoding, test stimuli |
| `src/room_simd.rs` | Runtime-dispatched AVX-512/AVX2/scalar f64 kernels for BRIR synthesis and FFTs |
| `src/room_config.rs` | Single-line static Equalizer APO `DynamicConvolution` directive generator |
| `src/peak_meter.rs` | Live APO/WASAPI peak capture, hold/clip state and snapshot API |
| `src/update.rs` | GitHub release/beta update check, installer download and elevated launch |

## Behavior notes

- Top menu bar: currently exposes only the **Import/Export** dropdown, containing all session/data actions: Import Equalizer APO / Peace curve file, Export Equalizer APO curve (.txt), Paste Equalizer APO / Peace curve text, Copy generated config, Reset all..., and Restore backup.... Other top-level menus will be added when they have real actions.
- Processing switch: clicking the header **Processing Active/Inactive** badge toggles `Bypass all filters`, disabling all EQ and applied Room Simulator processing (matching the Master-card bypass checkbox) and writing the updated config immediately; the change participates in undo.
- Output peak meter: the connection strip includes a live **PEAK** meter fed by the Equalizer APO post-mix APO's output tap, immediately after preamp, filters and Room Simulator processing and before the Windows output channel. It shows the current peak bar and a peak-hold marker that stays at new peaks for about 500 ms and then decays back down, and turns red with a **CLIP** latch when samples reach full scale (0.999, about -0.01 dBFS) or peak above -1 dBFS. Click the meter to reset the peak hold and clip latch; hover for current/held peak dBFS, active meter source and capture errors. If the post-APO tap is unavailable, the meter falls back to WASAPI loopback of the default playback endpoint. The adjacent **L/R** toggle splits the meter into separate left and right channel meters with independent peak-hold and clip state. It monitors only the default render endpoint, so exclusive-mode endpoints or missing output devices may show `--`.
- Equalizer curve import/export: **Import/Export → Import Equalizer APO / Peace curve file** loads Equalizer APO `config.txt` files (`Preamp`, numbered `Filter N:` biquad lines including PK/PEQ/LP/HP/BP/LS/HS/LSC/HSC/NO/AP aliases, `Channel:` directives, `GraphicEQ`, and relative `Include:` files) plus Peace Equalizer `.peace` presets (`Preamp`, `FrequencyN`/`GainN`/`QualityN`, `FilterN` type ids, `DisabledN`, and `GraphicEQ=1`). **Paste Equalizer APO / Peace curve text** opens a text box for pasting the same config/preset text directly (Ctrl+V). **Export Equalizer APO curve (.txt)** writes the current curve in the same APO notation: `Preamp: -14.37`, numbered `Filter N: ON LSC Fc ... Hz Gain ... dB Q ...` lines (with `Channel:` directives when bands carry channel targets), or `GraphicEQ:` in GEQ mode.
- EQ modes: the Equalizer master card offers **PEQ — per-band filter types** (GEQ disabled; each band has its own filter type PK/LSC/HSC/LP/HP/BP/NO/AP and Q, exported as numbered `Filter N:` lines) and **GEQ — graphic clamped curve** (graphic points joined linearly in log-frequency, each segment clamped to the next point, exported as `GraphicEQ:`; type/Q columns are disabled). Band frequencies span 1 Hz–20 kHz in PEQ mode and the graph axis shows the sub-20 Hz range down to 1 Hz. Filter points on the graph track the GEQ curve, and mode changes participate in undo. Clicking a filter point on the graph selects its row and scrolls the band list so that row is centered; the band list is sized to show about five bands at once. The Master card's **Band Q mode** selector offers **Constant** (fixed entered Q), **Proportional** (Q scales with `|gain| / 6 dB`, wider at low gain and narrower at high boost/cut), and **Asymmetric** (boost Q stays constant; cut Q scales with `|gain| / 3 dB`, widening cuts below -3 dB and narrowing cuts beyond -3 dB). Q modes apply to gain-bearing types PK/LSC/HSC, participate in undo, persist in state/saved configs, show the effective Q in the selected-band editor, and are written as the effective Q in exported `Filter N:` lines.
- Saved configurations: the Equalizer sidebar includes a **Saved configurations** card (replacing the old Room simulation shortcut) with a name field, Save current configuration, and a dropdown of saved configurations with Load/Delete buttons. Configurations store the full EQ state (bands, preamp, bypass, range, PEQ/GEQ mode, channels) in `saved-configs.json` in the active data directory; loading is undoable. Room Simulator remains accessible from the top tab bar.
- Saved rooms: the Room Simulator setup panel has a Saved rooms card where you can name and save the current room (dimensions, materials, listener, speakers, mix of all settings), then load or delete saved rooms from a dropdown. Saved rooms persist in `saved-rooms.json` in the active data directory; loading a room updates the simulator/edits and re-applies the BRIR circuit when enabled.
- Room dimensions and units: width and depth accept 1.5–50 m and height accepts 1.5–25 m (the live C++ room engine uses the same limits). The Room geometry card has a persisted **Units** selector for **Metric (m, °C)** and **Imperial (ft, °F)**; switching units converts dimension inputs, listener/speaker positions and heights, plan/3D dimension labels, saved-room labels, physics metrics (speed, volume, area, mean free path), temperature and BRIR download names for display, while room state and audio parameters remain in SI units. The preference is stored in `ui-units.json` in the active data directory.
- Per-wall materials: right-click any wall in the top-down plan or 3D view to choose its material from the context menu; only that wall changes. Current per-wall assignments are listed in the Room geometry card. The global **Wall material** field applies to all four walls and clears individual overrides, while per-wall choices persist in `room-state.json` and feed the Rust synthesis, metrics and C++ room engine independently.
- Resizing a room by any path (top-down edge/corner drag, 3D W/D/H handles, or width/depth/height fields) restores the centered listener and symmetric, equidistant default speakers while preserving facing, gain and polarity.
- Speakers now have a per-speaker vertical coordinate (`z`, 0..room height; default 1.2 m). Edit it in the speaker cards or drag a speaker icon vertically in the 3D viewport; the vertical position feeds image-source geometry and BRIR synthesis.
- Live room updates: the generated circuit is a single `DynamicConvolution: LyraEQRoom` directive; the C++ filter directly renders early reflections in real time (image sources up to order 4 via fractional-delay history, per-bounce-combination 7-band material absorption FIRs, exact 0.0.8 head-shadow/pinna direct kernel, ear resonance, and an aligned dry mix) with no Equalizer APO `Copy:`/`Channel:` lines. The late diffuse tail uses the exact 0.0.8 generative model (four deterministic 7-band decaying-noise IRs convolved via libHybridConv/FFTW), rebuilt off the audio thread only when room geometry/materials/RT60 settings change and crossfaded over 100 ms, so treble decay matches the original while listener/speaker motion updates continuously. Room edits publish a compact 256-byte snapshot immediately to the `%PUBLIC%\LyraEQ\room-params-v1.bin` shared mapping; the filter smooths geometry (~8 ms) and path parameters (~6 ms) so moving the listener, facing, or speakers changes delays/gains continuously with minimal latency and no config reloads. Metrics and visual room views remain synchronous; preview/WAV export still use the full offline BRIR synthesis.
- Room sources and woofers: main speakers A/B and up to four movable woofers labeled **WF**, **WF2**, etc. Add/remove woofers from Room setup or the Advanced speaker-match panel; move them in the top-down plan or set X/Y/height numerically, and drag their height in 3D. WF sources are bass-only, low-pass filtered at the room **WF low-pass** setting (40–200 Hz, 24 dB/oct, default 80 Hz) so higher frequencies do not pass through them; the same cutoff shapes the room-aware speaker-match crossover. Woofers merge with A/B in BRIR synthesis, reflection summaries, room-aware speaker targets, the live shared-memory snapshot and the C++ room engine.
- Headphone correction (Room Simulator → right-side **Advanced** island): selectable correction target — **AutoEq headphone target** (downloads the AutoEq headphone catalog (`results/INDEX.md`) into `headphone-curves/` in the active data directory, searches/selects from all catalog entries, downloads and caches each selected headphone's FR CSV and AutoEq `ParametricEQ.txt`, renders the headphone FR, target and correction curves) or **Measured speaker pair + room** (downloads the Spinorama metadata and lists all high-quality measured speakers, caches selected on-axis FR curves under `speaker-curves/`, and computes a correction matching the headphone to the selected speaker curve plus the current room pair and room WF woofers using a selectable crossover; re-apply after room or woofer edits). Both headphone and speaker pickers use live search suggestions with clickable matches instead of scrolling catalogs. Applied corrections are persisted in `headphone-correction.json`, appended to generated Equalizer APO config after the room circuit (respecting global bypass), and applied to Room Simulator preview playback and BRIR WAV downloads.
- Room EQ bypass: the Equalizer APO room circuit card has **Bypass EQ curve for room simulation**, persisted in `room-applied.json` as `bypassEq`. The bypass applies only to the room-simulation input: when original channels are mixed in, the main EQ bands and preamp are applied to the dry/original channels as usual (channel-routed via `Copy:`/`Channel:`), then mixed with the un-EQed room output; headphone correction stays after the mix. With original-channel mix disabled, the main EQ curve is omitted.
- Device Management: the top bar next to **Import/Export** and **Help** has a **Device Management** dropdown with **Select active audio devices...**. It lists active playback and capture endpoints from `MMDevices` with checkboxes for enabling/disabling Lyra EQ / Equalizer APO processing independently per device. Applying changes writes the endpoint FxProperties registry entries (preserving third-party APOs) and requests administrator elevation through `LyraEQ.exe --device-job <file>` when needed; `Refresh` reloads the list and the current status is shown for each device.
- Head tracking: the Room Simulator setup panel includes a **Head tracking (Argus)** card. When enabled, a background worker opens the selected webcam, runs Argus face detection + 468-point face mesh + PnP head pose (models shipped in `studio/Models` and deployed beside the exe), and updates `room.listener.facing_deg` live from smoothed yaw. Listener facing is `base_facing_deg - (yaw_deg - yaw_center_deg) * yaw_multiplier` by default (default multiplier 2.0×; subject-left/positive yaw turns the listener counter-clockwise from above; "Invert yaw direction" flips it). The first valid pose after enabling auto-centres head yaw and Listener facing at 0°; **Recentre** explicitly treats the current head position as 0° and zeroes Listener facing. **Calibrate** runs a three-pose guided calibration (center, turn left 90°, turn right 90°); press **Space** to confirm each pose while Listener facing is held at 0°, the confirmed center pose is treated as 0° in every readout, Listener facing is zeroed to that calibration, and the measured left/right yaw span derives the yaw multiplier so ±90° head turns map to ±90° room facing. Changing the yaw multiplier scales movement around that center without shifting it. Poses with `PoseRms > 15 px` are treated as low confidence and no face/pose holds the last facing. Listener facing stays live in the APO room snapshot; `head-tracking.json` stores enabled/camera index/FOV/multiplier/center yaw/invert/center facing. Requires x64 AVX2/FMA; the webcam is optional — with no device the card reports "No webcam found" and normal manual facing remains available.
- Original channel mix: enable "Play original unedited channels over the room simulation" below the apply-circuit option and set its volume in dB (-60..+6 dB; default -6 dB). The dry L/R channels are mixed inside the C++ room filter using the optional dB parameter on the `DynamicConvolution: LyraEQRoom <dB>` line (config changes only for the original-mix toggle/level, never for room edits). Both dry channels share a delay equal to the nearest speaker's propagation delay plus ear-FIR latency so original transients align with the room direct arrival rather than doubling kicks; the delay is smoothed while moving. The setting persists in `room-applied.json` as `originalMixEnabled` / `originalMixDb` and applies in the Play preview.
- Room preamp: the Room Simulator circuit section includes a **Room preamp** control (-60..0 dB, default 0 dB) that down-amplifies only the room-simulated output (early reflections and late tail). There is no automatic limiter on room volume, so use the preamp to prevent clipping when a speaker is close to the listener. Original channels, the original-channel dry mix, and Play preview dry mix are unaffected. The gain is sent live through the shared room parameter snapshot (`roomPreampDb` at shared offset 12), applied smoothly in C++ without rewriting the config, and persisted in `room-applied.json` as `roomPreampDb`.
- State persistence remains debounced until editing stops (~350 ms idle); live room parameters are published immediately on every room edit while state-file writes wait for idle. Writes are atomic with retry; the original non-Lyra EQ config is backed up once as `<target>.eapo-studio-backup`.
- Lyra EQ stores its state files in `ui\data` (EQ/room/saved configurations/theme) and accepts legacy `# Equalizer APO Studio` generated config headers without overwriting the original-config backup.
- The interface uses a theme selection menu in the header with **Crimson (Red)** (default), **Cyan**, **Ember (Orange)**, **Emerald (Green)**, **Violet**, and **Cobalt (Blue)** dark palettes. The selected theme is applied immediately and persisted in `ui\data\ui-theme.json`; the product name/executable are **Lyra EQ** / `LyraEQ.exe`.
- `launch-studio-native.cmd` and `ui\launch-studio.cmd` launch the native `LyraEQ.exe`; the legacy browser UI has been removed.
