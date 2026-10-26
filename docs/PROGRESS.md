# Progress log

Newest first. Every entry links its print in `docs/media/`.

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
