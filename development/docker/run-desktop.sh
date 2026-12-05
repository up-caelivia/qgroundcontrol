#!/usr/bin/env bash
set -euo pipefail

desktop_pids=()

cleanup() {
    if (( ${#desktop_pids[@]} )); then
        kill "${desktop_pids[@]}" 2>/dev/null || true
        wait "${desktop_pids[@]}" 2>/dev/null || true
    fi
}

trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

fluxbox >"${XDG_RUNTIME_DIR:-/tmp/runtime-qgc}/qgc-fluxbox.log" 2>&1 &
desktop_pids+=("$!")

x11vnc -display "$DISPLAY" -localhost -rfbport 5900 -forever -shared -nopw -quiet &
desktop_pids+=("$!")

# VS Code forwards this loopback port to the developer's host.
websockify --web /usr/share/novnc 127.0.0.1:6080 127.0.0.1:5900 &
desktop_pids+=("$!")

echo "QGroundControl desktop: http://127.0.0.1:6080/vnc.html?autoconnect=true&resize=scale"
"$@" &
desktop_pids+=("$!")
wait -n
