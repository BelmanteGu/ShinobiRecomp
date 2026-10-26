# Shader loop

Unity on Switch ships Maxwell machine code. The runtime needs SPIR-V for each shader, translated offline by the
Ryujinx-based harness (`tools/maxwell/spirv_harness`). The runtime tells us which ones it lacks.

```sh
NX_DUMP_SHADER_MISSES=1 NX_HEADLESS=1 NX_MUTE=1 private/shinobi/build/shinobi   # writes private/shinobi/shader_misses/
python3 tools/shinobi_shaders.py                                               # translate + merge into private/shinobi/spirv/
```

Repeat until the log has no `no .../<hash>.spv` lines. `tools/shinobi_shaders.py` builds a manifest for the harness
from the dumps, runs it with `spirv-val`, and merges the `.spv` files and `results.tsv` (storage-buffer info the
runtime needs, see `runtime/src/nvn/nvn_shaders.cpp`).

## Result so far (2026-10-26)

| Pass | Shaders | Notes |
|------|---------|-------|
| 1 | 21 translated | title/logo/UI shaders; 1 fails `spirv-val` (LocalInvocationId in a vertex stage) and 1 warns about a bindless image3D |
| later runs | 0 missing | the warning screen, SEGA and Seaven Studio logos draw with these |

Setup of the harness (.NET + Ryubing source in `private/third_party/`) is in [FRAMEWORK-BASE.md](FRAMEWORK-BASE.md).

## Seeing a frame without a window

`NX_DUMP_FRAMES=<n>` writes every n-th presented frame (and the first 3) to `private/shinobi/frames/NNNNN.ppm`,
read back offscreen. Unity renders with **dynamic resolution**: the dump is the whole 1920x1080 texture and the real
image is the crop the game sets (`nvn: window crop`, 1280x720 docked, 896x504 handheld) in the top-left corner; the
present pass scales that crop to the screen. Crop it to get the real frame (see `docs/media/m4-first-frame.png`).
