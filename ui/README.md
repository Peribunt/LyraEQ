# Equalizer APO Studio — Legacy Browser UI

> The native Rust rewrite lives in `../studio/` (`LyraEQ.exe`, `launch-studio-native.cmd`) and is the default launcher. This legacy Node/Edge browser UI keeps the older Equalizer APO Studio name and remains available via `launch-studio-web.cmd` for reference and compatibility.

A local, desktop-style real-time parametric equalizer for Equalizer APO. The Studio has **no npm dependencies**: its HTTP server uses Node.js built-ins, its UI is plain HTML/CSS/JavaScript, and its magnitude preview uses the same RBJ biquad arithmetic as Equalizer APO.

## Launch

Requirements: Node.js 24+, Microsoft Edge, and Equalizer APO when live processing is desired.

- Double-click `launch-studio.cmd`, or run `node launcher.js`. This starts the loopback-only server, opens Edge in app mode with a dedicated profile under `data/edge-profile`, and stops the server after the app window closes.
- `node server.js` starts the same server and attempts to open the Studio.
- `node server.js --no-open` starts the server without opening a browser. Navigate to `http://127.0.0.1:8765` manually.
- `node server.js --port 9000 --no-open` selects another port.
- `node server.js --config "D:\EQ Sandbox\config.txt" --no-open` selects a specific target file.

The server listens only on `127.0.0.1`. The default port is 8765. The default target is the `ConfigPath` value in `HKLM\SOFTWARE\EqualizerAPO`, with `\config.txt` appended; if the registry query is unavailable, it uses `C:\Program Files\EqualizerAPO\config\config.txt`.

**Live warning:** a normal launch can replace the active Equalizer APO configuration. Save any desired existing configuration through Equalizer APO's own tools first. The Studio also makes the one-time backup described below. Use `--config` with a sandbox path for development and testing.

## Live processing and safety

Equalizer APO watches its configuration and reloads changes automatically. Its reload path applies a short (approximately 10 ms) crossfade to avoid a hard discontinuity. Changes made here can therefore affect system audio almost immediately. Use conservative gains, avoid unexpected high-Q boosts, and lower output volume when experimenting.

State changes are serialized to valid Equalizer APO commands after a short 25 ms coalescing delay. HTTP responses do not wait for each audio-configuration write. Writes use a same-directory temporary file and atomic replacement, retrying transient Windows sharing errors; if replacement is still refused, a direct write is the final fallback. The header displays the target, write status, last successful write, pending state, and errors.

### Backup and restore

Before the Studio overwrites an existing file that does not carry its generated-file header, it attempts to save the original as:

```
<target>.eapo-studio-backup
```

The backup is created exclusively and is not replaced by later Studio writes. The status API exposes its presence. **Restore Backup** restores that original file and resets Studio state to flat so that the restored file is not immediately overwritten. Keep independent backups as well: backup creation can fail if the target is not writable, and the status area reports such failures.

### Session state

The current bands, preamp, bypass, and graph range are persisted in `data/state.json`. On restart the session is restored and, by default, synchronized to the target. The bypass setting is also persisted. A bypassed Studio emits comments only (no preamp or filters); turning bypass off restores the saved filters and preamp. Disabled individual bands are retained in state but omitted from the generated configuration.

The Edge app profile is deliberately separate under `data/edge-profile`. Do not put valuable browser data in that directory.

## UI operation

- **Add band:** use Add band to create a peaking band and redistribute all band frequencies evenly across the 20 Hz–20 kHz log axis; double-click a graph location to create one at that frequency and gain without redistributing.
- **Move band:** drag its handle. Horizontal movement is logarithmic in frequency; vertical movement is gain.
- **Q:** place the pointer over a handle and use the mouse wheel.
- **Select/edit:** click a handle or table row. The editor and table expose type, enable, frequency, gain, and Q.
- **Delete:** use Delete band or the Delete key while not editing an input.
- **Undo:** press Ctrl+Z to revert the last EQ change (band add/delete/drag/wheel/numeric edit, preamp, bypass, preset, import, reset, or backup restore). A drag or wheel burst is undone as one step.
- **Preamp/bypass/range:** use their header or editor controls. Range changes only the graph display (±12, ±24, or ±48 dB).
- **Room simulator:** open it with the Room simulator button to model a rectangular room. Edit dimensions, temperature, surface materials, reflection order/time, listener facing, and speaker gain/polarity; drag room edges/corners to resize the plan directly, drag speakers or the listener on the top-down canvas, or use the 3D perspective viewport to orbit/zoom the camera, rotate/roll the room orientation, and drag the W/D/H handles to resize width, depth and height. Live readouts/charts show speed of sound, mean free path, absorption, Sabine/Eyring RT60 and reflections to -60 dB, reflection counts by order, and the simplified ear-resonance curve. Compute response synthesizes a stereo BRIR (light base outer-ear resonance plus a subtle front/back directional pinna cue per path, head shadow/ILD, ear-spacing ITD, and RT60 diffuse tail), Play previews the selected test stimulus through Web Audio, Stop halts it, and Download BRIR WAV saves the impulse response. The room circuit preview shows the actual 4-channel per-speaker BRIR convolution circuit generated for 44.1/48/96/192 kHz devices; tick **Apply room circuit to all Equalizer APO audio devices** to append it to the active Studio config (persisted in `data/room-applied.json` via `/api/room/apply`); EQ edits keep the room block, room edits regenerate the BRIRs/config, and Studio bypass mutes it. Room state loads from and saves to `/api/room` (`data/room-state.json`) as you edit. This is an approximate educational model, not a measured HRTF or certification tool; see `../docs/room-simulation.md` for the model, formulas, and limitations.

PK, LSC, HSC, LPQ, HPQ, BP, NO, and AP are supported. There is no fixed band-count limit. Configuration numbers use invariant decimal notation (frequency to 0.01 Hz, gain/preamp to 0.01 dB, Q to 0.001). Shelf lines use `LSC`/`HSC` with explicit Q, matching Equalizer APO's center-frequency Q path rather than the DCX corner-frequency adjustment. Low/high-pass, band-pass, notch, and all-pass lines include explicit Q and omit irrelevant gain.

Presets are starting points, not room corrections. Flat, Bass Boost, Vocal Presence, Loudness, and Large Room EQ intent are available. JSON import/export can save or transfer Studio sessions. Copy Config copies the exact text currently generated for Equalizer APO.

## Architecture

- `server.js`: CommonJS Node HTTP server, API, persistence, one-time backup, coalesced live writer, and atomic writes. Exports `startServer()` for the launcher and sandbox tests.
- `launcher.js` / `launch-studio.cmd`: Edge app-mode process lifecycle.
- `dsp.mjs`: shared browser/server state normalization, Equalizer APO config generation, RBJ coefficients, and log-grid response summation.
- `room-data.mjs`, `room-acoustics.mjs`, `room-audio.mjs`, `room-config.mjs`, `room-topdown.mjs`, `room-view3d.mjs`, `room-charts.mjs`: dependency-free room simulation model, image-source acoustics, BRIR synthesis/WAV export, APO snippet generation, and canvas helpers (shared Node/browser where applicable).
- `room-window.js`, `room-window.css`: Room Simulator modal UI.
- `index.html`, `styles.css`, `app.js`: dependency-free UI and canvas graph.
- `tests/backend.test.mjs`, `tests/room.test.mjs`: Node's built-in test runner and `fetch`; no packages required.

API endpoints:

| Method | Path | Purpose |
| --- | --- | --- |
| GET | `/api/state` | Current normalized state and live writer/backup status |
| PUT | `/api/state` | Replace state; accepted writes are coalesced |
| POST | `/api/reset` | Reset to flat state |
| POST | `/api/restore-backup` | Restore the one-time original and reset state |
| GET | `/api/config` | Exact currently generated Equalizer APO text |
| GET | `/api/room` | Normalized room state, applied flag, and persistence status |
| PUT | `/api/room` | Replace and atomically persist room state; rewrites the active config when applied |
| GET/PUT | `/api/room/apply` | Read or set `{ applied }`; persists `data/room-applied.json`, renders BRIRs and updates the active config with/without the room circuit |
| GET | `/api/room/snippet` | Current room-only BRIR convolution circuit text (If/ElseIf sample-rate branches, Convolution, virtual speaker/ear routing) |

Static resources are limited to the UI files. The server binds to loopback and does not need internet access, a CDN, fonts, or other assets.

## Tests

Run from the repository root:

```
node --test ui/tests/backend.test.mjs
node --test ui/tests/room.test.mjs
```

The backend tests create unique directories under `test/ui-sandbox`, start servers on ephemeral loopback ports, and always pass an explicit sandbox `--config`-equivalent path to `startServer`. They cover syntax for all filter types, response prototypes, 1000-band generation/writing, backup/restore, reset, state persistence/reload, request coalescing, and HTTP endpoints. They do not use the installed Equalizer APO config. The room tests cover room normalization/metrics, image-source counts, BRIR synthesis/WAV encoding, APO snippet generation, and `/api/room` persistence using isolated sandbox paths.
