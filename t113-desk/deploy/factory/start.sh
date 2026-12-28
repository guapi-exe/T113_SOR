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
# Battery V2 has two independent lines. PE8 drives both TPS61187 EN
# pins (R93 pulls them low); PD22/PWM7 controls brightness. Leave PE9,
# the panel supply, and PWM to their existing owners. The panel worker
# calls prepare only after checking the bridge, before handing off PWM.
v2_backlight() {
    gpio=/sys/class/gpio
    bl=$gpio/gpio136
    [ "$(tr -d '\000' </proc/device-tree/model)" = 'T113-S3 custom board, UART3 SPI NAND bring-up' ] || return 1
    [ "$(cat "$gpio/gpiochip0/label")" = 2000000.pinctrl ] || return 1
    [ "$(cat "$gpio/gpiochip0/base")" = 0 ] || return 1
    grep -q 'LINK_VERIFIED=1 RBR=06 lanes=4' /tmp/t113-side-link.log || return 1
    grep -q 'word_bytes=4096 .*active_lines=1536' /tmp/t113-side-link.log || return 1
    if [ ! -d "$bl" ]; then
        echo 136 > "$gpio/export" || return 1
        i=0
        while [ ! -r "$bl/active_low" ]; do
            i=$((i + 1))
            [ "$i" -lt 20 ] || return 1
            sleep 0.01
        done
        [ "$(cat "$bl/active_low")" = 0 ] || return 1
        echo high > "$bl/direction" || return 1
    fi
    # Never change the direction/polarity of an already exported line.
    [ "$(cat "$bl/active_low")" = 0 ] && [ "$(cat "$bl/direction")" = out ] && [ "$(cat "$bl/value")" = 1 ]
}
if [ "${1:-run}" = prepare ]; then
    board=/etc/dsc-storage/battery-v2
    if [ -f "$board" ] && [ ! -L "$board" ] && [ "$(cat "$board")" = DSC-T113S3-BATTERY-V2 ]; then
        if v2_backlight; then
            echo 'V2 BL_EN PE8=1' >>/tmp/t113-boot.log
        else
            # Keep USB diagnostics and the desktop available on a hardware failure.
            echo 'V2 BL_EN PE8 failed' >>/tmp/t113-boot.log
        fi
    fi
    exit 0
fi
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
