#pragma once

#include <cstddef>
#include <cstdint>

namespace hm::orbis {

inline constexpr const char* kLogPath = "/data/GoldHEN/hitman3_move.log";
inline constexpr const char* kLogPathFallback = "/data/hitman3_move.log";  // used only when kLogPath cannot be opened

// Appends one line plus a newline to kLogPath (kLogPathFallback if that cannot be opened; one notification if
// neither can) and echoes it to the kernel log (printf). Opens and closes the file
// each call, so keep it off the per-frame path.
void AppendLogLine(const char* line);

// Monotonic microseconds.
[[nodiscard]] std::uint64_t NowMicroseconds();

}  // namespace hm::orbis
