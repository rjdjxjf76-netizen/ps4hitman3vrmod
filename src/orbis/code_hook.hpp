#pragma once

// One function hook: plans it from the bytes (prologue_plan.hpp), installs it (GoldHEN SDK Detour, our own
// relocating 5-byte hook, or an atomic jump for a forwarder export) and remembers how to call the original.

#include <atomic>
#include <cstdint>

#include "Detour.h"

namespace hm::orbis {

struct CodeHook {
    Detour detour;
    const char* name;
    int publicArgs;  // integer arguments of the public function; a forwarder must append exactly the next one
    bool installed;
    std::atomic<std::uint64_t> forwardTarget;  // non-zero = call this (with one extra 0 argument), not the stub
    std::atomic<std::uint64_t> stub;           // non-zero = our own relocated stub
};

// The stub to call with the function's own arguments (when forwardTarget is 0).
[[nodiscard]] inline std::uint64_t OriginalAddress(const CodeHook& hook) {
    const std::uint64_t own = hook.stub.load(std::memory_order_acquire);
    return own != 0 ? own : reinterpret_cast<std::uint64_t>(hook.detour.StubPtr);
}

// Logs what it did. false = nothing was changed (or it was rolled back).
[[nodiscard]] bool InstallCodeHook(CodeHook& hook, std::uint64_t function, void* replacement);

}  // namespace hm::orbis
