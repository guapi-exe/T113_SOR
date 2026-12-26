#!/bin/sh
# rcS has mounted UDISK already. Never populate the root overlay by mistake.
set -eu
umask 077
grep -q '^/dev/ubi0_8 /mnt/UDISK ubifs rw,' /proc/mounts || { echo 'DSC: UDISK not ready' >&2; exit 1; }
base=/mnt/UDISK
apps=$base/dsc-apps
test ! -L "$apps"
mkdir -p "$apps"
chmod 700 "$apps"
# Only a local, confirmed request can create this marker. Keep it until the
# whole operation has been made durable. Repeating it after a power loss is safe.
command_file=$apps/.maintenance
test ! -L "$command_file"
if [ -f "$command_file" ]; then
    operation=$(cat "$command_file")
    case "$operation" in reset|retry) ;; *) echo 'Unknown maintenance command; no data removed' >&2; exit 1 ;; esac
    # A power loss during activation can leave a mix of versions. Preserve that
    # tree for repair, then let seed() copy a complete, verified factory runtime.
    test ! -L "$apps/state"
    test ! -L "$apps/state/updates"
    if [ -e "$apps/state/updates/activating.json" ]; then
        test ! -L "$apps/current"
        test ! -L "$apps/.interrupted"
        if [ -d "$apps/current" ]; then
            saved="$apps/.interrupted"
            n=0
            while [ -e "$saved" ] || [ -L "$saved" ]; do
                n=$((n+1)); test "$n" -le 8
                saved="$apps/.interrupted.$n"
            done
            mv "$apps/current" "$saved"
            sync
        fi
        mv "$apps/state/updates/activating.json" "$apps/state/updates/interrupted.json"
        sync
    fi
    case "$operation" in
        reset)
            for path in "$apps/state" "$apps/clock" "$base/wifi" "$base/side-screen"; do
                test ! -L "$path"
                if [ -d "$path" ]; then
                    if grep -F -q " $path " /proc/mounts; then exit 1; fi
                    rm -rf "$path"
                fi
            done
            rm -f "$apps/.boot-pending" "$apps/.boot-pending.new"
            ;;
        retry) rm -f "$apps/.boot-pending" "$apps/.boot-pending.new" ;;

    esac
    sync
    rm -f "$command_file"
    sync
fi
for d in "$apps" "$apps/state" "$apps/clock" "$base/wifi"; do
    test ! -L "$d"
    mkdir -p "$d"
    chmod 700 "$d"
done
wifi=$base/wifi/wpa_supplicant.conf
if [ ! -s "$wifi" ]; then
    test ! -L "$wifi.new"
    printf 'ctrl_interface=/var/sockets\nupdate_config=0\n' > "$wifi.new"
    mv "$wifi.new" "$wifi"
fi
seed() {
    src=/opt/dsc/$1
    dest=$2
    test ! -L "$dest"
    if [ -d "$dest" ]; then return 0; fi
    test ! -e "$dest"
    work="$dest.factory.new"
    test ! -L "$work"
    mkdir -p "$work"
    chmod 700 "$work"
    # Only copy files listed in the factory manifest. A power cut can be retried.
    while read -r digest mode rel; do
        test ! -L "$work/$rel"
        folder="$(dirname "$rel")"
        mkdir -p "$work/$folder"
        cp "$src/$rel" "$work/$rel"
        chmod "$mode" "$work/$rel"
        got=$(md5sum "$work/$rel")
        test "${got%% *}" = "$digest" || { echo "Bad copy: $rel" >&2; return 1; }
    done < "/opt/dsc/$1.files"
    sync
    mv "$work" "$dest"
    sync
}
seed panel "$base/side-screen"
seed factory "$apps/current"
test -x "$base/side-screen/service.sh"
# The monitor can boot the immutable runtime if an update was interrupted.
test -x /opt/dsc/factory/bin/t113-desk
: > /tmp/dsc-storage-ready
