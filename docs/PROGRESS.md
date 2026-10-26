# Progress log

Newest first. Every entry links its print in `docs/media/`.

## 2026-10-26 - M2 Recompiler (in progress)

- Framework base (recompiler, runtime, tests, Maxwell tools) copied from the author's own `CastlevaniaRecomp`;
  `games/shinobi/game.cpp` added; `is_castlevania()` generalized to `is_unity()`. See [FRAMEWORK-BASE.md](FRAMEWORK-BASE.md).
- `sdk` (39,764 functions, 1.55M instructions) and `main` (232,590 functions, 16.1M instructions, 1.4 GB of C++) recompiled with 0 unhandled instructions (61 s and 487 s). Print: [m2-recomp.txt](media/m2-recomp.txt). Native build running.
- Blocked: building the Ryujinx-based shader harness (.NET + code from Codeberg) was denied by the permission
  classifier; needs the user's go-ahead (see FRAMEWORK-BASE.md, "Shader translation").

## 2026-10-26 - M1 Dump analysis

- Keys are valid; base + update 1.01 imported in 84.8 s into `private/shinobi/` (6.4 GB romfs, main/sdk/subsdk0).
- Engine identified: Unity 2021.3.45f1, IL2CPP (metadata v31), NVN. Details in [SHINOBI-DUMP.md](SHINOBI-DUMP.md).
- All runs headless and silent (no window, no audio).
- Print: [m1-import.txt](media/m1-import.txt).

## 2026-10-26 - M0 Bootstrap

- Private repo `BelmanteGu/ShinobiRecomp` created with `main` and `dev`.
- Project rules written ([RULES.md](RULES.md)), including the 700-line cap, enforced in CI.
- References cloned into `reference/` (gitignored): SuperMarioWonderRecomp `79c6031` and CastlevaniaRecomp `4b5fe76`.
- Print: [bootstrap-check.txt](media/bootstrap-check.txt) (line-cap check and reference snapshot).
