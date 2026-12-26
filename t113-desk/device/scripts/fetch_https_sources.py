"""Fetch pinned official HTTPS dependencies without weakening TLS verification."""
from pathlib import Path
import hashlib
import json
import shutil
import subprocess
import urllib.request

ROOT = Path(__file__).resolve().parents[2]
BUILD = ROOT / ".build/https-arm"
DOWNLOADS = BUILD / "downloads"
CERTS = ROOT / "assets/certs"
OPENSSL_VERSION = "3.5.9"
OPENSSL_SHA = "603f5602e2eef00d77fbd429d34dcd5822bb301757a1bc9cdb24c670f1eb859a"
CURL_VERSION = "8.23.0"
CURL_SHA = "8dadd7d2536a314f982ad05a651b713f426bf7d02cc2c76cffb9796f2218e6c5"
CURL_SIGNER = "27EDEAF22F3ABCEB50DB9A125CC908FDB71E12C2"
CURL_KEY_SHA = "64619d3c1a2b68da837014b2ab02a049ed2c69aaebfa10a20a4f29dab003ecb8"
CA_DATE = "2026-11-05"
CA_SHA = "427c064216761a1e72a8b30f0d954d08cb6e4435a82091fb865afd20c8497285"


def fetch(url, path, expected=None):
    path.parent.mkdir(parents=True, exist_ok=True)
    if not path.exists():
        print("Downloading", path.name, flush=True)
        temporary = path.with_name(path.name + ".part")
        total = 0
        with urllib.request.urlopen(url, timeout=120) as response, temporary.open("wb") as output:
            while chunk := response.read(1024 * 1024):
                total += len(chunk)
                if total > 100 * 1024 * 1024:
                    raise RuntimeError("Unexpected dependency download size")
                output.write(chunk)
        temporary.replace(path)
    digest = hashlib.sha256(path.read_bytes()).hexdigest()
    if expected and digest != expected:
        raise RuntimeError(f"Checksum mismatch: {path.name}")
    print("Verified SHA-256", path.name, digest, flush=True)
    return {"url": url, "file": path.name, "sha256": digest, "bytes": path.stat().st_size}


def verify_curl():
    candidates = [shutil.which("gpg"), r"C:/Program Files/Git/usr/bin/gpg.exe"]
    gpg = next((str(p) for p in candidates if p and Path(p).exists()), None)
    if not gpg:
        print("GPG verification will be enforced by the isolated Linux build script", flush=True)
        return "required-before-build"
    keyring = BUILD / "gnupg"
    keyring.mkdir(exist_ok=True)
    common = [gpg, "--batch", "--no-tty", "--homedir", str(keyring)]
    key = DOWNLOADS / "curl-release-key.asc"
    keys = subprocess.check_output(common + ["--with-colons", "--show-keys", str(key)], text=True)
    if CURL_SIGNER not in keys:
        raise RuntimeError("The official curl release fingerprint is missing")
    subprocess.run(common + ["--import", str(key)], check=True, capture_output=True)
    verify = subprocess.run(common + ["--no-auto-key-retrieve", "--status-fd", "1", "--verify", str(DOWNLOADS / f"curl-{CURL_VERSION}.tar.xz.asc"), str(DOWNLOADS / f"curl-{CURL_VERSION}.tar.xz")], capture_output=True, text=True)
    if verify.returncode or not any("VALIDSIG" in line and CURL_SIGNER in line for line in verify.stdout.splitlines()):
        raise RuntimeError("curl release signature verification failed")
    print("curl release signature verified against", CURL_SIGNER, flush=True)
    return "gpg-validsig-pinned-fingerprint"


def main():
    DOWNLOADS.mkdir(parents=True, exist_ok=True)
    CERTS.mkdir(parents=True, exist_ok=True)
    ssl_base = f"https://github.com/openssl/openssl/releases/download/openssl-{OPENSSL_VERSION}"
    openssl = fetch(f"{ssl_base}/openssl-{OPENSSL_VERSION}.tar.gz", DOWNLOADS / f"openssl-{OPENSSL_VERSION}.tar.gz", OPENSSL_SHA)
    fetch(f"{ssl_base}/openssl-{OPENSSL_VERSION}.tar.gz.sha256", DOWNLOADS / f"openssl-{OPENSSL_VERSION}.tar.gz.sha256")
    curl = fetch(f"https://curl.se/download/curl-{CURL_VERSION}.tar.xz", DOWNLOADS / f"curl-{CURL_VERSION}.tar.xz", CURL_SHA)
    fetch(f"https://curl.se/download/curl-{CURL_VERSION}.tar.xz.asc", DOWNLOADS / f"curl-{CURL_VERSION}.tar.xz.asc")
    bundled_key = ROOT / "vendor/https-deps/curl-release-key.asc"
    if bundled_key.exists() and hashlib.sha256(bundled_key.read_bytes()).hexdigest() == CURL_KEY_SHA:
        shutil.copyfile(bundled_key, DOWNLOADS / "curl-release-key.asc")
    fetch("https://daniel.haxx.se/mykey.asc", DOWNLOADS / "curl-release-key.asc", CURL_KEY_SHA)
    curl["verification"] = verify_curl()
    curl["signerFingerprint"] = CURL_SIGNER
    curl["signerReference"] = "https://curl.se/docs/verify.html"
    ca = fetch(f"https://curl.se/ca/cacert-{CA_DATE}.pem", CERTS / "cacert.pem", CA_SHA)
    fetch(f"https://curl.se/ca/cacert-{CA_DATE}.pem.sha256", CERTS / "cacert.pem.sha256")
    fetch("https://www.mozilla.org/en-US/MPL/2.0/", CERTS / "MPL-2.0.html")
    ca.update({"versionDate": CA_DATE, "license": "MPL-2.0", "licenseFile": "MPL-2.0.html", "reference": "https://curl.se/docs/caextract.html"})
    (CERTS / "sources.json").write_text(json.dumps(ca, indent=2) + "\n", encoding="utf-8")
    manifest = {"openssl": openssl, "curl": curl, "caBundle": ca}
    (BUILD / "sources.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    (DOWNLOADS / "SHA256SUMS").write_text("".join(f"{item['sha256']}  {item['file']}\n" for item in (openssl, curl)), encoding="ascii", newline="\n")
    print("Official source and CA manifests are ready", flush=True)


if __name__ == "__main__":
    main()
