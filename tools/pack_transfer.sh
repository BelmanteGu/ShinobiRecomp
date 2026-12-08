#!/usr/bin/env bash
# Builds ../shinobi-linux-transfer.zip: keys, the .nsp files and the translated shaders (docs/MOVE-TO-ANOTHER-PC.md).
# Run from the repository root. The zip holds your keys and the game: keep it private.
set -euo pipefail
cd "$(git rev-parse --show-toplevel)"
OUT="${1:-../shinobi-linux-transfer.zip}"
case "$OUT" in /*) ;; *) OUT="$PWD/$OUT" ;; esac
STAGE="$(mktemp -d)/shinobi-transfer"
mkdir -p "$STAGE/nsp" "$STAGE/private/shinobi"
ln -s "$PWD/prod.keys" "$STAGE/prod.keys"
ln -s "$PWD/title.keys" "$STAGE/title.keys"
for f in SHINOBI-*/*.nsp; do ln -s "$PWD/$f" "$STAGE/nsp/$(basename "$f")"; done
ln -s "$PWD/private/shinobi/spirv" "$STAGE/private/shinobi/spirv"
for x in user config.txt; do [ -e "private/shinobi/$x" ] && ln -s "$PWD/private/shinobi/$x" "$STAGE/private/shinobi/$x"; done
cp docs/MOVE-TO-ANOTHER-PC.md "$STAGE/README.txt"
(cd "$(dirname "$STAGE")" && zip -0 -r -q "$OUT" shinobi-transfer)
echo "wrote $OUT"
