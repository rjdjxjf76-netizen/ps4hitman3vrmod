#pragma once

#include <cstddef>
#include <cstdint>

namespace hm::orbis {

inline constexpr const char* kConfigPath = "/data/GoldHEN/hitman3_move.ini";
inline constexpr const char* kLogPath = "/data/GoldHEN/hitman3_move.log";
inline constexpr const char* kLogPathFallback = "/data/hitman3_move.log";  // used only when kLogPath cannot be opened

// Reads the whole file into `buffer` (NUL terminated, `length` excludes the NUL). false = cannot open, read error,
// or the file does not fit in capacity - 1 bytes; `length` is 0 and buffer[0] is '\0' on failure.
[[nodiscard]] bool ReadTextFile(const char* path, char* buffer, std::size_t capacity, std::size_t& length);

// Appends one line plus a newline to kLogPath (kLogPathFallback if that cannot be opened; one notification if
// neither can) and echoes it to the kernel log (printf). Opens and closes the file
// each call, so keep it off the per-frame path.
void AppendLogLine(const char* line);

// Monotonic microseconds.
[[nodiscard]] std::uint64_t NowMicroseconds();

}  // namespace hm::orbis
