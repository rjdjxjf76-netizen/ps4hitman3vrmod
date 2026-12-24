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

constexpr std::int32_t kAlreadyRegistered = static_cast<std::int32_t>(0x81260804);  // shadPS4 vr_tracker_error.h
constexpr std::uint32_t kRegisterRetryCalls = 300;  // a refused registration is retried about every few seconds
constexpr std::size_t kResultBuffer = 4096;         // well over the known struct size, in case the real one is bigger

using GetResultFn = std::int32_t (*)(const void*, void*);
using GetResultTargetFn = std::int32_t (*)(const void*, void*, std::int32_t);
using ParamFn = std::int32_t (*)(const void*);
using ParamTargetFn = std::int32_t (*)(const void*, std::int32_t);
using RegisterFn = std::int32_t (*)(std::int32_t, std::int32_t);

CodeHook g_getResult = {{}, "sceVrTrackerGetResult", 2, false, {0}};
CodeHook g_updateSensor = {{}, "sceVrTrackerUpdateMotionSensorData", 1, false, {0}};
CodeHook g_cpuProcess = {{}, "sceVrTrackerCpuProcess", 1, false, {0}};

TrackerOptions g_options{};  // written before the hooks exist, read-only afterwards
std::atomic<bool> g_active{false};
std::atomic<RegisterFn> g_register{nullptr};
std::atomic<std::int32_t> g_registered{-1};  // the Move handle the tracker accepted
std::atomic<std::int32_t> g_padClass{-1};    // pad handle already checked not to be the headset
std::atomic<std::int32_t> g_headsetHandle{-1};
std::atomic<std::uint32_t> g_registerCalls{0};
std::atomic<std::int32_t> g_lastRegisterRet{1};
std::atomic<std::int32_t> g_lastMoveState{-1000};
std::atomic<std::int32_t> g_seenHandles[4] = {{-1}, {-1}, {-1}, {-1}};
std::atomic<bool> g_loggedSize{false};
std::atomic<bool> g_loggedSensor{false};
std::atomic<bool> g_loggedCpu{false};
std::atomic<bool> g_saidFollowing{false};
std::atomic<bool> g_saidUnseen{false};
std::atomic<std::uint32_t> g_unseenCalls{0};

constexpr std::uint64_t kHeadStaleUs = 500000;
std::atomic<float> g_headYaw{0.0f};
std::atomic<float> g_headReference{0.0f};  // the tracker's own forward until the player recenters
std::atomic<std::uint64_t> g_headYawUs{0};  // 0 = never seen
std::atomic<bool> g_saidHead{false};
std::atomic<std::uint64_t> g_followingUs{0};  // last time the game was given the Move's pose

std::int32_t CallGetResult(const void* param, void* result) {
    const std::uint64_t target = g_getResult.forwardTarget.load(std::memory_order_acquire);
    if (target != 0) return reinterpret_cast<GetResultTargetFn>(target)(param, result, 0);
    return Detour_Stub(&g_getResult.detour, GetResultFn, param, result);
}

std::int32_t CallParam(CodeHook& hook, const void* param) {
    const std::uint64_t target = hook.forwardTarget.load(std::memory_order_acquire);
    if (target != 0) return reinterpret_cast<ParamTargetFn>(target)(param, 0);
    return Detour_Stub(&hook.detour, ParamFn, param);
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

bool EnsureRegistered(std::int32_t move) {
    if (g_registered.load(std::memory_order_acquire) == move) return true;
    const RegisterFn registerDevice = g_register.load(std::memory_order_acquire);
    if (registerDevice == nullptr || g_registerCalls.fetch_add(1) % kRegisterRetryCalls != 0) return false;

    const std::int32_t ret = registerDevice(hm::vrt::kDeviceMove, move);
    if (ret != g_lastRegisterRet.exchange(ret)) {
        hm::Logf("tracker: register Move handle %d returned 0x%x", static_cast<int>(move), static_cast<unsigned>(ret));
        char text[120];
        if (ret == 0 || ret == kAlreadyRegistered) {
            std::snprintf(text, sizeof(text), "hitman3_move [13]: Move registered with the tracker");
        } else {
            std::snprintf(text, sizeof(text), "hitman3_move: the tracker refused the Move (0x%x)",
                          static_cast<unsigned>(ret));
        }
        Notify(text);
    }
    if (ret != 0 && ret != kAlreadyRegistered) return false;
    g_registered.store(move, std::memory_order_release);
    return true;
}

// Reports how the Move's own tracking is going, only when it changes. state: PoseCheck, or a library error.
void NoteMoveState(std::int32_t state) {
    if (state == g_lastMoveState.exchange(state)) return;
    hm::Logf("tracker: Move pose state %d (0x%x) [0 ok, 1 wrong handle, 2 not tracked, 3 bad pose, else error]",
             static_cast<int>(state), static_cast<unsigned>(state));
}

// A result the game asked for about something other than the pad: keep the heading if it is the headset's.
void NoteHead(std::int32_t handle, const std::uint8_t* result) {
    const std::int32_t known = g_headsetHandle.load();
    if ((known >= 0 && handle != known) || handle == g_registered.load()) return;
    float yaw = 0.0f;
    if (hm::vrt::ReadHeadYaw(result, yaw)) {
        if (known < 0) {
            g_headsetHandle.store(handle);
            hm::Logf("tracker: handle %d is the headset, heading %.0f degrees", static_cast<int>(handle),
                     static_cast<double>(hm::RadToDeg(yaw)));
        }
        g_headYaw.store(yaw, std::memory_order_relaxed);
    } else if (known < 0 || g_headYawUs.load() == 0) {
        return;  // looking straight up or down keeps the last heading, but there has to be one
    }
    g_headYawUs.store(NowMicroseconds(), std::memory_order_release);
    if (!g_saidHead.exchange(true)) Notify("hitman3_move [15]: walking follows the headset");
}

std::int32_t GetResultHook(const void* param, void* result) {
    const std::int32_t ret = CallGetResult(param, result);
    if (!g_active.load(std::memory_order_acquire) || param == nullptr || result == nullptr) return ret;

    const std::uint32_t size = hm::vrt::ReadU32(param, 0);
    const std::int32_t handle = static_cast<std::int32_t>(hm::vrt::ReadU32(param, 4));
    const std::int32_t pad = CurrentPadHandle();
    NoteHandle(handle, ret, pad);
    if (size != hm::vrt::kGetResultParamSize) {
        if (!g_loggedSize.exchange(true)) {
            hm::Logf("tracker: GetResult parameter is %u bytes, expected %u: leaving tracking alone", size,
                     hm::vrt::kGetResultParamSize);
            Notify("hitman3_move: unknown tracker layout, the DualShock stays tracked (see the log)");
        }
        return ret;
    }
    if (pad < 0) return ret;
    if (handle != pad) {
        if (ret == 0 && g_options.observeHead) NoteHead(handle, static_cast<const std::uint8_t*>(result));
        return ret;
    }
    // A switched-off DualShock may make the library refuse the question; the Move can still answer it.
    if (ret != 0 && !StandingInForPad()) return ret;
    if (!g_options.substitutePose || handle == g_headsetHandle.load()) return ret;

    const std::int32_t move = g_options.source->DeviceHandle(g_options.moveSlot);
    if (move < 0 || !EnsureRegistered(move)) return ret;

    alignas(16) std::uint8_t query[hm::vrt::kGetResultParamSize];
    std::memcpy(query, param, sizeof(query));
    alignas(16) std::uint8_t other[kResultBuffer];

    // Make sure this handle is not the headset's (the two handle numbers come from different libraries). The
    // DualShock itself may well be out of the camera's sight while the Moves are in use, so that must not matter.
    if (ret == 0 && g_padClass.load() != handle) {
        std::memset(other, 0, sizeof(other));
        if (CallGetResult(query, other) != 0) return ret;
        if (hm::vrt::LooksLikeHeadset(other)) {
            g_headsetHandle.store(handle);
            hm::Logf("tracker: handle %d is the headset although it matches the pad handle: not replaced",
                     static_cast<int>(handle));
            return ret;
        }
        // Stop checking once it has been seen tracked without eye or head poses.
        if (hm::vrt::ReadU32(other, hm::vrt::kResultStatus) == hm::vrt::kStatusTracking) g_padClass.store(handle);
    }

    hm::vrt::WriteU32(query, 4, static_cast<std::uint32_t>(move));
    std::memset(other, 0, sizeof(other));
    const std::int32_t moveRet = CallGetResult(query, other);
    if (moveRet != 0) {
        NoteMoveState(moveRet);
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

// Whatever per-frame work the game asks for on the DualShock, ask for on the Move too.
std::int32_t UpdateSensorHook(const void* param) {
    const std::int32_t ret = CallParam(g_updateSensor, param);
    const std::int32_t move = g_registered.load(std::memory_order_acquire);
    if (!g_active.load(std::memory_order_acquire) || param == nullptr || move < 0) return ret;
    if (hm::vrt::ReadU32(param, 0) != hm::vrt::kUpdateSensorParamSize ||
        hm::vrt::ReadU32(param, 4) != static_cast<std::uint32_t>(hm::vrt::kDeviceDualShock4)) {
        return ret;
    }
    alignas(16) std::uint8_t copy[hm::vrt::kUpdateSensorParamSize];
    std::memcpy(copy, param, sizeof(copy));
    hm::vrt::WriteU32(copy, 4, static_cast<std::uint32_t>(hm::vrt::kDeviceMove));
    hm::vrt::WriteU32(copy, 8, hm::vrt::kModeByHandle);
    hm::vrt::WriteU32(copy, 12, static_cast<std::uint32_t>(move));
    const std::int32_t moveRet = CallParam(g_updateSensor, copy);
    if (!g_loggedSensor.exchange(true)) hm::Logf("tracker: Move sensor update returned 0x%x", static_cast<unsigned>(moveRet));
    return ret;
}

std::int32_t CpuProcessHook(const void* param) {
    const std::int32_t ret = CallParam(g_cpuProcess, param);
    const std::int32_t move = g_registered.load(std::memory_order_acquire);
    if (!g_active.load(std::memory_order_acquire) || param == nullptr || move < 0) return ret;
    if (hm::vrt::ReadU32(param, 0) != hm::vrt::kCpuProcessParamSize ||
        hm::vrt::ReadU32(param, 4) != hm::vrt::kModeByHandle ||
        static_cast<std::int32_t>(hm::vrt::ReadU32(param, 8)) != CurrentPadHandle()) {
        return ret;  // "process everything" already includes the Move
    }
    alignas(16) std::uint8_t copy[hm::vrt::kCpuProcessParamSize];
    std::memcpy(copy, param, sizeof(copy));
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

int InstallTrackerHooks(const TrackerOptions& options) {
    if (options.source == nullptr) return 0;
    g_options = options;

    const char* const word = sceKernelGetFsSandboxRandomWord();
    if (word == nullptr) {
        hm::Logf("tracker: no sandbox word, cannot build the module path");
        return 0;
    }
    char path[256];
    std::snprintf(path, sizeof(path), "/%s/common/lib/libSceVrTracker.sprx", word);
    // Already loaded by the game, so this only returns its handle.
    const std::int32_t module = static_cast<std::int32_t>(sceKernelLoadStartModule(path, 0, nullptr, 0, nullptr, nullptr));
    if (module < 0) {
        hm::Logf("tracker: cannot open libSceVrTracker (0x%x)", static_cast<unsigned>(module));
        return 0;
    }

    const std::uint64_t getResult = Resolve(module, "sceVrTrackerGetResult");
    const std::uint64_t registerDevice = Resolve(module, "sceVrTrackerRegisterDevice");
    if (getResult == 0 || (options.substitutePose && registerDevice == 0)) return 0;
    g_register.store(reinterpret_cast<RegisterFn>(registerDevice), std::memory_order_release);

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
