#!/usr/bin/env bash
# Builds the native Shinobi runtime from the dump (docs/FRAMEWORK-BASE.md, docs/MOVE-TO-ANOTHER-PC.md).
# usage: tools/shinobi_setup.sh [import nso gen build]   (no step: nso gen build)
#   import  nximport (CastlevaniaRecomp's android/castlevania/importer, NXIMPORT=<binary>) -> private/shinobi/{analysis,extract}
#   nso     rebuild an NSO from each flat analysis/<module>.bin (tools/flat_to_nso.py) into private/shinobi/nso/
#   gen     recompile sdk and main; main with the two game hooks of games/shinobi/gc_hook.cpp and the display size wrap
#   build   cmake + ninja -> private/shinobi/build/shinobi
# Needs prod.keys, title.keys and the .nsp files (base + update v262144; the hooks' addresses are that update's) in
# private/ for `import`.
set -euo pipefail
cd "$(git rev-parse --show-toplevel)"
ROOT=private/shinobi
PY=private/venv/bin/python
JOBS=${JOBS:-$(getconf _NPROCESSORS_ONLN)}
steps=${*:-nso gen build}
for s in $steps; do
  echo "== $s"
  case $s in
  import)
    ${NXIMPORT:?NXIMPORT=<nximport binary>} --out $ROOT --title 010046701B488000 prod.keys title.keys private/*.nsp ;;
  nso)
    mkdir -p $ROOT/nso && for m in main sdk subsdk0; do $PY tools/flat_to_nso.py $ROOT/analysis/$m.bin $ROOT/nso/$m; done ;;
  gen)
    $PY -m recomp $ROOT/nso/sdk $ROOT/gen/sdk --name sdk --base 0x4010000000 --landing-pads
    # 0xa1c700 GC_stopped_mark, 0x98b3c0 "collector is incremental?": see games/shinobi/gc_hook.cpp
    # --hook-wrap 0xeece30: the display size table, see games/shinobi/display_size.cpp
    NX_HOOKS=0xa1c700,0x98b3c0 $PY -m recomp $ROOT/nso/main $ROOT/gen/main --name main --base 0x4000000000 --landing-pads --hook-wrap 0xeece30 ;;
  build)
    cmake -S . -B $ROOT/build -G Ninja -DNX_GAME=shinobi -DCMAKE_BUILD_TYPE=Release
    ninja -C $ROOT/build -j"$JOBS" shinobi ;;
  *) echo "unknown step $s"; exit 2 ;;
  esac
done
echo "run: NX_HEADLESS=1 NX_MUTE=1 NX_LOG=$ROOT/nx.log $ROOT/build/shinobi"
