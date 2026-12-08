#!/usr/bin/env python3
"""Every NVN shader of a Unity game for the Switch, from its data files, for translating them all ahead of play.

Unity keeps a Shader object's compiled programs in compressedBlob (LZ4 chunks, one list per platform: offsets,
compressedLengths, decompressedLengths). For the Switch (platform 19) a decompressed chunk holds the programs as NVN
control sections (0x880 bytes, magic 0x98761234) each followed by its code block (code_size at control+0x704). The
runtime names a shader by the first 16 hex digits of the SHA1 of that code block (runtime/src/nvn/nvn_shaders.cpp,
shader_hash), so the same name comes out here: checked against the pack the game filled while playing.

  private/venv_unity/bin/python tools/maxwell/unity_shaders.py <data dir> <spirv dir> <out dir>

<out dir> gets code_<hash>.bin / ctrl_<hash>.bin for every shader not in <spirv dir> (the layout NX_DUMP_SHADER_MISSES
writes: tools/maxwell/misses_manifest.py and the harness take it as is), plus all.tsv: hash, stage word, file, shader.
Needs UnityPy and lz4 (a venv of its own: python3 -m venv private/venv_unity; private/venv_unity/bin/pip install UnityPy).
The out dir must be under private/ (the code comes from the game).
"""
import glob
import hashlib
import os
import struct
import sys

import lz4.block
import UnityPy

CONTROL_MAGIC = 0x98761234
CONTROL_SIZE = 0x880
SWITCH = 19


def programs(data):
    """(hash, code bytes, control bytes) of every NVN program in a decompressed chunk."""
    for i in range(0, len(data) - CONTROL_SIZE, 4):
        if struct.unpack_from("<I", data, i)[0] != CONTROL_MAGIC:
            continue
        code_size = struct.unpack_from("<I", data, i + 0x704)[0]
        start = i + CONTROL_SIZE
        if not code_size or start + code_size > len(data):
            continue
        code = data[start:start + code_size]
        yield hashlib.sha1(code).hexdigest()[:16], code, data[i:i + CONTROL_SIZE]


def shader_chunks(tt):
    blob = bytes(tt.get("compressedBlob") or b"")
    for plat, offs, cls, dls in zip(tt.get("platforms", []), tt.get("offsets", []), tt.get("compressedLengths", []),
                                    tt.get("decompressedLengths", [])):
        if plat != SWITCH:
            continue
        for o, c, d in zip(offs, cls, dls):
            try:
                yield lz4.block.decompress(blob[o:o + c], uncompressed_size=d)
            except Exception as e:  # noqa: BLE001 - a bad chunk is reported, the rest go on
                print(f"  lz4: {e}", file=sys.stderr)


def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    data_dir, spirv_dir, out = sys.argv[1:]
    if "/private/" not in os.path.abspath(out) + "/":
        sys.exit("the out dir must be under private/")
    os.makedirs(out, exist_ok=True)
    have = {os.path.basename(p)[:-4] for p in glob.glob(os.path.join(spirv_dir, "*.spv"))}
    files = [p for p in glob.glob(os.path.join(data_dir, "**", "*"), recursive=True)
             if os.path.isfile(p) and not p.endswith((".resS", ".resource", ".json", ".dll", ".config"))]
    seen, written, shaders, n_files = {}, 0, 0, 0
    tsv = open(os.path.join(out, "all.tsv"), "w")
    for k, path in enumerate(sorted(files)):
        try:
            env = UnityPy.load(path)
            objs = [o for o in env.objects if o.type.name == "Shader"]
        except Exception:  # noqa: BLE001 - not a Unity file
            continue
        if not objs:
            continue
        n_files += 1
        for obj in objs:
            try:
                tt = obj.read_typetree()
            except Exception as e:  # noqa: BLE001
                print(f"{path}: {e}", file=sys.stderr)
                continue
            shaders += 1
            name = (tt.get("m_ParsedForm") or {}).get("m_Name", "") or tt.get("m_Name", "")
            for chunk in shader_chunks(tt):
                for h, code, ctrl in programs(chunk):
                    if h in seen:
                        continue
                    seen[h] = path
                    tsv.write(f"{h}\t{struct.unpack_from('<I', code, 0)[0]:08x}\t{os.path.relpath(path, data_dir)}\t{name}\n")
                    if h in have:
                        continue
                    with open(os.path.join(out, f"code_{h}.bin"), "wb") as f:
                        f.write(code)
                    with open(os.path.join(out, f"ctrl_{h}.bin"), "wb") as f:
                        f.write(ctrl)
                    written += 1
        if k % 200 == 0:
            print(f"{k}/{len(files)} files: {shaders} shaders, {len(seen)} programs, {written} new", flush=True)
    tsv.close()
    found = set(seen)
    print(f"done: {n_files} files with shaders, {shaders} shaders, {len(found)} distinct programs; "
          f"{len(found & have)} of the {len(have)} in the pack found, {written} new written to {out}")
    missing = sorted(have - found)
    if missing:
        print(f"in the pack but not found in the files ({len(missing)}): {' '.join(missing[:20])}")


if __name__ == "__main__":
    main()
