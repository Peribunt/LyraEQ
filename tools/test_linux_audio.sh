#!/usr/bin/env bash
# Run the audio test on a private graph, without hardware discovery.
set -euo pipefail
cd "$(dirname "$0")/../studio"
cargo test --locked --no-run
runtime=$(mktemp -d)
trap 'rm -rf -- "$runtime"' EXIT
export XDG_RUNTIME_DIR="$runtime" PIPEWIRE_RUNTIME_DIR="$runtime"
export XDG_CONFIG_HOME="$runtime" XDG_STATE_HOME="$runtime" GIO_USE_VFS=local
unset PIPEWIRE_REMOTE PIPEWIRE_CONFIG_NAME PIPEWIRE_CONFIG_DIR
export LYRA_TEST_PIPEWIRE=isolated
dbus-run-session -- bash -eu <<'SCRIPT'
pipewire &
server=$!
trap 'kill "$server" 2>/dev/null || true' EXIT
for attempt in {1..50}; do
    [[ -S "$XDG_RUNTIME_DIR/pipewire-0" ]] && break
    sleep 0.1
done
wireplumber -p policy &
pw-cli create-node adapter '{ factory.name=support.null-audio-sink node.name=testout media.class=Audio/Sink object.linger=true audio.position=[ FL FR ] }'
for attempt in {1..50}; do
    if wpctl inspect @DEFAULT_AUDIO_SINK@ 2>/dev/null | grep -q 'node.name = "testout"'; then
        timeout 30 cargo test --locked linux::pipewire_roundtrip -- --ignored --nocapture
        exit
    fi
    sleep 0.1
done
echo "Private PipeWire sink did not become ready" >&2
exit 1
SCRIPT
