// stdio for files (the same calls the GoldHEN gamepad_helper and afr plugins use) and sceKernelGetProcessTime
// for time (declared in the OpenOrbis <orbis/libkernel.h> as uint64_t sceKernelGetProcessTime(void)).

#include "platform_io.hpp"

#include <orbis/libkernel.h>

#include <cstdio>

namespace hm::orbis {

bool ReadTextFile(const char* path, char* buffer, std::size_t capacity, std::size_t& length) {
    length = 0;
    if (buffer == nullptr || capacity == 0) return false;
    buffer[0] = '\0';

    std::FILE* file = std::fopen(path, "rb");
    if (file == nullptr) return false;

    const std::size_t room = capacity - 1;
    std::size_t total = 0;
    bool ok = true;
    while (total < room) {
        const std::size_t got = std::fread(buffer + total, 1, room - total, file);
        total += got;
        if (got == 0) {
            ok = std::ferror(file) == 0;
            break;
        }
    }
    if (ok && total == room && std::fgetc(file) != EOF) ok = false;  // file is larger than the buffer
    std::fclose(file);

    if (!ok) {
        buffer[0] = '\0';
        return false;
    }
    buffer[total] = '\0';
    length = total;
    return true;
}

void AppendLogLine(const char* line) {
    if (std::FILE* file = std::fopen(kLogPath, "a")) {
        std::fputs(line, file);
        std::fputc('\n', file);
        std::fclose(file);
    }
    std::printf("[hitman3_move] %s\n", line);
}

std::uint64_t NowMicroseconds() { return sceKernelGetProcessTime(); }

}  // namespace hm::orbis
