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
import re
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


def fix_vertex_local_invocation(spv: Path) -> bool:
    """A vertex shader that reads SR_TID comes out of the translator with BuiltIn LocalInvocationId, which Vulkan allows
    only in compute: spirv-val rejects it and the runtime drops every draw using it (no vertex shader). The read has no
    use in a vertex stage, so the input becomes a zero-initialised Private variable. Returns True when it patched."""
    dis, asm, val = (shutil.which(n) for n in ("spirv-dis", "spirv-as", "spirv-val"))
    if not (dis and asm and val):
        return False
    text = subprocess.run([dis, str(spv)], capture_output=True, text=True).stdout
    if "OpEntryPoint Vertex" not in text:
        return False
    m = re.search(r"OpDecorate (%\S+) BuiltIn LocalInvocationId", text)
    if not m:
        return False
    var = m.group(1)
    text = text.replace(m.group(0), "")
    text = re.sub(r"(OpEntryPoint Vertex [^\n]*?) " + re.escape(var) + r"\b", r"\1", text, count=1)
    ptr = re.search(re.escape(var) + r" = OpVariable (%\S+) Input", text)
    if not ptr:
        return False
    vec = re.search(re.escape(ptr.group(1)) + r" = OpTypePointer Input (%\S+)", text).group(1)
    text = text.replace(ptr.group(0), f"{var} = OpVariable %nx_ptr_private_tid Private %nx_null_tid")
    text = re.sub(r"(" + re.escape(ptr.group(1)) + r" = OpTypePointer Input " + re.escape(vec) + r")",
                  r"\1\n%nx_ptr_private_tid = OpTypePointer Private " + vec + "\n%nx_null_tid = OpConstantNull " + vec,
                  text, count=1)
    # access chains into it: their result pointers are Private too
    for chain in re.finditer(r"(%\S+) = OpAccessChain (%\S+) " + re.escape(var) + r"\b", text):
        elem = re.search(re.escape(chain.group(2)) + r" = OpTypePointer Input (%\S+)", text).group(1)
        priv = f"%nx_ptr_private_{elem[1:]}"
        if f"{priv} = OpTypePointer" not in text:
            text = text.replace(f"{chain.group(2)} = OpTypePointer Input {elem}",
                                f"{chain.group(2)} = OpTypePointer Input {elem}\n{priv} = OpTypePointer Private {elem}", 1)
        text = text.replace(chain.group(0), chain.group(0).replace(chain.group(2), priv, 1), 1)
    tmp = spv.with_suffix(".patched.spvasm")
    tmp.write_text(text)
    out = spv.with_suffix(".patched.spv")
    ok = subprocess.run([asm, "--target-env", "spv1.3", str(tmp), "-o", str(out)]).returncode == 0
    ok = ok and subprocess.run([val, "--target-env", "vulkan1.1", str(out)]).returncode == 0
    tmp.unlink(missing_ok=True)
    if ok:
        shutil.move(str(out), str(spv))
    else:
        out.unlink(missing_ok=True)
    return ok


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
            if fix_vertex_local_invocation(spirv / spv.name):
                print(f"patched {spv.name}: LocalInvocationId in a vertex stage -> Private zero")
            done += 1
        rows = merge_results(out / "results.tsv", spirv / "results.tsv")
    results = spirv / "results.tsv"
    if results.exists():  # hashes with translator warnings, read by the runtime (nvn_shaders.cpp) to log their use
        warned = [l.split("\t")[0] for l in results.read_text().splitlines()[1:] if len(l.split("\t")) > 8 and l.split("\t")[8]]
        (spirv / "warnings.txt").write_text("\n".join(warned) + "\n")
    print(f"merged {done} .spv, {rows} result rows into {spirv}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
