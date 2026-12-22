// The only file that touches the GoldHEN Detour API.
//
// How the pieces were checked: this file compiles (syntax only) against the real GoldHEN_Plugins_SDK headers and
// the OpenOrbis headers; the byte-level decisions it relies on are in prologue_plan.cpp and are unit-tested
// against the SDK's own disassembler. Whether it hooks libScePad correctly on a console has NOT been run.
//
// Assumptions that are mine, not verified:
//   - scePadReadState returns 0 on success; scePadRead returns the number of entries read (> 0) on success
//     (this is how GoldHEN's gamepad_helper plugin treats both).
//   - For scePadRead the overlay is applied to every returned entry, whatever their time order.
//   - The addresses of scePadReadState / scePadRead taken through the -lScePad import are the real function
//     addresses inside libScePad (gamepad_helper hooks the same two symbols this way).

#include "pad_hooks.hpp"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include <orbis/libkernel.h>

#include "Detour.h"
#include "Utilities.h"

#include "log.hpp"
#include "notify.hpp"
#include "pad_abi.hpp"
#include "pad_apply.hpp"
#include "platform_io.hpp"
#include "prologue_plan.hpp"

// Resolved through the -lScePad import library at plugin load, same as gamepad_helper.
extern "C" {
std::int32_t scePadReadState(std::int32_t handle, hm::orbis::PadData* data);
std::int32_t scePadRead(std::int32_t handle, hm::orbis::PadData* data, std::int32_t count);
}

namespace hm::orbis {

namespace {

constexpr std::int32_t kMaxEntries = 64;  // OpenOrbis ORBIS_PAD_MAX_DATA_NUM is 0x40

struct HookSlot {
    Detour detour;
    const char* name;
    bool installed;
    std::atomic<bool> seenFirstCall;
    int extraArg;  // index of the argument a forwarder export sets to 0: 2 for ReadState, 3 for Read
    std::atomic<std::uint64_t> forwardTarget;  // non-zero = call this instead of the SDK's stub
};

// Constant-initialized: no global constructor has to run for these.
HookSlot g_readState = {{}, "scePadReadState", false, {false}, 2, {0}};
HookSlot g_read = {{}, "scePadRead", false, {false}, 3, {0}};

std::atomic<Runtime*> g_runtime{nullptr};
std::atomic<bool> g_loggedUnset{false};
std::atomic<bool> g_loggedFirstOverlay{false};
std::atomic<bool> g_notifiedPadRead{false};      // popup [6]
std::atomic<bool> g_notifiedInputApplied{false};  // popup [11]
std::atomic<bool> g_notifiedIntercepted{false};
std::atomic<std::int32_t> g_loggedDisconnected{0};

constexpr hm::PadBitTable kBits = MakePadBitTable();
constexpr hm::StickPolicy kPolicy{};

using ReadStateFn = std::int32_t (*)(std::int32_t, PadData*);
using ReadFn = std::int32_t (*)(std::int32_t, PadData*, std::int32_t);
// What the forwarder exports jump to: the public arguments plus the one they set to 0.
using ReadStateTargetFn = std::int32_t (*)(std::int32_t, PadData*, std::int32_t);
using ReadTargetFn = std::int32_t (*)(std::int32_t, PadData*, std::int32_t, std::int32_t);

std::int32_t OriginalReadState(std::int32_t handle, PadData* data) {
    const std::uint64_t target = g_readState.forwardTarget.load(std::memory_order_acquire);
    if (target != 0) return reinterpret_cast<ReadStateTargetFn>(target)(handle, data, 0);
    return Detour_Stub(&g_readState.detour, ReadStateFn, handle, data);
}

std::int32_t OriginalRead(std::int32_t handle, PadData* data, std::int32_t count) {
    const std::uint64_t target = g_read.forwardTarget.load(std::memory_order_acquire);
    if (target != 0) return reinterpret_cast<ReadTargetFn>(target)(handle, data, count, 0);
    return Detour_Stub(&g_read.detour, ReadFn, handle, data, count);
}

void NoteFirstCall(HookSlot& slot, std::int32_t handle, std::int32_t result, const PadData* data) {
    if (!g_notifiedPadRead.exchange(true)) {
        char text[120];
        std::snprintf(text, sizeof(text), "hitman3_move [6]: the game is reading the pad (%s, handle %d, connected %d)",
                      slot.name, static_cast<int>(handle), data != nullptr ? static_cast<int>(data->connected) : -1);
        Notify(text);
    }
    if (slot.seenFirstCall.exchange(true)) return;
    hm::Logf("first %s call: handle=%d result=%d connected=%d buttons=0x%x", slot.name, static_cast<int>(handle),
             static_cast<int>(result), data != nullptr ? static_cast<int>(data->connected) : -1,
             data != nullptr ? static_cast<unsigned>(data->buttons) : 0u);
}

void Inject(std::int32_t handle, PadData* entries, std::int32_t count) {
    Runtime* const runtime = g_runtime.load(std::memory_order_acquire);
    if (runtime == nullptr || entries == nullptr || count <= 0) return;
    if (count > kMaxEntries) count = kMaxEntries;

    const auto overlay = runtime->OverlayFor(handle, entries[0].connected != 0, NowMicroseconds());
    if (!overlay) {
        if (entries[0].connected == 0 && g_loggedDisconnected.fetch_add(1) < 3) {
            hm::Logf("pad handle %d reads as not connected: Move input is only added to a connected pad",
                     static_cast<int>(handle));
        }
        return;
    }

    if (!g_loggedFirstOverlay.exchange(true)) hm::Logf("first overlay applied (handle %d)", static_cast<int>(handle));

    const bool hasInput = hm::HasInput(*overlay);
    bool applied = false;
    for (std::int32_t i = 0; i < count; ++i) {
        if ((entries[i].buttons & padbit::kIntercepted) != 0) continue;  // the system owns the pad right now
        applied = true;
        const hm::ApplyReport report = hm::ApplyOverlay(entries[i], *overlay, kBits, kPolicy);
        if (report.unsetButtons != 0 && !g_loggedUnset.exchange(true)) {
            hm::Logf("pad bit table has unset buttons, mask 0x%x", static_cast<unsigned>(report.unsetButtons));
        }
    }

    if (!hasInput) return;
    char text[120];
    if (applied) {
        if (!g_notifiedInputApplied.exchange(true)) {
            std::snprintf(text, sizeof(text), "hitman3_move [11]: Move input applied to the pad (handle %d)",
                          static_cast<int>(handle));
            Notify(text);
        }
    } else if (!g_notifiedIntercepted.exchange(true)) {
        std::snprintf(text, sizeof(text), "hitman3_move: Move input seen but the system owns the pad (handle %d)",
                      static_cast<int>(handle));
        Notify(text);
    }
}

std::int32_t ReadStateHook(std::int32_t handle, PadData* data) {
    const std::int32_t result = OriginalReadState(handle, data);
    NoteFirstCall(g_readState, handle, result, data);
    if (result == 0) Inject(handle, data, 1);
    return result;
}

std::int32_t ReadHook(std::int32_t handle, PadData* data, std::int32_t count) {
    const std::int32_t result = OriginalRead(handle, data, count);
    NoteFirstCall(g_read, handle, result, data);
    if (result > 0) Inject(handle, data, result);
    return result;
}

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

bool InstallSlot(HookSlot& slot, std::uint64_t function, void* hook) {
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
        if (choice.zeroedArg != slot.extraArg) {
            hm::Logf("%s not hooked: its forwarder clears argument %d, expected %d", slot.name, choice.zeroedArg,
                     slot.extraArg);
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

}  // namespace

int InstallPadHooks(Runtime* runtime) {
    g_runtime.store(runtime, std::memory_order_release);

    int installed = 0;
    if (InstallSlot(g_readState, reinterpret_cast<std::uint64_t>(&scePadReadState), reinterpret_cast<void*>(&ReadStateHook))) {
        ++installed;
    }
    if (InstallSlot(g_read, reinterpret_cast<std::uint64_t>(&scePadRead), reinterpret_cast<void*>(&ReadHook))) {
        ++installed;
    }
    if (installed == 0) g_runtime.store(nullptr, std::memory_order_release);
    hm::Logf("pad hooks live: %d of 2", installed);
    return installed;
}

void DeactivatePadHooks() { g_runtime.store(nullptr, std::memory_order_release); }

}  // namespace hm::orbis
