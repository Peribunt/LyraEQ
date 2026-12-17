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

Shipped installs use `LyraEQ-Setup.exe` (source in `installer/`, details in `docs/shipping.md`). The wizard elevates via UAC, lets the user select playback/capture audio devices for Equalizer APO support, offers optional desktop and Start Menu shortcuts, installs the optimizer runtime and Lyra EQ, and creates `LyraEQ-Uninstall.exe` while preserving legacy Equalizer APO files and keeping the shared engine usable by other Equalizer APO-compatible applications.

## Build and test

```bat
cd studio
cargo test
cargo build --release
```

Requires the stable Rust MSVC toolchain (`x86_64-pc-windows-msvc`). Release output: `studio\target\release\lyra-eq.exe`.

## Architecture

| Module | Role |
| --- | --- |
| `src/main.rs` | eframe native window entry point and CLI |
| `src/app.rs` | Studio shell, EQ graph/table/editor, undo, presets, import/export, backups, shortcuts |
| `src/dsp.rs` | EQ state normalization, Equalizer APO config generation, RBJ biquad arithmetic |
| `src/studio.rs` | Direct target/config writer, atomic writes, one-time backup, state persistence, BRIR files, winmm preview playback |
| `src/room_data.rs` | Room model, materials, ear resonance, Sabine/Eyring metrics, default source placement |
| `src/room_acoustics.rs` | 3D shoebox image-source enumeration and reflection summaries |
| `src/room_audio.rs` | Deterministic BRIR synthesis, per-speaker responses, FFT convolution, WAV encoding, test stimuli |
| `src/room_simd.rs` | Runtime-dispatched AVX-512/AVX2/scalar f64 kernels for BRIR synthesis and FFTs |
| `src/room_config.rs` | Equalizer APO BRIR convolution circuit snippet |
| `src/room_topdown.rs` | Top-down plan layout and edge/corner/icon hit testing |
| `src/room_view3d.rs` | Perspective camera/view-frustum projection, 3D handles and hit testing |
| `src/room_ui.rs` | Native Room Simulator tab: top-down canvas, 3D viewport, charts, BRIR export/apply |

## Behavior notes

- Top menu bar: currently exposes only the **Import/Export** dropdown, containing all session/data actions: Import Equalizer APO / Peace curve file, Export Equalizer APO curve (.txt), Paste Equalizer APO / Peace curve text, Copy generated config, Reset all..., and Restore backup.... Other top-level menus will be added when they have real actions.
- Processing switch: clicking the header **Processing Active/Inactive** badge toggles `Bypass all filters`, disabling all EQ and applied Room Simulator processing (matching the Master-card bypass checkbox) and writing the updated config immediately; the change participates in undo.
- Output peak meter: the connection strip includes a live **PEAK** meter fed by the Equalizer APO post-mix APO's output tap, immediately after preamp, filters and Room Simulator processing and before the Windows output channel. It shows the current peak bar and a peak-hold marker that stays at new peaks for about 500 ms and then decays back down, and turns red with a **CLIP** latch when samples reach full scale (0.999, about -0.01 dBFS) or peak above -1 dBFS. Click the meter to reset the peak hold and clip latch; hover for current/held peak dBFS, active meter source and capture errors. If the post-APO tap is unavailable, the meter falls back to WASAPI loopback of the default playback endpoint. The adjacent **L/R** toggle splits the meter into separate left and right channel meters with independent peak-hold and clip state. It monitors only the default render endpoint, so exclusive-mode endpoints or missing output devices may show `--`.
- Equalizer curve import/export: **Import/Export → Import Equalizer APO / Peace curve file** loads Equalizer APO `config.txt` files (`Preamp`, numbered `Filter N:` biquad lines including PK/PEQ/LP/HP/BP/LS/HS/LSC/HSC/NO/AP aliases, `Channel:` directives, `GraphicEQ`, and relative `Include:` files) plus Peace Equalizer `.peace` presets (`Preamp`, `FrequencyN`/`GainN`/`QualityN`, `FilterN` type ids, `DisabledN`, and `GraphicEQ=1`). **Paste Equalizer APO / Peace curve text** opens a text box for pasting the same config/preset text directly (Ctrl+V). **Export Equalizer APO curve (.txt)** writes the current curve in the same APO notation: `Preamp: -14.37`, numbered `Filter N: ON LSC Fc ... Hz Gain ... dB Q ...` lines (with `Channel:` directives when bands carry channel targets), or `GraphicEQ:` in GEQ mode.
- EQ modes: the Equalizer master card offers **PEQ — per-band filter types** (GEQ disabled; each band has its own filter type PK/LSC/HSC/LP/HP/BP/NO/AP and Q, exported as numbered `Filter N:` lines) and **GEQ — graphic clamped curve** (graphic points joined linearly in log-frequency, each segment clamped to the next point, exported as `GraphicEQ:`; type/Q columns are disabled). Filter points on the graph track the GEQ curve, and mode changes participate in undo. Clicking a filter point on the graph selects its row and scrolls the band list so that row is centered; the band list is sized to show about five bands at once.
- Saved configurations: the Equalizer sidebar includes a **Saved configurations** card (replacing the old Room simulation shortcut) with a name field, Save current configuration, and a dropdown of saved configurations with Load/Delete buttons. Configurations store the full EQ state (bands, preamp, bypass, range, PEQ/GEQ mode, channels) in `saved-configs.json` in the active data directory; loading is undoable. Room Simulator remains accessible from the top tab bar.
- Saved rooms: the Room Simulator setup panel has a Saved rooms card where you can name and save the current room (dimensions, materials, listener, speakers, mix of all settings), then load or delete saved rooms from a dropdown. Saved rooms persist in `saved-rooms.json` in the active data directory; loading a room updates the simulator/edits and re-applies the BRIR circuit when enabled.
- Resizing a room by any path (top-down edge/corner drag, 3D W/D/H handles, or width/depth/height fields) restores the centered listener and symmetric, equidistant default speakers while preserving facing, gain and polarity.
- Speakers now have a per-speaker vertical coordinate (`z`, 0..room height; default 1.2 m). Edit it in the speaker cards or drag a speaker icon vertically in the 3D viewport; the vertical position feeds image-source geometry and BRIR synthesis.
- Original channel mix: enable "Play original unedited channels over the room simulation" below the apply-circuit option and set its volume in dB (-60..+6 dB; default -6 dB). The dry L/R channels are mixed on top of the BRIR output at that gain in the applied Equalizer APO circuit (`Copy: L=R0A1L+R0B2L+<gain>*L ...`, regenerated after edits settle) and in the Play preview. The setting persists in `room-applied.json` as `originalMixEnabled` / `originalMixDb`.
- Room edits are debounced and deferred until the drag ends or editing stops (~350 ms idle), so continuous resizing/dragging does not write config, state or BRIR files mid-gesture. Writes are atomic with retry; the original non-Lyra EQ config is backed up once as `<target>.eapo-studio-backup`.
- Lyra EQ stores its state files in `ui\data` (EQ/room/saved configurations/theme) and accepts legacy `# Equalizer APO Studio` generated config headers without overwriting the original-config backup.
- The interface uses a theme selection menu in the header with **Crimson (Red)** (default), **Cyan**, **Ember (Orange)**, **Emerald (Green)**, **Violet**, and **Cobalt (Blue)** dark palettes. The selected theme is applied immediately and persisted in `ui\data\ui-theme.json`; the product name/executable are **Lyra EQ** / `LyraEQ.exe`.
- `launch-studio-native.cmd` and `ui\launch-studio.cmd` launch the native `LyraEQ.exe`; the legacy browser UI has been removed.
