// Files the APK carries that the runtime reads or puts in the data folder on a first run (split from
// platform_android.cpp: 700-line rule).
#include <android/asset_manager.h>
#include <sys/stat.h>

#include <cstdio>
#include <cstdlib>
#include <string>

#include <nx/runtime.h>

#include "platform.h"

namespace nx::plat {

// The APK's own defaults (assets/variant.txt, NX_KEY=value lines): what a build variant turns on (the "unlocked" APK:
// NX_TARGET_FPS=120) whatever config.txt an earlier install left; config.txt still wins for a key it sets (setenv without
// overwrite, after config.txt was read). Missing in other games' APKs.
static AAssetManager* g_assets = nullptr;  // kept for read_apk_asset

void apply_apk_variant(AAssetManager* assets) {
    g_assets = assets;
    AAsset* a = AAssetManager_open(assets, "variant.txt", AASSET_MODE_BUFFER);
    if (!a) return;
    std::string text(static_cast<const char*>(AAsset_getBuffer(a)), size_t(AAsset_getLength(a)));
    AAsset_close(a);
    size_t at = 0;
    while (at < text.size()) {
        size_t end = text.find('\n', at);
        std::string line = text.substr(at, end == std::string::npos ? std::string::npos : end - at);
        at = end == std::string::npos ? text.size() : end + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        auto eq = line.find('=');
        if (line.rfind("NX_", 0) == 0 && eq != std::string::npos) {
            setenv(line.substr(0, eq).c_str(), line.substr(eq + 1).c_str(), 0);
            nx::log("platform: APK default %s", line.c_str());
        }
    }
}

// assets/<name> -> dst, only when dst is missing or tiny: what the device has already (and grows) is kept.
// First user: pipelines.manifest (nvn_pipeline_warm.cpp), so a first run builds the pipelines known from earlier plays
// ahead of their draws instead of at them.
void copy_apk_asset_if_missing(AAssetManager* assets, const char* name, const std::string& dst) {
    struct stat st;
    if (stat(dst.c_str(), &st) == 0 && st.st_size >= 64) return;
    AAsset* a = AAssetManager_open(assets, name, AASSET_MODE_BUFFER);
    if (!a) return;
    if (FILE* out = std::fopen(dst.c_str(), "wb")) {
        std::fwrite(AAsset_getBuffer(a), 1, size_t(AAsset_getLength(a)), out);
        std::fclose(out);
        nx::log("platform: %s from the APK (%lld bytes)", name, (long long)AAsset_getLength(a));
    }
    AAsset_close(a);
}

bool read_apk_asset(const char* name, std::string& out) {
    AAsset* a = g_assets ? AAssetManager_open(g_assets, name, AASSET_MODE_BUFFER) : nullptr;
    if (!a) return false;
    out.assign(static_cast<const char*>(AAsset_getBuffer(a)), size_t(AAsset_getLength(a)));
    AAsset_close(a);
    return true;
}

}  // namespace nx::plat
