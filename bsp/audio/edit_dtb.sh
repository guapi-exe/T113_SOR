#!/bin/sh
set -eu
cd "${TINA_SDK:-$HOME/T113S3/Tina-Linux}/tmp/dsc-audio-20261204"
cp native-before.dtb native-audio.dtb
for node in codec@2030000 dummy_cpudai@203034c sound@2030340; do
    fdtput -t s native-audio.dtb /soc@3000000/$node status okay
done
fdtput -t i native-audio.dtb /soc@3000000/sound@2030340 jack_enable 0
fdtput -t i native-audio.dtb /soc@3000000/codec@2030000 digital_vol 32
fdtput -t i native-audio.dtb /soc@3000000/codec@2030000 mic3gain 8
fdtput -t i native-audio.dtb /soc@3000000/codec@2030000 pa_level 0
fdtput -t x native-audio.dtb /soc@3000000/codec@2030000 gpio-spk 13 3 e 0
dtc -q -E no-property_name_chars -I dtb -O dts native-audio.dtb -o native-audio.dts
sha256sum native-before.dtb native-audio.dtb
