// Where a frame's threads run, and how evenly frames reach the display (docs/nvn/android-perf/PLAN.md, phase 0 and
// R2). Every 600 ticks each frame thread logs which kind of core it was found on (Android: clusters by their highest
// clock, little/mid/prime on a Snapdragon 8 Gen 2) and how much of the wall clock it spent on a CPU; the presenting
// thread also logs a histogram of the intervals between presents and the thermal headroom.
//
// NX_AFFINITY (Android): 1 puts the thread that replays and presents on the fastest cluster and the game's main
// thread on the middle ones; 2 puts both on everything but the slowest cluster. Re-applied every 60 ticks (Android
// moves an app's threads between cpusets). 3: the game's main thread on the fastest cluster, the replay thread on the
// middle ones (Castlevania's default). Unset: 0 (the scheduler decides, as before), 3 for Castlevania.
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#if !defined(_WIN32)
#include <sys/resource.h>
#endif
#include <string>
#include <vector>

#include "platform.h"

#if defined(__ANDROID__)
#include <dlfcn.h>
#include <sched.h>
#include <unistd.h>
#endif

#include <nx/game.h>
#include <nx/runtime.h>

namespace nx::plat {

namespace {

uint64_t thread_cpu_ns() {
#if defined(CLOCK_THREAD_CPUTIME_ID)
    timespec ts{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    return uint64_t(ts.tv_sec) * 1'000'000'000ull + uint64_t(ts.tv_nsec);
#else
    return 0;
#endif
}

#if defined(__ANDROID__)
// Cluster of each CPU, 0 = slowest, from cpufreq's highest clock.
struct Cpus {
    std::vector<int> cluster;
    int clusters = 0;
};

const Cpus& cpus() {
    static const Cpus c = [] {
        Cpus x;
        long n = sysconf(_SC_NPROCESSORS_CONF);
        std::vector<long> freq;
        for (long k = 0; k < n && k < 32; k++) {
            char path[96];
            std::snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%ld/cpufreq/cpuinfo_max_freq", k);
            long f = 0;
            if (FILE* fp = std::fopen(path, "r")) {
                if (std::fscanf(fp, "%ld", &f) != 1) f = 0;
                std::fclose(fp);
            }
            freq.push_back(f);
        }
        std::vector<long> distinct = freq;
        std::sort(distinct.begin(), distinct.end());
        distinct.erase(std::unique(distinct.begin(), distinct.end()), distinct.end());
        for (long f : freq)
            x.cluster.push_back(int(std::lower_bound(distinct.begin(), distinct.end(), f) - distinct.begin()));
        x.clusters = int(distinct.size());
        std::string desc;
        for (size_t k = 0; k < freq.size(); k++)
            desc += (k ? " " : "") + std::to_string(freq[k] / 1000) + "/" + std::to_string(x.cluster[k]);
        log("threads: %ld CPUs, MHz/cluster: %s", n, desc.c_str());
        return x;
    }();
    return c;
}

// 3: the game's main thread on the fastest cluster, the replay thread on the middle ones (mode 1 the other way
// round). Castlevania's default on Android: Unity's main thread (game logic, scripts, NVN recording) is its long pole,
// and the lost Android port shipped 3 as Castlevania's measured default (launcher text of Castlevania-options-arm64.apk;
// docs/castlevania/studies/mobile-performance-1510.md). NX_AFFINITY=0 there: the scheduler decides.
int affinity_mode() {
    static const int m = [] {
        const char* e = std::getenv("NX_AFFINITY");
        return e ? std::atoi(e) : game::is_unity() ? 3 : 0;
    }();
    return m;
}

void place(int role) {
    const Cpus& c = cpus();
    int mode = affinity_mode();
    if (!mode || c.clusters < 2) return;
    cpu_set_t set;
    CPU_ZERO(&set);
    int top = c.clusters - 1;
    // Two clusters and at least two big cores (Galaxy A32: 6x A55 + 2x A75): no middle tier, so modes 1 and 3 gave both
    // roles the same big cores and they shared them with whatever else the scheduler put there. Each role gets its own
    // big core instead (the fast role the last one, the other role the rest), and the guest's other threads stay on the
    // little cores (place_other_thread). Measured 2026-12-02, docs/castlevania/studies/a32-performance-0212.md.
    std::vector<int> big;
    for (size_t k = 0; k < c.cluster.size(); k++)
        if (c.cluster[k] == top) big.push_back(int(k));
    const bool split = c.clusters == 2 && big.size() >= 2 && (mode == 1 || mode == 3);
    for (size_t k = 0; k < c.cluster.size(); k++) {
        int cl = c.cluster[k];
        int fast_role = mode == 3 ? 1 : 0;  // the role that gets the fastest cluster; the other the middle ones
        bool in = mode == 2 ? cl > 0
                  : split ? (role == fast_role ? int(k) == big.back() : cl == top && int(k) != big.back())
                  : role == fast_role ? cl == top
                                      : (c.clusters > 2 ? cl > 0 && cl < top : cl == top);
        if (in) CPU_SET(int(k), &set);
    }
    if (sched_setaffinity(0, sizeof set, &set) == 0) return;
    // The prime core paused (Android takes it offline when the phone is hot): every big core instead, not wherever
    // the scheduler left the thread (the little ones included).
    CPU_ZERO(&set);
    for (size_t k = 0; k < c.cluster.size(); k++)
        if (c.cluster[k] > 0) CPU_SET(int(k), &set);
    static uint64_t failed = 0;
    if (failed++ % 100 == 0)
        log("threads: sched_setaffinity to role %d's cores failed %llu times: all big cores instead", role,
            (unsigned long long)failed);
    sched_setaffinity(0, sizeof set, &set);
}

float thermal_headroom() {
    using Acquire = void* (*)();
    using Headroom = float (*)(void*, int);
    static void* mgr = nullptr;
    static Headroom headroom = nullptr;
    static bool tried = false;
    if (!tried) {
        tried = true;
        if (void* lib = dlopen("libandroid.so", RTLD_NOW)) {
            auto acquire = reinterpret_cast<Acquire>(dlsym(lib, "AThermal_acquireManager"));
            headroom = reinterpret_cast<Headroom>(dlsym(lib, "AThermal_getThermalHeadroom"));
            if (acquire && headroom) mgr = acquire();
        }
    }
    return mgr && headroom ? headroom(mgr, 0) : -1.0f;
}
#endif

struct Role {
    const char* name;
    uint64_t ticks = 0, cpu_from = 0, wall_from = 0;
    uint64_t on[4] = {};  // ticks found on each cluster (Android)
    long faults_from[2] = {}, switches_from[2] = {};  // major/minor page faults, voluntary/involuntary switches
};

// This thread's page faults and context switches (Linux and Android: RUSAGE_THREAD; elsewhere none).
void thread_usage(long faults[2], long switches[2]) {
    faults[0] = faults[1] = switches[0] = switches[1] = 0;
#if defined(RUSAGE_THREAD)
    rusage u{};
    if (getrusage(RUSAGE_THREAD, &u) == 0)
        faults[0] = u.ru_majflt, faults[1] = u.ru_minflt, switches[0] = u.ru_nvcsw, switches[1] = u.ru_nivcsw;
#endif
}
Role g_roles[2] = {{"replay+present"}, {"game main"}};

}  // namespace

void thread_counters(uint64_t& cpu_ns, long faults[2], long switches[2]) {
    cpu_ns = thread_cpu_ns();
    thread_usage(faults, switches);
}

// A guest thread other than the two placed roles (Unity's job workers, audio, loading): on a phone with two clusters
// (no middle tier) it starts on the little cores, so it does not take the big cores from the game's main thread and the
// replay thread (Unity's workers poll for jobs: on the A32 they were found on the big cores). The game's main thread
// starts here too and is moved to its big core by frame_thread_tick. NX_OTHERS_LITTLE=0 / 1: off / on whatever the
// cluster count.
void place_other_thread() {
#if defined(__ANDROID__)
    const Cpus& c = cpus();
    static const int env = [] { const char* e = std::getenv("NX_OTHERS_LITTLE"); return e ? std::atoi(e) : -1; }();
    const bool on = env >= 0 ? env > 0 : (c.clusters == 2 && affinity_mode() != 0);
    if (!on || c.clusters < 2) return;
    cpu_set_t set;
    CPU_ZERO(&set);
    for (size_t k = 0; k < c.cluster.size(); k++)
        if (c.cluster[k] == 0) CPU_SET(int(k), &set);
    sched_setaffinity(0, sizeof set, &set);
#endif
}

std::atomic<int64_t> g_role_tid[2] = {{0}, {0}};
int64_t role_thread_id(int role) { return g_role_tid[role & 1].load(); }
void note_role_thread(int role) { g_role_tid[role & 1] = current_thread_id(); }

void frame_thread_tick(int role) {
    Role& r = g_roles[role & 1];
    if (!r.ticks) g_role_tid[role & 1] = current_thread_id();
#if defined(__ANDROID__)
    if (r.ticks % 60 == 0) place(role);
    int cpu = sched_getcpu();
    const Cpus& c = cpus();
    if (cpu >= 0 && size_t(cpu) < c.cluster.size()) r.on[std::min(c.cluster[size_t(cpu)], 3)]++;
#endif
    uint64_t now = monotonic_ns();
    if (!r.wall_from) r.wall_from = now, r.cpu_from = thread_cpu_ns(), thread_usage(r.faults_from, r.switches_from);
    if (++r.ticks % 600) return;
    uint64_t cpu_ns = thread_cpu_ns();
    long faults[2], switches[2];
    thread_usage(faults, switches);
    log("threads: %s: %ld major and %ld minor page faults, %ld voluntary and %ld involuntary switches over 600", r.name,
        faults[0] - r.faults_from[0], faults[1] - r.faults_from[1], switches[0] - r.switches_from[0],
        switches[1] - r.switches_from[1]);
    for (int k = 0; k < 2; k++) r.faults_from[k] = faults[k], r.switches_from[k] = switches[k];
    double busy = now > r.wall_from ? 100.0 * double(cpu_ns - r.cpu_from) / double(now - r.wall_from) : 0.0;
#if defined(__ANDROID__)
    log("threads: %s (tid %lld) on clusters 0/1/2/3: %llu/%llu/%llu/%llu of 600, on a CPU %.0f%% of the time, "
        "thermal headroom %.2f",
        r.name, (long long)current_thread_id(), (unsigned long long)r.on[0], (unsigned long long)r.on[1],
        (unsigned long long)r.on[2], (unsigned long long)r.on[3], busy, double(thermal_headroom()));
#else
    log("threads: %s (tid %lld) on a CPU %.0f%% of the time", r.name, (long long)current_thread_id(), busy);
#endif
    for (auto& o : r.on) o = 0;
    r.wall_from = now, r.cpu_from = cpu_ns;
}

namespace {
// The last present intervals, for the Android launcher's FPS overlay (frame_history).
constexpr size_t kHistory = 64;
float g_hist[kHistory];
std::atomic<uint64_t> g_presented{0};
}  // namespace

size_t frame_history(float* out, size_t max, uint64_t& count) {
    count = g_presented.load();
    size_t n = std::min<size_t>({max, kHistory, size_t(count ? count - 1 : 0)});
    for (size_t i = 0; i < n; i++) out[i] = g_hist[(count - n + i) % kHistory];  // oldest first
    return n;
}

void frame_presented() {
    frame_thread_tick(0);
    static uint64_t last = 0, n = 0, bins[7] = {};
    uint64_t now = monotonic_ns();
    if (last) {
        double ms = double(now - last) / 1e6;
        g_hist[g_presented.load() % kHistory] = float(ms);
        bins[ms < 14 ? 0 : ms < 19 ? 1 : ms < 25 ? 2 : ms < 31 ? 3 : ms < 36 ? 4 : ms < 50 ? 5 : 6]++;
    }
    last = now;
    g_presented.fetch_add(1);
    if (++n % 600) return;
    log("present intervals over 600: <14 ms %llu, 14-19 %llu, 19-25 %llu, 25-31 %llu, 31-36 %llu, 36-50 %llu, "
        "more %llu",
        (unsigned long long)bins[0], (unsigned long long)bins[1], (unsigned long long)bins[2],
        (unsigned long long)bins[3], (unsigned long long)bins[4], (unsigned long long)bins[5],
        (unsigned long long)bins[6]);
    for (auto& b : bins) b = 0;
}

}  // namespace nx::plat
