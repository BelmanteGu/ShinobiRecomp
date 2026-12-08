# Progress log

Newest first. Every entry links its print in `docs/media/`.

## 2026-12-07 - Release 0.1.0: Station-Z notices and icons, smooth cutscenes, new touch controls

- Station-Z: the 31 icons ship in the APK and are copied to the phone when the launcher opens; `conquistas.json` names
  them (`imagem_local`), so the app gets them with the save; the "achievement unlocked" card shows over the game
  (`GameActivity` overlay, `AchievementToast`). Details: [STATIONZ.md](STATIONZ.md).
- Cutscenes (Galaxy A32): the clips are VP8 1080p, decoded by the phone (`c2.mtk.vpx.decoder`); their sound is Wwise's
  (music event + one voice line per subtitle), not the clip's. Under the 30 fps cap the video fell behind at the first
  slow frame and Unity seeked ahead every 1-2 s (20+ seeks in 30 s, each restarting at a key frame). Now the cap is
  lifted while a video decoder lives (`frame_cap_lift`, `nvn_queue.cpp`) and `VideoPlayer.Play` turns `skipOnDrop` off
  first: the intro plays smoothly. The missing YCbCr shader `8f8cb0951070060d` (Unity's, the same as Castlevania's) was
  added to the shader set.
- Touch controls: translucent white discs with the letter drawn as a distance field (sharp at any resolution), no
  word labels.
- Native mode: room for 512 hooked functions (CastlevaniaRecomp 48d2919). `NX_SOUND_TRACE=1` logs the game's sound
  requests and Wwise's answers (`games/shinobi/sound_probe.cpp`).
- The APK is no longer debuggable.
- Import on the phone: one page in the launcher takes the base NSP (v0), the update NSP (v262144), `prod.keys` and
  optionally `title.keys`; CastlevaniaRecomp's native importer (`android/importer`, `libnximport.so`) writes
  `analysis/` and `extract/romfs/` (the update's BKTR patch applied), then the shaders the APK carries
  (`assets/spirv.zip`, 1,866 files) are installed. Checked on the PC with the same code: every `analysis/*.bin` and all
  693 RomFS files (7.00 GB, 220 s) identical to the data the port was built and tested with. `analysis/main.bin` is
  checked against v262144's SHA-256, so another update is refused with a clear message.

## 2026-12-04 - Galaxy A32: gameplay in native ARM64 mode

- Framework synced with CastlevaniaRecomp 865e51e (native ARM64 mode, A32 and Mali work); dump = base + update v262144,
  every game hook re-found in this build (display size: 1.01 + 0x7660; GC: + 0x11ff0).
- Shaders: 1,864 SPIR-V, all valid: 1,854 from the Unity data (tools/maxwell/unity_shaders.py), 10 engine shaders from a
  play-through's misses; one vertex shader read gl_LocalInvocationID in dead code (patched out by hand, spirv-val clean).
- A32 (Mali-G52, native, 774x360 as wide as the phone): title 60 fps, Oboro Village gameplay ~49 fps without the touch
  overlay, ~31 fps with it. The present pass's overlay shader was the title's 14 fps (now culled per pixel; still
  ~15 ms of GPU: next).
- Open: the overlay's cost; dialogue scenes framed 16:9 (black bars) in ultra wide.

## 2026-10-27 - M6 Color, video, dialogue backgrounds and music (Linux x86-64)

Run on Linux with the same game files, driven by scripted input (`NX_INPUT_SCRIPT`), frames dumped with `NX_DUMP_FRAMES`.
The run goes through the intro cutscene, dialogues, the box tutorial (double jump), combat and game over / continue with no freeze.

| Problem | Cause | Fix |
|---------|-------|-----|
| Screen too bright / washed out | sRGB swapchain on top of an image the game already encodes (gamma twice) | UNORM swapchain by default (`NX_SC_SRGB=1` to get the old one), `runtime/src/nvn/nvn_vk.cpp` |
| No intro cutscene, black screen after it | no video decoder; then the end-of-stream output carried pts 0 and Unity dropped it | `games/shinobi/video_libmovie.cpp` (FFmpeg via dlopen, ported from CastlevaniaRecomp); EOS gets `last pts + 33333 us` |
| Dialogue background black | one vertex shader read `LocalInvocationId` (compute only), failed `spirv-val`, every draw using it was dropped (4,892 -> 0) | `fix_vertex_local_invocation` in `tools/shinobi_shaders.py` patches the SPIR-V |
| No music | `hwopus` returned silence | decodes with the host's libopus (dlopen), `runtime/src/hle_opus.cpp` |
| SIGSEGV at start on Linux | `gc_guard` used a hardcoded 0x300000000 | uses the loaded module base |

Prints in [media/m9/](media/m9/): [title](media/m9/title.png), [intro cutscene](media/m9/intro-cutscene.png),
[intro moon](media/m9/intro-moon.png), [dialogue with the scene behind](media/m9/dialogue-scene-bg.png),
[dialogue Naoko](media/m9/dialogue-naoko.png), [village](media/m9/village.png),
[combos tutorial](media/m9/combos-tutorial.png), [boxes / double jump](media/m9/boxes-double-jump.png),
[combat](media/m9/combat.png).

Also added: Android build (`games/shinobi/AndroidManifest.xml`, `tools/build_apk.sh`, bionic `pthread_t` casts, data path fallback).
Open: the Android app cannot read the data folder created over adb (EACCES; "All files access" is greyed out on the S23),
Android has no libopus (music would be silent), and the "character stuck in repeated frames" from the user's recording
was not reproduced after these fixes (unconfirmed). Mac steps: [FINISH-ON-MAC.md](FINISH-ON-MAC.md).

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

## M10 - Android (Galaxy S23): launcher, touch controls, title at 60 fps
- APK (`tools/build_apk.sh`, builds on macOS too): one-button launcher (`games/shinobi/java/.../Home.java`: asks all-files access, finds or picks the data folder, "Jogar"), icon, on-screen controls (`runtime/src/touch_layout.cpp`).
- Needs `spirv/` next to `analysis/` and `extract/` in the data folder (without it every draw is "no program": black screen).
- Prints: `docs/media/m10/s23-launcher.png`, `docs/media/m10/s23-title-touch-controls.png` (title screen, 60 fps, 0 draws without program).

## 2026-10-27 - M11 Mac: intro cutscene, ultra wide, memory fix, on-screen button labels (branch `feature/mac`)

Tested on the Mac in shadow mode only (`NX_HEADLESS=1 NX_MUTE=1`, scripted input): intro cutscene (VP8 through FFmpeg), the narration over the village,
dialogues (Naoko, Tomoe), the jump tutorial and combat, 24,000+ frames, no hang. Print: `docs/media/m11/mac-run-intro-to-combat.png`.

| Problem | Cause | Fix |
|---------|-------|-----|
| Memory 2 GB -> 8 GB in a minute during the intro video (the guard stopped the game) | `Texture::writes` kept every frame's NV12 planes of a texture nobody sampled (`heap`: `nx::nvn::resolve_deferred_copies`, 1,358 x 1.5 MB) | `Texture::push_write` drops earlier writes the new one fully covers (`runtime/src/nvn/nvn.h`); stays at ~2.4 GB |
| No cutscene on the Mac | FFmpeg headers/libs not found | `CMakeLists.txt` (Homebrew headers), `video_libmovie.cpp` dlopen names for `.dylib` (FFmpeg 9 works) |
| Dialogue background black, draws "no program" | the Mac had 76 translated shaders, the Linux machine more | 14 more translated (`tools/shinobi_shaders.py`, 90 `.spv`, all pass `spirv-val`); one vertex shader patched (LocalInvocationId). To confirm with a new run: `NX_DUMP_SHADER_MISSES=1`, repeat until the log has no `no .../<hash>.spv` |
| Ultra wide | the game never asks the system for the size | `games/shinobi/display_size.cpp`, `NX_DISPLAY_RES=<w>x<h>\|auto\|off`, [ULTRAWIDE.md](ULTRAWIDE.md) |
| Touch buttons had no names | circles only | present shader draws a label (A B X Y L R ZR + -) per button (`nvn_present.cpp`, `touch_layout.*`); not checked visually yet |
| Launcher | one button | switches "Ultra wide" and "Docked" write `NX_DISPLAY_RES` / `NX_HANDHELD` to the data folder's `config.txt` (`Home.java`) |

Data zip for the phone: `tools/pack_android.sh` -> `~/Downloads/Shinobi-dados.zip` (folder `Shinobi` with `analysis`, `extract/romfs`, `spirv`, `config.txt`; unzip on the phone, "Abrir pasta"). It must be rebuilt after new shaders are translated.
Android: the S23 hung twice at the start of gameplay with real audio on (main thread waits on a mutex held by a thread joining another, thread 74); muted it did not hang in a short run. Not diagnosed; the Mac video leak may be related (not tested on the phone, by request).
