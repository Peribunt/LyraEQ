# Lyra EQ room simulator

For the DirectX 11 app, see [Desk controls](../README.md#lyra-desk-controls).
Desk uses `src/desk/room_view.cpp`, `src/desk/scene.cpp` and `src/engine/room.cpp`.
Desk has 12 layouts and 24 finishes. Its live processor uses the extra finishes’ own
absorption curves and spreads scattered reflections across time and ears. Only
absorbed energy shortens the estimated decay; an all-diffuser room shows infinite
RT60, though playback still uses a bounded tail. These additions are specific to
Desk and its matching audio driver, not the standalone Studio preview or WAV export.

This document describes the shared Rust backend (`backend/src/room_*.rs`)
and its original Studio controls.
It models a rectangular listening room, surface
absorption, listener and speaker geometry, early reflections, and a simplified
outer-ear response, then synthesizes a stereo/4-channel binaural room impulse
response (BRIR) for native preview, WAV export, and static reference responses;
the live Equalizer APO room filter renders the same physics model directly in
C++ for continuous listener/speaker motion. No audio, image, web, or network
assets are used.

## Modules

| Module | Role |
| --- | --- |
| `backend/src/audio_endpoint.rs` | Default output endpoint WASAPI sample-rate detection and rate prioritization |
| `backend/src/room_shared.rs` | Compact shared-memory room parameter publisher (`%PUBLIC%\LyraEQ\room-params-v2.bin`) for the direct APO room engine |
| `backend/src/head_tracking.rs` | Argus webcam head-pose worker and yaw→listener-facing mapping for live Room Simulator tracking |
| `backend/src/room_data.rs` | Constants, material data, room state normalization, speed of sound, ear curve, Sabine/Eyring metrics |
| `backend/src/room_acoustics.rs` | Rectangular-room 3D image-source enumeration, reflection counts, ear geometry |
| `backend/src/room_audio.rs` | Discrete multi-channel BRIR synthesis, float32 WAV encoding, test stimuli, native playback |
| `backend/src/room_simd.rs` | Runtime-dispatched AVX-512/AVX2/scalar f64 kernels for FIR, path accumulation, tail bank and FFTs |
| `backend/src/room_config.rs` | Static Equalizer APO dynamic-convolution circuit generator |

## Physics model

Internal room data and audio/config calculations use meters, seconds, hertz,
decibels, Celsius, and degrees. The Room Simulator UI offers a persisted
**Metric (m, °C)** / **Imperial (ft, °F)** display-unit selector (`ui-units.json`);
imperial display converts lengths, areas, volumes, speed and temperature while
keeping the underlying room state and audio parameters in SI units.

### Speed of sound and room state

Dry-air speed of sound uses the ideal-gas approximation:

$$c = 331.3 \sqrt{1 + \frac{T_C}{273.15}} \ \text{m/s}$$

Temperature is clamped to 0–40 °C. Room state is normalized and clamped:
width/depth 1.5–50 m, height 1.5–25 m, reflection order 0–6 (default 4), and
maximum reflection time 20–1000 ms (default 250). `wallMaterial` is the default
material for all four vertical walls, while optional `leftWallMaterial`,
`rightWallMaterial`, `frontWallMaterial`, and `backWallMaterial` overrides let
each wall use its own material; the floor uses `floorMaterial` and the ceiling
uses `ceilingMaterial`. In the Room Simulator UI, right-click a wall in the
top-down plan or 3D view to choose that wall's material alone; the existing
**Wall material** field applies a material to all four walls and clears
per-wall overrides. Listener and default speaker heights are 1.2 m; speakers also
carry a saved vertical `z` coordinate (0..room height). The listener faces 0°
toward `-Y` with 90° toward `+X`. The default layout places the listener at the
room centre and speakers A/B symmetrically in front at 25%/75% width and 25%
depth; resizing width, depth, or height restores this layout while preserving
listener facing, speaker gain, polarity, and height.

Up to four movable woofers (`woofers`, displayed as **WF**, **WF2**, ...) can be
added alongside A/B. Each woofer has x/y/z, gain and polarity like a main
speaker, appears as a draggable source in the top-down plan and 3D view, and is
merged with A/B in BRIR synthesis, reflection summaries, room-aware headphone
correction targets, and the live room engine. WF sources are bass-only: offline
synthesis and the live C++ engine apply a 24 dB/oct low-pass at
`wooferLowpassHz` (40..200 Hz, default 80 Hz) so higher frequencies do not pass
through them. In live stereo processing woofers receive the low-passed mono
`(L+R)/2` sum while A/B continue to receive left/right.

### Source mode: speakers or head

`RoomState.sourceMode` selects between `"speakers"` (default; the placed A/B
and WF sources drive the room) and `"head"` (normal headphone channels drive
the room). In head mode the placed speakers and woofers are ignored for
acoustics: the stereo input passes through directly at unity gain with no
delay or head/pinna/ear coloration, while a virtual source at the listener's
head position radiates reflections and the diffuse tail into the room. Room
dimensions, materials, reflection order/time, pre-delay, early/tail gains,
reflection-rate filters, clarity, damping, binaural amount, wet width, bass
mono, ducking, limiter and room trim shape the echoes; the direct headphone
channels remain untouched. Speaker placement is preserved in the room state
and resumes when switching back to `"speakers"`. Presets use `LyraRoom 16`;
the live shared snapshot carries the mode in bit 1 of the limiter field.

### Anthropometry and ear resonance

The listener uses average adult anthropometric constants: head width 0.155 m,
ear-to-ear span 0.175 m (head radius 0.0875 m), ear canal length 0.025 m.
The ear canal quarter-wave resonance is approximately 3.43 kHz at 20 °C.
The simplified outer-ear transfer curve (96 log-spaced points, 20 Hz–20 kHz)
sums Lorentzian dB modes (ear-canal +10.5 dB / Q 2.0, concha +4.5 dB at 4.8 kHz
/ Q 2.4, pinna +2.5 dB at 8.2 kHz / Q 1.8) with a 4 dB/octave roll-off above
12 kHz and clamping to -24..18 dB. **This is an approximate visualization model,
not measured HRTF or clinical hearing data.**

### Materials, metrics, and reflections

Nine surface types are available (`drywall`, `plaster`, `wood`, `glass`,
`concrete`, `carpet`, `hardwood`, `tile`, `acousticPanel`), each with
absorption coefficients in octave bands 125–8000 Hz; unknown ids fall back to
drywall.

`computeRoomMetrics()` computes volume $V$, surface area $S$, mean free path,
area-weighted absorption per band, the Sabine and Eyring RT60 estimates,
decay rate, reflections to -60 dB, and Schroeder frequency. Image-source
enumeration applies the exact rectangular shoebox method in 3D with per-axis
reflection families up to the requested order, excluding paths beyond the
maximum reflection time. Path delay is distance/c and spreading is modeled as
1/d; totals are summarized by order and ear.

### BRIR synthesis and WAV export

`synthesizeRoomResponse()` (default 48 kHz, up to 3 s) models every
speaker × image-source path × ear with windowed-sinc fractional delay,
1/d spreading, per-wall frequency-dependent absorption, speaker gain/polarity,
light base ear resonance, directional pinna cue, head shadow, and a
deterministic diffuse late tail shaped by RT60. The binaural path mixes the ear
resonance curve at a light 12% so the direct sound stays natural instead of
cupping, and applies the same softened binaural shaping to the reflected/tail
field. Reflection-rate filters shape both early reflections and the late tail;
a 0% gain-shape filter removes that band from the wet field. The synthesis is
normalized to avoid clipping. All room sources (A, B and any WF woofers) are synthesized;
`synthesizeRoomSpeakerResponses()` produces one stereo ear pair per source with
energy/response normalization.
Synthesis stays in f64 and uses runtime-dispatched AVX-512/AVX2/scalar kernels
in `room_simd.rs` (FIR shaping, path accumulation, tail biquads, DIF/DIT FFTs,
complex multiply and magnitude extraction); all ISA paths are bit-identical.
`renderTestStimulus()` provides click, noise, and logarithmic sweep preview
signals. Float32 RIFF/WAVE encoding writes stereo BRIR downloads and 4-channel
BRIRs for Equalizer APO.

### Equalizer APO room circuit

Enabling the applied room circuit normally writes one static Equalizer APO
directive: `DynamicConvolution: LyraEQRoom` (or
`DynamicConvolution: LyraEQRoom <dB>` when the original-channel dry mix is
enabled). There are no per-sample-rate branches or WAV filenames. Equalizer APO
remains responsible for EQ and curves; the C++ `DynamicConvolutionFilter` is a
direct real-time room renderer rather than a BRIR-convolution player. It takes
stereo `L`/`R` (A/B drive left/right, WF woofers receive the mono sum), renders
binaural output internally for all active sources, and reduces the filter chain
to stereo `L`/`R`. The generated config can optionally bypass the main EQ curve
only on the room-simulation input while the room circuit is applied (`bypassEq`
in `room-applied.json`). When original-channel mix is enabled, generated routing
uses `Copy:`/`Channel:` to apply the main EQ curve and preamp to the dry/original
channels only, delays the dry path to match the room filter's direct-arrival
latency, mixes them with the un-EQed room output, and keeps headphone correction
active after the mix; with original-channel mix disabled the main EQ curve is
omitted. The same routing is used on **Lyra Music** when app routing is active:
the relay opens a raw render stream to the physical output so the room-bypassed
Music chain is not equalized a second time. While `bypassEq` is active, the
routed physical-output chain is emitted under `Stage: pre-mix` so a raw relay
skips it while Media and system sounds keep the physical output's EQ and
correction.

Room changes no longer synthesize BRIRs or rewrite config. Whenever the room
state changes, Studio publishes a compact 512-byte snapshot to
`%PUBLIC%\LyraEQ\room-params-v2.bin` (NULL DACL; room dimensions, temperature,
per-wall/floor/ceiling 7-band absorption, reflection order/time, listener
x/y/facing, both speakers' x/y/z/gain/polarity, up to four extra WF woofers
with their active count, speaker aim/pitch/beam width, and Sound Adjustments)
using a seqlock.

The **Sound Adjustments** inspector tab adds a dense-mix control layer that is
shared by the live engine and the offline synthesis where the control is
static. Its parametric **Reflection rate** graph holds up to six filters
(20 Hz–20 kHz, Q 0.1–20, 0–100% reflection rate) with the same filter shapes
as the EQ graph: Bell, low/high shelf, low/high cut, notch, band pass and all
pass. Each filter can be enabled, bypassed, selected, removed or changed
between shapes; Bell and shelf shapes use the reflection rate as attenuation
(100% unchanged, 0% fully absorbed), while cuts, notch, band pass and all pass
shape the wet spectrum directly. Filters shape the reflected/tail field only,
leaving the direct path untouched; overlapping filters multiply. The graph
background displays a live output-spectrum visualizer weighted by the current
reflection rate, showing the reflected energy at each frequency in real time.
**Pre-delay** offsets
reflections and the late tail behind the direct sound; **Early refl.** and
**Late tail** balance the wet components; **Binaural** scales head shadow,
pinna cues and the light ear resonance from 0% (flat stereo direct path) to
100% (full binaural coloration); **Clarity**
scales wet reflections/tail and adds HF damping; **HF damping** darkens
reflections and tail; **Tail decay** scales band-dependent RT60 (bass decays
longer than mids/highs); **Wet width** and **Bass mono** shape only the wet
field; and **Wet limiter** protects the wet path. **Wet ducking** and
**Presence duck** are live time-varying processors: a high-passed transient
detector lowers the wet level during transients, and a 1–5 kHz band detector
reduces only the wet presence band while the dry direct path stays untouched.
Presets (Default, Dense, Critical, Live) set a starting point. The existing
speaker **Pattern** and **Beam width** now also attenuate direct and reflected
paths in the live engine, matching the room visualization. Dynamic ducking,
limiting and stereo wet width/bass-mono are live-path adjustments; static
BRIR export retains the room impulse response without time-varying dynamics. The APO filter polls that
snapshot every 64-sample control block and smooths geometry (~8 ms) and path
parameters (~6 ms), so dragging the listener, head orientation, or speakers
updates audio continuously with minimal latency and no bank rebuilds.

The C++ engine renders early reflections directly from the room geometry:
direct sound plus image sources up to order 4 (order 3 at 90–150 kHz, order 2 at
≥150 kHz to bound CPU) with fractional-delay reads from a per-speaker
input-history ring and distance attenuation. The direct path uses the exact
head-shadow and spectral pinna kernel design from the 0.0.8 synthesis (combined
into one causal FIR per speaker/ear), and each reflection is grouped by its
wall/floor/ceiling bounce combination (35 combinations for order 4) and filtered
through a short FIR designed from the full 7-band material absorption curves, so
each surface's material colors reflection gain, low-frequency rolloff, and
high-frequency loss like the offline BRIR synthesis. The ear-resonance FIR is
applied to the combined early + tail signal.

The late diffuse tail matches the 0.0.8 generator: a background thread builds
four deterministic 7-band decaying-noise tail impulse responses in C++ (same
Mulberry32 seeds, 125–8000 Hz bandpass filters with Q 1.4, per-band Sabine RT60
decay, `reflection * sqrt(rt/max_rt) / sqrt(f/1000)` weights, 10 ms fades, and
duration rules), normalized to the 25% early-energy ratio, and convolves them
with the stereo speaker feeds using libHybridConv/FFTW. The tail bank is rebuilt
off the audio thread only when room dimensions, surface materials, temperature,
or maximum reflection time change (80 ms debounce) and crossfaded over 100 ms;
listener/speaker movement does not rebuild it — early path delays/gains update
continuously and the tail level tracks each speaker's current early energy.
This reproduces the 0.0.8 treble decay and diffuse texture while keeping motion
direct and low-latency. The room wet output has no automatic limiter; use the
**Room preamp** to attenuate the simulation if near-field speakers make it loud
or risk clipping. The optional dry mix is applied from the directive parameter
and time-aligned to the room: both dry channels are delayed by the nearest
speaker-to-listener propagation delay plus the direct-kernel and ear-FIR group
delays (read from the same input-history ring with fractional interpolation,
smoothed while the listener or speakers move). This places the original
transients on top of the direct room arrival instead of flamming/doubling kicks,
while sharing one delay for L/R preserves the dry stereo image. Native preview,
WAV export, and the reflection charts still use the full offline Rust BRIR
synthesis for high-detail static responses. Room metrics and 2D/3D views stay
synchronous.

## UI workflow

Open the **Room Simulator** tab in Lyra EQ:

- In **Speakers → Source**, switch between **Speakers** (placed speaker
  emulation) and **Head** (normal headphone channels at the listener head).
  Head mode keeps the direct L/R channels clean and radiates room echoes from
  the listener position; speaker placement is saved while Head is active.
- Edit room width, depth, height, temperature, wall/floor/ceiling materials,
  reflection order, maximum reflection time, listener facing, and per-speaker
  gain, polarity, and vertical height.
- Drag speakers or the listener in the top-down plan, drag room edges/corners
  to resize, or use the 3D viewport to orbit/zoom/rotate and drag its W/D/H
  resize handles and speaker height handles.
  In **Real** mode, orbiting or moving a source or listener keeps the strongest
  first bounce visible between beats. Turn off **Reflections** to hide it.
- With **Auto-face** off, moving the listener leaves the cabinets pointing in
  their original directions. Walking off-axis lowers a directional main's
  level in live playback and Studio. This gain applies to the whole source,
  not separately to each reflected path. **Auto gain by distance** is on by
  default for all speakers and woofers in every built-in room. It compensates
  for distance without cancelling the off-axis drop.
- Inspect speed of sound, ear/head geometry, volume, absorption, Sabine/Eyring
  RT60, reflections, and reflection-order charts.
- Preview synthesized BRIR responses with Play/Stop using the native audio
  output; download the stereo BRIR WAV; copy the generated Equalizer APO
  snippet.
- Save/load/delete named rooms in the Saved rooms card.
- With Room on, enable **Head tracking (Argus)** to drive listener facing from webcam head
  yaw: select the camera index and horizontal FOV (default 60°), set the yaw
  multiplier (default 2.0×, range 0.25–4.0×) to make head turns more or less
  pronounced, use **Recentre** to treat the current head position as 0° while
  keeping the current room facing, or invert yaw for an alternate camera
  mounting. **Calibrate** runs a guided three-pose calibration while listener
  facing is held: (1) Center your head towards the camera, (2) Turn your head
  left 90 degrees, (3) Turn your head right 90 degrees. Confirm each pose by
  pressing **Space**; the measured left/right yaw span is used to derive a yaw
  multiplier that maps the user's ±90° head turns to ±90° of room facing. The
  confirmed center pose is treated as **0°** in all calibration and tracking
  readouts (left/right measurements are deltas from it), and **Listener facing
  is zeroed to the same calibration** (held at 0° during calibration and driven
  relative to 0° afterward); the result is shown after calibration and saved to
  `head-tracking.json`. **Recentre** likewise treats the current head position
  as 0° and zeroes Listener facing. The first valid pose after enabling
  auto-centres both head yaw and Listener facing at 0°, and listener facing is
  held when no face is visible or pose RMS exceeds 15 px. Turning the head left
  decreases listener facing by default. The listener facing field is locked
  while tracking is active. The webcam preview overlays the live 468-point
  Argus face mesh as a wireframe, mirrored with **Flip preview**.
- Toggle **Apply room circuit to all Equalizer APO audio devices** and the
  original-channel mix option; applied room changes publish compact room
  parameters live through shared memory without rewriting the config. Use
  **Room preamp** (-60..0 dB, default 0 dB) to down-amplify only the room
  simulation output (early reflections and late tail); the original channels
  and original-channel dry mix are unaffected. There is no automatic limiter
  on room volume, so lower the preamp if near-field output would clip. The
  preamp is applied live via shared memory and in the Play preview.

## Persistence

- `ui/data/room-state.json` (repository) or
  `%LOCALAPPDATA%\Lyra EQ\room-state.json` (installed) — current room/layout,
  including `sourceMode` (`"speakers"` or `"head"`).
- `ui/data/room-applied.json` or `%LOCALAPPDATA%\Lyra EQ\room-applied.json` —
  applied-circuit, original-mix, room-preamp (`roomPreampDb`), and preview
  settings.
- `ui/data/saved-rooms.json` or `%LOCALAPPDATA%\Lyra EQ\saved-rooms.json` —
  named saved rooms.
- `ui/data/head-tracking.json` or `%LOCALAPPDATA%\Lyra EQ\head-tracking.json` —
  head tracking enabled flag, camera index, horizontal FOV, yaw multiplier,
  centered yaw zero, yaw inversion, and center room facing.
- `%PUBLIC%\LyraEQ\room-params-v2.bin` — compact live room parameter snapshot
  read by Equalizer APO's direct room simulation filter.
- `Models/argus_face_detector.agn` and `Models/argus_face_mesh.agn` — Argus
  face detector and face-mesh models deployed beside the executable (bundled
  copies live in `studio/Models`; `ARGUS_ROOT` selects the `Argus.lib` link
  directory at build time).

## Tests

Run from the repository root:

```bat
cd backend
cargo test
```

## Limitations

- The room is a rectangular shoebox; non-rectangular geometry, furniture,
  diffraction, and room-to-room coupling are not modeled.
- Ear resonance, pinna cue, and head-shadow kernels are simplified
  approximations, not measured/personalized HRTF data.
- The late tail is a deterministic stochastic approximation, not a full wave
  or ray-traced simulation.
- The applied circuit maps stereo `L`/`R` to virtual speakers A/B and replaces
  `L`/`R` with binaural room output. The live APO engine caps geometric early
  reflections at order 3 (2 at ≥150 kHz) and uses an FDN late tail for speed;
  static preview/export uses the full offline BRIR synthesis.
- Values are design/educational estimates, not medical or room-certification
  measurements.
