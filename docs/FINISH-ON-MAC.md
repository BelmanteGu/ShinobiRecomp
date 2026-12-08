# Finishing on the Mac

State at the end of the Linux session (branch `feature/4-reach-menu`): the game runs on Linux with correct color,
intro video, dialogue backgrounds and music. Prints: [PROGRESS.md](PROGRESS.md), `docs/media/m9/`.

1. `git pull` this branch. Game files, keys and generated code are not in git (see [MOVE-TO-ANOTHER-PC.md](MOVE-TO-ANOTHER-PC.md);
   `tools/pack_transfer.sh` bundles the keys, the NSPs and `private/shinobi/spirv/`, which now includes the patched vertex shader).
2. Regenerate with the usual steps ([FRAMEWORK-BASE.md](FRAMEWORK-BASE.md)), then build.
3. **macOS specifics to check** (these were only exercised on Linux):
   - Color: the UNORM swapchain default lives in `nvn_vk.cpp`; verify the colors against `docs/media/m9/*.png`. MoltenVK may pick another swapchain format, the log line `nvn/vk: window texture format .. swapchain format ..` shows both.
   - Video: `video_libmovie.cpp` loads FFmpeg with dlopen. It looks for the Linux sonames first; on macOS install FFmpeg 8 (`brew install ffmpeg`) and check the `.dylib` names the loader tries (search `dlopen` in that file). `NX_VIDEO_TRACE=1` logs every decoder call.
   - Music: `hle_opus.cpp` tries `libopus.0.dylib` (`brew install opus`). The log says "hwopus: decoding with the host's libopus" or falls back to silence.
   - Shaders: `python3 tools/shinobi_shaders.py` needs `spirv-dis`, `spirv-as`, `spirv-val` (`brew install spirv-tools`) for the vertex patch; if the .spv files are copied from the Linux machine this is already done.
4. Debug switches: `NX_INPUT_SCRIPT`, `NX_DUMP_FRAMES`, `NX_VIDEO_TRACE`, `NX_MUTE`, `NX_AUDIO_STATS`, `NX_SC_SRGB`, `NX_VIDEO`, `NX_DUMP_SHADER_MISSES`.
5. Still open: Android data access and music, and the "character stuck in repeated frames" report (not reproduced, ask where it happens).
