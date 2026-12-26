#!/bin/sh
set -eu
umask 077
resources=/opt/dsc
apps=/mnt/UDISK/dsc-apps
app=$apps/current
case "${1:-run}" in
    native)
        shift
        if [ "${1:-}" = ctl ] && [ ! -S /tmp/t113-side-screen.sock ]; then exit 1; fi
        exec "$resources/bin/side-screen" "$@" ;;
    prepare-native) test -x "$resources/bin/side-screen"; exit 0 ;;
    prepare|run) ;;
    *) exit 2 ;;
esac
grep -q '^/dev/ubi0_8 /mnt/UDISK ubifs rw,' /proc/mounts
state=$apps/state
clock=$apps/clock
if [ "${DSC_SAFE_MODE:-0}" = 1 ]; then
    app=$resources/factory
    state=/tmp/dsc-safe-state
    clock=/tmp/dsc-safe-clock
    mkdir -p "$state" "$clock"
    export DSC_DISABLE_DISCOVERY=1
else
    export DSC_FIRST_RUN=1 DSC_IDENTITY_FILE="$apps/device-id"
fi
test -x "$app/bin/t113-desk"
test -x "$app/bin/dsc-update-helper"
test -r "$app/deploy/start-desk.sh"
test -s "$resources/lib/libcurl.so.4"
test -d "$state"
if [ "${1:-run}" = prepare ]; then exit 0; fi
# This Tina BusyBox has hexdump, but no od. Use a fresh 192-bit token per board.
f=$state/pairing-token
test ! -L "$f"
if [ ! -s "$f" ]; then
    test ! -L "$f.new"
    hexdump -n 24 -v -e '1/1 "%02x"' /dev/urandom > "$f.new"
    token=$(cat "$f.new")
    test "${#token}" -eq 48
    case "$token" in *[!0-9a-f]*) exit 1;; esac
    chmod 600 "$f.new"
    mv "$f.new" "$f"
    unset token
    sync
fi
export DSC_RUNTIME_RESOURCES="$resources" T113_DESK_STATE="$state"
export DSC_CLOCK_STATE="$clock" DSC_CLOCK_SOUND=1
export T113_DESK_FONT=/rom/usr/res/font/PingFang_Bold.ttf T113_DESK_BIND=0.0.0.0
if [ "${DSC_SAFE_MODE:-0}" = 1 ]; then export T113_DESK_BIND=127.0.0.1; fi
export T113_DESK_G2D=1 T113_DESK_GPIO=1
export T113_DESK_LEGACY_HELPER="$app/deploy/legacy-side-screen.sh"
exec /bin/sh "$app/deploy/start-desk.sh" >> /tmp/dsc-runtime.log 2>&1
