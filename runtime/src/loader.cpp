// Module loader and dynamic linker (what rtld does on Horizon), indirect-call dispatch and HLE thunks.
#include <atomic>
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <fstream>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include <nx/runtime.h>

#include "kernel.h"
#include "platform.h"

namespace nx {
std::atomic<bool> g_watch_armed{false};  // set once the watched address is mapped (hle_audio.cpp, debug aid)

bool g_trace = false;
std::atomic<uint64_t> g_frame{0};

namespace {

std::mutex g_log_lock;
FILE* g_log_file = nullptr;

std::vector<LoadedModule> g_modules;
std::unordered_map<std::string, uint64_t> g_exports;

struct Thunk {
    std::string name;
    HleFn fn;
};
std::vector<Thunk> g_thunks;
std::unordered_map<std::string, uint64_t> g_thunk_by_name;

std::unordered_map<std::string, HleFn>& registry() {
    static std::unordered_map<std::string, HleFn> r;
    return r;
}

thread_local const char* t_missing_name = nullptr;

}  // namespace

// ---- logging --------------------------------------------------------------------------------------------------

void log(const char* fmt, ...) {
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    std::lock_guard lk(g_log_lock);
    if (!g_log_file) {
        const char* path = std::getenv("NX_LOG");
#if defined(__ANDROID__)
        std::string def = plat::data_root() + "/nx.log";  // next to the data, readable from the phone
#else
        std::string def = plat::data_root() + "/../nx.log";
#endif
        std::string file = path ? path : def;
        // Keep the previous session's log (a problem report should survive reopening the game).
        std::remove((file + ".prev").c_str());
        std::rename(file.c_str(), (file + ".prev").c_str());
        g_log_file = std::fopen(file.c_str(), "w");
    }
    plat::log_line(buf);
    if (g_log_file) {
        std::fprintf(g_log_file, "%s\n", buf);
        std::fflush(g_log_file);
    }
}

void fatal(const char* fmt, ...) {
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    log("FATAL: %s", buf);
    plat::exit_process(1);
}

// ---- HLE registry ---------------------------------------------------------------------------------------------

HleRegistrar::HleRegistrar(const char* name, HleFn fn) { registry()[name] = fn; }

HleFn hle_lookup(const char* name) {
    auto it = registry().find(name);
    return it == registry().end() ? nullptr : it->second;
}

static void missing_stub(CPU& c) {
    // Name comes from the thunk that dispatched here.
    log("missing import called: %s (lr %s) -> 0", t_missing_name, describe(c.x[30]).c_str());
    c.x[0] = 0;
}

uint64_t hle_address_or(const char* name, HleFn fallback) {
    static std::mutex lock;  // NVN hands out procs by name at run time, from any thread
    std::lock_guard lk(lock);
    // Other threads index g_thunks while we add to it: never reallocate (one entry per 16 bytes of the region).
    if (g_thunks.capacity() < kThunkSize / 16) g_thunks.reserve(kThunkSize / 16);
    auto it = g_thunk_by_name.find(name);
    if (it != g_thunk_by_name.end()) return it->second;
    if (g_thunks.size() == kThunkSize / 16) fatal("out of HLE thunks");
    HleFn fn = hle_lookup(name);
    uint64_t addr = kThunkBase + g_thunks.size() * 16;
    g_thunks.push_back({name, fn ? fn : fallback});
    g_thunk_by_name[name] = addr;
    return addr;
}

uint64_t hle_address(const char* name) { return hle_address_or(name, missing_stub); }

const char* hle_current_name() { return t_missing_name; }

// Native mode's gate (native_arm64.cpp): the game called the thunk with this index.
void hle_dispatch_index(CPU& c, size_t index) {
    if (index >= g_thunks.size()) fatal("native: call to an unassigned HLE thunk %zu (lr %s)", index, describe(c.x[30]).c_str());
    const Thunk& th = g_thunks[index];
    if (g_trace) log("hle %s", th.name.c_str());
    const char* prev = t_missing_name;
    t_missing_name = th.name.c_str();
    th.fn(c);
    t_missing_name = prev;
}

// ---- dispatch -------------------------------------------------------------------------------------------------

const LoadedModule* module_at(uint64_t addr) {
    for (auto& m : g_modules)
        if (addr - m.base < m.size) return &m;
    return nullptr;
}

std::string describe(uint64_t addr) {
    char buf[512];
    if (addr - kThunkBase < kThunkSize) {
        size_t i = (addr - kThunkBase) / 16;
        snprintf(buf, sizeof buf, "hle:%s", i < g_thunks.size() ? g_thunks[i].name.c_str() : "?");
        return buf;
    }
    const LoadedModule* m = module_at(addr);
    if (!m) {
        snprintf(buf, sizeof buf, "%llx", (unsigned long long)addr);
        return buf;
    }
    uint64_t off = addr - m->base;
    // Nearest preceding function symbol.
    const Symbol* best = nullptr;
    for (size_t k = 0; k < m->info->symbol_count; k++) {
        const Symbol& s = m->info->symbols[k];
        if (s.imported || s.type != 2 || s.value > off) continue;
        if (!best || s.value > best->value) best = &s;
    }
    if (best && off - best->value < 0x10000)
        snprintf(buf, sizeof buf, "%s+%llx (%s+%llx)", m->info->name, (unsigned long long)off, best->name,
                 (unsigned long long)(off - best->value));
    else
        snprintf(buf, sizeof buf, "%s+%llx", m->info->name, (unsigned long long)off);
    return buf;
}

void backtrace(CPU& c);

// Indirect calls (every blr of the game) look the target up here: the modules' text ranges in a small flat array.
struct FastModule {
    uint64_t base, text_size;
    const Fn* table;
};
FastModule g_fast[4];
size_t g_fast_count = 0;

void call(CPU& c, uint64_t t) {
    if (g_native_mode) [[unlikely]] {
        for (size_t k = 0; k < g_fast_count; k++)
            if (t - g_fast[k].base < g_fast[k].text_size) return native_call(c, t);
    }
    for (size_t k = 0; k < g_fast_count; k++) {
        const FastModule& m = g_fast[k];
        uint64_t off = t - m.base;
        if (off < m.text_size) [[likely]] {
            Fn fn = m.table[off >> 2];
            if (!fn) [[unlikely]] {
                for (int k = 0; k < 31; k += 4)
                    log("  x%-2d %016llx %016llx %016llx %016llx", k, (unsigned long long)c.x[k],
                        (unsigned long long)c.x[k + 1], (unsigned long long)c.x[k + 2],
                        (unsigned long long)(k + 3 < 31 ? c.x[k + 3] : c.x[31]));
                backtrace(c);
                fatal("call into the middle of a function: %s (lr %s)", describe(t).c_str(), describe(c.x[30]).c_str());
            }
            fn(c);
            return;
        }
    }
    uint64_t off = t - kThunkBase;
    if (off < kThunkSize && off / 16 < g_thunks.size()) {
        const Thunk& th = g_thunks[off / 16];
        if (g_trace) {
            static const uint64_t watch = [] {  // NX_WATCH_BYTE=<hex>: that guest byte is printed with every HLE call
                const char* e = std::getenv("NX_WATCH_BYTE");
                return e ? std::strtoull(e, nullptr, 16) : 0ull;
            }();
            if (watch && g_watch_armed.load())
                log("hle %s [%llx]=%02x lr %s", th.name.c_str(), (unsigned long long)watch,
                    unsigned(*reinterpret_cast<volatile uint8_t*>(watch)), describe(c.x[30]).c_str());
            else
                log("hle %s", th.name.c_str());
        }
        const char* prev = t_missing_name;
        t_missing_name = th.name.c_str();
        {
            HostScope scope;  // a stop-the-world request is honoured when this call returns (kernel.cpp)
            th.fn(c);
        }
        t_missing_name = prev;
        return;
    }
    if (std::getenv("NX_TRACE_UNHANDLED")) {  // a call through a bad pointer: the registers and what x0/x8 point at
        for (int k = 0; k < 31; k += 4)
            log("x%-2d %016llx %016llx %016llx %016llx", k, (unsigned long long)c.x[k], (unsigned long long)c.x[k + 1],
                (unsigned long long)(k + 2 < 31 ? c.x[k + 2] : 0), (unsigned long long)(k + 3 < 31 ? c.x[k + 3] : 0));
        auto readable = [](uint64_t a) { return a >= 0x100000000ull && a < 0x7000000000ull; };
        for (int reg : {0, 8, 19}) {
            uint64_t a = c.x[reg];
            if (!readable(a)) continue;
            for (uint64_t o = 0; o < 0x40; o += 0x20)
                log("x%d+%llx: %016llx %016llx %016llx %016llx", reg, (unsigned long long)o,
                    (unsigned long long)ld<uint64_t>(a + o), (unsigned long long)ld<uint64_t>(a + o + 8),
                    (unsigned long long)ld<uint64_t>(a + o + 16), (unsigned long long)ld<uint64_t>(a + o + 24));
        }
        for (int reg : {0, 19}) {  // il2cpp class name of the object (klass word with bit 0 cleared)
            uint64_t a = c.x[reg];
            if (!readable(a)) continue;
            uint64_t k = ld<uint64_t>(a) & ~1ull;
            if (!readable(k)) continue;
            uint64_t nm = ld<uint64_t>(k + 0x10), ns = ld<uint64_t>(k + 0x18);
            log("x%d: klass %llx (word %llx) class %s.%s", reg, (unsigned long long)k,
                (unsigned long long)ld<uint64_t>(a), readable(ns) ? reinterpret_cast<const char*>(ns) : "?",
                readable(nm) ? reinterpret_cast<const char*>(nm) : "?");
        }
        {  // klass-looking words near x0 (heap neighbours): are they all odd?
            uint64_t a0 = c.x[0] & ~0xfffull;
            int odd = 0, even = 0;
            std::string sample;
            for (uint64_t o = 0; o < 0x4000; o += 16) {
                uint64_t v = ld<uint64_t>(a0 + o);
                if (v >= 0x641000000ull && v < 0x643100000ull) {
                    (v & 1 ? odd : even)++;
                    if (sample.size() < 400 && ((odd + even) % 5 == 1)) {
                        char b[40];
                        std::snprintf(b, sizeof b, " %llx", (unsigned long long)v);
                        sample += b;
                    }
                }
            }
            for (uint64_t o = 0x800; o < 0x1000; o += 16) {  // every klass-like word in the same page, odd or even
                uint64_t v = ld<uint64_t>(a0 + o);
                if (v >= 0x641000000ull && v < 0x643100000ull) {
                    log("page obj %llx: word %llx [+8] %llx", (unsigned long long)(a0 + o), (unsigned long long)v,
                        (unsigned long long)ld<uint64_t>(a0 + o + 8));
                }
            }
            for (uint64_t o = 0; o < 0x4000; o += 16) {  // each odd klass word: class name and the next words
                uint64_t v = ld<uint64_t>(a0 + o);
                if (!(v >= 0x641000000ull && v < 0x643100000ull && (v & 1))) continue;
                uint64_t k = v & ~1ull, nm = ld<uint64_t>(k + 0x10), ns = ld<uint64_t>(k + 0x18);
                log("odd klass obj %llx: %s.%s  [+8] %llx [+10] %llx [+18] %llx", (unsigned long long)(a0 + o),
                    readable(ns) ? reinterpret_cast<const char*>(ns) : "?",
                    readable(nm) ? reinterpret_cast<const char*>(nm) : "?", (unsigned long long)ld<uint64_t>(a0 + o + 8),
                    (unsigned long long)ld<uint64_t>(a0 + o + 16), (unsigned long long)ld<uint64_t>(a0 + o + 24));
            }
            {  // where does main's data hold this object's klass (odd or even)? the static TypeInfo variable
                uint64_t kw = ld<uint64_t>(c.x[0]), ke = kw & ~1ull;
                for (uint64_t a = 0x300000000ull + 0x4d00000ull; a < 0x300000000ull + 0x5a00000ull; a += 8) {
                    uint64_t v = ld<uint64_t>(a);
                    if (v == kw || v == ke)
                        log("main data %llx (main+%llx) holds %llx", (unsigned long long)a,
                            (unsigned long long)(a - 0x300000000ull), (unsigned long long)v);
                }
            }
            log("heap near x0 (%llx..+0x4000): klass-like words odd %d even %d:%s", (unsigned long long)a0, odd, even,
                sample.c_str());
        }
        backtrace(c);
    }
    fatal("call to %llx (%s), lr %s", (unsigned long long)t, describe(t).c_str(), describe(c.x[30]).c_str());
}

void trace_sp(CPU& c, uint64_t pc) {
    log("sp %llx x19 %llx at %s", (unsigned long long)c.x[31], (unsigned long long)c.x[19], describe(pc).c_str());
}

[[noreturn]] void unimpl(CPU& c, uint64_t pc, const char* what) {
    for (int k = 0; k < 31; k += 4)
        log("  x%-2d %016llx %016llx %016llx %016llx", k, (unsigned long long)c.x[k], (unsigned long long)c.x[k + 1],
            (unsigned long long)c.x[k + 2], (unsigned long long)(k + 3 < 32 ? c.x[k + 3] : 0));
    backtrace(c);
    fatal("unimplemented instruction at %s: %s (lr %s)", describe(pc).c_str(), what, describe(c.x[30]).c_str());
}

// ---- loading and linking --------------------------------------------------------------------------------------

uint64_t find_symbol(const char* name) {
    auto it = g_exports.find(name);
    return it == g_exports.end() ? 0 : it->second;
}

void load_modules(const ModuleInfo* const* mods, size_t count, const std::string& data_dir) {
    // Map every module first so symbols of all of them are known before relocating.
    for (size_t i = 0; i < count; i++) {
        const ModuleInfo* mi = mods[i];
        uint64_t image = mi->data + mi->data_size;
        uint64_t size = ((mi->bss + mi->bss_size) + 0xFFF) & ~0xFFFull;
        if (!commit(mi->base, size)) fatal("cannot commit module %s", mi->name);
        std::string path = data_dir + "/" + mi->name + ".bin";
        std::ifstream f(path, std::ios::binary);
        if (!f) fatal("missing %s (run tools/nso2bin.py)", path.c_str());
        f.read(reinterpret_cast<char*>(mi->base), std::streamsize(image));
        if (uint64_t(f.gcount()) != image) fatal("%s: expected %llx bytes", path.c_str(), (unsigned long long)image);
        // Each segment's region runs up to the next segment's start, as Horizon maps them (whole pages). With the
        // NSO's own sizes, a real NSO whose .text is not a page multiple (the full Castlevania: 0x5133368) left a hole
        // before .rodata, and nn::ro::GetExceptionInfo, which walks the module's regions with svcQueryMemory, aborted at
        // the game's first C++ throw (castlevania-recomp-log abort-0610.md).
        vm_set(mi->base + mi->text, std::max<uint64_t>(mi->text_size, mi->ro - mi->text), kMemCode, 5);
        vm_set(mi->base + mi->ro, std::max<uint64_t>(mi->ro_size, mi->data - mi->ro), kMemCode, 1);
        vm_set(mi->base + mi->data, size - mi->data, kMemCodeData, 3);

        LoadedModule lm{mi, mi->base, size, new Fn[mi->text_size / 4]()};
        for (size_t k = 0; k < mi->func_count; k++) lm.table[mi->funcs[k].offset / 4] = mi->funcs[k].fn;
        g_modules.push_back(lm);
        if (g_fast_count < 4) g_fast[g_fast_count++] = {lm.base, mi->text_size, lm.table};

        for (size_t k = 0; k < mi->symbol_count; k++) {
            const Symbol& s = mi->symbols[k];
            if (s.imported || !s.name[0] || s.bind == 0) continue;  // skip locals
            auto it = g_exports.find(s.name);
            if (it == g_exports.end() || s.bind == 1)  // global beats weak; first global wins
                if (it == g_exports.end()) g_exports[s.name] = mi->base + s.value;
        }
        log("loaded %s at %llx (%llu functions, %llu relocs)", mi->name, (unsigned long long)mi->base,
            (unsigned long long)mi->func_count, (unsigned long long)mi->reloc_count);
    }

    size_t hle = 0, missing = 0, linked = 0;
    for (auto& lm : g_modules) {
        const ModuleInfo* mi = lm.info;
        for (size_t k = 0; k < mi->reloc_count; k++) {
            const Reloc& r = mi->relocs[k];
            uint64_t* slot = reinterpret_cast<uint64_t*>(lm.base + r.offset);
            if (r.type == R_AARCH64_RELATIVE) {
                *slot = lm.base + uint64_t(r.addend);
                continue;
            }
            if (r.type != R_AARCH64_GLOB_DAT && r.type != R_AARCH64_JUMP_SLOT && r.type != R_AARCH64_ABS64) {
                log("%s: relocation type %u at %llx not handled", mi->name, r.type, (unsigned long long)r.offset);
                continue;
            }
            const Symbol& s = mi->symbols[r.sym];
            uint64_t target = 0;
            if (s.type == 2 || s.imported) {
                if (hle_lookup(s.name) && !native_keeps_guest(s.name)) {
                    target = hle_address(s.name);
                    hle++;
                }
            }
            if (!target) {
                target = find_symbol(s.name);
                if (target) linked++;
            }
            if (!target && !s.imported) target = lm.base + s.value;
            if (!target) {
                // Unresolved: functions get a logging stub; data stays null.
                if (s.type == 2 || s.type == 0) target = hle_address(s.name);
                missing++;
            }
            *slot = target + uint64_t(r.addend);
        }
    }
    log("linked: %zu to HLE, %zu across modules, %zu unresolved", hle, linked, missing);
    native_prepare(g_modules);  // NX_NATIVE: the modules' own code made runnable in place (off: nothing)
}

}  // namespace nx
