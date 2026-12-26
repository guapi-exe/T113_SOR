#!/bin/sh
# Optional adapter for the previously verified side-screen CLI.
# The card runtime releases its display, backlight and GPIO before calling this.
set -eu
LEGACY_DIR=${T113_SIDE_SCREEN_DIR:-/mnt/UDISK/side-screen}
LEGACY_BIN="$LEGACY_DIR/side-screen"
bundle_bin="$(dirname "$0")/../bin/side-screen"
if [ -x "$bundle_bin" ]; then LEGACY_BIN="$bundle_bin"; fi
if [ "${T113_DESK_ORIGINAL_LD_LIBRARY_PATH+x}" = x ]; then
    if [ -n "$T113_DESK_ORIGINAL_LD_LIBRARY_PATH" ]; then
        export LD_LIBRARY_PATH="$T113_DESK_ORIGINAL_LD_LIBRARY_PATH"
    else
        unset LD_LIBRARY_PATH
    fi
fi
test -x "$LEGACY_BIN" || { echo 'Existing side-screen binary is missing' >&2; exit 3; }
# The verified ctl client has a four-second SO_RCVTIMEO; the native caller
# bounds this entire helper to five seconds. Tina omits BusyBox timeout.
control() { "$LEGACY_BIN" ctl "$1"; }
case "${1:-}" in
    cards)
        if control status >/dev/null 2>&1; then
            control stop >/dev/null
            # After acknowledging stop the receiver no longer answers status.
            # Its final cleanup unlinks the socket after freeing scanout and PWM.
            # A second datagram here can otherwise block for four seconds.
            n=0
            while [ "$n" -lt 35 ]; do
                if [ ! -e /tmp/t113-side-screen.sock ] && ! pidof side-screen >/dev/null 2>&1; then exit 0; fi
                n=$((n+1))
                sleep 0.1
            done
            echo 'Existing side-screen did not release resources in time' >&2
            exit 4
        fi
        ;;
    wired|wireless)
        case "${2:-balanced}" in quality|balanced|fast|original) profile=${2:-balanced} ;; *) exit 2 ;; esac
        case "${3:-60}" in 30|45|60) cap=${3:-60} ;; *) exit 2 ;; esac
        if ! control status >/dev/null 2>&1; then
            # Bridge/panel is already initialized; keep the old state and certificates.
            "$LEGACY_BIN" "$LEGACY_DIR" >> /tmp/t113-legacy-side-screen.log 2>&1 < /dev/null &
            n=0
            ready=0
            while [ "$n" -lt 20 ]; do
                if control status >/dev/null 2>&1; then ready=1; break; fi
                n=$((n+1))
                sleep 0.1
            done
            [ "$ready" -eq 1 ] || { echo 'Existing side-screen startup failed' >&2; exit 4; }
        fi
        control "profile-$profile" >/dev/null
        control "cap-$cap" >/dev/null
        if [ "$1" = wired ]; then control usb >/dev/null; else control wifi >/dev/null; fi
        ;;
    *) echo 'Expected cards, wired or wireless' >&2; exit 2 ;;
esac
