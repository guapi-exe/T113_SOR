#!/bin/sh
# Run in the extracted benchmark directory, not in the live application tree.
set -eu
umask 077
if [ "$#" -ne 2 ] || [ ! -r "$1" ] || [ ! -x ./desk-card-bench ] || [ ! -r ./card_bench.json ]; then
    echo 'Usage: sh run.sh FONT NEW_RESULTS_DIRECTORY' >&2
    exit 2
fi
case "$2" in ''|-*) echo 'Specify a fresh output path.' >&2; exit 2;; esac
if [ -r /proc/meminfo ]; then
    free_kib=$(awk '/^MemAvailable:/ {a=$2} /^MemFree:/ {f=$2} END {print a!="" ? a : f}' /proc/meminfo)
    if [ -z "$free_kib" ] || [ "$free_kib" -lt 40960 ]; then
        echo 'Need at least 40 MiB available memory for isolated replay.' >&2
        exit 3
    fi
fi
if command -v sha256sum >/dev/null 2>&1; then sha256sum -c SHA256SUMS > /dev/null; fi
mkdir "$2"
for mode in grid full single detail; do
    echo "[$mode]"
    ./desk-card-bench ./cards "$2/$mode" "$1" ./card_bench.json "$mode" > "$2/$mode.log"
    cat "$2/$mode.log"
done
