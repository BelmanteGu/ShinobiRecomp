#!/usr/bin/env bash
# Builds the Shinobi Android APK (arm64, Vulkan): cmake (NDK) -> libshinobi.so, the on-device importer (android/importer
# -> libnximport.so), the translated shaders (private/shinobi/spirv -> assets/spirv.zip + spirv.id), the pipeline list
# (private/shinobi/pipelines.manifest, when there) and the Station-Z list -> aapt2 -> zipalign -> apksigner.
# Needs the Android SDK (ANDROID_HOME, default ~/Android/Sdk) with NDK 28.2 and build-tools 35, and the Vulkan-Headers
# 1.4.357 clone in private/third_party (the CMake looks for $VULKAN_SDK/Include). The game itself is not in the APK: the
# player imports it in the launcher from their own NSPs and keys (NspImport.java).
# usage: tools/build_apk.sh [--install]
set -euo pipefail
cd "$(git rev-parse --show-toplevel)"
sdk="${ANDROID_HOME:-$HOME/Android/Sdk}"
[ -d "$sdk" ] || sdk="$HOME/Library/Android/sdk"  # macOS default
host=linux-x86_64; [ "$(uname)" = Darwin ] && host=darwin-x86_64
ndk="$sdk/ndk/28.2.13676358"
bt="$sdk/build-tools/35.0.0"
out=private/apk
build=private/shinobi/build-android
export VULKAN_SDK="$PWD/private/third_party/vulkan-sdk"
vkinc="$PWD/private/third_party/Vulkan-Headers-1.4.357/include"; [ -d "$vkinc" ] || vkinc=/opt/homebrew/include  # brew install vulkan-headers
mkdir -p "$VULKAN_SDK" && ln -sfn "$vkinc" "$VULKAN_SDK/Include"
[ -f "$build/build.ninja" ] || cmake -S . -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_TOOLCHAIN_FILE="$ndk/build/cmake/android.toolchain.cmake" \
    -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29 -DANDROID_STL=c++_static -DNX_GAME=shinobi
cmake --build "$build" --target shinobi -j"${JOBS:-$(getconf _NPROCESSORS_ONLN)}"
rm -rf "$out" && mkdir -p "$out/lib/arm64-v8a"
"$ndk/toolchains/llvm/prebuilt/$host/bin/llvm-strip" --strip-unneeded -o "$out/lib/arm64-v8a/libshinobi.so" "$build/libshinobi.so"
# The importer (the launcher's process only): keys + NSPs -> analysis/ and extract/romfs/ (android/importer, the same
# code as CastlevaniaRecomp's).
"$ndk/toolchains/llvm/prebuilt/$host/bin/clang++" --target=aarch64-linux-android30 -std=c++17 -O2 -fPIC -shared \
    -static-libstdc++ -fvisibility=hidden -Wl,-z,max-page-size=16384 -Wl,--gc-sections -ffunction-sections \
    -o "$out/lib/arm64-v8a/libnximport.so" android/importer/nximport_jni.cpp android/importer/nximport.cpp \
    android/importer/nxcrypto.cpp -llog
"$ndk/toolchains/llvm/prebuilt/$host/bin/llvm-strip" --strip-unneeded "$out/lib/arm64-v8a/libnximport.so"
# Launcher (games/shinobi/java: the shared design system io.github.belmantegu.ds + LauncherActivity -> classes.dex), the
# resources (R.java is generated from them) and the assets (launcher/logo.png, background.jpg)
jar="$sdk/platforms/android-35/android.jar"
rm -rf "$out/java" "$out/gen" "$out/res.zip" && mkdir -p "$out/java" "$out/gen"
"$bt/aapt2" compile --dir games/shinobi/res -o "$out/res.zip"
# Station-Z's achievements list and icons (tools/shinobi_achievements.py -> private/shinobi/stationz): game text and
# Steam art, so they live in private/ and only enter the APK (achievements.cpp reads the list from it; the launcher copies
# the icons to the phone, AchievementIconCache).
rm -rf "$out/assets" && cp -r games/shinobi/assets "$out/assets"
if [ -f private/shinobi/stationz/achievements.tsv ]; then
    mkdir -p "$out/assets/stationz" && cp private/shinobi/stationz/achievements.tsv "$out/assets/stationz/"
    [ -d private/shinobi/stationz/icons ] && cp -r private/shinobi/stationz/icons "$out/assets/stationz/"
else
    echo "WARNING: no private/shinobi/stationz/achievements.tsv: no achievements (tools/shinobi_achievements.py)"
fi
# The shaders, installed by the launcher into <game folder>/spirv after an import (NspImport.installShaders); spirv.id
# names the set, so an APK update with new shaders installs them again.
if [ -f private/shinobi/spirv/results.tsv ]; then
    python3 -I - private/shinobi/spirv "$out/assets/spirv.zip" "$out/assets/spirv.id" <<'PY'
import hashlib, os, sys, zipfile
src, dst, idf = sys.argv[1:4]
names = sorted(n for n in os.listdir(src) if n.endswith('.spv') or n == 'results.tsv')
h = hashlib.sha256()
with zipfile.ZipFile(dst, 'w', zipfile.ZIP_DEFLATED, compresslevel=6) as z:
    for n in names:
        data = open(os.path.join(src, n), 'rb').read()
        h.update(n.encode() + b'\0' + data)
        z.writestr(n, data)
open(idf, 'w').write(h.hexdigest()[:16] + '\n')
print(f'spirv.zip: {len(names)} files, {os.path.getsize(dst) / 1e6:.1f} MB, id {h.hexdigest()[:16]}')
PY
else
    echo "WARNING: no private/shinobi/spirv/results.tsv: the APK carries no shaders"
fi
# The pipelines to build ahead of play: copied to the game folder on a first run (platform_android.cpp).
[ -f private/shinobi/pipelines.manifest ] && cp private/shinobi/pipelines.manifest "$out/assets/pipelines.manifest"
"$bt/aapt2" link -o "$out/base.apk" -I "$jar" --manifest games/shinobi/AndroidManifest.xml --java "$out/gen" \
    -A "$out/assets" "$out/res.zip"
javac -nowarn -source 11 -target 11 -cp "$jar" -d "$out/java" $(find games/shinobi/java "$out/gen" -name '*.java') 2>&1 | grep -v "^Note\|warning" || true
"$bt/d8" --release --min-api 30 --lib "$jar" --output "$out" $(find "$out/java" -name '*.class')
(cd "$out" && zip -q -9 base.apk lib/arm64-v8a/libshinobi.so lib/arm64-v8a/libnximport.so classes.dex)
"$bt/zipalign" -f -p 4 "$out/base.apk" "$out/aligned.apk"
ks="$HOME/.android/debug.keystore"
[ -f "$ks" ] || { mkdir -p "$HOME/.android"; keytool -genkeypair -keystore "$ks" -storepass android -keypass android -alias androiddebugkey -dname "CN=Android Debug" -keyalg RSA -validity 10000; }
"$bt/apksigner" sign --ks "$ks" --ks-pass pass:android --key-pass pass:android --out "$out/shinobi.apk" "$out/aligned.apk"
echo "APK: $out/shinobi.apk ($(du -h "$out/shinobi.apk" | cut -f1))"
[ "${1:-}" = --install ] && "$sdk/platform-tools/adb" install -r "$out/shinobi.apk"
