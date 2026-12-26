#!/usr/bin/env bash
# Build v0.3 separately, retaining the previously verified HTTPS dependency set.
set -euo pipefail
task_root=/home/guapi/Desktop/T113S3/t113-desk-build/https
task_work="$task_root/v03"
task_sdk=${TINA_SDK:-/home/guapi/Desktop/T113S3/Tina-Linux}
task_source=/home/guapi/Desktop/T113S3/t113-desk-build/src
export TINA_SDK="$task_sdk"
export STAGING_DIR="$task_sdk/out/t113-100ask/staging_dir"
mkdir -p "$task_work/project" "$task_work/logs" "$task_work/export/bin"
tar -xzf "$task_root/device-v03.tar.gz" --no-same-owner -C "$task_work/project"
for dependency in vendor cards assets; do
  if [ ! -e "$task_work/project/$dependency" ]; then ln -s "$task_source/$dependency" "$task_work/project/$dependency"; fi
  test "$(readlink -f "$task_work/project/$dependency")" = "$(readlink -f "$task_source/$dependency")"
done
cmake -S "$task_work/project/device" -B "$task_work/native" -DCMAKE_BUILD_TYPE=Release \
  -DDESK_WITH_FREETYPE=ON -DDESK_WITH_CURL=ON -DDESK_WITH_ALSA=ON \
  >"$task_work/logs/native-configure.log" 2>&1
cmake --build "$task_work/native" --parallel 4 >"$task_work/logs/native-build.log" 2>&1
ctest --test-dir "$task_work/native" --output-on-failure >"$task_work/logs/native-tests.log" 2>&1
python3 "$task_work/project/device/tests/http_smoke.py" "$task_work/native/t113-desk" \
  --cards "$task_work/project/cards" >"$task_work/logs/native-http.log" 2>&1
python3 "$task_work/project/tools/qa_audio_http.py" "$task_work/native/t113-desk" --cards "$task_work/project/cards" >"$task_work/logs/native-audio-http.log" 2>&1
echo 'NATIVE_V03_TESTS_OK' 
cp -a "$task_root/export/lib" "$task_work/export/"
cmake -S "$task_work/project/device" -B "$task_work/arm" \
  -DCMAKE_TOOLCHAIN_FILE="$task_work/project/device/cmake/tina-arm.cmake" \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_SKIP_RPATH=ON \
  -DCMAKE_EXE_LINKER_FLAGS="-Wl,-rpath-link,$STAGING_DIR/target/usr/lib -Wl,-rpath-link,$STAGING_DIR/target/lib -Wl,-rpath-link,$task_root/install/curl/lib" \
  -DCMAKE_CROSSCOMPILING_EMULATOR="qemu-arm-static;-L;$STAGING_DIR/target/rootfs;-E;LD_LIBRARY_PATH=$task_work/export/lib" \
  -DDESK_WITH_FREETYPE=ON -DDESK_WITH_CURL=ON -DDESK_WITH_ALSA=ON -DDESK_WITH_G2D=ON \
  -DCURL_INCLUDE_DIR="$task_root/install/curl/include" \
  -DCURL_LIBRARY_RELEASE="$task_root/install/curl/lib/libcurl.so" \
  -DCURL_LIBRARY="$task_root/install/curl/lib/libcurl.so" \
  >"$task_work/logs/arm-configure.log" 2>&1
cmake --build "$task_work/arm" --parallel 4 >"$task_work/logs/arm-build.log" 2>&1
ctest --test-dir "$task_work/arm" --output-on-failure >"$task_work/logs/arm-tests.log" 2>&1
cp "$task_work/arm/t113-desk" "$task_work/export/bin/t113-desk"
readelf -h -A -d "$task_work/export/bin/t113-desk" >"$task_work/logs/arm-elf.txt"
echo 'ARM_V03_TESTS_OK'
