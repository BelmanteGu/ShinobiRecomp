#!/usr/bin/env python3
"""The shaders a run found missing (NX_DUMP_SHADER_MISSES=1: <data>/shader_misses/code_<hash>.bin + ctrl_<hash>.bin,
nvn_shaders.cpp) as a manifest.tsv the harness reads (spirv_harness --batch, Program.cs LoadJobs: column 10 the hash,
11 the code block, 12 the control section), so they translate with the same command as an offline inventory:

  python tools/maxwell/misses_manifest.py <data>/shader_misses
  dotnet spirv_harness.dll --batch <data>/shader_misses --out <data>/spirv --no-val

The hash is the runtime's own (the .spv name it looks for), so the result lands where the next run reads it. The game
data path must be under private/ (derived from the game, never in the repository).
"""
import os
import sys


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    d = sys.argv[1]
    hashes = sorted(f[5:-4] for f in os.listdir(d) if f.startswith("code_") and f.endswith(".bin")
                    and os.path.exists(os.path.join(d, "ctrl_" + f[5:])))
    with open(os.path.join(d, "manifest.tsv"), "w") as out:
        out.write("\t".join("c%d" % i for i in range(13)) + "\n")
        for h in hashes:
            out.write("\t".join(["-"] * 10 + [h, "code_%s.bin" % h, "ctrl_%s.bin" % h]) + "\n")
    print("%d shaders in %s" % (len(hashes), os.path.join(d, "manifest.tsv")))


if __name__ == "__main__":
    main()
