#!/usr/bin/env bash
# Build only inside an isolated task directory; the Tina SDK is read-only input.
set -euo pipefail
task_root=${1:-/home/guapi/Desktop/T113S3/t113-desk-build/https}
task_root=$(realpath -m "$task_root")
case "$task_root" in
  /home/guapi/Desktop/T113S3/t113-desk-build/https) ;;
  *) echo 'Unexpected HTTPS build directory' >&2; exit 2 ;;
esac
task_sdk=${TINA_SDK:-/home/guapi/Desktop/T113S3/Tina-Linux}
task_tc="$task_sdk/prebuilt/gcc/linux-x86/arm/toolchain-sunxi-musl/toolchain/bin"
task_prefix="$task_tc/arm-openwrt-linux-muslgnueabi"
export STAGING_DIR="$task_sdk/out/t113-100ask/staging_dir"
export PATH="$task_tc:$PATH"
task_flags='-O2 -fPIC -mcpu=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard'
task_downloads="$task_root/downloads"
task_install="$task_root/install"
mkdir -p "$task_root/src" "$task_root/build/openssl" "$task_root/build/curl" "$task_root/logs" "$task_root/licenses" "$task_root/gnupg"
chmod 700 "$task_root/gnupg"

cd "$task_downloads"
printf '%s  %s\n' 603f5602e2eef00d77fbd429d34dcd5822bb301757a1bc9cdb24c670f1eb859a openssl-3.5.9.tar.gz | sha256sum -c -
printf '%s  %s\n' 8dadd7d2536a314f982ad05a651b713f426bf7d02cc2c76cffb9796f2218e6c5 curl-8.23.0.tar.xz | sha256sum -c -
tr -d '\r' < SHA256SUMS | sha256sum -c -
gpg --batch --homedir "$task_root/gnupg" --import curl-release-key.asc >"$task_root/logs/curl-key-import.log" 2>&1
gpg --batch --homedir "$task_root/gnupg" --no-auto-key-retrieve --status-fd 1 --verify curl-8.23.0.tar.xz.asc curl-8.23.0.tar.xz >"$task_root/logs/curl-signature.log" 2>&1
grep 'VALIDSIG .*27EDEAF22F3ABCEB50DB9A125CC908FDB71E12C2' "$task_root/logs/curl-signature.log" >/dev/null
echo 'Official source hashes and pinned curl release signature verified'

if [ ! -f "$task_root/src/openssl-3.5.9/Configure" ]; then
  tar -xzf openssl-3.5.9.tar.gz --no-same-owner -C "$task_root/src"
fi
if [ ! -f "$task_root/src/curl-8.23.0/configure" ]; then
  tar -xJf curl-8.23.0.tar.xz --no-same-owner -C "$task_root/src"
fi

cd "$task_root/build/openssl"
echo 'Configuring OpenSSL 3.5.9 LTS: ARMhf, static PIC, no-asm, no-tests'
CC=gcc AR=ar RANLIB=ranlib CFLAGS="$task_flags" \
  perl "$task_root/src/openssl-3.5.9/Configure" linux-armv4 \
  --cross-compile-prefix=arm-openwrt-linux-muslgnueabi- \
  --prefix="$task_install/openssl" --libdir=lib --openssldir=/etc/ssl \
  no-shared no-asm no-tests no-module no-engine no-legacy \
  >"$task_root/logs/openssl-configure.log" 2>&1
make -j4 build_sw >"$task_root/logs/openssl-build.log" 2>&1
make install_sw >"$task_root/logs/openssl-install.log" 2>&1
cp "$task_root/src/openssl-3.5.9/LICENSE.txt" "$task_root/licenses/OpenSSL-LICENSE.txt"
echo 'OpenSSL static PIC libraries installed'

cd "$task_root/build/curl"
export CC="$task_prefix-gcc" AR="$task_prefix-ar" RANLIB="$task_prefix-ranlib" STRIP="$task_prefix-strip"
export CFLAGS="$task_flags"
export CPPFLAGS="-I$task_install/openssl/include"
export LDFLAGS="-L$task_install/openssl/lib -Wl,--exclude-libs,ALL"
export LIBS='-ldl -lpthread'
export PKG_CONFIG_LIBDIR="$task_install/openssl/lib/pkgconfig"
unset PKG_CONFIG_PATH PKG_CONFIG_SYSROOT_DIR
echo 'Configuring shared curl 8.23.0: HTTP(S) only, static OpenSSL'
"$task_root/src/curl-8.23.0/configure" \
  --host=arm-openwrt-linux-muslgnueabi --build=x86_64-pc-linux-gnu \
  --prefix="$task_install/curl" --enable-shared --disable-static \
  --with-openssl="$task_install/openssl" --with-ca-bundle=/etc/ssl/certs/ca-certificates.crt --without-ca-path \
  --without-zlib --without-brotli --without-zstd --without-libidn2 --without-libpsl \
  --without-nghttp2 --without-nghttp3 --without-ngtcp2 --without-libssh2 --without-libssh --without-wolfssh \
  --disable-ldap --disable-ldaps --disable-ftp --disable-file --disable-rtsp \
  --disable-dict --disable-telnet --disable-tftp --disable-pop3 --disable-imap \
  --disable-smb --disable-smtp --disable-gopher --disable-mqtt --disable-websockets --disable-ipfs \
  --disable-manual --disable-docs \
  >"$task_root/logs/curl-configure.log" 2>&1
make -j4 >"$task_root/logs/curl-build.log" 2>&1
make install >"$task_root/logs/curl-install.log" 2>&1
cp "$task_root/src/curl-8.23.0/COPYING" "$task_root/licenses/curl-COPYING.txt"
"$task_install/curl/bin/curl-config" --features >"$task_root/logs/curl-features.txt"
"$task_install/curl/bin/curl-config" --protocols >"$task_root/logs/curl-protocols.txt"
grep -x SSL "$task_root/logs/curl-features.txt" >/dev/null
grep -x HTTPS "$task_root/logs/curl-protocols.txt" >/dev/null
if grep -vE '^(HTTP|HTTPS)$' "$task_root/logs/curl-protocols.txt" | grep -q .; then
  echo 'Unexpected enabled curl protocol' >&2; exit 3
fi
readelf -h -A -d "$task_install/curl/lib/libcurl.so.4" >"$task_root/logs/libcurl-elf.txt"
if grep 'Shared library:.*lib\(ssl\|crypto\)' "$task_root/logs/libcurl-elf.txt"; then
  echo 'OpenSSL must be linked statically into the shared libcurl' >&2; exit 3
fi
echo 'HTTPS_ARM_BUILD_OK'
