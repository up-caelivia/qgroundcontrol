#!/usr/bin/env bash
set -euo pipefail

SOURCE_DIR="${QGC_SOURCE_DIR:-/workspaces/qgroundcontrol}"
BUILD_DIR="${QGC_BUILD_DIR:-/workspace-build}"
STAGING_DIR="${BUILD_DIR}/staging"

if [[ -n "${QGC_BINARY_NAME:-}" ]]; then
    BINARY_NAME="${QGC_BINARY_NAME}"
elif [[ -f "${SOURCE_DIR}/custom/custom.pri" ]]; then
    if [[ -e "${SOURCE_DIR}/custom/create_ABLUO" ]]; then
        BINARY_NAME="QGroundControlABLUO"
    else
        BINARY_NAME="QGroundControlUP"
    fi
else
    BINARY_NAME="QGroundControl"
fi

BINARY="${STAGING_DIR}/${BINARY_NAME}"

if [[ ! -x "${BINARY}" ]]; then
    echo "No executable found at ${BINARY}. Run qgc-build.sh first." >&2
    exit 1
fi

# Apply the staged Qt environment only to the QGC process.
command=(
    env
    "LD_LIBRARY_PATH=${STAGING_DIR}/usr/lib/x86_64-linux-gnu:${STAGING_DIR}/Qt/libs${LD_LIBRARY_PATH:+:${LD_LIBRARY_PATH}}"
    "QML2_IMPORT_PATH=${STAGING_DIR}/Qt/qml${QML2_IMPORT_PATH:+:${QML2_IMPORT_PATH}}"
    "QT_PLUGIN_PATH=${STAGING_DIR}/Qt/plugins"
    "QT_IM_MODULE=${QT_IM_MODULE:-qtvirtualkeyboard}"
    "${BINARY}" "$@"
)

if [[ -n "${DISPLAY:-}" ]]; then
    exec "${command[@]}"
fi

exec 9>"${XDG_RUNTIME_DIR:-/tmp/runtime-qgc}/qgc-desktop.lock"
if ! flock --nonblock 9; then
    echo "The QGroundControl browser desktop is already running." >&2
    exit 1
fi

exec xvfb-run --auto-servernum --server-args="-screen 0 1600x1000x24 -nolisten tcp" \
    qgc-desktop.sh "${command[@]}"
