#include "log.hpp"

#include <atomic>
#include <cstdarg>
#include <cstdio>

namespace hm {

namespace {
std::atomic<LogSink> g_sink{nullptr};
}

void SetLogSink(LogSink sink) { g_sink.store(sink, std::memory_order_release); }

void Logf(const char* fmt, ...) {
    const LogSink sink = g_sink.load(std::memory_order_acquire);
    if (sink == nullptr) return;

    char buffer[256];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(buffer, sizeof(buffer), fmt, args);
    va_end(args);
    sink(buffer);
}

}  // namespace hm
