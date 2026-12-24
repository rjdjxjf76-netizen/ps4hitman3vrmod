// Nothing here has run on a console. Every value read from the library is checked before it is used, and any
// surprise leaves the game's own DualShock tracking in place and says so in the log.

#include "tracker_hooks.hpp"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include <orbis/libkernel.h>

#include "code_hook.hpp"
#include "log.hpp"
#include "notify.hpp"
#include "math3d.hpp"
#include "pad_hooks.hpp"
#include "platform_io.hpp"
#include "tracker.hpp"

namespace hm::orbis {

namespace {

constexpr std::size_t kResultBuffer = 4096;       // well over the known struct size, in case the real one is bigger
constexpr std::uint64_t kPadQuietUs = 200000;     // no per-frame work for the pad this long: follow the headset's
constexpr std::size_t kDumpBytes = 384;           // of a tracked result, logged once per device to check the layout

using GetResultFn = std::int32_t (*)(const void*, void*);
using GetResultTargetFn = std::int32_t (*)(const void*, void*, std::int32_t);
using ParamFn = std::int32_t (*)(const void*);
using ParamTargetFn = std::int32_t (*)(const void*, std::int32_t);

CodeHook g_getResult = {{}, "sceVrTrackerGetResult", 2, false, {0}, {0}};
CodeHook g_updateSensor = {{}, "sceVrTrackerUpdateMotionSensorData", 1, false, {0}, {0}};
CodeHook g_cpuProcess = {{}, "sceVrTrackerCpuProcess", 1, false, {0}, {0}};

TrackerOptions g_options{};  // written before the hooks exist, read-only afterwards
std::atomic<std::int32_t> g_module{-1};
std::atomic<bool> g_active{false};
std::atomic<std::int32_t> g_headsetHandle{-1};
std::atomic<std::int32_t> g_controllerHandle{-1};  // the game's DualShock, when recognised by its result
std::atomic<std::int32_t> g_lastMoveState{-1000};
std::atomic<std::int32_t> g_ledColour{-1};
std::atomic<std::int32_t> g_seenHandles[4] = {{-1}, {-1}, {-1}, {-1}};
std::atomic<std::int32_t> g_dumpedHandles[3] = {{-1}, {-1}, {-1}};
std::atomic<bool> g_asked{false};
std::atomic<bool> g_padAsked{false};
std::atomic<bool> g_loggedSize{false};
std::atomic<bool> g_loggedSensor{false};
std::atomic<bool> g_loggedCpu{false};
std::atomic<bool> g_saidFollowing{false};
std::atomic<bool> g_saidUnseen{false};
std::atomic<std::uint32_t> g_unseenCalls{0};
std::atomic<std::uint32_t> g_unknownCalls{0};
std::atomic<std::uint64_t> g_padSensorUs{0};
std::atomic<std::uint64_t> g_padCpuUs{0};

constexpr std::uint64_t kHeadStaleUs = 500000;
std::atomic<float> g_headYaw{0.0f};
std::atomic<float> g_headReference{0.0f};  // the tracker's own forward until the player recenters
std::atomic<std::uint64_t> g_headYawUs{0};  // 0 = never seen
std::atomic<bool> g_saidHead{false};
std::atomic<std::uint64_t> g_followingUs{0};  // last time the game was given the Move's pose

std::int32_t CallGetResult(const void* param, void* result) {
    const std::uint64_t target = g_getResult.forwardTarget.load(std::memory_order_acquire);
    if (target != 0) return reinterpret_cast<GetResultTargetFn>(target)(param, result, 0);
    return reinterpret_cast<GetResultFn>(OriginalAddress(g_getResult))(param, result);
}

std::int32_t CallParam(CodeHook& hook, const void* param) {
    const std::uint64_t target = hook.forwardTarget.load(std::memory_order_acquire);
    if (target != 0) return reinterpret_cast<ParamTargetFn>(target)(param, 0);
    return reinterpret_cast<ParamFn>(OriginalAddress(hook))(param);
}

// Logs the first few different handles the game asks about, to check that one of them is the pad.
void NoteHandle(std::int32_t handle, std::int32_t ret, std::int32_t pad) {
    for (auto& slot : g_seenHandles) {
        std::int32_t expected = -1;
        if (slot.load() == handle) return;
        if (slot.compare_exchange_strong(expected, handle)) {
            hm::Logf("tracker: the game asks about handle %d (result 0x%x); the pad handle is %d",
                     static_cast<int>(handle), static_cast<unsigned>(ret), static_cast<int>(pad));
            return;
        }
    }
}

// Reports how the Move's own tracking is going, only when it changes. state: PoseCheck, or a library error.
void NoteMoveState(std::int32_t state) {
    if (state == g_lastMoveState.exchange(state)) return;
    hm::Logf("tracker: Move pose state %d (0x%x) [0 ok, 1 wrong handle, 2 not tracked, 3 bad pose, else error]",
             static_cast<int>(state), static_cast<unsigned>(state));
}

// Once per device: the start of a tracked result, so that the assumed layout can be checked against the console. A
// result that stays unreadable is dumped too (anyway = true), because a wrong layout would never look "tracked".
void DumpResult(std::int32_t handle, const std::uint8_t* zeroed, bool anyway) {
    if (!anyway && hm::vrt::ReadU32(zeroed, hm::vrt::kResultStatus) != hm::vrt::kStatusTracking) return;
    for (auto& slot : g_dumpedHandles) {
        std::int32_t expected = -1;
        if (slot.load() == handle) return;
        if (!slot.compare_exchange_strong(expected, handle)) continue;
        for (std::size_t line = 0; line < kDumpBytes; line += 32) {
            char hex[32 * 2 + 1];
            for (std::size_t i = 0; i < 32; ++i) std::snprintf(hex + i * 2, 3, "%02x", zeroed[line + i]);
            hm::Logf("tracker: handle %d +%03zx %s", static_cast<int>(handle), line, hex);
        }
        return;
    }
}

// What the game is asking about, judged from the library's answer written into our own zeroed buffer.
hm::vrt::ResultKind KindOf(std::int32_t handle, const void* param) {
    if (handle == g_headsetHandle.load()) return hm::vrt::ResultKind::Headset;
    if (handle == g_controllerHandle.load()) return hm::vrt::ResultKind::Controller;

    alignas(16) std::uint8_t zeroed[kResultBuffer];
    std::memset(zeroed, 0, sizeof(zeroed));
    if (CallGetResult(param, zeroed) != 0) return hm::vrt::ResultKind::Unknown;
    const hm::vrt::ResultKind kind = hm::vrt::ClassifyResult(zeroed);
    constexpr std::uint32_t kUnreadableCalls = 600;
    DumpResult(handle, zeroed,
               kind == hm::vrt::ResultKind::Unknown && g_unknownCalls.fetch_add(1) == kUnreadableCalls);
    if (kind == hm::vrt::ResultKind::Headset) {
        g_headsetHandle.store(handle);
        hm::Logf("tracker: handle %d is the headset", static_cast<int>(handle));
        return kind;
    }
    // "Not a headset" only means something once a headset has been recognised with the same layout.
    if (kind == hm::vrt::ResultKind::Controller && g_headsetHandle.load() >= 0) {
        g_controllerHandle.store(handle);
        hm::Logf("tracker: handle %d is a controller", static_cast<int>(handle));
        return kind;
    }
    return hm::vrt::ResultKind::Unknown;
}

// A result for the headset: keep the heading.
void NoteHead(const std::uint8_t* result) {
    float yaw = 0.0f;
    if (hm::vrt::ReadHeadYaw(result, yaw)) {
        g_headYaw.store(yaw, std::memory_order_relaxed);
    } else if (g_headYawUs.load() == 0) {
        return;  // looking straight up or down keeps the last heading, but there has to be one
    }
    g_headYawUs.store(NowMicroseconds(), std::memory_order_release);
    if (!g_saidHead.exchange(true)) Notify("hitman3_move [15]: walking follows the headset");
}

std::int32_t GetResultHook(const void* param, void* result) {
    const std::int32_t ret = CallGetResult(param, result);
    if (!g_active.load(std::memory_order_acquire) || param == nullptr || result == nullptr) return ret;
    g_asked.store(true, std::memory_order_relaxed);

    const std::uint32_t size = hm::vrt::ReadU32(param, 0);
    const std::int32_t handle = static_cast<std::int32_t>(hm::vrt::ReadU32(param, 4));
    const std::int32_t pad = CurrentPadHandle();
    NoteHandle(handle, ret, pad);
    if (size != hm::vrt::kGetResultParamSize && !g_loggedSize.exchange(true)) {
        hm::Logf("tracker: GetResult parameter is %u bytes, not the declared %u", size, hm::vrt::kGetResultParamSize);
    }
    if (!hm::vrt::PlausibleParamSize(size)) return ret;

    const hm::vrt::ResultKind kind = KindOf(handle, param);
    if (kind == hm::vrt::ResultKind::Headset) {
        if (ret == 0 && g_options.observeHead) NoteHead(static_cast<const std::uint8_t*>(result));
        return ret;
    }
    const std::int32_t move = g_options.keeper->RegisteredHandle();
    if (handle == move) return ret;  // the game's own question about a Move is left alone
    // The pad's handle, or another tracked controller (the DualShock under whatever number the tracker knows it by).
    const bool isPad = handle == pad;
    if (isPad) g_padAsked.store(true, std::memory_order_relaxed);
    if (!isPad && kind != hm::vrt::ResultKind::Controller) return ret;
    // A switched-off DualShock may make the library refuse the question; the Move can still answer it.
    if (ret != 0 && !(isPad && StandingInForPad())) return ret;
    if (!g_options.substitutePose || move < 0) return ret;

    alignas(16) std::uint8_t query[hm::vrt::kMaxParamBytes] = {};
    std::memcpy(query, param, size);
    alignas(16) std::uint8_t other[kResultBuffer];
    hm::vrt::WriteU32(query, 4, static_cast<std::uint32_t>(move));
    std::memset(other, 0, sizeof(other));
    const std::int32_t moveRet = CallGetResult(query, other);
    if (moveRet != 0) {
        NoteMoveState(moveRet);
        return ret;
    }

    if (hm::vrt::ReadU32(other, hm::vrt::kResultHandle) == static_cast<std::uint32_t>(move)) {
        g_ledColour.store(static_cast<std::int32_t>(hm::vrt::ReadU32(other, hm::vrt::kResultLedColor)),
                          std::memory_order_relaxed);
    }
    if (hm::vrt::LooksLikeHeadset(other)) {  // the number means the headset to the tracker: never put it in a hand
        NoteMoveState(static_cast<std::int32_t>(hm::vrt::PoseCheck::WrongHandle));
        return ret;
    }
    const hm::vrt::PoseCheck check = hm::vrt::SubstitutePose(other, move, static_cast<std::uint8_t*>(result),
                                                             g_options.pitchOffsetDeg);
    NoteMoveState(static_cast<std::int32_t>(check));
    const bool answered = check == hm::vrt::PoseCheck::Ok;
    if (check == hm::vrt::PoseCheck::Ok) {
        g_followingUs.store(NowMicroseconds(), std::memory_order_release);
        if (ret != 0) {  // the failed call left the buffer unfilled: hand over the rest of the Move's answer too
            auto* const out = static_cast<std::uint8_t*>(result);
            std::memcpy(out + hm::vrt::kResultLedColor, other + hm::vrt::kResultLedColor,
                        hm::vrt::kResultStatus - hm::vrt::kResultLedColor);
            std::memcpy(out + hm::vrt::kResultMotionEnd, other + hm::vrt::kResultMotionEnd,
                        hm::vrt::kResultPose - hm::vrt::kResultMotionEnd);
            hm::vrt::WriteU32(result, hm::vrt::kResultHandle, static_cast<std::uint32_t>(handle));
        }
        if (!g_saidFollowing.exchange(true)) Notify("hitman3_move [14]: the game is now tracking the Move");
    } else if (check == hm::vrt::PoseCheck::NotTracking && g_unseenCalls.fetch_add(1) == 600 &&
               !g_saidFollowing.load() && !g_saidUnseen.exchange(true)) {
        Notify("hitman3_move: the camera is not tracking the Move. Is its sphere lit and in view?");
    }
    return answered ? 0 : ret;
}

// Whatever per-frame work the game asks for on the DualShock, ask for on the Move too. With the DualShock switched
// off the game may stop asking for it, so then the headset's calls set the pace.
std::int32_t UpdateSensorHook(const void* param) {
    const std::int32_t ret = CallParam(g_updateSensor, param);
    if (!g_active.load(std::memory_order_acquire) || param == nullptr) return ret;
    const std::int32_t move = g_options.keeper->RegisteredHandle();
    const std::uint32_t size = hm::vrt::ReadU32(param, 0);
    if (move < 0 || !hm::vrt::PlausibleParamSize(size)) return ret;

    const std::int32_t type = static_cast<std::int32_t>(hm::vrt::ReadU32(param, 4));
    const std::uint64_t now = NowMicroseconds();
    if (type == hm::vrt::kDeviceDualShock4) {
        g_padSensorUs.store(now, std::memory_order_relaxed);
    } else if (type != hm::vrt::kDeviceHmd || now - g_padSensorUs.load(std::memory_order_relaxed) < kPadQuietUs) {
        return ret;
    }
    alignas(16) std::uint8_t copy[hm::vrt::kMaxParamBytes] = {};
    std::memcpy(copy, param, size);
    hm::vrt::WriteU32(copy, 4, static_cast<std::uint32_t>(hm::vrt::kDeviceMove));
    hm::vrt::WriteU32(copy, 8, hm::vrt::kModeByHandle);
    hm::vrt::WriteU32(copy, 12, static_cast<std::uint32_t>(move));
    const std::int32_t moveRet = CallParam(g_updateSensor, copy);
    if (!g_loggedSensor.exchange(true)) hm::Logf("tracker: Move sensor update returned 0x%x", static_cast<unsigned>(moveRet));
    return ret;
}

std::int32_t CpuProcessHook(const void* param) {
    const std::int32_t ret = CallParam(g_cpuProcess, param);
    if (!g_active.load(std::memory_order_acquire) || param == nullptr) return ret;
    const std::int32_t move = g_options.keeper->RegisteredHandle();
    const std::uint32_t size = hm::vrt::ReadU32(param, 0);
    if (move < 0 || !hm::vrt::PlausibleParamSize(size) || hm::vrt::ReadU32(param, 4) != hm::vrt::kModeByHandle) {
        return ret;  // "process everything" already includes the Move
    }
    const std::int32_t handle = static_cast<std::int32_t>(hm::vrt::ReadU32(param, 8));
    const std::uint64_t now = NowMicroseconds();
    if (handle == move) return ret;
    if (handle == CurrentPadHandle() || handle == g_controllerHandle.load()) {
        g_padCpuUs.store(now, std::memory_order_relaxed);
    } else if (handle != g_headsetHandle.load() || now - g_padCpuUs.load(std::memory_order_relaxed) < kPadQuietUs) {
        return ret;
    }
    alignas(16) std::uint8_t copy[hm::vrt::kMaxParamBytes] = {};
    std::memcpy(copy, param, size);
    hm::vrt::WriteU32(copy, 8, static_cast<std::uint32_t>(move));
    const std::int32_t moveRet = CallParam(g_cpuProcess, copy);
    if (!g_loggedCpu.exchange(true)) hm::Logf("tracker: Move CPU processing returned 0x%x", static_cast<unsigned>(moveRet));
    return ret;
}

std::uint64_t Resolve(std::int32_t module, const char* name) {
    void* address = nullptr;
    const std::int32_t ret = sceKernelDlsym(module, name, &address);
    if (ret < 0 || address == nullptr) {
        hm::Logf("tracker: cannot resolve %s (0x%x)", name, static_cast<unsigned>(ret));
        return 0;
    }
    return reinterpret_cast<std::uint64_t>(address);
}

}  // namespace

bool OpenTrackerLibrary(hm::RegisterDeviceFn& registerDevice) {
    registerDevice = nullptr;
    const char* const word = sceKernelGetFsSandboxRandomWord();
    if (word == nullptr) {
        hm::Logf("tracker: no sandbox word, cannot build the module path");
        return false;
    }
    char path[256];
    std::snprintf(path, sizeof(path), "/%s/common/lib/libSceVrTracker.sprx", word);
    // When the game has loaded it already, this only returns its handle.
    const std::int32_t module = static_cast<std::int32_t>(sceKernelLoadStartModule(path, 0, nullptr, 0, nullptr, nullptr));
    if (module < 0) {
        hm::Logf("tracker: cannot open libSceVrTracker (0x%x)", static_cast<unsigned>(module));
        return false;
    }
    g_module.store(module, std::memory_order_release);
    registerDevice = reinterpret_cast<hm::RegisterDeviceFn>(Resolve(module, "sceVrTrackerRegisterDevice"));
    return true;
}

int InstallTrackerHooks(const TrackerOptions& options) {
    const std::int32_t module = g_module.load(std::memory_order_acquire);
    if (options.keeper == nullptr || module < 0) return 0;
    g_options = options;

    const std::uint64_t getResult = Resolve(module, "sceVrTrackerGetResult");
    if (getResult == 0) return 0;

    g_active.store(true, std::memory_order_release);
    if (!InstallCodeHook(g_getResult, getResult, reinterpret_cast<void*>(&GetResultHook))) {
        g_active.store(false, std::memory_order_release);
        return 0;
    }
    int installed = 1;
    if (!options.substitutePose) return installed;
    const std::uint64_t updateSensor = Resolve(module, "sceVrTrackerUpdateMotionSensorData");
    if (updateSensor != 0 && InstallCodeHook(g_updateSensor, updateSensor, reinterpret_cast<void*>(&UpdateSensorHook))) {
        ++installed;
    }
    const std::uint64_t cpuProcess = Resolve(module, "sceVrTrackerCpuProcess");
    if (cpuProcess != 0 && InstallCodeHook(g_cpuProcess, cpuProcess, reinterpret_cast<void*>(&CpuProcessHook))) {
        ++installed;
    }
    return installed;
}

void DeactivateTrackerHooks() { g_active.store(false, std::memory_order_release); }

TrackerStats GetTrackerStats() {
    TrackerStats stats;
    stats.gameAsked = g_asked.load(std::memory_order_relaxed);
    stats.headSeen = g_headYawUs.load(std::memory_order_relaxed) != 0;
    stats.padAsked = g_padAsked.load(std::memory_order_relaxed);
    const std::int32_t state = g_lastMoveState.load(std::memory_order_relaxed);
    stats.moveState = state == -1000 ? -1 : static_cast<int>(state);
    stats.ledColour = static_cast<int>(g_ledColour.load(std::memory_order_relaxed));
    return stats;
}

bool FollowingMove(std::uint64_t nowUs) {
    const std::uint64_t seen = g_followingUs.load(std::memory_order_acquire);
    return seen != 0 && (nowUs <= seen || nowUs - seen <= kHeadStaleUs);
}

bool RelativeHeadYaw(std::uint64_t nowUs, float& yaw) {
    const std::uint64_t seen = g_headYawUs.load(std::memory_order_acquire);
    if (seen == 0 || (nowUs > seen && nowUs - seen > kHeadStaleUs)) return false;
    yaw = hm::WrapPi(g_headYaw.load(std::memory_order_relaxed) - g_headReference.load(std::memory_order_relaxed));
    return true;
}

void RecenterHeading(std::uint64_t nowUs) {
    float relative = 0.0f;
    if (!RelativeHeadYaw(nowUs, relative)) return;
    g_headReference.store(g_headYaw.load(std::memory_order_relaxed), std::memory_order_relaxed);
}

}  // namespace hm::orbis
