# Roadmap

Each milestone ends with a print (screenshot or log) saved in `docs/media/` and an entry in [PROGRESS.md](PROGRESS.md).

| # | Milestone | Done when |
|---|-----------|-----------|
| M0 | Bootstrap | Repo, branches, rules, CI, references cloned (this PR) |
| M1 | Dump analysis | Title ID, version, executable layout, engine identified; documented in `docs/SHINOBI-DUMP.md` |
| M2 | Recompiler | `main` and SDK lifted to C++, builds on Apple Silicon |
| M3 | Runtime on macOS ARM | Game boots to its frame loop (done 2026-10-26) |
| M4 | Graphics (NVN on Vulkan) | First frame renders through MoltenVK (done 2026-10-26: warning screen + logos); title screen next |
| M5 | Playable on macOS ARM | Input, audio, first stage playable at 60 fps (first stage runs at 60 fps, done 2026-10-26; audio is silent, controls by script) |
| M6 | Linux arm64 | Same build runs on native Vulkan |
| M7 | Android arm64 | APK runs on a real device on native Vulkan |
| M8 | Android polish | Memory, performance, touch and gamepad input |
