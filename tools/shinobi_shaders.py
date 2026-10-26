#!/usr/bin/env python3
"""Translate the Maxwell shaders the runtime reports as missing (NX_DUMP_SHADER_MISSES=1) into SPIR-V.

The loop (docs/SHADERS.md, after the playbook in the CastlevaniaRecomp reference):

    NX_DUMP_SHADER_MISSES=1 NX_HEADLESS=1 NX_MUTE=1 private/shinobi/build/shinobi   # writes shader_misses/
    python3 tools/shinobi_shaders.py                                               # translates and merges
    (run again until the log has no "no .../<hash>.spv" lines)

Inputs : private/shinobi/shader_misses/{code,ctrl}_<hash>.bin   (hash = the runtime's shader hash)
Outputs: private/shinobi/spirv/<hash>.spv and private/shinobi/spirv/results.tsv (merged across runs)

Needs the harness built as in docs/FRAMEWORK-BASE.md ("Shader translation"): .NET in private/third_party/dotnet and
private/build/spirv_harness. Everything stays under private/ (gitignored).
"""
import argparse
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DATA = ROOT / "private" / "shinobi"
HARNESS = ROOT / "private" / "build" / "spirv_harness" / "bin" / "Release" / "net10.0" / "spirv_harness.dll"
DOTNET = ROOT / "private" / "third_party" / "dotnet" / "dotnet"
# The harness reads manifest.tsv rows: field 10 = hash, 11 = code file, 12 = control file (see Program.cs LoadJobs).
MANIFEST_COLUMNS = 13


def pending(misses: Path, spirv: Path) -> list[str]:
    """Hashes with both a code and a control dump and no .spv yet."""
    out = []
    for code in sorted(misses.glob("code_*.bin")):
        h = code.stem[len("code_"):]
        if (misses / f"ctrl_{h}.bin").exists() and not (spirv / f"{h}.spv").exists():
            out.append(h)
    return out


def build_batch(hashes: list[str], misses: Path, batch: Path) -> None:
    batch.mkdir(parents=True, exist_ok=True)
    rows = ["\t".join(f"c{i}" for i in range(MANIFEST_COLUMNS))]
    for h in hashes:
        for kind in ("code", "ctrl"):
            shutil.copy(misses / f"{kind}_{h}.bin", batch / f"{kind}_{h}.bin")
        cols = ["-"] * MANIFEST_COLUMNS
        cols[10], cols[11], cols[12] = h, f"code_{h}.bin", f"ctrl_{h}.bin"
        rows.append("\t".join(cols))
    (batch / "manifest.tsv").write_text("\n".join(rows) + "\n")


def merge_results(new: Path, merged: Path) -> int:
    """Append the batch's rows to the merged results.tsv (header once); a hash already there is replaced."""
    if not new.exists():
        return 0
    new_lines = new.read_text().splitlines()
    header, rows = new_lines[0], new_lines[1:]
    keep: dict[str, str] = {}
    if merged.exists():
        old = merged.read_text().splitlines()
        header = old[0]
        for line in old[1:]:
            keep[line.split("\t")[0]] = line
    for line in rows:
        keep[line.split("\t")[0]] = line
    merged.write_text("\n".join([header] + [keep[k] for k in sorted(keep)]) + "\n")
    return len(rows)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--jobs", type=int, default=4)
    ap.add_argument("--data", type=Path, default=DATA)
    a = ap.parse_args()

    misses, spirv = a.data / "shader_misses", a.data / "spirv"
    spirv.mkdir(parents=True, exist_ok=True)
    todo = pending(misses, spirv) if misses.exists() else []
    print(f"{len(todo)} shaders to translate")
    if not todo:
        return 0
    for need in (DOTNET, HARNESS):
        if not need.exists():
            print(f"missing {need}: build the harness first (docs/FRAMEWORK-BASE.md)", file=sys.stderr)
            return 2

    with tempfile.TemporaryDirectory(dir=a.data) as tmp:
        batch, out = Path(tmp) / "in", Path(tmp) / "out"
        build_batch(todo, misses, batch)
        env = dict(os.environ, DOTNET_ROOT=str(DOTNET.parent), DOTNET_CLI_TELEMETRY_OPTOUT="1")
        cmd = [str(DOTNET), str(HARNESS), "--batch", str(batch), "--out", str(out), "--jobs", str(a.jobs),
               "--spirv-val", shutil.which("spirv-val") or "/opt/homebrew/bin/spirv-val"]
        r = subprocess.run(cmd, env=env)
        if r.returncode:
            return r.returncode
        done = 0
        for spv in out.glob("*.spv"):
            shutil.move(str(spv), spirv / spv.name)
            done += 1
        rows = merge_results(out / "results.tsv", spirv / "results.tsv")
    print(f"merged {done} .spv, {rows} result rows into {spirv}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
