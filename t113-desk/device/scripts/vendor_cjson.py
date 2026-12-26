"""Fetch cJSON 1.7.19 from its immutable upstream release commit."""
from pathlib import Path
import hashlib
import json
import urllib.request

COMMIT = "c859b25da02955fef659d658b8f324b5cde87be3"
ROOT = Path(__file__).resolve().parents[2] / "vendor"


def main():
    destination = ROOT / "cjson"
    destination.mkdir(parents=True, exist_ok=True)
    hashes = {}
    for name in ("cJSON.c", "cJSON.h", "LICENSE"):
        url = f"https://raw.githubusercontent.com/DaveGamble/cJSON/{COMMIT}/{name}"
        with urllib.request.urlopen(url, timeout=30) as response:
            content = response.read(200000)
        if len(content) >= 200000:
            raise RuntimeError("Unexpected upstream source size")
        (destination / name).write_bytes(content)
        hashes[name] = hashlib.sha256(content).hexdigest()
    manifest = ROOT / "sources.json"
    sources = json.loads(manifest.read_text(encoding="utf-8")) if manifest.exists() else {}
    sources["cjson"] = {"version": "1.7.19", "url": "https://github.com/DaveGamble/cJSON", "commit": COMMIT, "filesSha256": hashes, "license": "cjson/LICENSE"}
    manifest.write_text(json.dumps(sources, indent=2) + "\n", encoding="utf-8")
    print("Vendored official cJSON 1.7.19; immutable commit and file checksums recorded")


if __name__ == "__main__":
    main()
