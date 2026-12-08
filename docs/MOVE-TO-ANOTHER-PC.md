# Moving the project to another PC

What is **not** in git and must travel (or be regenerated):

| Item | Size | Travel? |
|------|------|---------|
| `prod.keys`, `title.keys` | tiny | yes (your own keys) |
| the three Shinobi `.nsp` files | 7 GB | yes |
| `private/shinobi/spirv/` (translated shaders + `results.tsv`) | small | yes, saves the shader loop |
| `private/shinobi/user/`, `config.txt` | tiny | yes if present |
| `private/shinobi/gen/` (generated C++) | 1.5 GB | no, regenerate (about 10 min) |
| `nso/`, `extract/`, `analysis/`, `build/`, `venv/`, `third_party/` | large | no, regenerate |

`tools/pack_transfer.sh` builds the zip with exactly that content plus a README with the steps for the new machine.
Never upload it anywhere public: it holds your keys and the game.
