#!/bin/sh
# Invoked only by the DSC lab console from a private tmpfs directory.
set -eu
cd /tmp/dsc-video-bulk
[ "$(pwd -P)" = /tmp/dsc-video-bulk ] || exit 2
[ "$(cat /sys/kernel/config/usb_gadget/g1/strings/0x409/serialnumber)" = "$1" ] || exit 3
[ "$(cat /sys/kernel/config/usb_gadget/g1/idProduct)" = 0xd002 ] || exit 4
[ ! -L /sys/kernel/config/usb_gadget/g1/configs/c.1/ffs.dsc ] || exit 5
ln -s owner active.lock
cleanup() {
    if [ -n "${owner:-}" ] && [ ! -L /sys/kernel/config/usb_gadget/g1/configs/c.1/ffs.dsc ]; then
        kill "$owner" 2>/dev/null || :
        wait "$owner" 2>/dev/null || :
    fi
    rm -f active.lock
}
trap cleanup EXIT
trap 'exit 1' INT TERM HUP
ffs=/dev/usb-ffs/dsc
func=/sys/kernel/config/usb_gadget/g1/functions/ffs.dsc
[ -d "$func" ] || mkdir "$func"
[ -d "$ffs" ] || mkdir "$ffs"
[ ! -L "$ffs" ] && [ ! -e "$ffs/ep1" ] || exit 6
if [ ! -e "$ffs/ep0" ]; then mount -t functionfs dsc "$ffs"; fi
grep -q '^dsc /dev/usb-ffs/dsc functionfs ' /proc/mounts || exit 7
chmod 700 dsc-bulk
./dsc-bulk </dev/null >daemon.log 2>&1 &
owner=$!
echo "$owner" >pid
sleep 1
kill -0 "$owner"
grep -q 'DSC FFS ready' daemon.log
sh trial.sh 0x4ee2 "$2"
