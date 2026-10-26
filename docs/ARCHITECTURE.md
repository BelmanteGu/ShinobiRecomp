# Architecture (draft)

Target game: **Shinobi: Art of Vengeance** (Nintendo Switch). Goal: a native ARM build first (Apple Silicon macOS, then
Linux arm64), then Android arm64 on Vulkan. Same approach as the references (see [REFERENCES.md](REFERENCES.md)).

```
Switch dump (private/)         tools/                     runtime/
 main (AArch64 ELF/NSO) ──► recomp: lift AArch64 ──► generated C++ ──┐
 shaders (Maxwell)       ──► shader translation  ──► SPIR-V          ├─► native binary
 assets (romfs)          ──► read at run time (never in git)         │
                                                                     │
 game calls horizon OS  ──► runtime/os   (threads, memory, fs, audio)┤
 game calls NVN         ──► runtime/nvn  (command buffers ► Vulkan)  ┘
                              Vulkan: MoltenVK (macOS), native (Linux, Android)
```

## Planned layout

| Path | Purpose |
|------|---------|
| `recomp/` | Lifter that turns the game's AArch64 code into C++ |
| `runtime/` | Host implementation of the Horizon OS services and NVN |
| `runtime/platform/` | One file per platform (macOS, Linux, Android) behind a single interface |
| `games/shinobi/` | Game-specific config and patches (no game code) |
| `android/` | Gradle project, Vulkan surface and input glue |
| `tools/` | Dev scripts, including `check_line_limit.sh` and `ref_sync.sh` |
| `docs/` | Everything documented (see [RULES.md](RULES.md)) |

## Decisions to take early

1. **Unity or not.** If the game is a Unity il2cpp build (as Castlevania is in the references), the il2cpp metadata
   path in `reference/CastlevaniaRecomp` applies. Confirm from the dump before choosing the pipeline.
2. **ARM-native on Apple Silicon.** The recompiled C++ is architecture-neutral, so the host being ARM mostly affects
   memory model and 16 KB pages (Apple), which the references already handle in their memory-guard layer.
3. **Android memory.** The references note memory pressure on a Galaxy S23; plan streaming and pool lifetimes early.

Each decision becomes an ADR in `docs/adr/` once taken.
