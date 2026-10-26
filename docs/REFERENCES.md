# References

Two projects are the base for this port. They are cloned read-only into `reference/` by
`tools/ref_sync.sh` (the clones are gitignored). Both are static recompilations of Switch games: the game's AArch64 code
is translated to C++ ahead of time, NVN calls are implemented on Vulkan, and no emulator runs.

| Reference | Repo | Role here |
|-----------|------|-----------|
| Super Mario Bros. Wonder Recomp | `BelmanteGu/SuperMarioWonderRecomp` (private, newest; upstream `BluetufieBugado/SuperMarioWonderRecomp`, MIT) | Main model: macOS/Linux/Windows/Android pipeline, NVN-on-Vulkan replay, Android notes |
| Castlevania Recomp | `BelmanteGu/CastlevaniaRecomp` (private) | Second model: Android crash fixes, il2cpp-based game, shared runtime layout |
| LAS Recomp | `peiikai/LASRecomp` (public, MIT, 1.8k stars) | Link's Awakening recomp for macOS/Windows/Linux. Not Unity, but same method. Useful: `runtime/nvn/maxwell/translate.c` (Maxwell to MSL/GLSL in C, no .NET), `runtime/nvn/shader_prep.c` (shaders built ahead of play), Metal backend (`metal.m`), MetalFX/FSR, AppImage packaging |

Snapshot taken when this repo was created (2026-10-26):

| Repo | Branch | Commit |
|------|--------|--------|
| SuperMarioWonderRecomp | `main` (`dev` is identical) | `79c6031` (2026-10-22) |
| CastlevaniaRecomp | `main` | `4b5fe76` (2026-10-16) |

Run `tools/ref_sync.sh` to pull the latest; the script prints the new commit of each.

## Where to read first in each reference

Both share the same layout (`recomp/`, `runtime/`, `games/`, `android/`, `tools/`, `docs/`).

| Topic | File |
|-------|------|
| Shared runtime design | `docs/FRAMEWORK.md`, `docs/RUNTIME.md` |
| CPU recompilation | `docs/RECOMP.md` |
| Graphics (NVN to Vulkan) | `docs/NVN.md`, `docs/nvn/` |
| Android | `docs/ANDROID.md`, `docs/nvn/android-perf/` |
| Findings and dead ends | `docs/FINDINGS.md`, `docs/REGRESSION.md` |
| Running log | `PROGRESS.md` |

## Credits

Ideas adapted from these references are credited here when they land in this repo. Third-party components seen in the
references (for example the Ryujinx shader translator, MIT) keep their own licenses.
