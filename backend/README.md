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
`LYRA_ARGUS_MODELS`.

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
listener; optionally applies the resulting correction). Speaker matching also
supports an optional virtual woofer in the room simulation (`addWoofer`,
`crossoverHz` 40..300 Hz, `wooferGainDb` -18..+12 dB): a front-center floor
subwoofer is synthesized in the current room and crossed over with the
high-passed main pair so targets retain bass when a measured speaker rolls off.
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
