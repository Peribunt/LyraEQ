# Room Simulator

Lyra EQ includes a deterministic native room acoustic simulator implemented in
Rust (`studio/src/room_*.rs`). It models a rectangular listening room, surface
absorption, listener and speaker geometry, early reflections, and a simplified
outer-ear response, then synthesizes a stereo/4-channel binaural room impulse
response (BRIR) for native preview, WAV export, and Equalizer APO convolution
snippets. No audio, image, web, or network assets are used.

## Modules

| Module | Role |
| --- | --- |
| `studio/src/room_data.rs` | Constants, material data, room state normalization, speed of sound, ear curve, Sabine/Eyring metrics |
| `studio/src/room_acoustics.rs` | Rectangular-room 3D image-source enumeration, reflection counts, ear geometry |
| `studio/src/room_audio.rs` | Discrete multi-channel BRIR synthesis, float32 WAV encoding, test stimuli, native playback |
| `studio/src/room_simd.rs` | Runtime-dispatched AVX-512/AVX2/scalar f64 kernels for FIR, path accumulation, tail bank and FFTs |
| `studio/src/room_config.rs` | Equalizer APO BRIR convolution config generator |
| `studio/src/room_topdown.rs` | Top-down room layout transforms and drag hit-testing |
| `studio/src/room_view3d.rs` | 3D perspective projection, view-frustum math, dimension handles and hit-testing |
| `studio/src/room_ui.rs` | Native egui Room Simulator controls, 2D/3D views, preview, saved rooms, persistence |

## Physics model

All units are meters, seconds, hertz, decibels, and degrees.

### Speed of sound and room state

Dry-air speed of sound uses the ideal-gas approximation:

$$c = 331.3 \sqrt{1 + \frac{T_C}{273.15}} \ \text{m/s}$$

Temperature is clamped to 0–40 °C. Room state is normalized and clamped:
width/depth 1.5–20 m, height 1.5–6 m, reflection order 0–6 (default 4), and
maximum reflection time 20–1000 ms (default 250). Walls along X use
`wallMaterial`, the floor uses `floorMaterial`, and the ceiling uses
`ceilingMaterial`. Listener and default speaker heights are 1.2 m; speakers also
carry a saved vertical `z` coordinate (0..room height). The listener faces 0°
toward `-Y` with 90° toward `+X`. The default layout places the listener at the
room centre and speakers A/B symmetrically in front at 25%/75% width and 25%
depth; resizing width, depth, or height restores this layout while preserving
listener facing, speaker gain, polarity, and height.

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
deterministic diffuse late tail shaped by RT60. The synthesis is normalized to
avoid clipping. `synthesizeRoomSpeakerResponses()` produces one stereo ear pair
per speaker for 4-channel convolution with energy/response normalization.
Synthesis stays in f64 and uses runtime-dispatched AVX-512/AVX2/scalar kernels
in `room_simd.rs` (FIR shaping, path accumulation, tail biquads, DIF/DIT FFTs,
complex multiply and magnitude extraction); all ISA paths are bit-identical.
`renderTestStimulus()` provides click, noise, and logarithmic sweep preview
signals. Float32 RIFF/WAVE encoding writes stereo BRIR downloads and 4-channel
BRIRs for Equalizer APO.

### Equalizer APO room circuit

Enabling the applied room circuit writes a 4-channel BRIR per supported sample
rate (44.1, 48, 96, 192 kHz) beside the active config
(`<config dir>/room-brir-<rate>.wav`). The generated snippet uses `If:` /
`ElseIf:` sample-rate branches to copy `L`/`R` to virtual speaker channels,
apply `Convolution: room-brir-<rate>.wav`, and mix the binaural speaker outputs
back to `L`/`R`. BRIR files must stay in the config directory because Equalizer
APO runs in `audiodg` under LocalService, which cannot read user profile data
directly. Optional original-channel mix settings add the dry L/R channels over
the BRIR output at a configurable gain.

## UI workflow

Open the **Room Simulator** tab in Lyra EQ:

- Edit room width, depth, height, temperature, wall/floor/ceiling materials,
  reflection order, maximum reflection time, listener facing, and per-speaker
  gain, polarity, and vertical height.
- Drag speakers or the listener in the top-down plan, drag room edges/corners
  to resize, or use the 3D viewport to orbit/zoom/rotate and drag its W/D/H
  resize handles and speaker height handles.
- Inspect speed of sound, ear/head geometry, volume, absorption, Sabine/Eyring
  RT60, reflections, and reflection-order charts.
- Preview synthesized BRIR responses with Play/Stop using the native audio
  output; download the stereo BRIR WAV; copy the generated Equalizer APO
  snippet.
- Save/load/delete named rooms in the Saved rooms card.
- Toggle **Apply room circuit to all Equalizer APO audio devices** and the
  original-channel mix option; changes are debounced and written atomically.

## Persistence

- `ui/data/room-state.json` (repository) or
  `%LOCALAPPDATA%\Lyra EQ\room-state.json` (installed) — current room/layout.
- `ui/data/room-applied.json` or `%LOCALAPPDATA%\Lyra EQ\room-applied.json` —
  applied-circuit, original-mix, and preview settings.
- `ui/data/saved-rooms.json` or `%LOCALAPPDATA%\Lyra EQ\saved-rooms.json` —
  named saved rooms.
- `<active config dir>/room-brir-<rate>.wav` — BRIR convolution files.

## Tests

Run from the repository root:

```bat
cd studio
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
  `L`/`R` with binaural room output; only 44.1/48/96/192 kHz branches are
  generated (other sample rates pass through dry).
- Values are design/educational estimates, not medical or room-certification
  measurements.
