# Ultra-wide (21:9 and wider)

Shinobi: Art of Vengeance at an aspect wider than the Switch's 16:9: gameplay and cinematics show more of the world
(Hor+), the screen is filled. Same design as the Castlevania port
(`reference/CastlevaniaRecomp/docs/castlevania/studies/widescreen-1510.md`), code in
[`games/shinobi/display_size.cpp`](../games/shinobi/display_size.cpp). Prints in [media/m11/](media/m11/).

## Switch

`NX_DISPLAY_RES` (PC: the variable; Android: `display_res=` in `config.txt`, the variable wins):

| Value | Effect |
|-------|--------|
| `<w>x<h>` | that size, e.g. `2520x1080` (21:9), `2340x1080` (Galaxy S23, 19.5:9) (any size: the width is used as given, the height sets the render height) |
| `auto` | 1080 high, as wide as the screen's aspect (Android: `plat::screen_size`; PC: the window or `NX_RESOLUTION`) between 16:9 and 32:9; 16:9 or narrower keeps the Switch picture |
| `off` | the Switch picture (1920x1080 docked, 1280x720 handheld) |

Default: `auto` on Android, `off` on PC. A 16:9 size the game names is mapped to `(w * W / 1920, h * H / 1080)`:
docked 1920x1080 -> `W x H`, handheld 1280x720 -> two thirds of it (2520x1080 -> 1680x720).

## Why four pieces

The Unity-Switch player never asks the system for the display size (`nn::oe::GetDefaultDisplayResolution` and
`nn::vi::GetDisplayResolution` are never called, checked with a log line), so the sizes that say 1920x1080 are found in
`main` by code shape and answered one by one (offsets are `main+`):

| # | What | Where | How |
|---|------|-------|-----|
| 1 | size table `void (int* w, int* h)`: 1280x720 / 1920x1080 from immediates, by operation mode | `0xEE57D0`, called with `bl` at `0xEE4510` in the device constructor `0xEE21D0` | `--hook-wrap 0xee57d0`: the original runs, the ints it wrote are mapped (`nx_hook_main_00EE57D0`) |
| 2 | window textures (colour, depth, colour of the rebuild path): `nvnTextureBuilderSetSize2D(b, 0x780, 0x438)` from immediates, flags 9 / 8 / 9 set just before | `blr` at `0xEE5C24`, `0xEE5CB0`, `0xEE5E48` (return addresses `0xEE5C28`, `0xEE5CB4`, `0xEE5E4C`) | `NX_HLE("nvnTextureBuilderSetSize2D")` rewrites only calls from those return addresses, then runs the SDK driver's proc |
| 3 | backbuffer RenderSurface: device vtable slot `+0x410` = `0xD9EA74` (three device vtables `0x4DB3438`, `0x4DB6CB8`, `0x4DB82B0`), called at `0xEE4564` with `0x780 x 0x438` | return address `0xEE4568` | function-table entry wrapped; only that call is changed |
| 4 | screen object size getters, vtable `+0xB0` / `+0xB8` = `0xE5179C` / `0xE517A4` (`ldr w0,[x0,#0xC0/#0xC4]; ret`); `Screen.SetResolution` (`0xE515E4` region) clamps the stored size to 1920x1080 | | function-table entries wrapped; mapped as a pair |

Pieces 2-4 need no regeneration. Piece 1 does: `tools/shinobi_setup.sh gen` now passes `--hook-wrap 0xee57d0`. On
ELF (Linux, Android) the reference to `main_00EE57D0_orig` is weak, so an old `gen/main` still links (and the log says
`size table ... NOT hooked`), but then some render targets stay 1920x1080 and the picture is a 16:9 frame scaled to
cover (a vertical crop, no extra world). On macOS the regenerated main is required. Regenerating changes
`code_321.cpp` and `funcs.h`; touching `funcs.h` makes ninja rebuild all of `game_main`: sync with `rsync -rc` and
reset the mtime of `funcs.h` if the objects are current (it only gained a declaration).

## What was verified (Mac M1, shadow mode)

`NX_DISPLAY_RES=2520x1080 NX_HEADLESS=1 NX_MUTE=1 NX_DUMP_FRAMES=600 NX_INPUT_SCRIPT=...`, frames read from the dump.
Log lines: `size table 1920x1080 -> 2520x1080`, three `texture builder ... -> 2520x1080`, `backbuffer RenderSurface ->
2520x1080`, `object+0xb0 (width) answered 1920, replaced by 2520`, `window crop 0,0 2520x1080` and `1680x720`.

- Gameplay (Oboro Village, tutorial "Press B to jump"): real Hor+, HUD prompt centred
  ([ultrawide-gameplay.png](media/m11/ultrawide-gameplay.png)).
- Dialogue: the scene behind is wide and undimmed outside the centre; the dark panel is 16:9
  ([ultrawide-dialogue.png](media/m11/ultrawide-dialogue.png)).
- Title and menus: art authored at 16:9, pillarboxed, not stretched ([ultrawide-title.png](media/m11/ultrawide-title.png));
  the stage map is wide, the "STAGE Start" banner is 16:9
  ([ultrawide-stage-start.png](media/m11/ultrawide-stage-start.png)).

## Known limits

- UI overlays authored for 16:9 stay 16:9 in the middle of a wide frame: the cinematic letterbox bars and the dialogue
  dimming cover only the centre 16:9 region, the world shows beside them. Fixing it needs managed code
  (`LetterBoxWidget`, canvas scalers) found through `global-metadata.dat`; not done.
- The first intro cutscene (village, narration subtitles) is drawn at 16:9 and scaled to cover the frame: its sides are
  cropped vertically, no extra world.
- One 1920x1080 render surface (builder return address `main+0xEED9D8`, the generic RenderSurface -> texture path) is
  left alone on purpose (logged `left alone`).
- Not run: Android (the `auto` path through `plat::screen_size`), handheld at other aspects, aspects narrower than 16:9.
- Unrelated: with the scripted run the process footprint passed 8 GB around the stage load (also at 16:9); use
  `NX_MEM_LIMIT_GB=12` for such runs.
