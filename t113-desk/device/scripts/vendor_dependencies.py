"""Materialize pinned C dependencies without changing the existing Tina SDK."""
from pathlib import Path, PurePosixPath
import hashlib
import io
import os
import json
import re
import tarfile
import urllib.request

ROOT = Path(__file__).resolve().parents[2]
VENDOR = ROOT / "vendor"
SOURCE = Path(os.environ.get("DSC_TINA_BASE", Path.home() / "T113S3-build")) / "source-downloads/package-7f4072cfded9.tar.gz"
LUA_URL = "https://www.lua.org/ftp/lua-5.4.9.tar.gz"
LUA_SHA256 = "2335b6c582a52654f94612bf10d2f4672805d05329aa6568b1d8cd9e5c6fb8e6"
FREETYPE_FILE = "lvgl/src/extra/libs/freetype/lv_freetype.c"
FREETYPE_PATCH = "patches/lvgl-8.1.0-freetype-image-cache.patch"
FREETYPE_UPSTREAM_SHA256 = "9a994430f1627d39b59e47f72c549a6b9e0fa65929fefc15893af2c4e012560f"
FREETYPE_PATCHED_SHA256 = "82a76b0f5482a5a5ee926652ee21f7499677ae009a5c95cc1c3138741398a782"


def write_member(archive, item, root, relative):
    relative = PurePosixPath(relative)
    if item.isfile() and not relative.is_absolute() and ".." not in relative.parts:
        target = root.joinpath(*relative.parts)
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(archive.extractfile(item).read())


def apply_freetype_diff(original, patch):
    """Replay this one pinned, context-checked unified diff without Git/patch."""
    source = original.decode("utf-8").splitlines(keepends=True)
    changes = patch.decode("utf-8").splitlines(keepends=True)
    expected_path = "src/extra/libs/freetype/lv_freetype.c"
    if changes[:2] != [f"--- a/{expected_path}\n", f"+++ b/{expected_path}\n"]:
        raise RuntimeError("Unexpected FreeType patch target")
    result, cursor, index, hunks = [], 0, 2, 0
    while index < len(changes):
        header = re.fullmatch(r"@@ -(\d+)(?:,(\d+))? \+(\d+)(?:,(\d+))? @@[^\n]*\n", changes[index])
        if not header:
            raise RuntimeError("Invalid FreeType patch hunk")
        old_start, old_count = int(header[1]) - 1, int(header[2] or "1")
        new_start, new_count = int(header[3]) - 1, int(header[4] or "1")
        if old_start < cursor or old_start > len(source):
            raise RuntimeError("Overlapping or out-of-range FreeType patch hunk")
        result.extend(source[cursor:old_start])
        if len(result) != new_start:
            raise RuntimeError("FreeType patch output position mismatch")
        cursor, removed, added = old_start, 0, 0
        index += 1
        while index < len(changes) and not changes[index].startswith("@@ "):
            line = changes[index]
            if line[:1] not in (" ", "-", "+"):
                raise RuntimeError("Invalid FreeType patch line")
            if line[0] in " -":
                if cursor >= len(source) or source[cursor] != line[1:]:
                    raise RuntimeError("FreeType patch context does not match pinned source")
                cursor += 1
                removed += 1
            if line[0] in " +":
                result.append(line[1:])
                added += 1
            index += 1
        if (removed, added) != (old_count, new_count):
            raise RuntimeError("FreeType patch hunk length mismatch")
        hunks += 1
    if not hunks:
        raise RuntimeError("FreeType patch is empty")
    result.extend(source[cursor:])
    return "".join(result).encode("utf-8")


def patch_freetype_cache(vendor=VENDOR):
    path = vendor / FREETYPE_FILE
    original = path.read_bytes()
    source_hash = hashlib.sha256(original).hexdigest()
    if source_hash != FREETYPE_PATCHED_SHA256:
        if source_hash != FREETYPE_UPSTREAM_SHA256:
            raise RuntimeError("Unexpected LVGL 8.1.0 FreeType source checksum")
        patched = apply_freetype_diff(original, (VENDOR / FREETYPE_PATCH).read_bytes())
        if hashlib.sha256(patched).hexdigest() != FREETYPE_PATCHED_SHA256:
            raise RuntimeError("FreeType patched source checksum mismatch")
        path.write_bytes(patched)
    return {"file": FREETYPE_FILE, "patch": FREETYPE_PATCH,
            "upstreamSha256": FREETYPE_UPSTREAM_SHA256,
            "patchedSha256": FREETYPE_PATCHED_SHA256}


def main():
    VENDOR.mkdir(exist_ok=True)
    lua_archive = VENDOR / "lua-5.4.9.tar.gz"
    if not lua_archive.exists():
        with urllib.request.urlopen(LUA_URL, timeout=30) as response:
            payload = response.read(500000)
        if hashlib.sha256(payload).hexdigest() != LUA_SHA256:
            raise RuntimeError("Lua archive checksum does not match the pinned release")
        lua_archive.write_bytes(payload)
    payload = lua_archive.read_bytes()
    if hashlib.sha256(payload).hexdigest() != LUA_SHA256:
        raise RuntimeError("Lua archive checksum mismatch")
    with tarfile.open(fileobj=io.BytesIO(payload), mode="r:gz") as archive:
        for item in archive:
            if item.name.startswith("lua-5.4.9/"):
                write_member(archive, item, VENDOR / "lua", item.name[len("lua-5.4.9/"):])
    count = 0
    with tarfile.open(SOURCE, "r|gz") as archive:
        for item in archive:
            name = item.name.split("/", 1)[-1]
            if name.startswith("gui/littlevgl-8/lvgl/"):
                write_member(archive, item, VENDOR / "lvgl", name[len("gui/littlevgl-8/lvgl/"):])
                count += 1
    font_patch = patch_freetype_cache()
    manifest = VENDOR / "sources.json"
    sources = json.loads(manifest.read_text(encoding="utf-8")) if manifest.exists() else {}
    sources.update({
        "lua": {"version": "5.4.9", "url": LUA_URL, "sha256": LUA_SHA256, "license": "lua/doc/readme.html"},
        "lvgl": {"version": "8.1.0", "sourceArchive": SOURCE.name, "sourceCommit": "7f4072cfded97aef8d6ace123056f9f8a7dcebfc", "license": "lvgl/LICENCE.txt", "localPatches": [font_patch]},
    })
    manifest.write_text(json.dumps(sources, indent=2) + "\n", encoding="utf-8")
    from vendor_cjson import main as vendor_cjson
    vendor_cjson()
    print(f"Pinned Lua verified; LVGL archive entries: {count}; official cJSON available")


if __name__ == "__main__":
    main()
