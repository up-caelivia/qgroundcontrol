#!/usr/bin/env bash
set -euo pipefail

# This script resets NTRIP data in this test package. Never use a production package.
package=com.qgroundcontrol.up.ntriptest
activity=org.mavlink.qgroundcontrol.QGCActivity
config=files/settings/configurations
settings='files/.config/qgroundcontrol.org/QGroundControlUP.ini'

if [[ $# != 1 ]]; then
    echo "Usage: bash $0 DEVICE_SERIAL" >&2
    exit 2
fi
adb_cmd=(adb -s "$1")

remote() {
    "${adb_cmd[@]}" shell "run-as $package sh -c '$1'"
}

start_app() {
    "${adb_cmd[@]}" shell am start -n "$package/$activity" >/dev/null
}

stop_app() {
    "${adb_cmd[@]}" shell am force-stop "$package" >/dev/null
}

wait_for() {
    local description=$1 condition=$2
    for ((attempt = 0; attempt < 30; ++attempt)); do
        if remote "$condition" >/dev/null 2>&1; then
            return 0
        fi
        sleep 1
    done
    echo "FAIL: $description" >&2
    return 1
}

if [[ $("${adb_cmd[@]}" get-state 2>/dev/null | tr -d '\r') != device ]]; then
    echo "FAIL: device $1 is not connected and authorized in adb." >&2
    exit 1
fi
if ! remote 'true' >/dev/null 2>&1; then
    echo "FAIL: $package must be installed and debuggable on device $1." >&2
    exit 1
fi

start_app
wait_for 'test app did not initialize its settings' "test -d $config && test -f \"$settings\""
stop_app

# Refuse to overwrite an existing legacy fixture in the test package.
if ! remote "test ! -e $config/ntrip.json && ! grep -q \"^\\[NTRIP\\]\" \"$settings\""; then
    echo 'FAIL: test app already contains legacy NTRIP data; inspect it before running.' >&2
    exit 1
fi

json='{"fileType":"NTRIPProfiles","version":1,"profiles":[{"id":"9d360aea-1434-4b1e-b17d-1696882dc835","name":"Ignored JSON fixture","hostAddress":"ignored.example","port":2101,"username":"ignored-user","password":"NTRIP-JSON-TEST-9C41","mountpoint":"TEST","whitelist":[],"enableVRS":false,"forceNtripV1":false}]}'
remote "rm -f $config/ntrip.enc"
printf '%s' "$json" | remote "cat > $config/ntrip.json"
printf '\n[NTRIP]\nntripServerHostAddress=caster.example\nntripServerPort=2101\nntripUsername=test-user\nntripPassword=NTRIP-SETTINGS-TEST-71A4\nntripMountpoint=TEST\nntripServerConnectEnabled=false\nntripEnableVRS=false\nntripForceNtripV1=false\nntripWhitelist=\n' | remote "cat >> \"$settings\""
start_app
wait_for 'legacy settings were not migrated' "test -s $config/ntrip.enc && test -f \"$settings\" && ! grep -q NTRIP-SETTINGS-TEST-71A4 \"$settings\" && ! grep -q \"^\\[NTRIP\\]\" \"$settings\""
if ! remote "test -s $config/ntrip.enc && ! grep -q NTRIP-SETTINGS-TEST-71A4 $config/ntrip.enc"; then
    echo 'FAIL: settings synthetic password was found in the encrypted file.' >&2
    exit 1
fi
if [[ $(remote "cat $config/ntrip.json") != "$json" ]]; then
    echo 'FAIL: the stray JSON fixture changed during INI migration.' >&2
    exit 1
fi
echo 'PASS: INI migrated while the stray JSON fixture stayed unchanged.'

stop_app
start_app
wait_for 'encrypted file missing after restart' "test -s $config/ntrip.enc && test -f \"$settings\" && ! grep -q NTRIP-SETTINGS-TEST-71A4 \"$settings\""
echo 'PASS: encrypted file remains and synthetic plaintext settings are absent after restart.'
if [[ $(remote "cat $config/ntrip.json") != "$json" ]]; then
    echo 'FAIL: the stray JSON fixture changed after restart.' >&2
    exit 1
fi
remote "rm -f $config/ntrip.json"
echo 'NOTE: file presence does not verify that the application loaded the profile.'
