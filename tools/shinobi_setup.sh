#!/usr/bin/env bash
# Builds the native Shinobi runtime from the dump (docs/FRAMEWORK-BASE.md, docs/MOVE-TO-ANOTHER-PC.md).
# usage: tools/shinobi_setup.sh [import nso gen build]   (no step: nso gen build)
#   import  nximport (built from the Wonder reference) -> private/shinobi/{analysis,exefs,extract}
#   nso     copy the raw NSOs to private/shinobi/nso/
#   gen     recompile sdk and main; main with the two game hooks of games/shinobi/gc_hook.cpp and the display size wrap
#   build   cmake + ninja -> private/shinobi/build/shinobi
# Needs prod.keys, title.keys and the .nsp files (base + update) next to the repository for `import`.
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
    cmake -S reference/SuperMarioWonderRecomp/android/wonder/importer -B private/build/importer -G Ninja >/dev/null
    ninja -C private/build/importer
    private/build/importer/nximport --exefs --out $ROOT prod.keys title.keys nsp/*Base*.nsp nsp/*Update*.nsp ;;
  nso)
    mkdir -p $ROOT/nso && cp $ROOT/exefs/{main,sdk,subsdk0} $ROOT/nso/ ;;
  gen)
    $PY -m recomp $ROOT/nso/sdk $ROOT/gen/sdk --name sdk --base 0x4010000000 --landing-pads
    # 0xa0a710 GC_stopped_mark, 0x979400 "collector is incremental?": see games/shinobi/gc_hook.cpp
    # --hook-wrap 0xee57d0: the display size table, see games/shinobi/display_size.cpp
    NX_HOOKS=0xa0a710,0x979400 $PY -m recomp $ROOT/nso/main $ROOT/gen/main --name main --base 0x4000000000 --landing-pads --hook-wrap 0xee57d0 ;;
  build)
    cmake -S . -B $ROOT/build -G Ninja -DNX_GAME=shinobi -DCMAKE_BUILD_TYPE=Release
    ninja -C $ROOT/build -j"$JOBS" shinobi ;;
  *) echo "unknown step $s"; exit 2 ;;
  esac
done
echo "run: NX_HEADLESS=1 NX_MUTE=1 NX_LOG=$ROOT/nx.log $ROOT/build/shinobi"
