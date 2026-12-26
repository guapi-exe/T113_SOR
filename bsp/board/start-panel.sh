#!/bin/sh
set -eu
base=/mnt/UDISK/side-screen
cd "$base"
if "$base/side-screen" ctl status >/dev/null 2>&1; then exit 0; fi
if [ -r "$base/performance.sh" ]; then
    /bin/sh "$base/performance.sh" >/tmp/t113-side-performance.log 2>&1 || true
fi
size=$(cat /sys/class/graphics/fb0/virtual_size)
case "$size" in 2048,1536|2048,3072) ;; *) echo "等待 iPad 原生显示内核，当前 framebuffer $size" >&2;exit 3;; esac
attempt=1
while [ "$attempt" -le 5 ]; do
    log="/tmp/t113-side-link.$attempt.log"
    if "$base/lvgl-bridge" dsi >"$log" 2>&1; then
        if grep -q 'LINK_VERIFIED=1' "$log" &&
           grep -q 'word_bytes=4096 .*active_lines=1536' "$log"; then
            cp "$log" /tmp/t113-side-link.log
            exec "$base/side-screen" "$base"
        fi
    fi
    cp "$log" /tmp/t113-side-link.log
    echo "LT8911EXB initialization attempt $attempt/5 failed" >&2
    if [ "$attempt" -lt 5 ]; then sleep 1; fi
    attempt=$((attempt + 1))
done
echo 'Panel link/input was not verified; display service was not started' >&2
exit 4

