#pragma once

// One function hook: plans it from the bytes (prologue_plan.hpp), installs it with the GoldHEN SDK's Detour or,
// for a forwarder export, with an atomic jump, and remembers how to call the original.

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
};

// Logs what it did. false = nothing was changed (or it was rolled back).
[[nodiscard]] bool InstallCodeHook(CodeHook& hook, std::uint64_t function, void* replacement);

}  // namespace hm::orbis
