// What the host threads were doing, for the stall report (kernel_watch.cpp): the replay thread and the game-side HLE
// calls that can take long (loading a shader) set a phase name with a scope; the stall sampler counts the phases it sees
// every 5 ms while no frame comes. Two relaxed atomics: no cost worth measuring. Names are string literals.
#pragma once
#include <atomic>

namespace nx {

extern std::atomic<const char*> g_replay_phase;  // the replay + present thread
extern std::atomic<const char*> g_game_phase;    // HLE calls made by guest threads (shader load, ...)

template <std::atomic<const char*>& V>
struct PhaseScope {
    const char* prev;
    explicit PhaseScope(const char* name) : prev(V.exchange(name, std::memory_order_relaxed)) {}
    ~PhaseScope() { V.store(prev, std::memory_order_relaxed); }
};
using ReplayPhase = PhaseScope<g_replay_phase>;
using GamePhase = PhaseScope<g_game_phase>;

}  // namespace nx
