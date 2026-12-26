#!/bin/sh
# Service helper. rc.common only dispatches to this file; SSD owns the startup worker.
base=/mnt/UDISK/side-screen
helper=/mnt/UDISK/side-screen/service.sh
pidfile=/tmp/t113-side-screen-start.pid

worker_pid() {
    worker=
    [ ! -r "$pidfile" ] || read -r worker < "$pidfile"
    case "$worker" in ''|*[!0-9]*) return 1;; esac
    [ -r "/proc/$worker/cmdline" ] &&
        tr '\000' '\n' < "/proc/$worker/cmdline" | grep -F -x -q -e "$helper" -e "$base/start-panel.sh" -e /etc/dsc-storage/supervisor.sh
}
start() {
    if pidof t113-desk >/dev/null; then return 0; fi
    if [ -x "$base/side-screen" ] && "$base/side-screen" ctl status >/dev/null 2>&1; then return 0; fi
    if pidof side-screen >/dev/null; then
        echo 'Display process exists but control is unavailable; stop it first' >&2
        return 1
    fi
    if worker_pid; then return 0; fi
    start-stop-daemon -S -b -m -p "$pidfile" -x /bin/sh -- "$helper" worker
}
stop() {
    if worker_pid; then kill "$worker" 2>/dev/null || true; fi
    for app_pid in $(pidof t113-desk); do kill "$app_pid" 2>/dev/null || true; done
    if [ -x "$base/side-screen" ]; then "$base/side-screen" ctl stop >/dev/null 2>&1 || true; fi
    i=0
    while pidof side-screen >/dev/null || pidof t113-desk >/dev/null; do
        i=$((i + 1))
        if [ "$i" -ge 8 ]; then echo 'Display process has not stopped' >&2; return 1; fi
        sleep 1
    done
    rm -f "$pidfile"
}
run_worker() {
    exec </dev/null >/tmp/t113-side-screen.log 2>&1
    i=0
    while [ "$i" -lt 30 ]; do
        if [ -x "$base/side-screen" ] && [ -r /sys/class/graphics/fb0/virtual_size ]; then
            exec /bin/sh /etc/dsc-storage/supervisor.sh
        fi
        sleep 1
        i=$((i + 1))
    done
    echo 'Native panel framebuffer unavailable at boot' >&2
    return 3
}
case "${1:-start}" in
    start|boot) start;;
    stop|shutdown) stop;;
    restart) stop && start;;
    status) if pidof t113-desk >/dev/null; then echo "DSC running"; else "$base/side-screen" ctl status; fi;;
    worker) run_worker;;
    *) echo 'Usage: t113-side-screen start|stop|restart|status' >&2; exit 2;;
esac
