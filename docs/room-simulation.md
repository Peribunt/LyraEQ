# Room Simulator

Equalizer APO Studio includes a dependency-free, deterministic room acoustic simulator. It models a rectangular listening room, its surface absorption, listener geometry, early reflections, and a simplified outer-ear response; it then synthesizes a stereo binaural room impulse response (BRIR) for in-browser preview, WAV export, and Equalizer APO snippets. No audio, image, or network assets are used.

The implementation is shared between Node and the browser:

| Module | Role |
| --- | --- |
| `ui/room-data.mjs` | Constants, material data, room state normalization, speed of sound, ear curve, Sabine/Eyring metrics |
| `ui/room-acoustics.mjs` | Rectangular-room 3D image-source enumeration, reflection counts, ear geometry |
| `ui/room-audio.mjs` | Discrete multi-channel BRIR synthesis, stereo float WAV encoder, test stimuli |
| `ui/room-config.mjs` | Equalizer APO config snippet generator |
| `ui/room-topdown.mjs` | Canvas top-down room rendering and hit-testing |
| `ui/room-charts.mjs` | Ear resonance, decay, and reflection-order charts |
| `ui/room-window.js` | Modal Room Simulator UI wired to the modules and `/api/room` |

## Physics model

All units are meters, seconds, hertz, decibels, and degrees.

### Speed of sound and room state

Dry-air speed of sound uses the common ideal-gas approximation:

$$c = 331.3 \sqrt{1 + \frac{T_C}{273.15}} \ \text{m/s}$$

Temperature is clamped to 0–40 °C. At 20 °C this yields **343.2 m/s**. The speed feeds every delay, quarter-wave resonance, and RT60 calculation.

Room state is normalized and clamped: width/depth 1.5–20 m, height 1.5–6 m, reflection order 0–6 (default 4), and maximum reflection time 20–1000 ms (default 250). The room is rectangular: walls along X use `wallMaterial`, the floor uses `floorMaterial`, and the ceiling uses `ceilingMaterial`. Listener and speaker heights are fixed at 1.2 m; the listener faces 0° toward `-Y` with 90° toward `+X`. The default layout places the listener at the room centre and speakers A/B symmetrically in front at 25%/75% width and 25% depth, equidistant from the listener; any change to room width, depth, or height restores this layout while keeping the listener facing and each speaker's gain/polarity.

### Anthropometry and simplified ear resonance

The listener uses average adult anthropometric constants:

- Head width: **0.155 m**
- Ear-to-ear span / spherical-head diameter: **0.175 m** (head radius 0.0875 m)
- Ear canal length: **0.025 m**

The ear canal is modeled as a quarter-wave resonator:

$$f_{1/4} = \frac{c}{4 L} = \frac{343.2}{4 \times 0.025} \approx 3432 \ \text{Hz} \approx 3.43 \ \text{kHz}$$

`earResonanceCurve()` evaluates a simplified outer-ear transfer curve (96 log-spaced points, 20 Hz–20 kHz) as a sum of Lorentzian dB modes: the ear-canal quarter-wave peak (+10.5 dB, Q 2.0), a concha mode at 4.8 kHz (+4.5 dB, Q 2.4), and a pinna mode at 8.2 kHz (+2.5 dB, Q 1.8), with a 4 dB/octave roll-off above 12 kHz and clamping to -24..18 dB. **This is an approximate visualization model, not a measured HRTF or clinical hearing model.**

### Material absorption

Nine surface types are included (`drywall`, `plaster`, `wood`, `glass`, `concrete`, `carpet`, `hardwood`, `tile`, `acousticPanel`), each with published-style absorption coefficients in octave bands 125, 250, 500, 1000, 2000, 4000, and 8000 Hz. `absorptionAtFrequency()` interpolates linearly against log2 frequency, clamps to 0.001–0.99, and falls back to drywall for unknown ids. For example, heavy carpet on concrete ranges from 0.08 at 125 Hz to 0.73 at 8 kHz, while bare concrete is 0.01–0.03 across the band.

### Room metrics, RT60, and reflection counts

`computeRoomMetrics()` computes volume $V$, total surface area $S$, mean free path:

$$L = \frac{4V}{S}, \qquad R = \frac{c}{L} \ \text{reflections/s}$$

and area-weighted absorption $\alpha$ per octave band (all four walls at `wallMaterial`, floor at `floorMaterial`, ceiling at `ceilingMaterial`). Per band it reports the reflection coefficient $\sqrt{1-\alpha}$ and both reverberation estimates:

$$\text{RT60}_{\text{Sabine}} = \frac{24 \ln(10) V}{c S \alpha}, \qquad \text{RT60}_{\text{Eyring}} = \frac{24 \ln(10) V}{-c S \ln(1-\alpha)}$$

Decay rate is $60 / \text{RT60}$ dB/s, and reflections before -60 dB decay equal $R \times \text{RT60}_{\text{Sabine}}$. The Schroeder frequency is $2000\sqrt{\text{RT60}_{1\text{kHz}} / V}$.

### Early reflections: 3D image sources

`enumerateImageSources()` applies the exact rectangular shoebox image-source method in 3D. Each axis uses the standard image families up to the requested reflection order, so order, bounce counts per axis, and wall/floor/ceiling hits are exact. The direct path is order 0; reflected paths are excluded when their travel time exceeds `maxReflectionTimeMs` and the remainder are sorted by delay ascending. Path delay is $d/c$ (milliseconds) and spreading is modeled as $1/d$. `computeReflectionSummary()` aggregates path and reflection counts by order for both speakers to the listener center and reports early path counts separately for each ear.

### BRIR synthesis

`synthesizeRoomResponse()` (default 48 kHz, up to 3 s, typically well under one second in Node) combines:

- **Discrete virtual channels:** every combination of 2 speakers × image-source path (direct and early reflections) × 2 ears. Each path gets a windowed-sinc fractional delay for sub-sample accuracy, $1/d$ attenuation, per-wall frequency-dependent absorption kernels derived from the material bands, speaker gain and polarity (`1` or `-1`), and a second directional ear treatment:
  - **Light base ear resonance:** the outer-ear curve is applied at 40% strength globally rather than at full gain.
  - **Front/back pinna cue:** each path's arrival direction relative to the listener's facing vector selects a subtle pinna resonance kernel ($\pm$2.2 dB near 4.8 kHz and $\pm$1.8 dB near 9.5 kHz, frontness quantized to 8 levels). Front sources are slightly brighter in this band than rear sources, giving a light front/behind cue in addition to head shadow/ITD.
- **Head shadow / ILD:** shadow strength is derived from the lateral angle between the image source and the listener's right axis, quantized to 16 levels and applied as a low-pass head kernel. Ear positions are separated by the 0.175 m ear-to-ear span along the listener's facing-right axis, so arrival-time differences arise from geometry. A left-placed speaker therefore produces more early energy at the left ear, and vice versa.
- **Speaker directivity:** reflected paths carry a per-bounce 0.5 amplitude attenuation factor approximating directional loudspeakers, keeping early reflections and room modes from overwhelming the direct sound while retaining a dense room field.
- **Diffuse late tail:** a deterministic per-ear noise tail (seeded mulberry32, separate seeds per ear and independent seeds per speaker in the per-speaker responses) shaped by per-band RT60 with envelope $\exp(-6.9078 t / \text{RT60})$, i.e. -60 dB per RT60. The tail starts near half the reflection window (capped at 80 ms) and is excluded when `includeLateTail` is false. This is the audible room echo/decay that a pure delay/crossfeed network lacks.
- **Output:** finite stereo `Float32Array` left/right channels, peak-normalized to 0.97 by default (unless silent), with peak levels and times, virtual channel count, early path count, and metrics. The synthesis is fully deterministic (no `Math.random`). `synthesizeRoomSpeakerResponses()` produces one stereo ear pair per speaker for 4-channel convolution and supports `normalization: 'energy'` or `'response'` (0.95 worst-case combined ear transfer magnitude to prevent room-gain clipping).

`renderTestStimulus()` provides deterministic mono preview signals: a short band-limited `click`, a 0.5 s pink-ish `noise` burst, and a 1 s logarithmic `sweep`.

### WAV BRIR export

`encodeStereoFloat32Wav(left, right, sampleRate)` writes a valid RIFF/WAVE file with format tag 3 (32-bit IEEE float), 2 interleaved channels, and a 44-byte header. `encodeFloat32Wav(channels, sampleRate)` generalizes this to N channels for the 4-channel Equalizer APO BRIRs. The UI downloads the preview BRIR as a stereo WAV.

### Equalizer APO room circuit (BRIR convolution)

The applied Equalizer APO circuit uses `generateRoomBrirApoConfig(room, brirFilesByRate)` and real room impulse responses rather than a short early-delay network:

- The server synthesizes a **4-channel BRIR per supported sample rate** (44.1, 48, 96, 192 kHz) using `synthesizeRoomSpeakerResponses()` with `normalization: 'response'`: channels are `[speaker A -> left ear, speaker A -> right ear, speaker B -> left ear, speaker B -> right ear]`. Each BRIR contains the full early reflection field, directional head/pinna coloring, ear resonance, and the diffuse RT60 late tail, so room echo and decay are reproduced during playback.
- The snippet uses `If:` / `ElseIf:` `sampleRate == ...` branches. In each branch it copies stereo `L` to virtual speaker A channels and `R` to virtual speaker B channels (`Copy:`), selects those four virtual channels, applies `Convolution: room-brir-<rate>.wav` (relative to the config file directory), then mixes `L = A->L + B->L` and `R = A->R + B->R`.
- BRIR files are written beside the active Studio config file (`<config dir>/room-brir-<rate>.wav`) and referenced by relative filename in `config.txt`, written atomically before the config is updated. Keeping them in the config directory is required because Equalizer APO runs in `audiodg` under LocalService, which cannot read the user profile directory (`ui/data`) by default. Device sample rates not in that list pass through dry because no `If` branch matches.
- `generateRoomApoConfig()` remains available as the older discrete early-reflection `Copy`/`Delay`/`GraphicEQ` snippet generator (48 virtual delay channels), but the studio snippet preview (`GET /api/room/snippet`) and applied room circuit use the BRIR convolution path above.

## UI workflow

Open the simulator from **Room simulator** in Studio. The modal dialog:

- Loads saved room state from `/api/room` and saves changes back with a debounced `PUT` (status shows saving/saved/error).
- Lets you edit room width, depth, height, temperature, wall/floor/ceiling materials, reflection order, maximum reflection time, and listener facing, plus speaker gain (±24 dB) and polarity. Values are clamped through room normalization (width/depth commit on change so intermediate typing does not clamp source positions; other edits apply live).
- Draws a top-down room canvas with speaker A/B icons and the listener head/ears/facing arrow. Drag speakers or the listener to reposition them inside the room, or drag any room edge or corner handle directly to resize width and depth. The opposite wall stays anchored during the drag; resizing the room restores the default source layout (listener centred, speakers symmetric and equidistant from the listener), preserving listener facing and speaker gain/polarity.
- Draws a 3D perspective viewport of the room using a fixed-FOV view frustum (`ui/room-view3d.mjs`). Drag empty space to orbit the camera, use the wheel to zoom, use Shift+drag to rotate the room (yaw/pitch) and Ctrl+drag to roll it; the Room yaw/pitch/roll inputs set the rigid view-only room orientation precisely. Drag the color-coded `W`, `D`, and `H` handles on the 3D room to resize width, depth, and height; every 3D resize restores the same default source layout (centred listener, symmetric equidistant speakers) while keeping facing, gain, and polarity. The viewport also draws the room grid, speakers, listener facing, dimension labels, a world-axis triad, and a top-down inset of the camera view frustum. Orientation and camera state are visual-only and do not alter acoustic calculations.
- Shows readouts and dark-theme charts for speed of sound, head/ear geometry, ear canal quarter-wave frequency, volume, surface area, mean free path, per-band absorption, Sabine/Eyring RT60, reflections to -60 dB, decay dB/s, and reflection counts by order.
- **Compute response** synthesizes the BRIR on demand (cached by normalized room), displays channel/path/IR/peak summaries, and **Play** renders the selected test stimulus through the Web Audio API at the device sample rate. **Stop** halts playback; **Download BRIR WAV** saves the stereo BRIR; the generated Equalizer APO snippet is shown in a text area with a **Copy** button.
- **Apply room circuit to all Equalizer APO audio devices** toggles whether that generated circuit is appended to the active Studio `config.txt` (the same config that Equalizer APO applies to every device it processes). EQ filters and preamp stay before the room block; room geometry/material changes rewrite the applied circuit automatically; Studio bypass mutes both EQ and the applied room circuit. The toggle state persists in `ui/data/room-applied.json` (via `/api/room/apply`) and is disabled by Restore Backup.

Because browsers require a user gesture to start audio, playback only begins after pressing Play.

## Persistence API

`ui/server.js` serves room state over the loopback server:

| Method | Path | Behavior |
| --- | --- | --- |
| GET | `/api/room` | Returns `{ room, applied, status: { statePath, lastWrite, error } }`. Missing or corrupt files return normalized defaults; never writes |
| PUT | `/api/room` | Validates a JSON object (400 otherwise), normalizes, atomically writes pretty 2-space JSON, returns the normalized room, `applied`, and status; when applied, rewrites the active Studio config |
| GET | `/api/room/apply` | Returns `{ applied, status }` for the room-circuit application toggle |
| PUT | `/api/room/apply` | Requires `{ applied: boolean }`, renders the 4-channel BRIR WAVs when enabling, persists `ui/data/room-applied.json`, rewrites the active Studio config with or without the room circuit, returns `{ applied, status }` |
| GET | `/api/room/snippet` | Renders/returns the current room-only BRIR convolution circuit text shown in the Room Simulator preview |
| GET | `/api/config` | Returns the exact current Studio config, including the applied room circuit when enabled |

Storage defaults to `ui/data/room-state.json`, `ui/data/room-applied.json`, and `<active config dir>/room-brir-<rate>.wav` (for the installed Studio target: `C:\Program Files\EqualizerAPO\config\room-brir-<rate>.wav`). Paths can be overridden with `startServer({ roomStatePath, roomAppliedPath, roomBrirBasePath })`. Static routes serve the room modules and window assets with JavaScript/CSS MIME types.

## Tests

Run from the repository root:

```
node --test ui/tests/room.test.mjs
```

## Limitations

- The room is a rectangular shoebox; non-rectangular geometry, furniture, diffraction, and coupling between rooms are not modeled.
- The ear resonance curve, directional pinna cue, and head-shadow kernel are simplified approximations, not measured HRTF or personalized binaural data.
- The late tail is a deterministic stochastic approximation of diffuse decay, not a full wave or ray-traced simulation.
- The applied Equalizer APO circuit maps stereo `L`/`R` to virtual speakers A/B and replaces `L`/`R` with binaural room output; other channels on multichannel devices are left unchanged. Only 44.1, 48, 96, and 192 kHz device branches are generated (other sample rates pass through dry). Room-gain normalization targets a 0.95 combined transfer peak for 20 Hz–20 kHz so full-scale material does not clip.
- `generateRoomApoConfig()` remains an early-reflection discrete-delay approximation for manual/copy use; it does not include the diffuse tail itself.
- Browser audio playback requires a user gesture and the availability of Web Audio API; WAV export does not require playback.
- Values are design/educational estimates, not medical, audiometric, or room-certification accuracy.
