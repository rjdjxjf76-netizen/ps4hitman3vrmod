// File access goes through the kernel calls (sceKernelOpen / Read / Write / Close), not stdio: GoldHEN's own plugin
// loader notes (plugin_src/plugin_loader/source/main.c, "Does not work, may not have write access") that fopen for
// writing does not work in a game process while sceKernelOpen does, and that is why the first builds of this plugin
// never produced a log file. Time comes from sceKernelGetProcessTime.

#include "platform_io.hpp"

#include <orbis/libkernel.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "notify.hpp"

namespace hm::orbis {

namespace {

// FreeBSD open flags, the values GoldHEN's loader passes (0x200 | 0x001 for create + write-only).
constexpr std::int32_t kOpenReadOnly = 0x0000;
constexpr std::int32_t kOpenWriteOnly = 0x0001;
constexpr std::int32_t kOpenAppend = 0x0008;
constexpr std::int32_t kOpenCreate = 0x0200;
constexpr std::int32_t kNewFileMode = 0777;

// sceKernelRead / sceKernelWrite return size_t: an error shows up as a huge value, so go through a signed type.
std::int64_t Signed(std::size_t value) { return static_cast<std::int64_t>(value); }

bool AppendTo(const char* path, const char* line) {
    const std::int32_t fd = sceKernelOpen(path, kOpenWriteOnly | kOpenCreate | kOpenAppend, kNewFileMode);
    if (fd < 0) return false;

    // One write per line so lines from two threads cannot interleave inside a line.
    char buffer[512];
    const int length = std::snprintf(buffer, sizeof(buffer) - 1, "%s", line);
    std::size_t size = length < 0 ? 0 : (static_cast<std::size_t>(length) < sizeof(buffer) - 1 ? static_cast<std::size_t>(length)
                                                                                                : sizeof(buffer) - 2);
    buffer[size++] = '\n';
    const bool ok = Signed(sceKernelWrite(fd, buffer, size)) == static_cast<std::int64_t>(size);
    (void)sceKernelClose(fd);
    return ok;
}

std::atomic<bool> g_warnedNoLog{false};

}  // namespace

bool ReadTextFile(const char* path, char* buffer, std::size_t capacity, std::size_t& length) {
    length = 0;
    if (buffer == nullptr || capacity == 0) return false;
    buffer[0] = '\0';

    const std::int32_t fd = sceKernelOpen(path, kOpenReadOnly, 0);
    if (fd < 0) return false;

    const std::size_t room = capacity - 1;
    std::size_t total = 0;
    bool ok = true;
    while (total < room) {
        const std::int64_t got = Signed(sceKernelRead(fd, buffer + total, room - total));
        if (got < 0) {
            ok = false;
            break;
        }
        if (got == 0) break;
        total += static_cast<std::size_t>(got);
    }
    if (ok && total == room) {  // is there more than fits?
        char extra = 0;
        if (Signed(sceKernelRead(fd, &extra, 1)) != 0) ok = false;
    }
    (void)sceKernelClose(fd);

    if (!ok) {
        buffer[0] = '\0';
        return false;
    }
    buffer[total] = '\0';
    length = total;
    return true;
}

void AppendLogLine(const char* line) {
    if (!AppendTo(kLogPath, line) && !AppendTo(kLogPathFallback, line) && !g_warnedNoLog.exchange(true)) {
        Notify("hitman3_move: cannot write a log file (/data/GoldHEN/ and /data/ both refused)");
    }
    std::printf("[hitman3_move] %s\n", line);
}

std::uint64_t NowMicroseconds() { return sceKernelGetProcessTime(); }

}  // namespace hm::orbis
