# Progress log

Newest first. Every entry links its print in `docs/media/`.

## 2026-10-26 - M5 The game starts, first stage at 60 fps

- Title screen, "Press any button", stage select and the **first stage (Oboro Village)** run natively on the M1,
  headless and silent: **59.6 fps average over 210 s, minimum 48.8 (a loading hitch), no crash, no hang**, 2.15 GB.
- The game files are used as dumped: no config edits (`boot.config` untouched).
- Fixes of this round, in order: real stop-the-world for IL2CPP liveness; `hwopus` decoder service; AudioOut getters
  (stops FMOD re-opening the output thousands of times); `movie::Extractor` stub; incremental-GC driver neutralised.
  Full story with the evidence for each: [EVOLUTION.md](EVOLUTION.md).
- Prints: [evolution/](media/evolution/) (warning, SEGA, title, press any button, stage select, gameplay),
  [m5-run.txt](media/m5-run.txt).
- Open: the stage plays its opening scene; walking around, combat and later stages are not exercised yet (input is
  scripted with `NX_INPUT_SCRIPT`). 76 shaders translated so far. Linux arm64 and Android are next (M6, M7).

## 2026-10-26 - M3/M4 First native frame

- Native build (arm64, 1,520 units) done; the game boots on macOS ARM, headless and silent, to its frame loop.
- Fixes needed to get there (all in this repo, see [FRAMEWORK-BASE.md](FRAMEWORK-BASE.md)):
  - macOS `decommit` zeroed pages that were never committed (SIGBUS in `nn::os` VAMM): pages are made writable first;
  - managed (IL2CPP) exceptions through the guest unwinder (`games/shinobi/managed_exceptions.cpp`, jumpto at sdk+0x5de9ec);
  - svc 0x32/0x33 (thread activity/context) answered instead of left with stack garbage;
  - `nn::audio::OpenAudioOut(AudioOut*, SystemEvent*, name, param)` emulated like `OpenDefaultAudioOut`;
  - `WaitSystemEvent` on an already finalized event returns instead of aborting (audio thread race).
- 21 shaders translated with the harness ([SHADERS.md](SHADERS.md)). The photosensitivity warning, the SEGA logo and
  the Seaven Studio logo render at 60 fps through NVN on Vulkan (MoltenVK).
- Prints: [m4-first-frame.png](media/m4-first-frame.png) (1280x720), [m4-sega-logo.png](media/m4-sega-logo.png),
  [m4-first-frame-1080-canvas.png](media/m4-first-frame-1080-canvas.png) (the raw 1920x1080 target, dynamic resolution),
  run log [m4-run.txt](media/m4-run.txt).
- Open: after about 1,000 frames (the logos) the game calls a virtual method through an invalid vtable slot
  (`FATAL: call to f00000000301ff82`, lr main+0x20c8fe4) and the process ends. Next: find the object (use-after-free
  or an unresolved lazily initialised slot), then reach the title screen.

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
