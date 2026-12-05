#!/usr/bin/env bash
# Compiles runtime/shaders/nvn_present.frag (the NVN present pass, with the drawn touch controls) and rewrites the embedded
# kFragment[] array in runtime/src/nvn/nvn_present_frag.inc. Needs glslc (Android NDK: shader-tools/*/glslc, or the Vulkan SDK).
set -euo pipefail
cd "$(git rev-parse --show-toplevel)"
glslc="$(command -v glslc || ls "$HOME"/Android/Sdk/ndk/*/shader-tools/*/glslc "$HOME"/Library/Android/sdk/ndk/*/shader-tools/*/glslc 2>/dev/null | head -1 || true)"
tmp="$(mktemp -d)"
"$glslc" -O --target-env=vulkan1.0 runtime/shaders/nvn_present.frag -o "$tmp/f.spv"
python3 - "$tmp/f.spv" <<'P'
import re, struct, sys
w = struct.unpack("<%dI" % (len(open(sys.argv[1], "rb").read()) // 4), open(sys.argv[1], "rb").read())
rows = ["    " + ", ".join("0x%08x" % x for x in w[i:i + 9]) + "," for i in range(0, len(w), 9)]
p = "runtime/src/nvn/nvn_present_frag.inc"
body = "const uint32_t kFragment[] = {\n" + "\n".join(rows) + "\n};"
open(p, "w").write("// runtime/shaders/nvn_present.frag compiled (tools/embed_present_frag.sh writes this file; do not edit).\n" + body + "\n")
P
echo "kFragment rewritten ($(wc -c < "$tmp/f.spv") bytes of SPIR-V)"
