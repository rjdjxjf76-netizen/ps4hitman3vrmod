// The only file that patches code.

#include "code_hook.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>

#include <orbis/libkernel.h>

#include "Utilities.h"

#include "log.hpp"
#include "prologue_plan.hpp"

namespace hm::orbis {

namespace {

// No fault protection: function entry points of a loaded module are readable.
bool ReadCode(void* /*context*/, std::uint64_t address, std::uint8_t* out, std::size_t count) {
    std::memcpy(out, reinterpret_cast<const void*>(address), count);
    return true;
}

void FormatHex(const std::uint8_t* bytes, std::size_t count, char* out, std::size_t outSize) {
    std::size_t used = 0;
    out[0] = '\0';
    for (std::size_t i = 0; i < count && used + 4 <= outSize; ++i) {
        used += static_cast<std::size_t>(std::snprintf(out + used, outSize - used, "%02x ", bytes[i]));
    }
}

}  // namespace

bool InstallCodeHook(CodeHook& slot, std::uint64_t function, void* hook) {
    std::uint8_t original[kPlanWindow];
    ReadCode(nullptr, function, original, sizeof(original));

    char hex[16 * 3 + 1];
    FormatHex(original, 16, hex, sizeof(hex));
    hm::Logf("%s at %p, first bytes: %s", slot.name, reinterpret_cast<void*>(function), hex);

    const HookChoice choice = ChooseHook(function, CodeReader{nullptr, &ReadCode});
    if (choice.mode == HookMode::None) {
        hm::Logf("%s not hooked: %s", slot.name, choice.reason);
        return false;
    }

    if (choice.mode == HookMode::Forwarder) {
        if (choice.zeroedArg != slot.publicArgs) {
            hm::Logf("%s not hooked: its forwarder clears argument %d, expected %d", slot.name, choice.zeroedArg,
                     slot.publicArgs);
            return false;
        }
        if (sceKernelMprotect(reinterpret_cast<void*>(function), choice.stolen, VM_PROT_ALL) != 0) {
            hm::Logf("%s not hooked: cannot make its code writable", slot.name);
            return false;
        }
        // Published before the patch: the game can call the hook as soon as the jump is written.
        slot.forwardTarget.store(choice.forwardTarget, std::memory_order_release);
        if (!WriteForwarderPatch(reinterpret_cast<std::uint8_t*>(function), reinterpret_cast<std::uint64_t>(hook))) {
            slot.forwardTarget.store(0, std::memory_order_release);
            hm::Logf("%s not hooked: could not patch the forwarder (not 16-byte aligned, or it changed)", slot.name);
            return false;
        }
        std::uint8_t patched[16];
        ReadCode(nullptr, function, patched, sizeof(patched));
        FormatHex(patched, 16, hex, sizeof(hex));
        hm::Logf("%s hooked (forwarder to %p), bytes now: %s", slot.name,
                 reinterpret_cast<void*>(choice.forwardTarget), hex);
        slot.installed = true;
        return true;
    }

    Detour_Construct(&slot.detour, choice.mode == HookMode::X64 ? DetourMode_x64 : DetourMode_x32);
    void* const stub = Detour_DetourFunction(&slot.detour, function, hook);
    if (stub == nullptr) {
        hm::Logf("%s not hooked: the SDK refused (mode %s)", slot.name, choice.mode == HookMode::X64 ? "x64" : "x32");
        return false;
    }

    if (!choice.chained && slot.detour.Mode == DetourMode_x32) {
        // The SDK writes jmp rel32 to a malloc'd trampoline and truncates the offset without checking the range.
        const std::int64_t distance = static_cast<std::int64_t>(reinterpret_cast<std::intptr_t>(slot.detour.TrampolinePtr)) -
                                      (static_cast<std::int64_t>(function) + 5);
        if (distance < INT32_MIN || distance > INT32_MAX) {
            // Put the original bytes back ourselves: the SDK's own restore copies the wrong length in x32 mode.
            // The stub stays mapped, so a thread that already jumped into the hook can still call through.
            sceKernelMprotect(reinterpret_cast<void*>(function), choice.stolen, VM_PROT_ALL);
            std::memcpy(reinterpret_cast<void*>(function), original, choice.stolen);
            hm::Logf("%s hook rolled back: trampoline is %lld bytes away, beyond +-2 GiB", slot.name,
                     static_cast<long long>(distance));
            return false;
        }
    }

    std::uint8_t after[16];
    ReadCode(nullptr, reinterpret_cast<std::uint64_t>(slot.detour.FunctionPtr), after, sizeof(after));
    FormatHex(after, 16, hex, sizeof(hex));
    hm::Logf("%s hooked (%s%s), stub %p, bytes now: %s", slot.name, choice.mode == HookMode::X64 ? "x64" : "x32",
             choice.chained ? ", chained" : "", stub, hex);
    slot.installed = true;
    return true;
}

}  // namespace hm::orbis
