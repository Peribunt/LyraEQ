# Changelog

All notable changes to Lyra EQ are documented here.

## [1.6.0] - 2026-12-26

### Added

- **Head source mode** in Room → Speakers → Source: switch between **Speakers**
  (placed speaker emulation) and **Head** (normal headphone L/R channels at the
  listener's head). In Head mode the direct L/R signal passes through unchanged
  while room reflections and the late tail radiate from the listener position;
  speaker placement is saved and resumes when switching back. Persisted as
  `RoomState.sourceMode`, `LyraRoom 16` presets and the shared snapshot limiter
  bit; offline synthesis, live engine, analysis and BRIR export all support it.
- **Head tracking face-mesh overlay**: the webcam preview now draws the live
  468-point Argus face-mesh wireframe over the detected face, following
  **Flip preview** and the preview's aspect-fit scaling.
- **Binaural directivity tuning**: reduced ear-canal resonance mix, pinna cue
  gains and head-shadow high-frequency attenuation in both live and offline
  synthesis to remove the cupped/muffled direct sound while retaining spatial
  cues.

### Fixed

- **Zero reflection rate**: offline synthesis now applies the reflection-rate
  kernel to the late tail after normalization (instead of renormalizing it back
  to full level) and honors non-gain reflection filter shapes, so 0% gain
  filters mute both early reflections and the tail.
- **Live reflection-rate wet muting**: verified zero-rate shelves mute the
  live wet reflections and tail while leaving the direct path untouched.

### Changed

- Stable release build version: `1.6.0` (backend `1.6.0`).

## [1.5.0] - 2026-12-25

### Added

- **Theme presets** in Advanced → Preferences: 20 palettes across dark and light
  themes, including Cobalt, Crimson, Cyan, Ember, Emerald, Forest, Midnight,
  Nord, OLED, Rose, Slate, Sunset, Violet, Warm, Cream, Day, Mint, Paper, and
  Sky. Presets are sorted by tone and name in a compact responsive grid, and
  the procedural grain background persists across every palette.
- **Binaural directivity / ear-acoustics amount** control (0–100%) in Room →
  Sound Adjustments → Image. It scales head shadow, pinna cues, and ear
  resonance in both live and offline synthesis: 0% gives a flat stereo direct
  path while preserving latency, and 100% preserves the full binaural model.
- **Reflection rate filter shapes**: Bell, Low shelf, High shelf, Low cut, High
  cut, Notch, Band pass, and All pass, with per-filter Band n power toggle,
  previous/next navigation, trash removal, shape preview, and live output
  spectrum visualizer behind the reflection graph.
- **Sound Adjustments** controls for clarity, pre-delay, early/late balance,
  HF damping, tail decay, wet/presence ducking, wet limiter, wet width, bass
  mono, and Default/Dense/Critical/Live presets.
- **Manual hearing test** with per-ear correction after headphone EQ and
  shared preamp headroom.
- **Movable bass-only WF woofers** with a shared 24 dB/oct low-pass filter
  (40–200 Hz) in offline synthesis and the live C++ room engine, plus speaker
  matching against the room woofers.
- Runtime AVX-512/AVX2/SSE2/scalar DSP dispatch, hybrid partitioned
  convolution, direct shared-memory room parameter transport, and live room
  analysis.

<p align="center">
  <img src="assets/features/desk-preferences.png" alt="Lyra Desk Preferences showing 20 dark and light theme presets" width="760"><br>
  <em>Theme presets in Advanced → Preferences</em>
</p>

<p align="center">
  <img src="assets/features/desk-binaural.png" alt="Lyra Desk Sound Adjustments showing the Binaural directivity slider at 100%" width="760"><br>
  <em>Binaural directivity amount in Room → Sound Adjustments → Image</em>
</p>

<p align="center">
  <img src="assets/features/desk-sound.png" alt="Lyra Desk Sound Adjustments with reflection-rate filters and live weighted spectrum" width="760"><br>
  <em>Reflection-rate filters and live weighted spectrum in Sound Adjustments</em>
</p>

### Fixed

- **Routed room EQ bypass** no longer re-applies the main EQ to the raw Music
  relay. While `bypassEq` is active, the physical-output chain is emitted
  under `Stage: pre-mix` so Media and system sounds keep their EQ and
  correction while Music keeps the room-bypassed chain.
- **Original-channel dry path quality**: the dry mix now uses a 24-tap
  Hann-windowed sinc fractional delay instead of linear interpolation, removing
  high-frequency rolloff and muffled sound when room trim is low and only the
  original channels are audible.
- **Original-channel EQ bypass semantics**: with EQ bypass enabled and original
  channels mixed in, the main EQ/preamp still applies to the dry channels,
  while the room wet path is un-EQed and headphone correction follows the final
  mix.

### Changed

- Room preset format is now `LyraRoom 15`, adding the binaural amount while
  remaining backward-compatible with older presets.
- The 512-byte shared room snapshot stores the binaural amount in spare bits of
  the reflection-filter packing, preserving the existing layout.
- Stable release build version: `1.5.0` (backend `1.5.0`).

### Previous releases

- Beta releases: `1.5.0b`, `1.2.0b`, `1.1.5b`, `1.1.1b`, `1.1.0b`
- Stable releases: `1.0.7`, `1.0.6`, `1.0.5`, `1.0.0`

See [GitHub Releases](https://github.com/Peribunt/LyraEQ/releases) for older
release notes and downloads.
