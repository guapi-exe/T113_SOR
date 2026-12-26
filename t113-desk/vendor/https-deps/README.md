# Verified ARM HTTPS dependency build

The existing Tina SDK libcurl supports HTTP but was built without SSL. It must not be used for direct Alpha Vantage HTTPS requests. This dependency set uses official OpenSSL 3.5.9 LTS and curl 8.23.0, pinned in `sources.json`. OpenSSL is static PIC with assembly and tests disabled; libcurl is shared, exposes only HTTP/HTTPS, and embeds OpenSSL statically. The output keeps the existing ARM hard-float musl ABI.

The official OpenSSL SHA-256 and the pinned curl release signature are checked before compilation. The curl signing fingerprint is `27EDEAF22F3ABCEB50DB9A125CC908FDB71E12C2`, as published on the [official verification page](https://curl.se/docs/verify.html). The checked release public key and both dependency licenses are retained here. CA source, hash and MPL license are in `assets/certs/`; its fixed runtime filename is `cacert.pem`.

From the project root on the network-connected controller:

```sh
python device/scripts/fetch_https_sources.py
```

Copy `.build/https-arm/downloads`, `.build/https-arm/sources.json`, `assets/certs`, and `device/scripts/build_https_arm.sh` to the isolated Linux directory below. Then run:

```sh
HTTPS_BUILD=/home/guapi/Desktop/T113S3/t113-desk-build/https
bash "$HTTPS_BUILD/build_https_arm.sh" "$HTTPS_BUILD"
```

The script uses the existing Tina compiler as read-only input and runs `make -j4`. It never installs into the SDK. The prefix is `$HTTPS_BUILD/install`; configure/build/signature/ELF records are under `$HTTPS_BUILD/logs`.

To relink the device, stage a current `device/` tar archive as `device-update.tar.gz`, plus `tools/collect_sdk_libs.py` and `device/scripts/relink_https_device.sh` in the same directory. The relink script reads the existing checked project vendor/cards/assets through links, builds only inside `https`, and explicitly selects the new curl headers/library:

```sh
-DCURL_INCLUDE_DIR="$HTTPS_BUILD/install/curl/include"
-DCURL_LIBRARY_RELEASE="$HTTPS_BUILD/install/curl/lib/libcurl.so"
-DCURL_LIBRARY="$HTTPS_BUILD/install/curl/lib/libcurl.so"
```

The main `device/CMakeLists.txt` prioritizes the pinned Lua/cJSON/LVGL and selected curl headers before broad SDK include paths. The recipe uses link-time `-rpath-link` directories for SDK transitive dependencies while omitting build-machine runtime RPATHs. It collects the new curl first, then its actual ELF dependencies, and checks the collected curl bytes against the verified installation. The system C runtime is not replaced.

`relink_https_device.sh` configures QEMU as the cross-compiling emulator and runs all four ARM CTests. The final runtime's health and authenticated state are additionally checked by `verify_https_program.py`.

`verify_https_arm.py` executes the actual ARM curl under `qemu-arm-static`: it verifies its OpenSSL/HTTPS features, accepts a correct explicit test CA/hostname, rejects an untrusted certificate, rejects a hostname mismatch, and can verify a public HTTPS site with the bundled Mozilla CA. `--address` can provide a genuine DNS result when the VM DNS is unavailable; `--https-proxy` can provide an explicitly configured CONNECT route. Neither option changes certificate or hostname verification. The local test certificates are temporary and never enter the shipped trust store.

The C runtime now requires both `CURL_VERSION_SSL` and the HTTPS protocol before advertising `stocks.direct` or `stocks.alphavantage`. `T113_DESK_CA_BUNDLE` selects an explicit local CA file through `CURLOPT_CAINFO`; peer and hostname verification remain enabled. The deployment launcher exports the shipped bundle path.
