#pragma once

namespace hm {

// One line per call, no trailing newline. The sink owns thread safety and destination.
using LogSink = void (*)(const char* line);

void SetLogSink(LogSink sink);

#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 1, 2)))
#endif
void Logf(const char* fmt, ...);

}  // namespace hm
