#!/usr/bin/env python3
"""Offline inventory of every Maxwell shader the game ships, so they can be translated before playing.

Unity keeps the Switch shaders inside the Shader objects of the asset bundles (platform entry = LZ4 block). Each
sub-program in a block holds a control section (magic 0x98761234, 0x880 bytes) followed by the code block (magic
0x12345678, size at control+0x704). The runtime's hash is sha1(code)[:16], the same name used by the miss dumps, so
the output has the same layout the translator already reads:

    python3 tools/shinobi_shader_inventory.py                # -> private/shinobi/shader_misses/{code,ctrl}_<hash>.bin
    python3 tools/shinobi_shaders.py                         # translates everything not yet in private/shinobi/spirv/

Needs UnityPy and lz4 in the venv (uv pip install UnityPy). Everything stays under private/ (gitignored).
"""
import argparse
import glob
import hashlib
import struct
import sys
from pathlib import Path

import UnityPy
import lz4.block

ROOT = Path(__file__).resolve().parent.parent
DATA = ROOT / "private" / "shinobi"
BUNDLES = DATA / "extract" / "romfs" / "Data" / "StreamingAssets" / "aa" / "Switch"
ASSETS = DATA / "extract" / "romfs" / "Data"
CTRL_MAGIC = struct.pack("<I", 0x98761234)
CTRL_SIZE = 0x880
CODE_MAGIC = 0x12345678


def first(v):
    while isinstance(v, list):
        v = v[0]
    return v


def programs(blob: bytes):
    """(control, code) pairs found in one decompressed platform block."""
    i = 0
    while True:
        i = blob.find(CTRL_MAGIC, i)
        if i < 0:
            return
        if i + CTRL_SIZE + 4 <= len(blob):
            size = struct.unpack_from("<I", blob, i + 0x704)[0]
            start = i + CTRL_SIZE
            if 0 < size <= 16 << 20 and struct.unpack_from("<I", blob, start)[0] == CODE_MAGIC and start + size <= len(blob):
                yield blob[i:start], blob[start:start + size]
        i += 4


def shaders_of(path: str):
    env = UnityPy.load(path)
    for o in env.objects:
        if o.type.name != "Shader":
            continue
        try:
            t = o.read_typetree()
        except Exception as e:  # a shader the typetree cannot read is reported, not fatal
            print(f"  {path}: unreadable shader ({e})", file=sys.stderr)
            continue
        blob = bytes(t.get("compressedBlob") or [])
        for off, cl, dl in zip(t["offsets"], t["compressedLengths"], t["decompressedLengths"]):
            off, cl, dl = first(off), first(cl), first(dl)
            try:
                yield lz4.block.decompress(blob[off:off + cl], uncompressed_size=dl)
            except Exception as e:
                print(f"  {path}: bad block ({e})", file=sys.stderr)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--data", type=Path, default=DATA)
    a = ap.parse_args()
    out = a.data / "shader_misses"
    out.mkdir(parents=True, exist_ok=True)
    spirv = a.data / "spirv"
    files = sorted(glob.glob(str(BUNDLES / "*.bundle"))) + [str(p) for p in ASSETS.glob("*.assets")] + \
        [str(ASSETS / "globalgamemanagers")]
    seen: set[str] = set()
    for n, f in enumerate(files, 1):
        found = 0
        for blob in shaders_of(f):
            for ctrl, code in programs(blob):
                h = hashlib.sha1(code).hexdigest()[:16]
                if h in seen:
                    continue
                seen.add(h)
                found += 1
                if not (spirv / f"{h}.spv").exists():
                    (out / f"code_{h}.bin").write_bytes(code)
                    (out / f"ctrl_{h}.bin").write_bytes(ctrl)
        print(f"[{n}/{len(files)}] {Path(f).name[:60]}: {found} new ({len(seen)} total)", flush=True)
    todo = [h for h in seen if not (spirv / f"{h}.spv").exists()]
    print(f"{len(seen)} distinct shaders in the game, {len(todo)} without SPIR-V")
    return 0


if __name__ == "__main__":
    sys.exit(main())
