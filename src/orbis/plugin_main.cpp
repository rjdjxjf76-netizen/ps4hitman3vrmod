// GoldHEN plugin entry points. GoldHEN's plugin loader (plugin_src/plugin_loader in the plugin repository) loads
// the .prx with sceKernelLoadStartModule, looks up g_pluginName, plugin_load and plugin_unload by name, calls
// plugin_load, and calls plugin_unload only when plugin_load returned non-zero. It never unloads the module, so
// every function in this file and every hook stub stays mapped for the life of the process.
//
// Start-up policy: plugin_load runs while the game is still booting, so it does almost nothing: one notification
// and one background thread. The thread waits a fixed grace period, then waits for the activation
// trigger (by default: the game has loaded a PSVR library) and only then loads libScePad, installs the pad hooks
// and starts the Move source. That keeps everything risky away from game boot.
//
// Lifetime policy: the Runtime lives in static storage and is never destroyed, because a game thread can be inside
// a pad detour at any moment and quiescence cannot be proven. plugin_unload therefore only turns injection off;
// the detours remain installed as pass-through.
//
// Nothing here relies on global constructors: every global is constant-initialized or created by placement new.

#include <orbis/libkernel.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <new>

#include "Syscall.h"

#include "activation.hpp"
#include "config.hpp"
#include "game_image.hpp"
#include "log.hpp"
#include "move_keeper.hpp"
#include "move_source_orbis.hpp"
#include "notify.hpp"
#include "pad_hooks.hpp"
#include "platform_io.hpp"
#include "resolution_table.hpp"
#include "runtime.hpp"
#include "tracker_hooks.hpp"

#ifndef attr_public
#define attr_public __attribute__((visibility("default")))
#endif
#ifndef attr_module_hidden
#define attr_module_hidden __attribute__((weak)) __attribute__((visibility("hidden")))
#endif

extern "C" {
attr_public const char* g_pluginName = "hitman3_move";
attr_public const char* g_pluginDesc = "PS Move controls for Hitman 3 VR (PSVR1)";
attr_public const char* g_pluginAuth = "hitman3-move";
attr_public std::uint32_t g_pluginVersion = 0x00000100;  // 1.00

std::int32_t attr_public plugin_load(std::int32_t argc, const char* argv[]);
std::int32_t attr_public plugin_unload(std::int32_t argc, const char* argv[]);

// Defined here so an unoptimized build (which can keep the abstract base's vtable) never leaves this import
// unresolved: the plugin links no C++ runtime library. Reaching it means a pure virtual call, which is a bug.
attr_module_hidden void __cxa_pure_virtual() {
    for (;;) {
    }
}

// The template plugin ships these as empty weak stubs; the loader's real entry is plugin_load.
std::int32_t attr_module_hidden module_start(std::int64_t argc, const void* args) {
    (void)argc;
    (void)args;
    return 0;
}
std::int32_t attr_module_hidden module_stop(std::int64_t argc, const void* args) {
    (void)argc;
    (void)args;
    return 0;
}
}

namespace {

constexpr int kNotLoaded = 0;
constexpr int kLoading = 1;
constexpr int kDone = 2;

constexpr std::uint32_t kBootGraceUs = 5'000'000;     // nothing is touched for this long after plugin_load
constexpr std::uint32_t kPollIntervalUs = 1'000'000;  // activation trigger polling
constexpr std::uint32_t kMoveRetryUs = 5'000'000;
constexpr int kMoveStartAttempts = 3;
// GoldHEN's own loader passes sizeof(array) (bytes) as the size argument of sceKernelGetModuleList, the Sony
// documentation counts elements. The array holds 1024 entries so that 1024 is a safe number under either reading
// (under the byte reading it still allows 256 modules).
constexpr std::size_t kMaxModules = 1024;
constexpr std::size_t kThreadStackBytes = 256 * 1024;

std::atomic<int> g_state{kNotLoaded};
std::atomic<bool> g_shutdown{false};
alignas(hm::Runtime) unsigned char g_runtimeStorage[sizeof(hm::Runtime)];
std::atomic<hm::Runtime*> g_runtime{nullptr};
alignas(hm::MoveKeeper) unsigned char g_keeperStorage[sizeof(hm::MoveKeeper)];  // read by the tracker hooks for good

void LogLine(const char* line) { hm::orbis::AppendLogLine(line); }

// Sleeps in short pieces so plugin_unload can interrupt it. false = shutdown requested.
bool SleepUs(std::uint32_t microseconds) {
    constexpr std::uint32_t kPiece = 100'000;
    while (microseconds > 0) {
        if (g_shutdown.load(std::memory_order_acquire)) return false;
        const std::uint32_t step = microseconds < kPiece ? microseconds : kPiece;
        sceKernelUsleep(step);
        microseconds -= step;
    }
    return !g_shutdown.load(std::memory_order_acquire);
}

// Reads the process's module list. Returns true if a PSVR (libSceHmd...) module is loaded; with logNames every
// module name goes to the log, which is how the real names on a console can be checked.
bool ScanModules(bool logNames) {
    OrbisKernelModule handles[kMaxModules];
    std::size_t count = 0;
    const std::int32_t ret = sceKernelGetModuleList(handles, kMaxModules, &count);
    if (ret != 0) {
        if (logNames) hm::Logf("module list unavailable: 0x%x", static_cast<unsigned>(ret));
        return false;
    }
    if (count > kMaxModules) count = kMaxModules;
    if (logNames) hm::Logf("%zu modules loaded", count);

    bool vr = false;
    for (std::size_t i = 0; i < count; ++i) {
        OrbisKernelModuleInfo info;
        std::memset(&info, 0, sizeof(info));
        info.size = sizeof(info);
        if (sceKernelGetModuleInfo(handles[i], &info) != 0) continue;
        info.name[sizeof(info.name) - 1] = '\0';
        if (logNames) hm::Logf("  module %zu: %s", i, info.name);
        if (hm::IsVrModuleName(info.name)) vr = true;
    }
    return vr;
}

// The module list above only shows the game's own modules (console log, build-13: eboot.bin and three .prx), so a
// system library like libSceHmd never appears in it. Ask the sysmodule service about PSVR instead.
extern "C" std::int32_t HmSysmoduleIsLoaded(std::uint32_t id) __asm__("sceSysmoduleIsLoaded");
constexpr std::uint32_t kSysmoduleHmd = 0x00D4;  // OpenOrbis orbis/_types/sysmodule.h: ORBIS_SYSMODULE_HMD
constexpr std::uint32_t kSysmoduleVrTracker = 0x00ED;  // same file: ORBIS_SYSMODULE_VR_TRACKER
constexpr int kTrackerWaitSeconds = 20;                // then try anyway, in case the query above is no use
constexpr std::uint32_t kKeeperTickUs = 500'000;       // how often the Move is offered to the tracker
constexpr std::uint32_t kReopenTicks = 20;             // ticks between attempts to open the tracker library
constexpr std::uint32_t kReportTicks[] = {40, 120, 300};  // about 20, 60 and 150 s: the on-screen report
constexpr int kDumpAfterVrSeconds = 60;                   // so the game has set its VR rendering up
constexpr int kDumpAnywaySeconds = 180;                   // without VR (or without it being detected)

bool IsHmdSysmoduleLoaded() {
    static std::int32_t lastLogged = 1;  // sceSysmoduleIsLoaded returns 0 or a negative code, never 1
    const std::int32_t ret = HmSysmoduleIsLoaded(kSysmoduleHmd);
    if (ret != lastLogged) {
        lastLogged = ret;
        hm::Logf("sceSysmoduleIsLoaded(HMD) = 0x%x", static_cast<unsigned>(ret));
    }
    return ret == 0;
}

// Mirrors what GoldHEN's gamepad_helper does before hooking the pad library.
void EnsurePadLibraryLoaded() {
    const char* const word = sceKernelGetFsSandboxRandomWord();
    if (word == nullptr) {
        hm::Logf("no sandbox word, skipping explicit libScePad load");
        return;
    }
    char path[256];
    std::snprintf(path, sizeof(path), "/%s/common/lib/%s", word, "libScePad.sprx");
    int id = 0;
    const int ret = sys_dynlib_load_prx(path, &id);
    hm::Logf("libScePad load: ret=0x%x id=%d", static_cast<unsigned>(ret), id);
}

// Waits for the activation trigger. false = shutdown requested.
bool WaitForActivation(const hm::Config& config) {
    const bool vrMode = config.activation.mode == hm::ActivateMode::Vr;
    hm::ActivationGate gate(config.activation, hm::orbis::NowMicroseconds());
    char text[128];

    if (vrMode) {
        (void)ScanModules(true);  // one full listing for the log
        hm::orbis::Notify("hitman3_move [3]: waiting for VR mode, nothing is installed yet");
        hm::Logf("waiting for libSceHmd to be loaded (activate = vr, fallback after %d s)",
                 static_cast<int>(config.activation.fallbackSeconds));
    } else if (gate.phase() == hm::ActivationGate::Phase::Counting) {
        std::snprintf(text, sizeof(text), "hitman3_move [3]: starting in %d s", static_cast<int>(config.activation.delaySeconds));
        hm::orbis::Notify(text);
    }

    hm::ActivationGate::Phase last = gate.phase();
    for (;;) {
        const bool vrLoaded = vrMode && (IsHmdSysmoduleLoaded() || ScanModules(false));
        const hm::ActivationGate::Phase phase = gate.Update(hm::orbis::NowMicroseconds(), vrLoaded);
        if (phase != last) {
            if (last == hm::ActivationGate::Phase::Waiting) {  // leaves Waiting by the VR trigger or by the fallback
                (void)ScanModules(true);
                if (gate.viaFallback()) {
                    hm::Logf("no libSceHmd module seen after %d s: starting anyway (activate_fallback_s)",
                             static_cast<int>(config.activation.fallbackSeconds));
                    std::snprintf(text, sizeof(text), "hitman3_move [4]: no VR module seen after %d s, starting anyway",
                                  static_cast<int>(config.activation.fallbackSeconds));
                } else {
                    hm::Logf("VR module detected, starting in %d s", static_cast<int>(config.activation.delaySeconds));
                    std::snprintf(text, sizeof(text), "hitman3_move [4]: VR detected, starting in %d s",
                                  static_cast<int>(config.activation.delaySeconds));
                }
                hm::orbis::Notify(text);
            }
            last = phase;
        }
        if (phase == hm::ActivationGate::Phase::Open) return true;
        if (!SleepUs(kPollIntervalUs)) return false;
    }
}

// One line that says how far tracking got, on screen and in the log, because the log cannot always be fetched.
void Report(int hooks, const hm::MoveKeeper& keeper) {
    const hm::orbis::TrackerStats stats = hm::orbis::GetTrackerStats();
    char reg[16];
    if (keeper.RegisteredHandle() >= 0) {
        std::snprintf(reg, sizeof(reg), "ok");
    } else if (keeper.Tried()) {
        std::snprintf(reg, sizeof(reg), "0x%x", static_cast<unsigned>(keeper.LastError()));
    } else {
        std::snprintf(reg, sizeof(reg), "no");
    }
    char text[160];
    std::snprintf(text, sizeof(text),
                  "hitman3_move report: hooks=%d asked=%d head=%d pad=%d reg=%s lights=%d move=%d led=%d", hooks,
                  stats.gameAsked ? 1 : 0, stats.headSeen ? 1 : 0, stats.padAsked ? 1 : 0, reg, keeper.SpheresLit(),
                  stats.moveState, stats.ledColour);
    hm::Logf("%s", text);
    hm::orbis::Notify(text);
}

// Lights the Moves, offers the primary one to the game's tracker in place of the DualShock, and hooks the tracker for
// its pose and for the headset's heading. Runs for as long as the plugin does.
void RunTracking(const hm::Config& config) {
    const bool observeHead = config.walkDirection != hm::WalkDirection::Game;
    if (!config.trackWithMove) hm::Logf("tracking = pad: the DualShock stays the tracked device");

    hm::Logf("tracker: waiting for the game to load libSceVrTracker");
    for (int second = 0; second < kTrackerWaitSeconds; ++second) {
        if (HmSysmoduleIsLoaded(kSysmoduleVrTracker) == 0) break;
        if (!SleepUs(kPollIntervalUs)) return;
    }

    auto* const keeper = new (g_keeperStorage) hm::MoveKeeper(*hm::orbis::GetMoveSource(), config.swapMoves ? 1 : 0);
    hm::RegisterDeviceFn registerDevice = nullptr;
    bool open = false;
    int hooks = 0;
    std::size_t report = 0;
    for (std::uint32_t tick = 0;; ++tick) {
        if (!open && tick % kReopenTicks == 0 && hm::orbis::OpenTrackerLibrary(registerDevice)) {
            open = true;
            hm::orbis::TrackerOptions options;
            options.keeper = keeper;
            options.pitchOffsetDeg = config.trackingPitchOffsetDeg;
            options.substitutePose = config.trackWithMove;
            options.observeHead = observeHead;
            hooks = hm::orbis::InstallTrackerHooks(options);
            char text[128];
            if (hooks == 0) {
                std::snprintf(text, sizeof(text), "hitman3_move: could not hook the tracker (see the log)");
            } else {
                std::snprintf(text, sizeof(text), "hitman3_move [12]: tracker hooked (%d of %d)", hooks,
                              config.trackWithMove ? 3 : 1);
            }
            hm::Logf("%s", text);
            hm::orbis::Notify(text);
        }

        const hm::orbis::TrackerStats stats = hm::orbis::GetTrackerStats();
        const hm::KeeperEvent event = keeper->Tick(config.trackWithMove ? registerDevice : nullptr,
                                                   hm::TrackView{stats.ledColour, stats.moveState == 0});
        if (event == hm::KeeperEvent::Registered) {
            hm::Logf("tracker: the Move (handle %d) is registered", static_cast<int>(keeper->RegisteredHandle()));
            hm::orbis::Notify("hitman3_move [13]: Move registered with the tracker");
        } else if (event == hm::KeeperEvent::Refused) {
            char text[96];
            std::snprintf(text, sizeof(text), "hitman3_move: the tracker refused the Move (0x%x)",
                          static_cast<unsigned>(keeper->LastError()));
            hm::Logf("%s", text);
            hm::orbis::Notify(text);
        }

        if (report < std::size(kReportTicks) && tick == kReportTicks[report]) {
            ++report;
            Report(hooks, *keeper);
        }
        if (!SleepUs(kKeeperTickUs)) return;
    }
}

// Everything that used to run inside plugin_load, now on the start-up thread after the trigger.
void ActivatePlugin(const hm::Config& config) {
    hm::orbis::MoveSourceOptions moveOptions;
    moveOptions.userId = config.moveUserId;
    moveOptions.sensorLog = config.sensorLog;
    hm::orbis::ConfigureMoveSource(moveOptions);
    hm::Runtime* const runtime = new (g_runtimeStorage) hm::Runtime(config, hm::orbis::GetMoveSource());

    hm::Logf("activating: loading libScePad");
    EnsurePadLibraryLoaded();

    hm::Logf("activating: installing the pad hooks");
    const int hooks = hm::orbis::InstallPadHooks(runtime);
    if (hooks == 0) {
        hm::Logf("no pad hook could be installed, nothing active");
        hm::orbis::Notify("hitman3_move: no pad hook could be installed, nothing active");
        return;
    }
    g_runtime.store(runtime, std::memory_order_release);

    char summary[160];
    if (!config.moveEnabled) {
        hm::Logf("move_enabled = off: pad hooks only, the Move source will not be started");
        std::snprintf(summary, sizeof(summary), "hitman3_move: %d of 2 pad hooks, Move is off (move_enabled = off)", hooks);
        hm::orbis::Notify(summary);
        return;
    }
    std::snprintf(summary, sizeof(summary), "hitman3_move [5]: %d of 2 pad hooks installed, starting Move in %d ms", hooks,
                  static_cast<int>(config.moveStartDelayMs));
    hm::orbis::Notify(summary);

    if (!SleepUs(static_cast<std::uint32_t>(config.moveStartDelayMs) * 1000u)) return;
    for (int attempt = 1; attempt <= kMoveStartAttempts; ++attempt) {
        hm::Logf("starting the Move source (attempt %d of %d)", attempt, kMoveStartAttempts);
        if (runtime->Start()) {
            hm::Logf("Move source running");
            RunTracking(config);
            return;
        }
        if (attempt < kMoveStartAttempts && !SleepUs(kMoveRetryUs)) return;
    }
    hm::Logf("Move source did not start after %d attempts: the pad passes through unchanged", kMoveStartAttempts);
    hm::orbis::Notify("hitman3_move: Move source did not start (see the log), pad passes through unchanged");
}

// Saves the game's loaded code once, while there is no resolution address for this build. Runs on its own thread
// because the start-up thread never returns, and works without VR too.
void* CaptureMain(void* /*unused*/) {
    char game[48];
    hm::orbis::DescribeGame(game, sizeof(game));
    char text[160];
    const hm::orbis::SaveState state = hm::orbis::GameCodeState();
    if (state == hm::orbis::SaveState::Saved) {
        std::snprintf(text, sizeof(text), "hitman3_move [19]: game code already saved in %s", hm::orbis::kDumpFolder);
        hm::orbis::Notify(text);
    } else if (state == hm::orbis::SaveState::Unfinished) {
        std::snprintf(text, sizeof(text), "hitman3_move [19]: last save did not finish, delete %s to retry",
                      hm::orbis::kDumpFolder);
        hm::orbis::Notify(text);
    } else {
        std::snprintf(text, sizeof(text), "hitman3_move [17]: %s, no resolution patch for this version yet", game);
        hm::Logf("%s", text);
        hm::orbis::Notify(text);

        int vrSeconds = 0;
        bool wait = true;
        for (int second = 0; wait && second < kDumpAnywaySeconds; ++second) {
            if (HmSysmoduleIsLoaded(kSysmoduleHmd) == 0 && ++vrSeconds >= kDumpAfterVrSeconds) wait = false;
            if (wait && !SleepUs(kPollIntervalUs)) break;
        }
        if (!g_shutdown.load(std::memory_order_acquire)) {
            hm::orbis::Notify("hitman3_move [18]: saving the game code for the resolution patch, keep the game open");
            if (hm::orbis::SaveGameCode()) {
                std::snprintf(text, sizeof(text), "hitman3_move [19]: saved. Send the folder %s", hm::orbis::kDumpFolder);
            } else {
                std::snprintf(text, sizeof(text), "hitman3_move: could not save the game code (see the log)");
            }
            hm::Logf("%s", text);
            hm::orbis::Notify(text);
        }
    }
    scePthreadExit(nullptr);
    return nullptr;
}

// Detached in effect: nothing ever joins these threads.
bool StartThread(void* (*entry)(void*), const char* name) {
    OrbisPthreadAttr attr;
    const bool haveAttr = scePthreadAttrInit(&attr) == 0;
    if (haveAttr) (void)scePthreadAttrSetstacksize(&attr, kThreadStackBytes);

    OrbisPthread thread;
    const std::int32_t ret = scePthreadCreate(&thread, haveAttr ? &attr : nullptr, entry, nullptr, name);
    if (haveAttr) (void)scePthreadAttrDestroy(&attr);
    return ret == 0;
}

void* StartupMain(void* /*unused*/) {
    if (SleepUs(kBootGraceUs)) {
        hm::SetLogSink(&LogLine);
        hm::Logf("hitman3_move 1.00: start-up thread running");

        const hm::Config config{};  // built in: no settings file is read
        hm::orbis::SetNotificationsEnabled(config.notifications);
        if (!hm::orbis::HaveResolutionPatches() && !StartThread(&CaptureMain, "hitman3_move_dump")) {
            hm::Logf("could not start the thread that saves the game code");
        }
        if (WaitForActivation(config)) {
            ActivatePlugin(config);
        }
    }
    scePthreadExit(nullptr);
    return nullptr;
}

// true = the plugin is in a defined state (the start-up thread is running).
bool Load() {
    hm::orbis::Notify("hitman3_move [1]: plugin_load reached");  // the very first sign of life

    // The resolution has to change before the game creates its render targets, so this is not left to the thread.
    hm::SetLogSink(&LogLine);
    hm::PatchResult patch = hm::PatchResult::NothingToDo;
    if (hm::orbis::ApplyResolutionPatches(patch)) {
        if (patch == hm::PatchResult::Applied) {
            hm::orbis::Notify("hitman3_move [20]: PSVR2-size headset resolution applied");
        } else {
            char text[96];
            std::snprintf(text, sizeof(text), "hitman3_move [20]: resolution NOT changed (reason %d)",
                          static_cast<int>(patch));
            hm::orbis::Notify(text);
        }
    }

    if (!StartThread(&StartupMain, "hitman3_move_start")) {
        hm::orbis::Notify("hitman3_move: could not start the start-up thread, nothing active");
        return false;
    }
    hm::orbis::Notify("hitman3_move [2]: loaded, idle until VR");
    return true;
}

}  // namespace

std::int32_t attr_public plugin_load(std::int32_t argc, const char* argv[]) {
    (void)argc;
    (void)argv;
    int expected = kNotLoaded;
    if (!g_state.compare_exchange_strong(expected, kLoading)) return 0;  // already loaded once

    const bool ok = Load();
    g_state.store(kDone, std::memory_order_release);
    return ok ? 0 : -1;
}

// Only called by the loader when plugin_load failed. Turns everything off; the hooks (if any) stay as pass-through.
std::int32_t attr_public plugin_unload(std::int32_t argc, const char* argv[]) {
    (void)argc;
    (void)argv;
    g_shutdown.store(true, std::memory_order_release);
    if (hm::Runtime* const runtime = g_runtime.load(std::memory_order_acquire)) runtime->Stop();
    hm::orbis::DeactivateTrackerHooks();
    hm::orbis::DeactivatePadHooks();
    hm::Logf("plugin_unload: injection off, hooks left as pass-through");
    return 0;
}
