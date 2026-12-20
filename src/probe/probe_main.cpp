// hitman3_probe: the smallest possible GoldHEN plugin, built with the same toolchain, flags and link recipe as
// hitman3_move. It does three things in plugin_load and nothing else: shows a notification, appends a line to
// /data/GoldHEN/hitman3_probe.log, returns 0. No hooks, no Move, no config, no threads.
//
// Purpose: if the game crashes with this one loaded, the crash is not caused by hitman3_move's logic (it is the
// file format / loading path, GoldHEN's plugin loading for this title, or the game itself). If the game runs and
// the notification shows, the build and loading path are fine and the cause is inside hitman3_move.

#include <cstdint>
#include <cstdio>

#include "notify.hpp"

#ifndef attr_public
#define attr_public __attribute__((visibility("default")))
#endif
#ifndef attr_module_hidden
#define attr_module_hidden __attribute__((weak)) __attribute__((visibility("hidden")))
#endif

extern "C" {
attr_public const char* g_pluginName = "hitman3_probe";
attr_public const char* g_pluginDesc = "Does nothing but say hello (crash bisect for hitman3_move)";
attr_public const char* g_pluginAuth = "hitman3-move";
attr_public std::uint32_t g_pluginVersion = 0x00000100;

std::int32_t attr_public plugin_load(std::int32_t argc, const char* argv[]);
std::int32_t attr_public plugin_unload(std::int32_t argc, const char* argv[]);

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

std::int32_t attr_public plugin_load(std::int32_t argc, const char* argv[]) {
    (void)argc;
    (void)argv;
    hm::orbis::Notify("hitman3_probe: plugin_load ran");
    if (std::FILE* file = std::fopen("/data/GoldHEN/hitman3_probe.log", "a")) {
        std::fputs("hitman3_probe: plugin_load ran\n", file);
        std::fclose(file);
    }
    return 0;
}

std::int32_t attr_public plugin_unload(std::int32_t argc, const char* argv[]) {
    (void)argc;
    (void)argv;
    return 0;
}
