// Achievements for Station-Z (docs/STATIONZ.md). The game detects every achievement itself (Mist.Achievement.
// AchievementManager) and hands it to the platform through AchievementAPIInterface.UnlockAchievement(RuntimeAchievementData)
// (main+0x24B0950, update v262144), which on the Switch is `mov w0, #1; ret`: nothing is kept anywhere. That entry is
// replaced here: the unlock is recorded (with its date) in the save folder, so it travels with the cloud save, and the
// list Station-Z reads (conquistas.json, its format: sdk/android/README.md of the Station-Z repository) is written
// again in the phone's language (English, Spanish or Brazilian Portuguese).
//
// RuntimeAchievementData: +0x10 AchievementBankData*, whose +0x10 is the Steam api name (System.String: length at
// +0x10, UTF-16 at +0x14), e.g. FIRST_ZONE_COMPLETE. The list's texts and icons come from assets/stationz/achievements.tsv
// of the APK (tools/shinobi_achievements.py, from the game's own string tables; on the PC <data folder>/stationz/).
// ALL_ACHIEVEMENTS ("unlocked all trophies") is unlocked here once every other one is.
//
// Icons: each entry also names its local copy, "imagem_local": <app files>/conquistas/icons/<id>.jpg (the launcher puts
// them there from the APK, AchievementIconCache.java): the Station-Z library hands those files to the app with the save.
// Each new unlock is queued for the in-game notice (GameActivity polls shinobi_achievement_poll, AchievementToast.java):
// "id \t title \t text \t image \t 1 when it is the all-achievements one", image being the local file when present.
//
// Test without playing: a file <data folder>/stationz_test with achievement ids ("FIRST_ZONE_COMPLETE DASH_UNLOCKED")
// goes through unlock() as the game's call does (date recorded, conquistas.json written, notice shown), then is deleted.
// Undo a test by removing its lines from <save>/stationz_conquistas.txt.
#include <sys/stat.h>

#include <chrono>
#include <deque>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#if defined(__ANDROID__)
#include <sys/system_properties.h>
#endif

#include <nx/runtime.h>

#include "platform.h"

namespace nx {
namespace {

constexpr uint64_t kApiUnlock = 0x24B0950;  // AchievementAPIInterface.UnlockAchievement (v262144)
constexpr const char* kAll = "ALL_ACHIEVEMENTS";
constexpr const char* kSlug = "shinobi-art-of-vengeance";

struct Entry {
    std::string id, title, text, image;
};

std::mutex g_lock;
std::vector<Entry> g_list;                   // in the phone's language, table order
std::map<std::string, std::string> g_dates;  // id -> ISO 8601 date of the unlock
std::deque<std::string> g_notices;           // for the in-game notice (shinobi_achievement_poll)

std::string icon_path(const std::string& id) {
    const std::string own = plat::app_files_dir();
    return own.empty() ? std::string() : own + "/conquistas/icons/" + id + ".jpg";
}

bool file_exists(const std::string& p) {
    struct stat st{};
    return !p.empty() && stat(p.c_str(), &st) == 0 && st.st_size > 0;
}

void notice(const Entry& e, bool all) {  // under g_lock
    const std::string local = icon_path(e.id);
    g_notices.push_back(e.id + "\t" + e.title + "\t" + e.text + "\t" + (file_exists(local) ? local : e.image) + "\t" +
                        (all ? "1" : "0"));
    while (g_notices.size() > 32) g_notices.pop_front();
}

std::string language() {
    char v[128] = {};  // PROP_VALUE_MAX is 92
#if defined(__ANDROID__)
    if (__system_property_get("persist.sys.locale", v) <= 0) __system_property_get("ro.product.locale", v);
#endif
    if (!std::strncmp(v, "pt", 2)) return "pt";
    if (!std::strncmp(v, "es", 2)) return "es";
    return "en";
}

std::string state_path() { return save_root() + "/stationz_conquistas.txt"; }

std::string now_iso() {
    std::time_t t = std::time(nullptr);
    std::tm g{};
    gmtime_r(&t, &g);
    char b[32];
    std::strftime(b, sizeof b, "%Y-%m-%dT%H:%M:%SZ", &g);
    return b;
}

std::string json_string(const std::string& s) {
    std::string o = "\"";
    for (unsigned char ch : s) {
        if (ch == '"' || ch == '\\') o += '\\', o += char(ch);
        else if (ch < 0x20) {
            char b[8];
            std::snprintf(b, sizeof b, "\\u%04x", ch);
            o += b;
        } else o += char(ch);
    }
    return o + "\"";
}

void load() {
    std::string lang = language();
    std::string text;
#if defined(__ANDROID__)
    if (!plat::read_apk_asset("stationz/achievements.tsv", text))
#endif
    {
        std::ifstream f(plat::data_root() + "/stationz/achievements.tsv");
        std::stringstream b;
        b << f.rdbuf();
        text = b.str();
    }
    std::stringstream tsv(text);
    for (std::string line; std::getline(tsv, line);) {
        std::vector<std::string> f;
        std::stringstream ss(line);
        for (std::string x; std::getline(ss, x, '\t');) f.push_back(x);
        if (f.size() >= 5 && f[1] == lang) g_list.push_back({f[0], f[2], f[3], f[4]});
    }
    std::ifstream st(state_path());
    for (std::string id, date; st >> id >> date;) g_dates.emplace(id, date);
    log("achievements: %zu in the list (%s), %zu unlocked", g_list.size(), lang.c_str(), g_dates.size());
}

bool write_file(const std::string& path, const std::string& body) {
    std::string dir = path.substr(0, path.rfind('/'));
    for (size_t k = 1; k < dir.size(); k++)
        if (dir[k] == '/') mkdir(dir.substr(0, k).c_str(), 0775);
    mkdir(dir.c_str(), 0775);
    std::string tmp = path + ".tmp";
    FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) return false;
    bool ok = std::fwrite(body.data(), 1, body.size(), f) == body.size();
    ok = std::fclose(f) == 0 && ok;
    return ok && std::rename(tmp.c_str(), path.c_str()) == 0;
}

// Under g_lock. The state file first (the truth), then the list in both places the manifest's ACHIEVEMENTS_DIR names.
void publish() {
    std::string state;
    for (auto& [id, date] : g_dates) state += id + " " + date + "\n";
    write_file(state_path(), state);
    std::string j = "{\n  \"jogo\": \"" + std::string(kSlug) + "\",\n  \"versao\": 1,\n  \"atualizado_em\": \"" + now_iso() +
                    "\",\n  \"conquistas\": [\n";
    for (size_t k = 0; k < g_list.size(); k++) {
        const Entry& e = g_list[k];
        auto d = g_dates.find(e.id);
        j += "    {\"id\": " + json_string(e.id) + ", \"titulo\": " + json_string(e.title) + ", \"texto\": " +
             json_string(e.text) + ", \"imagem\": " + json_string(e.image) +
             (icon_path(e.id).empty() ? std::string() : ", \"imagem_local\": " + json_string(icon_path(e.id))) +
             ", \"desbloqueada_em\": " +
             (d == g_dates.end() ? std::string("null") : json_string(d->second)) + "}" +
             (k + 1 < g_list.size() ? ",\n" : "\n");
    }
    j += "  ]\n}\n";
    bool shared = write_file(std::string("/storage/emulated/0/Documents/Stationz/") + kSlug + "/conquistas.json", j);
    std::string own = plat::app_files_dir();
    bool local = !own.empty() && write_file(own + "/conquistas/conquistas.json", j);
    if (!shared && !local) log("achievements: conquistas.json not written");
}

void unlock(const std::string& id) {
    std::lock_guard lk(g_lock);
    if (g_dates.count(id)) return;
    g_dates[id] = now_iso();
    log("achievements: %s unlocked", id.c_str());
    const Entry* entry = nullptr;
    const Entry* platinum = nullptr;
    for (const Entry& e : g_list) {
        if (e.id == id) entry = &e;
        if (e.id == kAll) platinum = &e;
    }
    if (entry) notice(*entry, id == kAll);
    // Every other achievement of the list unlocked: the all-trophies one too.
    bool all = !g_list.empty();
    for (const Entry& e : g_list) all = all && (e.id == kAll || g_dates.count(e.id));
    if (all && !g_dates.count(kAll)) {
        g_dates[kAll] = g_dates[id];
        if (platinum) notice(*platinum, true);
    }
    publish();
}

std::string il2cpp_ascii(uint64_t str) {
    if (!str) return "";
    int32_t n = ld<int32_t>(str + 0x10);
    std::string s;
    for (int32_t k = 0; k < n && k < 64; k++) {
        uint16_t ch = ld<uint16_t>(str + 0x14 + 2 * uint64_t(k));
        s += ch < 0x80 ? char(ch) : '?';
    }
    return s;
}

// bool AchievementAPIInterface.UnlockAchievement(RuntimeAchievementData runtimeData)
void api_unlock(CPU& c) {
    uint64_t data = c.x[0];
    uint64_t bank = data ? ld<uint64_t>(data + 0x10) : 0;
    std::string id = bank ? il2cpp_ascii(ld<uint64_t>(bank + 0x10)) : "";
    if (!id.empty()) unlock(id);
    c.x[0] = 1;  // what the Switch build answers: unlocked
}

// <data folder>/stationz_test: ids unlocked as if the game had (see the top), checked once a second by the poll.
void test_file() {
    static int64_t next = 0;
    int64_t now = int64_t(std::chrono::steady_clock::now().time_since_epoch() / std::chrono::milliseconds(1));
    if (now < next) return;
    next = now + 1000;
    const std::string path = plat::data_root() + "/stationz_test";
    std::ifstream f(path);
    if (!f) return;
    std::vector<std::string> ids;
    for (std::string id; f >> id;) ids.push_back(id);
    f.close();
    std::remove(path.c_str());
    for (const std::string& id : ids) {
        log("achievements: test unlock %s", id.c_str());
        unlock(id);
    }
}

}  // namespace

// GameActivity (games/shinobi/game_activity_jni.cpp): the next notice to show, or "".
std::string shinobi_achievement_poll() {
    test_file();
    std::lock_guard lk(g_lock);
    if (g_notices.empty()) return {};
    std::string n = g_notices.front();
    g_notices.pop_front();
    return n;
}

// From game::after_init: the table entry exists by then (native mode turns it into a branch at the entry).
void shinobi_achievements_install() {
    const LoadedModule* m = module_at(find_symbol("nnMain"));
    if (!m || !m->table || !m->table[kApiUnlock / 4]) {
        log("achievements: AchievementAPIInterface.UnlockAchievement not in the table; not recorded");
        return;
    }
    if (ld<uint32_t>(m->base + kApiUnlock) != 0x52800020u) {  // mov w0, #1: the Switch stub of this update
        log("achievements: main+%llx is not the expected stub; not recorded", (unsigned long long)kApiUnlock);
        return;
    }
    {
        std::lock_guard lk(g_lock);
        load();
        if (!g_list.empty()) publish();  // the whole list, locked ones too, from the first run
    }
    m->table[kApiUnlock / 4] = api_unlock;
}

}  // namespace nx
