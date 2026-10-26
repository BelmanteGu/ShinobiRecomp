# Roadmap

Each milestone ends with a print (screenshot or log) saved in `docs/media/` and an entry in [PROGRESS.md](PROGRESS.md).

| # | Milestone | Done when |
|---|-----------|-----------|
| M0 | Bootstrap | Repo, branches, rules, CI, references cloned (this PR) |
| M1 | Dump analysis | Title ID, version, executable layout, engine identified; documented in `docs/SHINOBI-DUMP.md` |
| M2 | Recompiler | `main` and SDK lifted to C++, builds on Apple Silicon |
| M3 | Runtime on macOS ARM | Game boots to a log of OS calls, no graphics yet |
| M4 | Graphics (NVN on Vulkan) | Title screen renders through MoltenVK |
| M5 | Playable on macOS ARM | Input, audio, first stage playable at 60 fps |
| M6 | Linux arm64 | Same build runs on native Vulkan |
| M7 | Android arm64 | APK runs on a real device on native Vulkan |
| M8 | Android polish | Memory, performance, touch and gamepad input |
