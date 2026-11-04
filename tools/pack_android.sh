#!/usr/bin/env bash
# Builds the zip with the game data the Android app reads (docs/ANDROID.md): a folder "Shinobi" with analysis/ (the two
# recompiled modules' images), extract/romfs/ (6 GB), spirv/ (translated shaders) and config.txt. Unzip it anywhere on the
# phone (e.g. Downloads), open the app, "Abrir pasta" and pick the "Shinobi" folder. Run from the repository root.
# The zip holds the game: keep it private. usage: tools/pack_android.sh [output.zip]
set -euo pipefail
cd "$(git rev-parse --show-toplevel)"
OUT="${1:-$HOME/Downloads/Shinobi-dados.zip}"
case "$OUT" in /*) ;; *) OUT="$PWD/$OUT" ;; esac
S=private/shinobi
for f in $S/analysis/main.bin $S/analysis/sdk.bin $S/extract/romfs $S/spirv/results.tsv; do [ -e "$f" ] || { echo "missing $f"; exit 1; }; done
STAGE="$(mktemp -d)"
mkdir -p "$STAGE/Shinobi/analysis" "$STAGE/Shinobi/extract"
ln -s "$PWD/$S/analysis/main.bin" "$STAGE/Shinobi/analysis/main.bin"
ln -s "$PWD/$S/analysis/sdk.bin" "$STAGE/Shinobi/analysis/sdk.bin"
ln -s "$PWD/$S/extract/romfs" "$STAGE/Shinobi/extract/romfs"
ln -s "$PWD/$S/spirv" "$STAGE/Shinobi/spirv"
printf 'NX_DISPLAY_RES=off\nNX_HANDHELD=1\n' > "$STAGE/Shinobi/config.txt"
cat > "$STAGE/Shinobi/LEIA-ME.txt" <<'T'
Shinobi: Art of Vengeance (recomp) - dados do jogo
1. Extraia este zip no celular (por exemplo em Download): vai sair a pasta "Shinobi".
2. Abra o app "Shinobi (recomp)", toque em "Arquivos do jogo" e escolha a pasta "Shinobi" (a que tem analysis, extract e spirv).
3. Toque em "Jogar". Ultra wide, Docked e Botoes padrao Xbox ficam em "Opcoes".
Estes arquivos vem do seu proprio jogo: nao compartilhe.
T
rm -f "$OUT"
(cd "$STAGE" && zip -0 -r -q "$OUT" Shinobi)
echo "wrote $OUT ($(du -h "$OUT" | cut -f1))"
