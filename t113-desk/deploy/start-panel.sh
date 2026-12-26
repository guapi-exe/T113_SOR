#!/bin/sh
set -eu
base=/mnt/UDISK/side-screen
cd "$base"
# This worker only owns startup. Never reset a bridge being used by another UI.
display_running() {
    pidof t113-desk >/dev/null || pidof side-screen >/dev/null ||
        "$base/side-screen" ctl status >/dev/null 2>&1
}
if display_running; then exit 0; fi
# Timestamps are monotonic milliseconds since Linux boot, including on a
# board with no RTC. Never wait for a Wi-Fi radio before lighting the panel.
bootlog=/tmp/t113-boot.log
mark() {
    read -r stamp rest </proc/uptime || return 0
    printf '%s %s\n' "$(echo "$stamp" | tr -d .)0" "$1" >>"$bootlog" || :
}
: >"$bootlog"
mark panel-worker
if [ -r "$base/performance.sh" ]; then
    /bin/sh "$base/performance.sh" </dev/null >/tmp/t113-side-performance.log 2>&1 &
fi
stop_splash() {
    if [ -n "${DSC_BOOT_CHILD:-}" ]; then
        kill "$DSC_BOOT_CHILD" 2>/dev/null || :
        wait "$DSC_BOOT_CHILD" 2>/dev/null || :
        unset DSC_BOOT_CHILD
    fi
}
unset DSC_BOOT_CHILD
trap 'stop_splash; exit 143' TERM INT HUP
size=$(cat /sys/class/graphics/fb0/virtual_size)
case "$size" in 2048,1536|2048,3072) ;; *) echo "等待 iPad 原生显示内核，当前 framebuffer $size" >&2;exit 3;; esac
# The verified storage helper only mounts/checks the application volume and
# expands into a temporary directory; it does not open the display or bus.
# A single job spans retries and is joined before any desktop launch.
prepare_pid=
if [ -x /etc/dsc-storage/start.sh ] && [ -r /etc/dsc-storage/runtime.env ] &&
   [ -f /etc/dsc-storage/apps-v1 ] && [ ! -e /tmp/dsc-resources/.compact-sha256 ]; then
    # Keep the GPIO timing path responsive on a busy two-core boot.
    if [ -x /bin/nice ]; then
        /bin/nice -n 12 /bin/sh /etc/dsc-storage/start.sh prepare </dev/null &
    else
        /bin/sh /etc/dsc-storage/start.sh prepare </dev/null &
    fi
    prepare_pid=$!
    mark resources-start
fi
ready_resources() {
    if [ -n "$prepare_pid" ]; then
        wait "$prepare_pid"
    else
        /bin/sh /etc/dsc-storage/start.sh prepare
    fi
}
# Only accept an actual U-Boot handoff once per boot. A later service
# restart, an older image, or a broken link must take the cold path.
try_panel() {
    splash_mode=--panel-ready
    if [ "$attempt" -eq 1 ] && [ -f /proc/device-tree/soc@3000000/disp@5000000/dsc,logo-v1 ] &&
       [ -f /etc/dsc-storage/apps-v1 ] && [ -x "$base/dsc-splash" ] &&
       mkdir /tmp/dsc-panel-inherited 2>/dev/null; then
        if "$base/dsc-splash" --check-uboot >"$log" 2>&1; then
            splash_mode=--inherit
            mark uboot-link-verified
            return 0
        fi
        mark uboot-link-invalid
    fi
    "$base/lvgl-bridge" dsi >"$log" 2>&1
}
# Only the initial address probe on an idle bus qualifies. Do not mistake a
# later register write failure, stuck bus or bad EDID for a cold bridge.
idle_address_nack() {
    [ "$(cat "$log")" = "PE12/SCL=1 PE13/SDA=1
I2C address byte 0x52 NACK" ]
}
# A missing logo handoff can leave the LCD stopped before the bridge even
# answers. The helper rechecks the LCD, its lock, PWM and two IRQ samples.
cold_lcd_stopped() {
    [ "$attempt" = 1 ] && [ "$idle_nack" = 1 ] &&
        [ ! -e /proc/device-tree/soc@3000000/disp@5000000/dsc,logo-v1 ] &&
        [ ! -e /sys/class/pwm/pwmchip0/pwm7 ] &&
        grep -Eq '[[:space:]]irq:0([[:space:]]|$)' /sys/class/disp/disp/attr/sys 2>/dev/null
}
# --check-uboot already sampled the chip twice. Linux training must see
# three distinct stable samples. The upper hex digit of PCR contains bit 4.
input_verified() {
    if [ "$splash_mode" = --inherit ]; then
        grep -Fxq 'DSC_UBOOT_V1 LINK_VERIFIED=1 RBR=06 lanes=4' "$log" &&
            grep -Fxq 'MIPI word_bytes=4096 active_lines=1536 pcr=stable' "$log"
        return
    fi
    grep -Fq 'LINK_VERIFIED=1 RBR=06 lanes=4 lane01=77 lane23=77 align=01' "$log" || return 1
    [ "$(grep -c '^MIPI sample=' "$log")" = 3 ] || return 1
    for sample in 1 2 3; do
        grep -Eq "^MIPI sample=$sample byteclock_st=03 measured_kHz=[1-9][0-9]* word_bytes=4096 dtype=47 active_lines=1536 vtotal=[1-9][0-9]* pcr=[13579bBdDfF][[:xdigit:]]([[:space:]]|$)" "$log" || return 1
    done
}
empty_input() {
    grep -Fq 'LINK_VERIFIED=1 RBR=06 lanes=4' "$log" &&
        [ "$(grep -c '^MIPI sample=[123] byteclock_st=00 measured_kHz=0 word_bytes=0 dtype=00 active_lines=0 ' "$log")" = 3 ]
}
# Keep the initial five attempts. Only an address NACK gets the longer,
# bounded recovery window. service.sh runs this worker in the background.
attempt=0
idle_nack=0
# Address NACKs may consume several slots before DSI can be diagnosed.
# Reserve one final slot to verify a successful recovery, even at the end.
recheck=0
for delay in 0 1 1 1 1 2 3 4 6 8 12 20 30 60 120 180 240 verify; do
    if [ "$recheck" = 1 ]; then
        recheck=0
        delay=1
    elif [ "$delay" = verify ]; then
        break
    fi
    # dsi already holds reset for 120 ms and waits another 140 ms. Avoid
    # long early gaps but retain backoff for a genuinely absent bridge.
    if [ "$idle_nack" = 1 ]; then
        case "$attempt" in
            1|2|3|4) delay=0.35 ;;
            5|6|7|8) delay=0.65 ;;
            9|10) delay=2 ;;
            11|12) delay=4 ;;
            13) delay=10 ;;
        esac
    fi
    if [ "$delay" != 0 ]; then
        sleep "$delay"
        if display_running; then exit 0; fi
    fi
    attempt=$((attempt + 1))
    mark "bridge-$attempt"
    log="/tmp/t113-side-link.$attempt.log"
    if try_panel; then
        if input_verified; then
            cp "$log" /tmp/t113-side-link.log
            mark panel-verified
            if [ -x /etc/dsc-storage/start.sh ] && [ -r /etc/dsc-storage/runtime.env ]; then
                if [ -x "$base/dsc-splash" ] && [ -f /etc/dsc-storage/apps-v1 ] &&
                   [ "$("$base/dsc-splash" --boot-protocol 2>/dev/null)" = DSC_SPLASH_V2 ]; then
                    "$base/dsc-splash" "$splash_mode" </dev/null >>"$bootlog" 2>&1 &
                    DSC_BOOT_CHILD=$!
                fi
                if ready_resources; then
                    mark resources-ready
                    # Only a known-compatible binary may inherit the lit panel.
                    # A fallback bundle or a rollback must keep its old ownership rules.
                    if [ -n "${DSC_BOOT_CHILD:-}" ]; then
                        if [ -s /tmp/dsc-resources/.compact-sha256 ] &&
                           [ "$(LD_LIBRARY_PATH=/tmp/dsc-resources/lib /mnt/dsc-apps/current/bin/t113-desk --boot-protocol 2>/dev/null)" = DSC_SPLASH_V2 ]; then
                            export DSC_BOOT_CHILD
                        else
                            stop_splash
                        fi
                    fi
                    exec /bin/sh /etc/dsc-storage/start.sh run
                fi
                stop_splash
                echo "DSC restore failed, starting the receiver" >&2
            fi
            exec "$base/side-screen" "$base"
        fi
    fi
    cp "$log" /tmp/t113-side-link.log
    echo "LT8911EXB initialization attempt $attempt failed" >&2
    idle_nack=0
    if idle_address_nack; then
        idle_nack=1
        mark bridge-nack
    elif empty_input; then
        mark dsi-empty
    elif grep -Fq 'LINK_VERIFIED=1' "$log"; then
        mark dsi-unstable
    else
        mark bridge-unverified
    fi
    # Both paths share one recovery per boot. IRQ alone never lights the panel.
    if [ -x "$base/dsc-splash" ] && { cold_lcd_stopped || empty_input; } &&
       mkdir /tmp/dsc-dsi-restart 2>/dev/null; then
        if display_running; then exit 0; fi
        if [ "$idle_nack" = 1 ]; then mark dsi-cold-no-irq; fi
        if "$base/dsc-splash" --recover-dsi >>"$bootlog" 2>&1; then
            mark dsi-restart-ok
            recheck=1
            continue
        else
            mark dsi-restart-failed
        fi
    fi
    if [ "$attempt" -ge 5 ] && ! grep -Fq 'I2C address byte 0x52 NACK' "$log"; then
        break
    fi
done
echo 'Panel link/input was not verified; display service was not started' >&2
exit 4

