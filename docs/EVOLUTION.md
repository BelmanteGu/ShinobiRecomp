# Evolution: from a Switch dump to the first stage, natively

Every step below was run headless and silent (`NX_HEADLESS=1 NX_MUTE=1`) on an Apple M1, and every image is a frame
read back from the GPU (`NX_DUMP_FRAMES`), cropped to the 1280x720 area the game renders (see [SHADERS.md](SHADERS.md)).

| # | What the player sees | Print | What it took |
|---|----------------------|-------|--------------|
| 1 | Photosensitivity warning | ![](media/evolution/01-photosensitivity-warning.png) | Recompile `main` + `sdk` (16.1M instructions), NVN on Vulkan, 21 shaders translated offline |
| 2 | SEGA logo | ![](media/evolution/02-sega-logo.png) | Same frame loop, 60 fps |
| 3 | Title screen | ![](media/evolution/04-title-screen.png) | Real stop-the-world (see below): the first long run without a crash |
| 4 | "Press any button to continue" | ![](media/evolution/04b-press-any-button.png) | Scripted input (`NX_INPUT_SCRIPT`) |
| 5 | Stage select, Oboro Village | ![](media/evolution/05-stage-select.png) | `hwopus` Opus decoder service answering with silence |
| 6 | **First stage, Oboro Village** | ![](media/evolution/06-gameplay-oboro-village.png) | AudioOut getters, movie extractor stub, GC settings |
| 7 | The same scene at **60 fps** (avg 59.6 over 210 s) | ![](media/evolution/07-gameplay-60fps.png) | Incremental-GC driver neutralised ([m5-run.txt](media/m5-run.txt)) |

## The bugs that stood between each print (and how they were found)

1. **`SIGBUS` in `nn::os` address regions.** The guest frees whole VAMM regions it never mapped; Apple's 16 KB pages
   made the runtime's zeroing touch a `PROT_NONE` page. Edge pages are made writable first (`platform_mac.cpp`).
2. **Managed (IL2CPP) exceptions.** Handled by the guest's own libunwind through re-enterable landing pads
   (`games/shinobi/managed_exceptions.cpp`, `main` generated with `--landing-pads`).
3. **An audio thread aborting in `WaitSystemEvent`.** Unity's FMOD output opens `nn::audio::OpenAudioOut` by name (we
   emulated only `OpenDefaultAudioOut`), and its worker closes the event it is about to wait on.
4. **A call through `0xf00000000301ff82` about 1,000 frames in.** Traced with a register dump at the bad call
   (`NX_TRACE_UNHANDLED`), a write watch on the object's header (`debug_watch`) and the call chains of every thread at
   the moment of the write. The object's `klass` word had bit 0 set: IL2CPP's liveness calculation marks objects that
   way. On the console the player stops every other thread (`svcSetThreadActivity`) while it does; here the svc was a
   no-op. Fix: a real stop-the-world (`SIGUSR2` plus parking at the end of svc/HLE calls, `kernel.cpp`).
5. **A crash when the title music starts.** The SDK's `hwopus` decoder service was a stub that returned a null
   object; `runtime/src/hle_opus.cpp` now answers with the right sizes and silence.
6. **Thousands of threads and a hang when the stage starts.** FMOD read the audio output's format through SDK getters
   our opaque handle did not fill (channel count 0), judged the device broken, closed and reopened it in a loop. The
   getters are emulated (`hle_audio.cpp`).
7. **A null call when a video starts.** libmovie is not linked; the `Extractor` object gets a vtable whose entries all
   fail, so the clip is reported unplayable and the game goes on (`games/shinobi/video_stub.cpp`).
8. **Frame rate falling in the first stage.** The frame loop's incremental-GC driver (`main+0xdc7b80`) spun for its
   whole time budget each frame because collections are abandoned (they cannot be correct here: live pointers sit
   in host registers the collector cannot see). The driver's "is incremental?" query (`main+0x979400`) now answers no.

## Tools added along the way

| Tool | Use |
|------|-----|
| `tools/shinobi_shaders.py` | translate the shaders the runtime reports missing, merge `.spv` and `results.tsv` |
| `NX_TRACE_UNHANDLED=1` | backtraces for unhandled svcs, `Break`, and registers + object dump at a bad call |
| `NX_TRACE_ALLOC=1` | `games/shinobi/gc_hook.cpp`: allocator tracing and the object header write watch |
| `NX_DUMP_ADDR`, `NX_WATCH_BYTE`, `NX_TRACE_DECOMMIT`, `NX_THREAD_DUMP_AT` | memory and thread diagnostics |
| `sample <pid>` (macOS) | CPU profile of the host process; recompiled functions show as `main_00XXXXXX` |
