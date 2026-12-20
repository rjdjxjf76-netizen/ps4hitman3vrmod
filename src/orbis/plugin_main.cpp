// GoldHEN plugin entry points. GoldHEN's plugin loader (plugin_src/plugin_loader in the plugin repository) loads
// the .prx with sceKernelLoadStartModule, looks up g_pluginName, plugin_load and plugin_unload by name, calls
// plugin_load, and calls plugin_unload only when plugin_load returned non-zero. It never unloads the module, so
// every function in this file and every hook stub stays mapped for the life of the process.
//
// Lifetime policy: the Runtime lives in static storage and is never destroyed, because a game thread can be inside
// a pad detour at any moment and quiescence cannot be proven. plugin_unload therefore only turns injection off;
// the detours remain installed as pass-through.
//
// Nothing here relies on global constructors: every global is constant-initialized or created by placement new
// inside plugin_load.

#include <orbis/libkernel.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <new>
#include <string_view>

#include "Syscall.h"

#include "ini_config.hpp"
#include "log.hpp"
#include "move_source_orbis.hpp"
#include "notify.hpp"
#include "pad_hooks.hpp"
#include "platform_io.hpp"
#include "runtime.hpp"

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

std::atomic<int> g_state{kNotLoaded};
alignas(hm::Runtime) unsigned char g_runtimeStorage[sizeof(hm::Runtime)];
hm::Runtime* g_runtime = nullptr;
char g_configText[16 * 1024];

void LogLine(const char* line) { hm::orbis::AppendLogLine(line); }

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

hm::Config LoadConfig() {
    std::size_t length = 0;
    if (!hm::orbis::ReadTextFile(hm::orbis::kConfigPath, g_configText, sizeof(g_configText), length)) {
        hm::Logf("no readable config at %s (missing, unreadable or over %zu bytes), using defaults",
                 hm::orbis::kConfigPath, sizeof(g_configText) - 1);
        return hm::Config{};
    }
    const hm::ParseResult parsed = hm::ParseConfig(std::string_view(g_configText, length));
    for (std::size_t i = 0; i < parsed.warningCount; ++i) {
        hm::Logf("config line %d: %s", parsed.warnings[i].line, parsed.warnings[i].text);
    }
    if (parsed.warningsDropped != 0) hm::Logf("config: %zu more problems not shown", parsed.warningsDropped);
    return parsed.config;
}

// true = the plugin is in a defined, intended state (running, or disabled by the user).
//
// plugin_load runs while the game is still booting, so it does as little as it can: read the config, make sure the
// pad library is loaded, install the pad hooks. Everything Move-related (loading libSceMove, UserService,
// sceMoveInit) is armed here but only runs later, from the game's pad reads, after config.moveStartDelayMs.
// Each stage writes a log line first, so the last line in the log file names the stage a crash happened in.
bool Load() {
    hm::orbis::Notify("hitman3_move: plugin_load reached");  // before anything else can go wrong
    hm::SetLogSink(&LogLine);
    hm::Logf("hitman3_move 1.00 starting");

    const hm::Config config = LoadConfig();
    hm::orbis::SetNotificationsEnabled(config.notifications);
    hm::Logf("stage 1: config read (enabled=%d move_enabled=%d)", config.enabled ? 1 : 0, config.moveEnabled ? 1 : 0);
    if (!config.enabled) {
        hm::Logf("disabled in config (enabled = off): nothing installed");
        hm::orbis::Notify("hitman3_move: disabled in the INI (enabled = off), nothing installed");
        return true;
    }

    hm::orbis::MoveSourceOptions moveOptions;
    moveOptions.userId = config.moveUserId;
    moveOptions.sensorLog = config.sensorLog;
    hm::orbis::ConfigureMoveSource(moveOptions);
    g_runtime = new (g_runtimeStorage) hm::Runtime(config, hm::orbis::GetMoveSource());

    hm::Logf("stage 2: loading libScePad");
    EnsurePadLibraryLoaded();

    hm::Logf("stage 3: installing the pad hooks");
    const int hooks = hm::orbis::InstallPadHooks(g_runtime);
    if (hooks == 0) {
        hm::Logf("no pad hook could be installed");
        hm::orbis::Notify("hitman3_move: no pad hook could be installed, nothing active");
        return false;
    }

    char summary[160];
    if (g_runtime->ArmLazyStart()) {
        hm::Logf("stage 4: Move start armed, it runs %d ms after the game's first pad read", config.moveStartDelayMs);
        std::snprintf(summary, sizeof(summary), "hitman3_move: ready, %d of 2 pad hooks, Move starts %d ms after the first pad read",
                      hooks, static_cast<int>(config.moveStartDelayMs));
    } else {
        hm::Logf("move_enabled = off: pad hooks only, the Move source will not be started");
        std::snprintf(summary, sizeof(summary), "hitman3_move: %d of 2 pad hooks, Move is off (move_enabled = off)", hooks);
    }
    hm::Logf("plugin_load done");
    hm::orbis::Notify(summary);
    return true;
}

// The one cleanup path: used by a failed plugin_load (the loader then calls plugin_unload) and by plugin_unload.
void Teardown() {
    if (g_runtime != nullptr) g_runtime->Stop();
    hm::orbis::DeactivatePadHooks();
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

std::int32_t attr_public plugin_unload(std::int32_t argc, const char* argv[]) {
    (void)argc;
    (void)argv;
    Teardown();
    hm::Logf("plugin_unload: injection off, hooks left as pass-through");
    return 0;
}
