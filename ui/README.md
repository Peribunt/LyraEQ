# `ui/` — Lyra EQ runtime data

The legacy Node/Edge browser UI has been removed. All UI code now lives in
`../studio/` (native Rust + eframe/egui).

This directory remains for compatibility with the native app's repository data
layout:

- `data/state.json` — EQ bands, preamp, bypass, range, and curve mode
- `data/room-state.json` — Room Simulator room/layout state
- `data/room-applied.json` — applied room-circuit toggle and original-mix settings
- `data/saved-configs.json` — saved EQ configurations
- `data/saved-rooms.json` — saved rooms
- `data/ui-theme.json` — selected theme
- `launch-studio.cmd` — launches `../LyraEQ.exe`
