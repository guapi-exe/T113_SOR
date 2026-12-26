#!/usr/bin/env bash
# Stage/relink inside the HTTPS task directory; read existing SDK/source only.
set -euo pipefail
task_root=${1:-/home/guapi/Desktop/T113S3/t113-desk-build/https}
task_root=$(realpath -m "$task_root")
case "$task_root" in /home/guapi/Desktop/T113S3/t113-desk-build/https) ;; *) exit 2;; esac
task_sdk=${TINA_SDK:-/home/guapi/Desktop/T113S3/Tina-Linux}
task_source=/home/guapi/Desktop/T113S3/t113-desk-build/src
export TINA_SDK="$task_sdk"
export STAGING_DIR="$task_sdk/out/t113-100ask/staging_dir"
task_project="$task_root/project"
task_export="$task_root/export"
mkdir -p "$task_project" "$task_export/bin" "$task_export/include" "$task_export/licenses"
tar -xzf "$task_root/device-update.tar.gz" --no-same-owner -C "$task_project"
for dependency in vendor cards assets; do
  if [ ! -e "$task_project/$dependency" ]; then ln -s "$task_source/$dependency" "$task_project/$dependency"; fi
  test "$(readlink -f "$task_project/$dependency")" = "$(readlink -f "$task_source/$dependency")"
done
cmake -S "$task_project/device" -B "$task_root/build/device" \
  -DCMAKE_TOOLCHAIN_FILE="$task_project/device/cmake/tina-arm.cmake" \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_SKIP_RPATH=ON \
  -DCMAKE_EXE_LINKER_FLAGS="-Wl,-rpath-link,$STAGING_DIR/target/usr/lib -Wl,-rpath-link,$STAGING_DIR/target/lib -Wl,-rpath-link,$task_root/install/curl/lib" \
  -DCMAKE_CROSSCOMPILING_EMULATOR="qemu-arm-static;-L;$STAGING_DIR/target/rootfs;-E;LD_LIBRARY_PATH=$task_export/lib" \
  -DDESK_WITH_FREETYPE=ON -DDESK_WITH_CURL=ON -DDESK_WITH_ALSA=ON -DDESK_WITH_G2D=ON \
  -DCURL_INCLUDE_DIR="$task_root/install/curl/include" \
  -DCURL_LIBRARY_RELEASE="$task_root/install/curl/lib/libcurl.so" \
  -DCURL_LIBRARY="$task_root/install/curl/lib/libcurl.so" \
  >"$task_root/logs/device-configure.log" 2>&1
cmake --build "$task_root/build/device" --parallel 4 \
  >"$task_root/logs/device-build.log" 2>&1
cp "$task_root/build/device/t113-desk" "$task_export/bin/t113-desk"
cp "$task_root/install/curl/bin/curl" "$task_export/bin/curl"
cp -a "$task_root/install/curl/include/curl" "$task_export/include/"
cp "$task_root/licenses/"* "$task_export/licenses/"
python3 "$task_root/collect_sdk_libs.py" \
  --binary "$task_export/bin/t113-desk" --sysroot "$STAGING_DIR/target" \
  --extra-lib-dir "$task_root/install/curl/lib" \
  --extra-lib-dir "$STAGING_DIR/target/rootfs/lib" --output "$task_export/lib"
cmp "$task_export/lib/libcurl.so.4" "$task_root/install/curl/lib/libcurl.so.4"
readelf -h -A -d "$task_export/bin/t113-desk" >"$task_root/logs/device-elf.txt"
ctest --test-dir "$task_root/build/device" --output-on-failure \
  >"$task_root/logs/arm-runtime-tests.log" 2>&1
echo 'HTTPS_DEVICE_RELINK_OK'
