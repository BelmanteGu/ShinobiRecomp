# ShinobiRecomp

Port of **Shinobi: Art of Vengeance** from Nintendo Switch to **native ARM** (Apple Silicon, then Linux arm64) and then
to **Android on Vulkan**, by static recompilation: the game's AArch64 code becomes C++ built for the host, and the
Switch's graphics API (NVN) is implemented on Vulkan. No emulator.

> [!NOTE]
> **No game files are included or ever committed.** You need your own legally dumped copy. Everything derived from
> the game stays in `private/` (gitignored).

Status: **0.1.0, playable on Android** (native ARM64; checked on a Galaxy A32): ultrawide, touch controls and
gamepads, Station-Z achievements and cloud saves, cutscenes. See [docs/PROGRESS.md](docs/PROGRESS.md).

## Playing on Android

You need an arm64 Android phone with Vulkan, about **8 GB free**, and these files from **your own** Switch:

| File | Title ID | Version |
|------|----------|---------|
| The base game NSP | `010046701B488000` | `v0` |
| The update NSP | `010046701B488800` | **`v262144`** (exactly this one: the port's hooks are for this build) |
| `prod.keys` (and `title.keys` if you have it) | | from the same console |

1. Install the APK from the [releases](https://github.com/BelmanteGu/ShinobiRecomp/releases) and open it.
2. **Arquivos do jogo -> Importar o jogo (NSP + keys)**: choose the base game, the update and `prod.keys`
   (`title.keys` is optional), then **Importar**. Everything is converted on the phone (a few minutes); nothing is sent
   anywhere. Another update version is refused with a message saying which one is needed.
3. **Jogar**.

The APK carries the shaders, the achievement list and its icons; the game data comes only from your files.

## Documentation

| Doc | Content |
|-----|---------|
| [docs/RULES.md](docs/RULES.md) | Project rules and the PR checklist |
| [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | Pipeline and planned layout |
| [docs/ROADMAP.md](docs/ROADMAP.md) | Milestones M0 to M8 |
| [docs/REFERENCES.md](docs/REFERENCES.md) | Base projects (Mario Wonder, Castlevania) |
| [docs/PROGRESS.md](docs/PROGRESS.md) | Running log with prints |

## Branches

`main` is stable, `dev` is where work lands. Features go `feature/<n>-<slug>` to `dev` by PR, and `dev` to `main` by PR.

## Quick start

```sh
tools/ref_sync.sh            # clone or update the read-only reference repos into reference/
tools/check_line_limit.sh    # fail if any tracked file exceeds 700 lines
```
