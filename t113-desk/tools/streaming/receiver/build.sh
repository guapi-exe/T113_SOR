#!/bin/sh
set -eu
sdk=${TINA_SDK:-/home/guapi/Desktop/T113S3/Tina-Linux}
tc="$sdk/prebuilt/gcc/linux-x86/arm/toolchain-sunxi-musl/toolchain/bin/arm-openwrt-linux-muslgnueabi"
export STAGING_DIR="$sdk/out/t113-100ask/staging_dir"
usr="$STAGING_DIR/target/usr"
cd "$(dirname "$0")"
tls="$(pwd)/../third_party/tls"
test -f "$tls/lib/libssl.a"
lz4="${LZ4_SRC:-$sdk/out/t113-100ask/compile_dir/host/lz4-1.9.2/lib}"
test -f "$lz4/lz4.c"
python3 make_font.py /usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc
"$tc-gcc" -O2 -mcpu=cortex-a7 -mfpu=neon-vfpv4 -std=gnu99 -Wformat=2 -Werror=implicit-function-declaration -I"$tls/include" -I"$usr/include" -I"$lz4" -I"$usr/include/allwinner/include" -I"$sdk/lichee/linux-5.4/include/video" -L"$usr/lib" -Wl,-rpath-link,"$usr/lib" screen.c video.c monitor.c native_scanout.c "$lz4/lz4.c" "$tls/lib/libssl.a" "$tls/lib/libcrypto.a" -Wl,--dynamic-list=cedar-exports.list -Wl,--as-needed -lvdecoder -lvideoengine -lMemAdapter -lz -lpthread -ldl -o side-screen
"$tc-strip" side-screen
"$tc-readelf" -Ws side-screen | grep -E 'GLOBAL.*DEFAULT +[0-9]+ +SemTimedWait$' >/dev/null
file side-screen
sha256sum side-screen

