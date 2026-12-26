#!/bin/sh
# Run only after the native display kernel and LT8911 panel initialization work.
set -eu
APP_ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
RESOURCES=${DSC_RUNTIME_RESOURCES:-$APP_ROOT}
STATE_DIR=${T113_DESK_STATE:-/mnt/UDISK/t113-desk-state}
umask 077
mkdir -p "$STATE_DIR"
TOKEN_FILE="$STATE_DIR/pairing-token"
if [ ! -s "$TOKEN_FILE" ]; then
    od -An -N24 -tx1 /dev/urandom | tr -d ' \n' > "$TOKEN_FILE.new"
    token=$(cat "$TOKEN_FILE.new")
    test "${#token}" -eq 48
    mv "$TOKEN_FILE.new" "$TOKEN_FILE"
fi
chmod 600 "$TOKEN_FILE"
export DSC_PRINTER_STATE="${DSC_PRINTER_STATE:-${DSC_CLOCK_STATE:-$STATE_DIR}/printers}"
export T113_DESK_ORIGINAL_LD_LIBRARY_PATH="${LD_LIBRARY_PATH:-}"
export LD_LIBRARY_PATH="$RESOURCES/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
# This board has no battery-backed RTC. BusyBox ntpd retries after Wi-Fi becomes
# available and continues disciplining the clock while the desktop is offline.
if [ -x /usr/sbin/ntpd ] && ! pidof ntpd >/dev/null 2>&1; then
    /usr/sbin/ntpd -N -p ntp.aliyun.com -p time.cloudflare.com >/dev/null 2>&1 || true
fi
# Keep tmux's libraries and terminfo private to its launcher. Honour an explicit
# administrator override; relocating the runtime must not require /usr writes.
if [ -z "${DSC_TMUX:-}" ] && [ -x "$RESOURCES/assets/tmux/run-tmux" ] && [ -x "$RESOURCES/assets/tmux/usr/bin/tmux" ]; then
    export DSC_TMUX="$RESOURCES/assets/tmux/run-tmux"
fi
if [ -f "$RESOURCES/assets/certs/cacert.pem" ]; then
    export T113_DESK_CA_BUNDLE="${T113_DESK_CA_BUNDLE:-$RESOURCES/assets/certs/cacert.pem}"
fi
set -- --cards "$APP_ROOT/cards" --state "$STATE_DIR" \
    --token-file "$TOKEN_FILE" --bind "${T113_DESK_BIND:-127.0.0.1}" \
    --fb /dev/fb0 --font "${T113_DESK_FONT:-$RESOURCES/assets/fonts/NotoSansCJKsc-Regular.otf}"
if [ "${T113_DESK_GPIO:-1}" = 1 ]; then set -- "$@" --gpio; fi
if [ "${T113_DESK_G2D:-0}" = 1 ]; then set -- "$@" --g2d; fi
# Optional legacy startup override: explicitly enables capture for this run.
# Leave unset when /v1/audio + state/audio.json should control capture across restarts.
if [ -n "${T113_DESK_AUDIO:-}" ]; then set -- "$@" --audio "$T113_DESK_AUDIO"; fi
if [ -n "${T113_DESK_LEGACY_HELPER:-}" ]; then set -- "$@" --legacy-helper "$T113_DESK_LEGACY_HELPER"; fi
exec "$APP_ROOT/bin/t113-desk" "$@"
