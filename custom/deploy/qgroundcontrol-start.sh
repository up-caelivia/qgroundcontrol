#!/bin/sh
HERE="$(dirname "$(readlink -f "$0")")"
export LD_LIBRARY_PATH="$HERE/usr/lib/x86_64-linux-gnu:$HERE/Qt/libs${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export QML2_IMPORT_PATH="$HERE/Qt/qml"
export QT_PLUGIN_PATH="$HERE/Qt/plugins"
export QT_IM_MODULE=qtvirtualkeyboard

for executable in QGroundControlUP QGroundControlABLUO; do
    if [ -x "$HERE/$executable" ]; then
        exec "$HERE/$executable" "$@"
    fi
done

printf '%s\n' 'Cannot find the staged QGroundControl executable.' >&2
exit 1
