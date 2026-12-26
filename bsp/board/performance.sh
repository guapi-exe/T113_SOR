#!/bin/sh
# Select the tested 1008 MHz OPP only when this boot image exposes it.
# Voltage, DDR timing, and thermal cooling limits remain owned by the kernel.
policy=/sys/devices/system/cpu/cpufreq/policy0
if [ -r "$policy/scaling_available_frequencies" ] &&
   grep -q -w 1008000 "$policy/scaling_available_frequencies" &&
   grep -q -w userspace "$policy/scaling_available_governors"; then
    if echo 1008000 > "$policy/scaling_max_freq" &&
       echo userspace > "$policy/scaling_governor" &&
       echo 1008000 > "$policy/scaling_setspeed"; then
        echo "CPU requested 1008000 kHz; current $(cat "$policy/scaling_cur_freq") kHz; kernel thermal limits retained"
    else
        echo 'CPU policy update failed; retaining kernel limits' >&2
    fi
else
    echo '1008 MHz OPP unavailable; retaining the fallback image CPU policy'
fi
# AIC8800 emits per-packet LOGDEBUG using printk's default priority.
# Keep the other driver categories and normal kernel warnings available.
debug=/sys/module/aic8800_fdrv/parameters/aicwf_dbg_level
i=0
while { [ ! -r "$debug" ] || [ ! -d /sys/class/net/wlan0 ]; } && [ "$i" -lt 30 ]; do
    sleep 1
    i=$((i + 1))
done
if [ ! -r "$debug" ]; then
    echo 'AIC8800 debug parameter unavailable; display startup may continue' >&2
    exit 1
fi
before=$(cat "$debug")
case "$before" in ''|*[!0-9]*) echo 'Unexpected AIC8800 debug mask' >&2; exit 1;; esac
after=$((before & ~8))
if ! echo "$after" > "$debug"; then exit 1; fi
actual=$(cat "$debug")
if [ "$actual" != "$after" ]; then echo 'AIC8800 debug mask verification failed' >&2; exit 1; fi
echo 5 > /proc/sys/kernel/printk
echo "AIC8800 debug mask $before -> $actual; per-packet DEBUG disabled"
# Power saving is disabled for the low-latency wireless display session.
if iw dev wlan0 set power_save off; then
    iw dev wlan0 get power_save
else
    echo 'Wi-Fi power-save setting unavailable' >&2
fi
# No DDR or regulator changes, and no loop that overrides thermal throttling.
exit 0
