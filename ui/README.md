# `ui/` — Lyra EQ runtime data

The DirectX 11 interface lives in `../src/desk/`. Run `launch-studio.cmd`
to open Desk. In the repository, Desk saves the current session to
`data/desk.state`. Installed builds use `%LOCALAPPDATA%\Lyra EQ` instead.

Desk can read the previous Studio EQ, room and preset files without overwriting them:

- `data/state.json` — EQ bands, preamp, bypass, range, and curve mode
- `data/room-state.json` — Room Simulator room/layout state
- `data/room-applied.json` — applied room-circuit toggle and original-mix settings
- `data/saved-configs.json` — saved EQ configurations
- `data/saved-rooms.json` — saved rooms

The old theme and head-tracking settings are not used by Desk.
