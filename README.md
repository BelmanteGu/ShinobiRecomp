# ShinobiRecomp

Port of **Shinobi: Art of Vengeance** from Nintendo Switch to **native ARM** (Apple Silicon, then Linux arm64) and then
to **Android on Vulkan**, by static recompilation: the game's AArch64 code becomes C++ built for the host, and the
Switch's graphics API (NVN) is implemented on Vulkan. No emulator.

> [!NOTE]
> **No game files are included or ever committed.** You need your own legally dumped copy. Everything derived from
> the game stays in `private/` (gitignored).

Status: **M0 bootstrap** (see [docs/ROADMAP.md](docs/ROADMAP.md)).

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
