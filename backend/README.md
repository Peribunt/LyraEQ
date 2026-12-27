# Lyra EQ Backend DLL

The entire Lyra EQ backend — EQ DSP/config generation/import, room simulation,
shared-memory live room publisher, persistence, head tracking, peak meter and
update helpers — lives in the `lyra-eq-backend` crate and builds as a native
Windows DLL (`LyraEQBackend.dll`) with a stable C ABI in
`include/LyraEQBackend.h`. The existing native egui UI is just a frontend over
this backend.

## Build

```bat
cd backend
cargo test
cargo build --release
```

Outputs in `backend/target/release/`:

- `lyra_eq_backend.dll` — copy/rename to `LyraEQBackend.dll`
- `lyra_eq_backend.dll.lib` — import library (`LyraEQBackend.lib`)
- `LyraEQBackend.h` — C/C++ header at `backend/include/LyraEQBackend.h`

`tools\build_installer.cmd` builds the DLL, copies `LyraEQBackend.dll` and
`LyraEQBackend.lib` to the repository root, rebuilds `LyraEQ.exe`, and embeds
`LyraEQBackend.dll` in `LyraEQ-Setup.exe` so other UIs can load the backend
from an installed copy.

`ARGUS_ROOT` selects the Argus static library directory used for head tracking
(default `C:\Users\ReaP\source\repos\Argus`, as for Studio). Argus models live in
`studio/Models/argus_face_detector.agn` and `studio/Models/argus_face_mesh.agn`;
a consumer UI should place a `Models` folder beside its executable or set
`LYRA_ARGUS_MODELS`. The latest 468-point face mesh is exposed through
`lyra_head_tracker_mesh` as normalized x,y pairs for preview overlays.

## Integration

Any language that can call C or load a DLL can use the backend:

```cpp
#include "LyraEQBackend.h"
#include <cstdlib>
#include <cstdio>

int main() {
    char* error = nullptr;
    LyraStudio* studio = lyra_studio_create(nullptr, nullptr, 0, &error);
    if (!studio) {
        std::printf("error: %s\n", error);
        lyra_backend_string_free(error);
        return 1;
    }

    char* response = lyra_studio_call(studio, "studio.snapshot", nullptr);
    std::printf("%s\n", response);
    lyra_backend_string_free(response);

    response = lyra_backend_call("room.metrics", "{}");
    std::printf("%s\n", response);
    lyra_backend_string_free(response);

    lyra_studio_destroy(studio);
    return 0;
}
```

All `*_call` functions use a JSON request/response envelope:

- success: `{"ok":true,"result":...}`
- failure: `{"ok":false,"error":"..."}`

`room.synthesize` is also available as a binary handle API
(`lyra_room_synthesize`) returning float PCM buffers and WAV bytes without JSON
sample overhead. Free every returned string with `lyra_backend_string_free` and
WAV bytes with `lyra_backend_bytes_free`.

Headphone FR correction is exposed through Studio methods `headphones.catalog`
(downloads/caches the AutoEq index), `headphones.curve` (downloads/caches the
selected FR CSV and AutoEq parametric correction), `headphones.apply`,
`headphones.get` and `headphones.clear`. Downloaded data is cached under
`<data-dir>/headphone-curves/`; applying a correction persists it to
`headphone-correction.json`, appends its filters to the generated APO config,
and filters Room Simulator preview/WAV output.

Speaker-target headphone matching is exposed through `speakers.catalog`
(downloads/caches the Spinorama metadata and lists speakers with high-quality
measurements), `speakers.curve` (downloads/caches the selected on-axis FR
curve), and `speakers.match` (combines the headphone FR, the measured speaker
on-axis curve, and the current Room Simulator pair's binaural response at the
listener; optionally applies the resulting correction). Curves are fetched from
the Spinorama API (`https://api.spinorama.org/v1/speaker/{name}/version/{measurement}/measurements/On%20Axis?measurement_format=json`).
Spinorama now requires a personal API key for the full catalog: set
`SPINORAMA_API_KEY` in the environment or save the key to
`<data-dir>/spinorama-api-key.txt`. Without a key, the 10-speaker public demo
set is tried first, then public Spinorama build mirrors (`ovska/spin` compact
`.spb` curves, then `alankila/spinorama-html` raw measurement ZIPs parsed from
`CEA2034.txt` or `SPL Horizontal.txt`). If both fail, the error explains the
API-key requirement instead of returning a stale 404. Room `RoomState` supports up to four movable `woofers` (labelled `WF`,
`WF2`, ... in the UI) alongside main speakers A/B. WF sources are bass-only:
they are low-pass filtered through a 24 dB/oct filter at the room's
`wooferLowpassHz` setting (40..200 Hz, default 80 Hz), so higher frequencies
are attenuated in both offline BRIR synthesis and the live C++ room engine.
Woofers participate in offline BRIR synthesis, reflection summaries, the
published 512-byte live room snapshot and the C++ `DynamicConvolution` room
engine (where they receive the low-passed mono L/R sum and merge with the room
output). `room.add_woofer` and `room.remove_woofer` manage them, and
`RoomState.woofers` / `RoomState.wooferLowpassHz` round-trip through
`room.set`/`room.get` and saved rooms. `RoomState.sourceMode` is `"speakers"`
(default) or `"head"`: in `"head"` mode the placed speakers/woofers are ignored
and the normal headphone L/R direct path passes through unchanged while a
virtual source at the listener head position drives room reflections and the
tail. The mode is packed into bit 1 of the shared snapshot limiter field.
Speaker matching uses the actual room woofers when present (`addWoofer`,
`crossoverHz` 40..300 Hz, `wooferGainDb` -18..+12 dB): the main group is
high-passed and the summed room woofers are low-passed with a complementary
second-order crossover so targets retain bass when a measured speaker rolls
off. If `addWoofer` is requested with no room woofers, the backend falls back
to a virtual front-center floor woofer for API compatibility.

Room simulation includes a persisted **Bypass EQ curve for room simulation**
option (`room.set_bypass_eq`; stored as `bypassEq` in `room-applied.json`).
When enabled and the room circuit is applied, the room simulation path receives
un-EQed input while headphone correction remains active after the room/mix. If
the original-channel mix is enabled, the generated config routes copies through
`Copy:`/`Channel:` commands so the main EQ curve and preamp apply normally to
the dry/original channels only, then mixes the EQ-processed dry channels with
the room output. With original-channel mix disabled, the main EQ curve is
omitted entirely.
Speaker data is cached under `<data-dir>/speaker-curves/`. The resulting
correction persists through the same `headphone-correction.json` file and
carries `kind: "speaker"`, the target speaker ID/name, woofer settings and a
room signature (including woofer options) so the UI can flag stale room
matches after room or woofer edits. Network downloads use Windows `curl.exe`.

Audio-device processing management is exposed through `devices.list`,
`devices.is_elevated`, `devices.apply` and `devices.set_enabled`. Changing
endpoint FxProperties requires the calling UI to run elevated (or to relaunch
itself with `runas`); `devices.list` and `devices.is_elevated` are read-only and
work without elevation.

See `include/LyraEQBackend.h` for the full method list and payload shapes.
