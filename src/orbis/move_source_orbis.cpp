// Reads the physical PS Move controllers through libSceMove.
//
// How it works (public sources only, see move_abi.hpp for provenance and what is unverified):
//   Start(): load /<sandbox word>/common/lib/libSceMove.sprx with sceKernelLoadStartModule, resolve the exports
//            with sceKernelDlsym, sceMoveInit, open slot 0 and slot 1 for the user.
//   Poll():  sceMoveReadStateLatest per open slot, translated by ToSample(). A slot that cannot be opened yet is
//            retried every two seconds, so a Move that is paired later still shows up.
//   Stop():  close the handles, sceMoveTerm if this source was the one that initialized the library.
//
// The libSceMove exports are resolved by name instead of linked, because no stub library for it is known to ship
// with the toolchain. Nothing is ever unloaded: the module stays mapped, like the plugin itself.
//
// Open question to settle on the console: does Hitman 3 (in PSVR1 mode) already initialize libSceMove or open
// these slots? An already-initialized library is tolerated (and then not terminated by this source), but a slot the
// game already holds cannot be opened a second time; the log says so ("already opened").

#include <orbis/UserService.h>
#include <orbis/libkernel.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>

#include "log.hpp"
#include "move_abi.hpp"
#include "move_source_orbis.hpp"
#include "notify.hpp"
#include "platform_io.hpp"

namespace hm::orbis {

namespace {

using InitFn = std::int32_t (*)();
using TermFn = std::int32_t (*)();
using OpenFn = std::int32_t (*)(std::int32_t userId, std::int32_t deviceType, std::int32_t deviceIndex);
using CloseFn = std::int32_t (*)(std::int32_t handle);
using ReadLatestFn = std::int32_t (*)(std::int32_t handle, MoveData* out);
// shadPS4 move.cpp declares it (handle, u8 red, u8 green, u8 blue).
using SetSphereFn = std::int32_t (*)(std::int32_t handle, std::uint8_t r, std::uint8_t g, std::uint8_t b);

struct MoveApi {
    InitFn init = nullptr;
    TermFn term = nullptr;
    OpenFn open = nullptr;
    CloseFn close = nullptr;
    ReadLatestFn readLatest = nullptr;
    SetSphereFn setSphere = nullptr;  // optional: without it the spheres are left alone
};

constexpr std::int32_t kStandardDevice = 0;  // the only device type the source lists
constexpr std::size_t kSlotCount = 2;
constexpr std::uint64_t kReopenIntervalUs = 2000000;
constexpr std::uint64_t kSensorLogIntervalUs = 1000000;

// Per-slot status codes for change-only logging. Real library codes pass through unchanged.
constexpr std::int32_t kStatusUnknown = 0x7FFFFFFF;
constexpr std::int32_t kStatusStale = 0x7FFFFFF0;
constexpr std::int32_t kStatusImplausible = 0x7FFFFFF1;

struct Slot {
    std::int32_t handle = -1;
    std::uint64_t nextOpenUs = 0;
    std::uint64_t nextSensorLogUs = 0;
    std::int32_t lastStatus = kStatusUnknown;
    FreshnessTracker fresh{};
    bool notifiedOpenError = false;  // each of these popups is shown once per slot
    bool notifiedData = false;
    bool notifiedButton = false;
};

const char* StatusText(std::int32_t status) {
    switch (status) {
        case moveerr::kOk: return "reading";
        case moveerr::kNoControllerConnected: return "no controller connected";
        case kStatusStale: return "no new data for a while, treated as disconnected";
        case kStatusImplausible: return "implausible sensor values, treated as disconnected";
        case moveerr::kNotInit: return "library not initialized";
        case moveerr::kInvalidArg: return "invalid argument";
        case moveerr::kInvalidHandle: return "invalid handle";
        case moveerr::kMaxControllersExceeded: return "max controllers exceeded";
        case moveerr::kInvalidPort: return "invalid port";
        case moveerr::kAlreadyOpened: return "already opened (probably by the game)";
        case moveerr::kFatal: return "fatal error";
        default: return "unrecognized code";
    }
}

template <class Fn>
bool Resolve(std::int32_t module, const char* name, Fn& out) {
    void* address = nullptr;
    const std::int32_t ret = sceKernelDlsym(module, name, &address);
    if (ret < 0 || address == nullptr) {
        hm::Logf("libSceMove: cannot resolve %s (0x%x)", name, static_cast<unsigned>(ret));
        return false;
    }
    out = reinterpret_cast<Fn>(address);
    return true;
}

class OrbisMoveSource final : public hm::MoveSource {
public:
    constexpr OrbisMoveSource() = default;

    void Configure(const MoveSourceOptions& options) { options_ = options; }

    std::int32_t DeviceHandle(std::size_t slot) const override {
        if (slot >= kSlotCount) return -1;
        return published_[slot].load(std::memory_order_acquire) - 1;  // stored +1 so zero-initialized means none
    }

    std::int32_t SetSphere(std::size_t slot, std::uint8_t r, std::uint8_t g, std::uint8_t b) override {
        const std::int32_t handle = DeviceHandle(slot);  // published only after the library is loaded
        if (handle < 0 || api_.setSphere == nullptr) return -1;
        const std::int32_t ret = api_.setSphere(handle, r, g, b);
        if (ret != lastSphere_[slot]) {
            lastSphere_[slot] = ret;
            hm::Logf("Move slot %zu: set sphere colour returned 0x%x", slot, static_cast<unsigned>(ret));
        }
        return ret;
    }

    bool Start() override {
        if (started_) return true;
        const bool ok = StartImpl();
        Notify(ok ? "hitman3_move [7]: Move source started" : "hitman3_move: Move source failed to start (see the log)");
        return ok;
    }

    bool StartImpl() {

        if (!LoadLibrary()) return false;

        userId_ = options_.userId;
        if (userId_ < 0) {
            std::int32_t id = -1;
            const std::int32_t ret = sceUserServiceGetInitialUser(&id);
            if (ret < 0 || id < 0) {
                hm::Logf("cannot get the initial user (0x%x); Config::moveUserId has to be set", static_cast<unsigned>(ret));
                return false;
            }
            userId_ = id;
        }
        hm::Logf("Move user id 0x%x%s", static_cast<unsigned>(userId_), options_.userId >= 0 ? " (configured)" : "");

        const std::int32_t initRet = api_.init();
        if (initRet == moveerr::kOk) {
            ownsInit_ = true;
        } else if (initRet == moveerr::kAlreadyInit) {
            ownsInit_ = false;
            hm::Logf("sceMoveInit: already initialized by someone else, sharing it");
        } else {
            hm::Logf("sceMoveInit failed: 0x%x", static_cast<unsigned>(initRet));
            return false;
        }

        slots_ = {};
        started_ = true;
        const std::uint64_t now = NowMicroseconds();
        for (std::size_t i = 0; i < kSlotCount; ++i) TryOpen(i, now);  // a Move paired later is picked up by Poll
        return true;
    }

    void Poll(std::array<hm::MoveSample, 2>& out) override {
        out = {};
        if (!started_) return;

        const std::uint64_t now = NowMicroseconds();
        for (std::size_t i = 0; i < kSlotCount; ++i) {
            Slot& slot = slots_[i];
            if (slot.handle < 0) {
                TryOpen(i, now);
                if (slot.handle < 0) continue;
            }

            MoveData data{};
            const std::int32_t ret = api_.readLatest(slot.handle, &data);

            if (ret != moveerr::kOk) {
                slot.fresh.Reset();
                Note(i, slot, ret);
                const bool handleIsDead = ret == moveerr::kInvalidHandle || ret == moveerr::kNotInit ||
                                          ret == moveerr::kFatal;
                if (handleIsDead) {
                    published_[i].store(0, std::memory_order_release);
                    (void)api_.close(slot.handle);
                    slot.handle = -1;
                    slot.nextOpenUs = now + kReopenIntervalUs;
                }
                continue;  // out[i] stays disconnected
            }

            const bool fresh = slot.fresh.Update(data, now);
            out[i] = ToSample(data, fresh);
            if (out[i].connected) Note(i, slot, moveerr::kOk);
            else Note(i, slot, fresh ? kStatusImplausible : kStatusStale);
            if (out[i].connected) NotifyProgress(i, slot, data, out[i]);

            if (options_.sensorLog && out[i].connected && now >= slot.nextSensorLogUs) {
                slot.nextSensorLogUs = now + kSensorLogIntervalUs;
                const float a2 = data.accelerometer[0] * data.accelerometer[0] +
                                 data.accelerometer[1] * data.accelerometer[1] +
                                 data.accelerometer[2] * data.accelerometer[2];
                hm::Logf("sensor slot %zu raw: accel %.3f %.3f %.3f G (|a|^2 %.3f), gyro %.3f %.3f %.3f rad/s, "
                         "buttons 0x%04x, T %u, counter %d",
                         i, static_cast<double>(data.accelerometer[0]), static_cast<double>(data.accelerometer[1]),
                         static_cast<double>(data.accelerometer[2]), static_cast<double>(a2),
                         static_cast<double>(data.gyro[0]), static_cast<double>(data.gyro[1]),
                         static_cast<double>(data.gyro[2]), static_cast<unsigned>(data.buttonData.buttons),
                         static_cast<unsigned>(data.buttonData.analogT), static_cast<int>(data.counter));
            }
        }
    }

    void Stop() override {
        if (!started_) return;
        started_ = false;
        for (auto& handle : published_) handle.store(0, std::memory_order_release);
        for (Slot& slot : slots_) {
            if (slot.handle >= 0) (void)api_.close(slot.handle);
        }
        slots_ = {};
        if (ownsInit_) (void)api_.term();
        ownsInit_ = false;
    }

private:
    bool LoadLibrary() {
        if (api_.readLatest != nullptr) return true;  // loaded by an earlier Start()

        const char* const word = sceKernelGetFsSandboxRandomWord();
        if (word == nullptr) {
            hm::Logf("libSceMove: no sandbox word, cannot build the module path");
            return false;
        }
        char path[256];
        std::snprintf(path, sizeof(path), "/%s/common/lib/libSceMove.sprx", word);

        const std::int32_t module = static_cast<std::int32_t>(sceKernelLoadStartModule(path, 0, nullptr, 0, nullptr, nullptr));
        if (module < 0) {
            hm::Logf("libSceMove load failed: 0x%x", static_cast<unsigned>(module));
            return false;
        }

        MoveApi api;
        const bool ok = Resolve(module, "sceMoveInit", api.init) && Resolve(module, "sceMoveTerm", api.term) &&
                        Resolve(module, "sceMoveOpen", api.open) && Resolve(module, "sceMoveClose", api.close) &&
                        Resolve(module, "sceMoveReadStateLatest", api.readLatest);
        if (!ok) return false;
        (void)Resolve(module, "sceMoveSetLightSphere", api.setSphere);
        api_ = api;  // published only once every export resolved
        hm::Logf("libSceMove loaded (module %d)", static_cast<int>(module));
        return true;
    }

    void TryOpen(std::size_t index, std::uint64_t now) {
        Slot& slot = slots_[index];
        if (now < slot.nextOpenUs) return;
        slot.nextOpenUs = now + kReopenIntervalUs;

        const std::int32_t handle = api_.open(userId_, kStandardDevice, static_cast<std::int32_t>(index));
        if (handle < 0) {
            Note(index, slot, handle);
            if (!slot.notifiedOpenError) {
                slot.notifiedOpenError = true;
                char text[120];
                std::snprintf(text, sizeof(text), "hitman3_move: Move %zu could not be opened: %s (0x%x)", index,
                              StatusText(handle), static_cast<unsigned>(handle));
                Notify(text);
            }
            return;
        }
        slot.handle = handle;
        published_[index].store(handle + 1, std::memory_order_release);
        slot.fresh.Reset();
        slot.lastStatus = kStatusUnknown;
        hm::Logf("Move slot %zu opened (handle %d)", index, static_cast<int>(handle));
        char text[64];
        std::snprintf(text, sizeof(text), "hitman3_move [8]: Move %zu connected", index);
        Notify(text);
    }

    // One popup each for: the first sample that carries data, and the first sample with a button or the trigger.
    static void NotifyProgress(std::size_t index, Slot& slot, const MoveData& data, const hm::MoveSample& sample) {
        char text[120];
        if (!slot.notifiedData) {
            slot.notifiedData = true;
            std::snprintf(text, sizeof(text), "hitman3_move [9]: Move %zu is sending data", index);
            Notify(text);
        }
        if (!slot.notifiedButton && (sample.buttons != 0 || sample.trigger > 0.1f)) {
            slot.notifiedButton = true;
            std::snprintf(text, sizeof(text), "hitman3_move [10]: Move %zu input seen (raw buttons 0x%04x, T %u)", index,
                          static_cast<unsigned>(data.buttonData.buttons), static_cast<unsigned>(data.buttonData.analogT));
            Notify(text);
        }
    }

    // Logs a slot's status only when it changes, so a Move that is simply not there does not flood the log.
    static void Note(std::size_t index, Slot& slot, std::int32_t status) {
        if (status == slot.lastStatus) return;
        slot.lastStatus = status;
        hm::Logf("Move slot %zu: %s (0x%x)", index, StatusText(status), static_cast<unsigned>(status));
    }

    MoveSourceOptions options_{};
    MoveApi api_{};
    std::int32_t userId_ = -1;
    bool started_ = false;
    bool ownsInit_ = false;
    std::array<Slot, kSlotCount> slots_{};
    std::array<std::int32_t, kSlotCount> lastSphere_{-1, -1};  // used only by the thread that sets the spheres
    std::array<std::atomic<std::int32_t>, kSlotCount> published_{};
};

constinit OrbisMoveSource g_source;

}  // namespace

void ConfigureMoveSource(const MoveSourceOptions& options) { g_source.Configure(options); }

hm::MoveSource* GetMoveSource() { return &g_source; }

}  // namespace hm::orbis
