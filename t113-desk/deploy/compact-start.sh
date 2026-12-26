#!/bin/sh
# Run from a provisioned application volume or restore the compact UDISK fallback.
set -eu
umask 077
storage=/etc/dsc-storage
data=/mnt/UDISK/dsc-home
app=/tmp/dsc-home
. "$storage/runtime.env"

restore_native() {
    native_dir="/tmp/dsc-native-$DSC_NATIVE_SHA256"
    native_bin="$native_dir/side-screen"
    if [ -L "$native_dir" ]; then return 1; fi
    mkdir -p "$native_dir"
    chmod 700 "$native_dir"
    if [ -x "$native_bin" ]; then return 0; fi
    temporary="$native_dir/side-screen.new.$$"
    # An update keeps the old archive until the verified split copy is active.
    if [ "${DSC_NATIVE_SPLIT:-0}" = 1 ] || [ ! -r "$data/native.xz" ]; then
        set -- "$storage/native.xz.0" "$data/native.xz.1"
    else
        set -- "$data/native.xz"
    fi
    if ! "$storage/dsc-restore" file "$temporary" "$DSC_NATIVE_SHA256" "$@"; then
        rm -f "$temporary"
        return 1
    fi
    chmod 700 "$temporary"
    mv -f "$temporary" "$native_bin"
}

restore_app() {
    if [ -L "$app" ]; then return 1; fi
    if [ -r "$app/.compact-sha256" ] &&
       [ "$(cat "$app/.compact-sha256")" = "$DSC_RUNTIME_SHA256" ] &&
       [ -x "$app/bin/t113-desk" ]; then return 0; fi
    # A running version owns its files until the service has stopped it.
    if pidof t113-desk >/dev/null; then
        echo 'Stop the DSC service before replacing its RAM runtime' >&2
        return 1
    fi
    if [ -d "$app" ] && [ ! -f "$app/.compact-sha256" ]; then
        echo 'Existing RAM state must be migrated before compact installation' >&2
        return 1
    fi
    temporary="$app.new.$$"
    # Updates can stage across both Flash volumes before committing runtime.env.
    if [ "${DSC_RUNTIME_SPLIT:-0}" = 1 ]; then
        set -- "$storage/runtime.xz.0" "$data/runtime.xz.1"
    else
        set -- "$data/runtime.xz"
    fi
    if ! "$storage/dsc-restore" package "$temporary" "$DSC_RUNTIME_SHA256" "$@"; then
        rm -rf "$temporary"
        return 1
    fi
    mkdir -p "$data/state"
    chmod 700 "$data/state"
    ln -s "$data/state" "$temporary/state"
    printf '%s\n' "$DSC_RUNTIME_SHA256" > "$temporary/.compact-sha256"
    if [ -d "$app" ]; then rm -rf "$app"; fi
    mv "$temporary" "$app"
}

# Opt-in only after provisioning and verifying the independent application
# volume. Never populate or format storage on a failed or missing mount.
apps=/mnt/dsc-apps
resources=/tmp/dsc-resources
mount_apps() {
    [ "$(cat /sys/class/ubi/ubi0_9/name 2>/dev/null)" = dsc-apps ] || return 1
    [ "$(cat /sys/class/ubi/ubi0_9/corrupted)" = 0 ] || return 1
    [ "$(cat /sys/class/ubi/ubi0_9/upd_marker)" = 0 ] || return 1
    [ ! -L "$apps" ] && [ -d "$apps" ] || return 1
    if ! grep -q ' /mnt/dsc-apps ' /proc/mounts; then
        mount -t ubifs -o nodev,nosuid,noatime /dev/ubi0_9 "$apps" || return 1
    fi
    grep -q '^/dev/ubi0_9 /mnt/dsc-apps ubifs rw,' /proc/mounts || return 1
    [ -f "$apps/.dsc-apps-v1" ] && [ ! -L "$apps/current" ] &&
        [ -x "$apps/current/bin/t113-desk" ] && [ -x "$apps/current/bin/dsc-update-helper" ] &&
        [ -r "$apps/current/deploy/start-desk.sh" ] && [ -d "$apps/current/cards" ] &&
        [ ! -L "$apps/state" ] && [ -s "$apps/state/pairing-token" ] &&
        [ ! -L "$apps/clock" ] && [ -d "$apps/clock" ]
}

prepare_apps() {
    mount_apps || return 1
    [ ! -L "$resources" ] || return 1
    if [ -r "$resources/.compact-sha256" ] &&
       [ "$(cat "$resources/.compact-sha256")" = "$DSC_RUNTIME_SHA256" ] &&
       [ -f "$resources/lib/libcurl.so.4" ]; then return 0; fi
    if pidof t113-desk >/dev/null; then return 1; fi
    if [ -d "$resources" ] && [ ! -f "$resources/.compact-sha256" ]; then return 1; fi
    temp_res="$resources.new.$$"
    [ ! -e "$temp_res" ] && [ ! -L "$temp_res" ] || return 1
    if [ "${DSC_RUNTIME_SPLIT:-0}" = 1 ]; then
        set -- "$storage/runtime.xz.0" "$data/runtime.xz.1"
    else
        set -- "$data/runtime.xz"
    fi
    if ! "$storage/dsc-restore" resources "$temp_res" "$DSC_RUNTIME_SHA256" "$@"; then
        rm -rf "$temp_res"
        return 1
    fi
    printf '%s\n' "$DSC_RUNTIME_SHA256" > "$temp_res/.compact-sha256" || return 1
    if [ -d "$resources" ]; then rm -rf "$resources" || return 1; fi
    mv "$temp_res" "$resources" || return 1
}

prepare_desk() {
    if [ -f "$storage/apps-v1" ]; then
        if prepare_apps; then
            app="$apps/current"
            export DSC_RUNTIME_RESOURCES="$resources"
            export T113_DESK_STATE="$apps/state"
            export DSC_CLOCK_STATE="$apps/clock"
            return 0
        fi
        echo 'DSC app volume unavailable; using the previous UDISK installation' >&2
    fi
    restore_app
    unset DSC_RUNTIME_RESOURCES
    export T113_DESK_STATE="$data/state"
    export DSC_CLOCK_STATE=/mnt/UDISK/dsc-clock
}

case "${1:-run}" in
    native)
        shift
        # Startup polls call ctl even when the receiver has never been launched.
        # Only a running receiver can own its control socket.
        if [ "${1:-}" = ctl ] && [ ! -S /tmp/t113-side-screen.sock ]; then exit 1; fi
        restore_native
        exec "$native_bin" "$@"
        ;;
    prepare-native) restore_native ;;
    prepare) prepare_desk ;;
    run)
        prepare_desk
        export DSC_CLOCK_SOUND=1
        export T113_DESK_FONT=/rom/usr/res/font/PingFang_Bold.ttf
        export T113_DESK_BIND=0.0.0.0
        export T113_DESK_G2D=1
        export T113_DESK_GPIO=1
        export T113_DESK_LEGACY_HELPER="$app/deploy/legacy-side-screen.sh"
        exec /bin/sh "$app/deploy/start-desk.sh" >> "${DSC_RUNTIME_RESOURCES:-$app}/runtime.log" 2>&1
        ;;
    *) echo 'Expected run, prepare, prepare-native or native' >&2; exit 2 ;;
esac
