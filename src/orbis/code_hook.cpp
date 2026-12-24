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

// A page close enough to `target` that a 32-bit offset reaches both ways, or null.
void* AllocateNear(std::uint64_t target) {
    constexpr std::size_t kPage = 0x4000;
    constexpr std::int64_t kReach = 0x70000000;
    constexpr std::int64_t kHints[] = {0x1000000,  -0x1000000,  0x8000000,  -0x8000000,
                                       0x20000000, -0x20000000, 0x40000000, -0x40000000};
    for (const std::int64_t delta : kHints) {
        const std::uint64_t want = (target + static_cast<std::uint64_t>(delta)) & ~static_cast<std::uint64_t>(kPage - 1);
        void* got = nullptr;
        if (sceKernelMmap(reinterpret_cast<void*>(want), kPage, VM_PROT_ALL, 0x1000 | 0x2, -1, 0, &got) < 0 ||
            got == nullptr) {
            continue;
        }
        const std::int64_t distance = static_cast<std::int64_t>(reinterpret_cast<std::uint64_t>(got) - target);
        if (distance < kReach && distance > -kReach) return got;
        (void)sceKernelMunmap(got, kPage);
    }
    return nullptr;
}

bool InstallNearHook(CodeHook& slot, std::uint64_t function, const std::uint8_t* original, void* hook) {
    void* const page = AllocateNear(function);
    if (page == nullptr) {
        hm::Logf("%s not hooked: no memory could be allocated near it", slot.name);
        return false;
    }
    const NearHook near = BuildNearHook(original, function, reinterpret_cast<std::uint64_t>(page),
                                        reinterpret_cast<std::uint64_t>(hook));
    if (!near.ok) {
        hm::Logf("%s not hooked: %s", slot.name, near.reason);
        return false;
    }
    if (sceKernelMprotect(reinterpret_cast<void*>(function), 8, VM_PROT_ALL) != 0) {
        hm::Logf("%s not hooked: cannot make its code writable", slot.name);
        return false;
    }
    std::memcpy(page, near.page, sizeof(near.page));
    // Published before the patch: the game can call the hook as soon as the jump is written.
    slot.stub.store(reinterpret_cast<std::uint64_t>(page) + kNearStubOffset, std::memory_order_release);
    WriteNearPatch(reinterpret_cast<std::uint8_t*>(function), near.patch);

    char hex[16 * 3 + 1];
    FormatHex(reinterpret_cast<const std::uint8_t*>(function), 16, hex, sizeof(hex));
    hm::Logf("%s hooked (near, %zu bytes moved to %p), bytes now: %s", slot.name, near.stolen, page, hex);
    slot.installed = true;
    return true;
}

}  // namespace

bool InstallCodeHook(CodeHook& slot, std::uint64_t function, void* hook) {
    std::uint8_t original[kPlanWindow];
    ReadCode(nullptr, function, original, sizeof(original));

    char hex[16 * 3 + 1];
    FormatHex(original, 16, hex, sizeof(hex));
    hm::Logf("%s at %p, first bytes: %s", slot.name, reinterpret_cast<void*>(function), hex);

    HookChoice choice = ChooseHook(function, CodeReader{nullptr, &ReadCode});
    if (choice.mode == HookMode::None) {
        hm::Logf("%s not hooked: %s", slot.name, choice.reason);
        return false;
    }

    if (choice.mode == HookMode::Forwarder && choice.zeroedArg != slot.publicArgs) {
        hm::Logf("%s: its forwarder clears argument %d, expected %d: moving its bytes instead", slot.name,
                 choice.zeroedArg, slot.publicArgs);
        choice.mode = HookMode::Near;
    }
    if (choice.mode == HookMode::Near) return InstallNearHook(slot, function, original, hook);

    if (choice.mode == HookMode::Forwarder) {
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

    Detour_Construct(&slot.detour, DetourMode_x64);
    void* const stub = Detour_DetourFunction(&slot.detour, function, hook);
    if (stub == nullptr) {
        hm::Logf("%s not hooked: the SDK refused", slot.name);
        return false;
    }

    std::uint8_t after[16];
    ReadCode(nullptr, function, after, sizeof(after));
    FormatHex(after, 16, hex, sizeof(hex));
    hm::Logf("%s hooked (x64), stub %p, bytes now: %s", slot.name, stub, hex);
    slot.installed = true;
    return true;
}

}  // namespace hm::orbis
