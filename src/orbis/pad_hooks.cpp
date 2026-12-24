// Hooks for libScePad. The patching itself is in code_hook.cpp.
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

#include "code_hook.hpp"
#include "log.hpp"
#include "notify.hpp"
#include "pad_abi.hpp"
#include "pad_apply.hpp"
#include "platform_io.hpp"
#include "tracker_hooks.hpp"

// Resolved through the -lScePad import library at plugin load, same as gamepad_helper.
extern "C" {
std::int32_t scePadReadState(std::int32_t handle, hm::orbis::PadData* data);
std::int32_t scePadRead(std::int32_t handle, hm::orbis::PadData* data, std::int32_t count);
}

namespace hm::orbis {

namespace {

constexpr std::int32_t kMaxEntries = 64;  // OpenOrbis ORBIS_PAD_MAX_DATA_NUM is 0x40

struct HookSlot {
    CodeHook code;
    std::atomic<bool> seenFirstCall;
};

// Constant-initialized: no global constructor has to run for these.
HookSlot g_readState = {{{}, "scePadReadState", 2, false, {0}, {0}}, {false}};
HookSlot g_read = {{{}, "scePadRead", 3, false, {0}, {0}}, {false}};
std::atomic<std::int32_t> g_padHandle{-1};  // the handle of the last pad read that was connected

std::atomic<Runtime*> g_runtime{nullptr};
std::atomic<bool> g_loggedUnset{false};
std::atomic<bool> g_loggedFirstOverlay{false};
std::atomic<bool> g_notifiedPadRead{false};      // popup [6]
std::atomic<bool> g_notifiedInputApplied{false};  // popup [11]
std::atomic<bool> g_notifiedIntercepted{false};
std::atomic<std::int32_t> g_loggedDisconnected{0};
std::atomic<bool> g_standingIn{false};
std::atomic<bool> g_loggedStandIn{false};
std::atomic<std::int32_t> g_standInReads{0};
std::atomic<std::int32_t> g_lastReadError{0};
std::atomic<std::int32_t> g_loggedReadErrors{0};
// An empty second pad handle can be read before the real one at start-up, so the popup waits until it lasts.
constexpr std::int32_t kStandInNoticeReads = 120;

constexpr hm::PadBitTable kBits = MakePadBitTable();
constexpr hm::StickPolicy kPolicy{};

using ReadStateFn = std::int32_t (*)(std::int32_t, PadData*);
using ReadFn = std::int32_t (*)(std::int32_t, PadData*, std::int32_t);
// What the forwarder exports jump to: the public arguments plus the one they set to 0.
using ReadStateTargetFn = std::int32_t (*)(std::int32_t, PadData*, std::int32_t);
using ReadTargetFn = std::int32_t (*)(std::int32_t, PadData*, std::int32_t, std::int32_t);

std::int32_t OriginalReadState(std::int32_t handle, PadData* data) {
    const std::uint64_t target = g_readState.code.forwardTarget.load(std::memory_order_acquire);
    if (target != 0) return reinterpret_cast<ReadStateTargetFn>(target)(handle, data, 0);
    return reinterpret_cast<ReadStateFn>(OriginalAddress(g_readState.code))(handle, data);
}

std::int32_t OriginalRead(std::int32_t handle, PadData* data, std::int32_t count) {
    const std::uint64_t target = g_read.code.forwardTarget.load(std::memory_order_acquire);
    if (target != 0) return reinterpret_cast<ReadTargetFn>(target)(handle, data, count, 0);
    return reinterpret_cast<ReadFn>(OriginalAddress(g_read.code))(handle, data, count);
}

void NoteFirstCall(HookSlot& slot, std::int32_t handle, std::int32_t result, const PadData* data) {
    if (!g_notifiedPadRead.exchange(true)) {
        char text[120];
        std::snprintf(text, sizeof(text), "hitman3_move [6]: the game is reading the pad (%s, handle %d, connected %d)",
                      slot.code.name, static_cast<int>(handle), data != nullptr ? static_cast<int>(data->connected) : -1);
        Notify(text);
    }
    if (slot.seenFirstCall.exchange(true)) return;
    hm::Logf("first %s call: handle=%d result=%d connected=%d buttons=0x%x", slot.code.name, static_cast<int>(handle),
             static_cast<int>(result), data != nullptr ? static_cast<int>(data->connected) : -1,
             data != nullptr ? static_cast<unsigned>(data->buttons) : 0u);
}

void Inject(std::int32_t handle, PadData* entries, std::int32_t count) {
    Runtime* const runtime = g_runtime.load(std::memory_order_acquire);
    if (runtime == nullptr || entries == nullptr || count <= 0) return;
    if (count > kMaxEntries) count = kMaxEntries;
    const bool real = entries[0].connected != 0;
    const auto overlay = runtime->OverlayFor(handle, real, NowMicroseconds());
    if (real) {
        g_padHandle.store(handle, std::memory_order_relaxed);
        if (overlay) {
            g_standingIn.store(false, std::memory_order_relaxed);
            g_standInReads.store(0, std::memory_order_relaxed);
        }
    }
    if (!overlay) {
        if (!real && g_loggedDisconnected.fetch_add(1) < 3) {
            hm::Logf("pad handle %d reads as not connected and no Move is reporting", static_cast<int>(handle));
        }
        return;
    }
    if (!real) {
        const std::uint64_t stamp = NowMicroseconds();
        for (std::int32_t i = 0; i < count; ++i) MakeNeutralPad(entries[i], stamp);
        g_padHandle.store(handle, std::memory_order_relaxed);
        g_standingIn.store(true, std::memory_order_relaxed);
        if (!g_loggedStandIn.exchange(true)) {
            hm::Logf("pad handle %d is not connected: the Moves stand in for it", static_cast<int>(handle));
        }
        if (g_standInReads.fetch_add(1) == kStandInNoticeReads) {
            Notify("hitman3_move [16]: DualShock is off, the Moves are standing in");
        }
    }

    if (!g_loggedFirstOverlay.exchange(true)) hm::Logf("first overlay applied (handle %d)", static_cast<int>(handle));

    hm::PadOverlay steered = *overlay;
    const std::uint64_t now = NowMicroseconds();
    if (steered.recentered) RecenterHeading(now);
    if (!FollowingMove(now)) steered.motionValid = false;  // the DualShock is still the tracked device
    const hm::WalkDirection direction = runtime->config().walkDirection;
    float yaw = 0.0f;
    if (direction != hm::WalkDirection::Game && RelativeHeadYaw(now, yaw)) {
        const float heading = direction == hm::WalkDirection::HeadMirrored ? -yaw : yaw;
        hm::SteerWalk(steered, heading);
        hm::TurnWithHead(steered, heading);
    }

    const bool hasInput = hm::HasInput(steered);
    bool applied = false;
    for (std::int32_t i = 0; i < count; ++i) {
        if ((entries[i].buttons & padbit::kIntercepted) != 0) continue;  // the system owns the pad right now
        applied = true;
        const hm::ApplyReport report = hm::ApplyOverlay(entries[i], steered, kBits, kPolicy);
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

// A failing read cannot be stood in for without knowing what the game expects, so record the real code.
void NoteReadError(std::int32_t handle, std::int32_t result) {
    if (result >= 0 || g_lastReadError.exchange(result) == result || g_loggedReadErrors.fetch_add(1) >= 8) return;
    hm::Logf("pad read on handle %d failed: 0x%x", static_cast<int>(handle), static_cast<unsigned>(result));
}

std::int32_t ReadStateHook(std::int32_t handle, PadData* data) {
    const std::int32_t result = OriginalReadState(handle, data);
    NoteFirstCall(g_readState, handle, result, data);
    if (result == 0) Inject(handle, data, 1);
    else NoteReadError(handle, result);
    return result;
}

std::int32_t ReadHook(std::int32_t handle, PadData* data, std::int32_t count) {
    const std::int32_t result = OriginalRead(handle, data, count);
    NoteFirstCall(g_read, handle, result, data);
    if (result > 0) Inject(handle, data, result);
    else NoteReadError(handle, result);
    return result;
}

}  // namespace

int InstallPadHooks(Runtime* runtime) {
    g_runtime.store(runtime, std::memory_order_release);

    int installed = 0;
    if (InstallCodeHook(g_readState.code, reinterpret_cast<std::uint64_t>(&scePadReadState), reinterpret_cast<void*>(&ReadStateHook))) {
        ++installed;
    }
    if (InstallCodeHook(g_read.code, reinterpret_cast<std::uint64_t>(&scePadRead), reinterpret_cast<void*>(&ReadHook))) {
        ++installed;
    }
    if (installed == 0) g_runtime.store(nullptr, std::memory_order_release);
    hm::Logf("pad hooks live: %d of 2", installed);
    return installed;
}

void DeactivatePadHooks() { g_runtime.store(nullptr, std::memory_order_release); }

std::int32_t CurrentPadHandle() { return g_padHandle.load(std::memory_order_relaxed); }

bool StandingInForPad() { return g_standingIn.load(std::memory_order_relaxed); }

}  // namespace hm::orbis
