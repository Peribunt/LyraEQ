/*
 * Lyra EQ Backend DLL — stable C ABI
 *
 * Link against LyraEQBackend.lib or load LyraEQBackend.dll dynamically.
 * All `*_call` functions take a method name and a UTF-8 JSON payload and
 * return a heap-allocated UTF-8 JSON envelope:
 *
 *   { "ok": true,  "result": ... }
 *   { "ok": false, "error": "..." }
 *
 * Free returned strings with lyra_backend_string_free(). A null payload means
 * an empty JSON payload. The backend never stores borrowed UI pointers.
 * When using LoadLibrary/GetProcAddress instead of linking the import library,
 * define LYRA_BACKEND_STATIC before including this header.
 */
#ifndef __LYRA_EQ_BACKEND_H__
#define __LYRA_EQ_BACKEND_H__

#include <stddef.h>
#include <stdint.h>

#ifdef _WIN32
#  ifdef LYRA_BACKEND_STATIC
#    define LYRA_BACKEND_API
#  else
#    define LYRA_BACKEND_API __declspec(dllimport)
#  endif
#else
#  define LYRA_BACKEND_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Opaque handles. */
typedef struct LyraStudio LyraStudio;
typedef struct LyraRoomResponse LyraRoomResponse;
typedef struct LyraPeakMeter LyraPeakMeter;
typedef struct LyraHeadTracker LyraHeadTracker;

/* ---- Version and allocation ------------------------------------------------ */

/* Backend version (static storage; do not free). */
LYRA_BACKEND_API const char* lyra_backend_version(void);
LYRA_BACKEND_API uint32_t lyra_backend_abi_version(void);
LYRA_BACKEND_API void lyra_backend_string_free(char* text);
LYRA_BACKEND_API void lyra_backend_bytes_free(uint8_t* data, size_t length);

/* ---- Stateless JSON API ---------------------------------------------------- */

/* Supported methods:
 *
 *  backend.info
 *  eq.constants
 *  eq.default
 *  eq.normalize                 payload: EqState
 *  eq.presets                   payload: "bass" | {"name":"vocal"}
 *  eq.generate_config           payload: EqState
 *  eq.generate_curve_config     payload: EqState
 *  eq.response_curve            payload: {"state":EqState,"sampleRate":48000,"points":600}
 *  eq.effective_q               payload: {"band":Band,"qMode":"constant|proportional|asymmetric"}
 *  eq.import_text               payload: "..." | {"text":"Equalizer APO / Peace config"}
 *  room.default
 *  room.normalize               payload: RoomState
 *  room.materials               -> [{id,label,absorption:[7]}]
 *  room.metrics                 payload: RoomState
 *  room.reflection_summary      payload: RoomState (optional maxOrder,maxTimeSec)
 *  room.ear_curve               payload: {"temperatureC":20,"points":96}
 *  head_tracking.limits
 *  head_tracking.default_config
 *  head_tracking.normalize_config       payload: config
 *  head_tracking.facing_from_yaw        payload: {"config":...,"yaw":0}
 *  head_tracking.recenter_config        payload: {"config":...,"yaw":0}
 *  head_tracking.apply_pose             payload: {"config":...,"pose":...,"needsCalibration":false,"facing":0}
 *  head_tracking.apply_calibration      payload: {"config":...,"result":...}
 *  sound.render_stimulus        payload: {"kind":"click|noise|sweep","sampleRate":48000}
 *  sound.play_file              payload: {"path":"..."}
 *  sound.stop
 *  devices.list                 -> [{id,name,input,installed,disabled,unplugged,kind,state,active}]
 *  devices.is_elevated          -> boolean
 *  devices.apply                payload: {"updates":[{"id":"...","input":false,"enabled":true}]}
 *  devices.set_enabled          payload: {"id":"...","input":false,"enabled":true}
 *  update.check                 payload: {"currentVersion":"1.5.0b","channel":"release|beta"}
 *  update.launch_installer      payload: {"path":"LyraEQ-Setup.exe"}
 */
LYRA_BACKEND_API char* lyra_backend_call(const char* method, const char* payload_json);

/* ---- Studio session -------------------------------------------------------- */

/* Empty/null paths use Lyra EQ defaults. Returns NULL on error and writes an
 * allocated error message to *out_error when non-null. */
LYRA_BACKEND_API LyraStudio* lyra_studio_create(
    const char* config_path,
    const char* data_dir,
    int32_t no_sync,
    char** out_error);
LYRA_BACKEND_API void lyra_studio_destroy(LyraStudio* studio);

/* Supported methods:
 *
 *  studio.snapshot              -> paths, eq, room, flags, lastWrite/lastError
 *  studio.mark_dirty
 *  studio.pending
 *  studio.poll_flush            payload: {"debounceMs":600}
 *  studio.flush                 write config/state files now
 *  studio.try_flush             flush without surfacing error; returns error string or null
 *  studio.save_room_state
 *  studio.restore_backup
 *  studio.play_file             payload: {"path":"..."}
 *  studio.stop_preview
 *  eq.get | eq.set              set payload: EqState
 *  eq.reset
 *  room.get | room.set          set payload: RoomState (sourceMode: "speakers" | "head")
 *  room.snippet                 DynamicConvolution snippet
 *  room.applied_json
 *  room.live_enabled
 *  room.publish                 publish live shared-memory snapshot
 *  room.enable_live
 *  room.poll_live
 *  room.set_applied             payload: true | {"applied":true}
 *  room.set_original_mix        payload: {"enabled":false,"db":-6.0}
 *  room.set_preamp              payload: -6.0 | {"db":-6.0}
 *  room.set_bypass_eq           payload: true | {"enabled":true} (bypass EQ only on room-simulation input; original-channel mix keeps EQ)
 *  room.add_woofer              append a movable bass-only WF woofer source (max 4; 24 dB/oct low-pass at RoomState.wooferLowpassHz)
 *  room.remove_woofer           payload: 0 | {"index":0}
 *  config.compose               full Equalizer APO config
 *  config.preview               EQ plus room circuit preview
 *  head_tracking.get | head_tracking.set
 *  headphones.catalog          payload: {"refresh":false} -> [{id,name,source,measurement,displayName}]
 *  headphones.curve            payload: "entry id" | {"entry":{...},"refresh":false} -> FR curve + parametric correction
 *  headphones.get              -> active HeadphoneCorrection or null
 *  headphones.apply            payload: "entry id" | {"entry":{...}} | {"correction":{...}} -> applied correction
 *  headphones.clear            -> null
 *  speakers.catalog            payload: {"refresh":false} -> [{id,name,brand,model,measurement,origin,shape,speakerType,displayName}]
 *  speakers.curve              payload: "entry id" | {"entry":{...},"refresh":false} -> measured on-axis FR curve
 *  speakers.match              payload: {"headphone":"id"|{...},"speaker":"id"|{...},"apply":false,"options":{"addWoofer":false,"crossoverHz":80,"wooferGainDb":0}} -> room-aware speaker match (uses room WF woofers when present), optionally applied
 *  saved_rooms.list | saved_rooms.load | saved_rooms.save | saved_rooms.delete
 *  saved_configs.list | saved_configs.load | saved_configs.save | saved_configs.delete
 *
 * Load/save/delete methods accept "name" or {"name":"..."}.
 */
LYRA_BACKEND_API char* lyra_studio_call(
    LyraStudio* studio,
    const char* method,
    const char* payload_json);

/* ---- Room synthesis (binary PCM) ------------------------------------------- */

/* Synthesize a room response. Negative max_order/only_speaker or non-positive
 * max_time_sec use defaults. include_tail/normalize are boolean integers.
 * Returns NULL on error and writes an allocated message to *out_error. */
LYRA_BACKEND_API LyraRoomResponse* lyra_room_synthesize(
    const char* room_json,
    uint32_t sample_rate,
    int32_t max_order,
    double max_time_sec,
    int32_t include_tail,
    int32_t only_speaker,
    int32_t normalize,
    char** out_error);
LYRA_BACKEND_API void lyra_room_response_destroy(LyraRoomResponse* response);
LYRA_BACKEND_API uint32_t lyra_room_response_sample_rate(const LyraRoomResponse* response);
LYRA_BACKEND_API size_t lyra_room_response_length(const LyraRoomResponse* response);
LYRA_BACKEND_API const float* lyra_room_response_left(const LyraRoomResponse* response);
LYRA_BACKEND_API const float* lyra_room_response_right(const LyraRoomResponse* response);
LYRA_BACKEND_API char* lyra_room_response_metadata_json(const LyraRoomResponse* response);
/* Returns stereo float32 WAV bytes; free with lyra_backend_bytes_free(). */
LYRA_BACKEND_API uint8_t* lyra_room_response_encode_wav(
    const LyraRoomResponse* response,
    size_t* out_length);

/* ---- Peak meter ------------------------------------------------------------ */

LYRA_BACKEND_API LyraPeakMeter* lyra_peak_meter_create(void);
LYRA_BACKEND_API void lyra_peak_meter_destroy(LyraPeakMeter* meter);
/* Methods: snapshot, reset, toggle_split, shutdown. */
LYRA_BACKEND_API char* lyra_peak_meter_call(
    LyraPeakMeter* meter,
    const char* method,
    const char* payload_json);

/* ---- Head tracking --------------------------------------------------------- */

LYRA_BACKEND_API LyraHeadTracker* lyra_head_tracker_create(void);
LYRA_BACKEND_API void lyra_head_tracker_destroy(LyraHeadTracker* tracker);
/* Methods: sync (payload: config), poll, status, stop, is_running,
 * needs_calibration, clear_calibration. */
LYRA_BACKEND_API char* lyra_head_tracker_call(
    LyraHeadTracker* tracker,
    const char* method,
    const char* payload_json);
/* Copy the latest normalized 468-point face mesh as interleaved x,y pairs
 * into out_xy. Returns the number of points copied (0 without a face). */
LYRA_BACKEND_API uint32_t lyra_head_tracker_mesh(
    LyraHeadTracker* tracker,
    float* out_xy,
    uint32_t capacity_points);

#ifdef __cplusplus
}
#endif

#endif
