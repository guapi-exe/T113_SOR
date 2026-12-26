#!/bin/sh
# Tina development trial only. No boot files, flash or driver changes.
# Run on the independent console; the caller must already own a ready ep0.
set -eu
cd /sys/kernel/config/usb_gadget/g1
ctl=4100000.udc-controller
run=/tmp/dsc-video-bulk
cfg=configs/c.1
adb=functions/ffs.adb
vid=functions/ffs.dsc
prod=$(cat idProduct)
rev=$(cat bcdDevice)
[ "$prod" = 0xd002 ] && [ "$(cat idVendor)" = 0x18d1 ] && [ "$rev" = 0x0504 ] || exit 2
# Refuse to displace an unrelated gadget configuration.
for entry in "$cfg"/*; do
    if [ -L "$entry" ]; then [ "$entry" = "$cfg/ffs.adb" ] || exit 3; fi
done
[ "$(cat UDC)" = "$ctl" ] && [ -L "$cfg/ffs.adb" ] && [ -f /dev/usb-ffs/dsc/ep2 ] || exit 3
[ "$(cat os_desc/use)" = 0 ] && [ ! -L os_desc/c.1 ] && [ ! -L "$cfg/ffs.dsc" ] || exit 4
[ "$(cat os_desc/b_vendor_code)" = 0x00 ] || exit 5
pid=$(cat "$run/pid")
[ "$(readlink /proc/$pid/exe)" = "$run/dsc-bulk" ] || exit 6
case "$1" in 0x4ee2) profile=$1;; *) exit 7;; esac
case "$2" in
    25|60|240|600|1200) seconds=$2;;
    session) seconds=50;; # Require a paired video session before extending.
    *) exit 8;;
esac
restore(){
    trap - EXIT HUP INT TERM
    set +e
    echo restoring
    if [ -n "$(cat UDC)" ]; then echo '' > UDC; fi
    sleep 1
    if [ -L "$cfg/ffs.dsc" ]; then rm "$cfg/ffs.dsc"; fi
    if [ -L os_desc/c.1 ]; then rm os_desc/c.1; fi
    echo 0 > os_desc/use
    echo 0 > os_desc/b_vendor_code
    # Never submit an empty signature: Tina returns a zero-length write.
    # os_desc/use is off; the inactive signature is reset at power cycle.
    echo "$prod" > idProduct
    echo "$rev" > bcdDevice
    if [ ! -L "$cfg/ffs.adb" ]; then ln -s "$PWD/$adb" "$cfg/ffs.adb"; fi
    echo "$ctl" > UDC
    if [ "$(cat UDC)" = "$ctl" ] && [ "$(cat idProduct)" = "$prod" ] &&
       [ "$(cat bcdDevice)" = "$rev" ] && [ -L "$cfg/ffs.adb" ] &&
       [ ! -L "$cfg/ffs.dsc" ] && [ "$(cat os_desc/use)" = 0 ]; then
        echo restored
    else
        echo 'Restore incomplete; reboot the board.' >&2
        exit 9
    fi
}
trap restore EXIT
trap 'exit 1' HUP INT TERM
echo '' > UDC
sleep 1
rm "$cfg/ffs.adb"
echo "$profile" > idProduct
echo 0x0511 > bcdDevice
echo 1 > os_desc/use
echo 0x21 > os_desc/b_vendor_code
echo MSFT100 > os_desc/qw_sign
ln -s "$PWD/$cfg" os_desc/c.1
ln -s "$PWD/$vid" "$cfg/ffs.dsc"
ln -s "$PWD/$adb" "$cfg/ffs.adb"
echo "$ctl" > UDC
echo trial
verified=0
absent=0
while [ ! -e "$run/restore" ] && kill -0 "$pid"; do
    sleep 1
    if [ "$verified" = 1 ]; then
        if [ "$(cat /sys/class/udc/$ctl/state)" = configured ]; then
            absent=0
        else
            absent=$((absent+1))
            [ "$absent" -lt 12 ] || break
        fi
    else
        seconds=$((seconds-1))
        [ "$seconds" -gt 0 ] || break
        # The independent UART owner must see proof from the desktop via
        # the restored ADB interface. Enumeration on its own is insufficient.
        if [ "$2" = session ] && [ -e "$run/confirmed" ]; then
            verified=1
            echo confirmed
        fi
    fi
done
