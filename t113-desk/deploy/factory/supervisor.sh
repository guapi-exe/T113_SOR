#!/bin/sh
# The panel worker execs the runtime, preserving its ownership of the splash.
# A successful exec is not a successful boot: the UI loop acknowledges readiness.
set -eu
umask 077
apps=/mnt/UDISK/dsc-apps
panel=/mnt/UDISK/side-screen/start-panel.sh
pending=$apps/.boot-pending
export DSC_READY_FILE=/tmp/dsc-ui-ready DSC_MAINTENANCE_FILE="$apps/.maintenance" DSC_SUPERVISED=1
test -f /tmp/dsc-storage-ready
grep -q '^/dev/ubi0_8 /mnt/UDISK ubifs rw,' /proc/mounts
test ! -L "$apps"
test ! -L "$pending"
test ! -L "$pending.new"
test ! -e "$DSC_MAINTENANCE_FILE"
failures=0
if [ -s "$pending" ]; then
    case "$(cat "$pending")" in 1) failures=1;; 2) failures=2;; *) failures=3;; esac
fi
child=
stop_worker() {
    trap - TERM INT HUP
    if [ -n "$child" ]; then
        kill "$child" 2>/dev/null || :
        # Do not let the session close before PWM and display locks are released.
        wait "$child" 2>/dev/null || :
    fi
    exit 0
}
trap stop_worker TERM INT HUP
while :; do
    DSC_SAFE_MODE=0
    if [ "$failures" -ge 3 ] || [ -e "$apps/state/updates/activating.json" ] ||
       [ ! -x "$apps/current/bin/t113-desk" ] || [ ! -r "$apps/current/deploy/start-desk.sh" ] ||
       [ ! -x "$apps/current/bin/dsc-update-helper" ]; then
        DSC_SAFE_MODE=1
    fi
    export DSC_SAFE_MODE DSC_BOOT_FAILURES="$failures"
    if [ "$DSC_SAFE_MODE" = 0 ]; then
        echo $((failures+1)) > "$pending.new"
        mv "$pending.new" "$pending"
        sync
    fi
    rm -f "$DSC_READY_FILE"
    echo "DSC: prior failures=$failures recovery=$DSC_SAFE_MODE"
    /bin/sh "$panel" &
    child=$!
    elapsed=0
    healthy=0
    timeout=0
    while kill -0 "$child" 2>/dev/null; do
        sleep 1
        if [ "$healthy" = 0 ] && [ -s "$DSC_READY_FILE" ]; then
            healthy=1
            if [ "$DSC_SAFE_MODE" = 0 ]; then rm -f "$pending"; sync; fi
        fi
        # Boot timeout only; never kill a live application during ordinary use.
        if [ "$healthy" = 0 ] && [ "$elapsed" -ge 90 ]; then
            timeout=1
            echo 'DSC: no UI acknowledgement within startup window' >&2
            kill "$child" 2>/dev/null || :
            sleep 2
            kill -KILL "$child" 2>/dev/null || :
            break
        fi
        elapsed=$((elapsed+1))
    done
    status=0
    wait "$child" || status=$?
    child=
    if [ -f "$DSC_MAINTENANCE_FILE" ]; then
        sync
        exec /sbin/reboot
    fi
    # Updater owns shutdown and rollback after activation. Do not race it.
    if [ -e "$apps/state/updates/activating.json" ]; then exit 0; fi
    if [ "$status" = 0 ] && [ "$timeout" = 0 ]; then exit 0; fi
    if [ "$DSC_SAFE_MODE" = 1 ]; then echo 'DSC: recovery stopped; retaining service access' >&2; exit 1; fi
    if [ "$healthy" = 1 ]; then failures=1; else failures=$((failures+1)); fi
    sleep $((failures*2))
done
