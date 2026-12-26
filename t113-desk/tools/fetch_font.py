"""Fetch the official Noto CJK font with its license; record immutable provenance."""
from pathlib import Path
import hashlib
import json
import urllib.request

ROOT = Path(__file__).resolve().parents[1]
HEADERS = {"User-Agent": "T113-Desk-build/0.1"}

def fetch(url, limit):
    with urllib.request.urlopen(urllib.request.Request(url, headers=HEADERS), timeout=60) as response:
        blob = response.read(limit + 1)
    if len(blob) > limit:
        raise ValueError("Download exceeds expected limit")
    return blob

def main():
    folder = ROOT / "assets" / "fonts"
    folder.mkdir(parents=True, exist_ok=True)
    manifest = folder / "sources.json"
    if manifest.exists():
        records = json.loads(manifest.read_text(encoding="utf-8"))
        for r in records:
            if r["file"] not in {"NotoSansCJKsc-Regular.otf", "OFL.txt"} or not r["url"].startswith("https://raw.githubusercontent.com/notofonts/noto-cjk/"):
                raise ValueError("Unexpected font provenance record")
            path = folder / r["file"]
            if path.is_file() and hashlib.sha256(path.read_bytes()).hexdigest() == r["sha256"]:
                continue
            data = fetch(r["url"], 24*1024*1024)
            if hashlib.sha256(data).hexdigest() != r["sha256"]:
                raise ValueError("Pinned font artifact checksum mismatch")
            path.write_bytes(data)
        print("Pinned font and license verified")
        return
    info = json.loads(fetch("https://api.github.com/repos/notofonts/noto-cjk/commits/main", 256*1024))
    commit = info["sha"]
    records = []
    for remote, local in [("Sans/OTF/SimplifiedChinese/NotoSansCJKsc-Regular.otf", "NotoSansCJKsc-Regular.otf"), ("Sans/LICENSE", "OFL.txt")]:
        url = f"https://raw.githubusercontent.com/notofonts/noto-cjk/{commit}/{remote}"
        data = fetch(url, 24*1024*1024)
        if local.endswith(".otf") and data[:4] != b"OTTO":
            raise ValueError("Downloaded file is not an OpenType font")
        if local.endswith(".txt") and b"SIL OPEN FONT LICENSE" not in data:
            raise ValueError("Missing font license")
        (folder/local).write_bytes(data)
        records.append(dict(file=local,url=url,commit=commit,size=len(data),sha256=hashlib.sha256(data).hexdigest()))
    manifest.write_text(json.dumps(records,ensure_ascii=False,indent=2)+"\n",encoding="utf-8")
    print(json.dumps(records,indent=2))

if __name__ == "__main__":
    main()
