#!/bin/sh
# T113 direct-power board: MIC3 differential input; HPOUTL/R -> PAM8406.
# PD14 drives Q1: 0 enables the amplifier, 1 shuts it down (kernel pa_level=0).
set -eu
mix() { amixer -q -c 0 cset "name=$1" "$2"; }
mute() {
    mix 'HpSpeaker Switch' off || true
    mix 'Headphone Switch' off || true
}
init_audio() {
    test -e /dev/snd/controlC0 || return 3
    mute
    mix 'LINEOUT Switch' off
    mix 'ADC1 Input MIC1 Boost Switch' off
    mix 'ADC2 Input MIC2 Boost Switch' off
    mix 'ADC1 Input FMINL Switch' off
    mix 'ADC2 Input FMINR Switch' off
    mix 'ADC1 Input LINEINL Switch' off
    mix 'ADC2 Input LINEINR Switch' off
    mix 'MIC3 Input Select' MIC_DIFFER
    mix 'MIC3 gain volume' 28
    mix 'ADC3 volume' 159
    mix 'ADC3 Input MIC3 Boost Switch' on
    mix 'DAC volume' 159,159
    mix 'Headphone volume' 7
    mix 'digital volume' 61
}
case "${1:-status}" in
  init) init_audio;;
  mute) mute;;
  play)
    test "$#" -eq 2 && test -f "$2" || { echo 'Usage: audio.sh play FILE.wav' >&2; exit 2; }
    init_audio
    trap mute EXIT
    trap 'exit 130' INT TERM HUP
    mix 'Headphone Switch' on
    mix 'HpSpeaker Switch' on
    aplay -D plughw:0,0 "$2"
    ;;
  record)
    test "$#" -eq 3 || { echo 'Usage: audio.sh record SECONDS OUTPUT.wav' >&2; exit 2; }
    case "$2" in ''|*[!0-9]*) exit 2;; esac
    test "$2" -ge 1 && test "$2" -le 300 || exit 2
    test ! -e "$3" || { echo 'Output already exists' >&2; exit 2; }
    init_audio
    exec arecord -D hw:0,0 -f S16_LE -r 48000 -c 1 -d "$2" "$3"
    ;;
  status) aplay -l; arecord -l; amixer -c 0 contents;;
  *) echo 'Usage: audio.sh init|mute|status|play FILE.wav|record SECONDS OUTPUT.wav' >&2; exit 2;;
esac
