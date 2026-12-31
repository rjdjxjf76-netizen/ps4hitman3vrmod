// Module list, fingerprint and segments come from the kernel. The addresses of a few video and headset functions are
// written into info.txt next to the dump: the game's import table holds those addresses, which is how their callers
// are found in the saved code. Nothing here has run on a console.

#include "game_image.hpp"

#include <orbis/libkernel.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "GoldHEN.h"
#include "Syscall.h"

#include "game_patch.hpp"
#include "log.hpp"
#include "resolution_table.hpp"

namespace hm::orbis {

namespace {

constexpr std::size_t kMaxModules = 1024;  // see plugin_main.cpp
constexpr std::size_t kMaxSavedModules = 16;
constexpr std::int32_t kOpenReadOnly = 0x0000;
constexpr std::int32_t kOpenWriteOnly = 0x0001;
constexpr std::int32_t kOpenCreate = 0x0200;
constexpr std::int32_t kOpenTruncate = 0x0400;
constexpr std::int32_t kSeekSet = 0;
constexpr std::int32_t kMode = 0777;

std::uint8_t g_zeros[kCaptureBlock];  // never written: stays zero, and in .bss it adds nothing to the file

struct Module {
    char name[64];
    GameImage image;
};

bool ReadModule(OrbisKernelModule handle, Module& out) {
    OrbisKernelModuleInfo info;
    std::memset(&info, 0, sizeof(info));
    info.size = sizeof(info);
    if (sceKernelGetModuleInfo(handle, &info) != 0) return false;
    info.name[sizeof(info.name) - 1] = '\0';
    std::snprintf(out.name, sizeof(out.name), "%.63s", info.name);
    out.image = GameImage{};
    std::memcpy(out.image.fingerprint.data(), info.fingerprint, kFingerprintBytes);
    const std::size_t count = info.segmentCount < kMaxSegments ? info.segmentCount : kMaxSegments;
    for (std::size_t i = 0; i < count; ++i) {
        out.image.segments[i] = {reinterpret_cast<std::uint64_t>(info.segmentInfo[i].address), info.segmentInfo[i].size,
                                 info.segmentInfo[i].prot};
    }
    out.image.segmentCount = count;
    return true;
}

std::size_t ListModules(Module* out, std::size_t capacity) {
    OrbisKernelModule handles[kMaxModules];
    std::size_t count = 0;
    if (sceKernelGetModuleList(handles, kMaxModules, &count) != 0) return 0;
    if (count > kMaxModules) count = kMaxModules;
    std::size_t used = 0;
    for (std::size_t i = 0; i < count && used < capacity; ++i) {
        if (ReadModule(handles[i], out[used])) ++used;
    }
    return used;
}

// One module at a time: this also runs inside plugin_load, on a thread whose stack size is not known.
bool FindGame(Module& out) {
    OrbisKernelModule handles[kMaxModules];
    std::size_t count = 0;
    if (sceKernelGetModuleList(handles, kMaxModules, &count) != 0) return false;
    if (count > kMaxModules) count = kMaxModules;
    for (std::size_t i = 0; i < count; ++i) {
        if (ReadModule(handles[i], out) && std::strcmp(out.name, "eboot.bin") == 0 && out.image.segmentCount > 0) {
            return true;
        }
    }
    return false;
}

class LiveMemory final : public PatchMemory {
public:
    bool MakeWritable(std::uint64_t address, std::size_t length) override {
        return sceKernelMprotect(reinterpret_cast<void*>(address), length, VM_PROT_ALL) == 0;
    }
    void Read(std::uint64_t address, std::uint8_t* out, std::size_t length) override {
        std::memcpy(out, reinterpret_cast<const void*>(address), length);
    }
    void Write(std::uint64_t address, const std::uint8_t* in, std::size_t length) override {
        std::memcpy(reinterpret_cast<void*>(address), in, length);
    }
};

// The kernel does the reading inside sceKernelWrite, so an unreadable page is an error here and not a crash.
class FileSink final : public CaptureSink {
public:
    explicit FileSink(std::int32_t fd) : fd_(fd) {}

    bool WriteFrom(std::uint64_t offset, std::uint64_t address, std::size_t length) override {
        return Put(offset, reinterpret_cast<const void*>(address), length);
    }
    bool MakeReadable(std::uint64_t address, std::size_t length) override {
        return sceKernelMprotect(reinterpret_cast<void*>(address), length, VM_PROT_ALL) == 0;
    }
    bool WriteZeros(std::uint64_t offset, std::size_t length) override { return Put(offset, g_zeros, length); }

private:
    bool Put(std::uint64_t offset, const void* from, std::size_t length) {
        if (sceKernelLseek(fd_, static_cast<off_t>(offset), kSeekSet) != static_cast<off_t>(offset)) return false;
        return static_cast<std::int64_t>(sceKernelWrite(fd_, from, length)) == static_cast<std::int64_t>(length);
    }
    std::int32_t fd_;
};

bool WriteText(std::int32_t fd, const char* text) {
    const std::size_t length = std::strlen(text);
    return static_cast<std::int64_t>(sceKernelWrite(fd, text, length)) == static_cast<std::int64_t>(length);
}

// Names as OpenOrbis declares them in orbis/VideoOut.h and orbis/Hmd.h.
struct Library {
    const char* file;
    const char* functions[8];
};
constexpr Library kLibraries[] = {
    {"libSceVideoOut.sprx", {"sceVideoOutRegisterBuffers", "sceVideoOutSetBufferAttribute", "sceVideoOutOpen"}},
    {"libSceHmd.sprx",
     {"sceHmdReprojectionStart", "sceHmdReprojectionStart2dVr", "sceHmdReprojectionStartMultilayer",
      "sceHmdReprojectionStartMultilayer2", "sceHmdReprojectionStartWideNear", "sceHmdReprojectionSetDisplayBuffers",
      "sceHmdReprojectionAddDisplayBuffer"}},
};

bool WriteImports(std::int32_t fd) {
    const char* const word = sceKernelGetFsSandboxRandomWord();
    if (word == nullptr) return WriteText(fd, "imports: no sandbox word\n");
    char line[256];
    for (const Library& library : kLibraries) {
        char path[256];
        std::snprintf(path, sizeof(path), "/%s/common/lib/%s", word, library.file);
        int module = 0;
        const int ret = sys_dynlib_load_prx(path, &module);
        std::snprintf(line, sizeof(line), "library %s load=0x%x id=%d\n", library.file, static_cast<unsigned>(ret), module);
        if (!WriteText(fd, line)) return false;
        if (ret != 0) continue;
        for (const char* name : library.functions) {
            if (name == nullptr) break;
            std::uint64_t address = 0;
            if (sys_dynlib_dlsym(module, name, &address) != 0) address = 0;
            std::snprintf(line, sizeof(line), "import %s 0x%llx\n", name, static_cast<unsigned long long>(address));
            if (!WriteText(fd, line)) return false;
        }
    }
    return true;
}

}  // namespace

void DescribeGame(char* out, unsigned long size) {
    struct proc_info info;
    std::memset(&info, 0, sizeof(info));
    if (sys_sdk_proc_info(&info) != 0) {
        std::snprintf(out, size, "unknown");
        return;
    }
    info.titleid[sizeof(info.titleid) - 1] = '\0';
    info.version[sizeof(info.version) - 1] = '\0';
    std::snprintf(out, size, "%s %s", info.titleid, info.version);
}

bool ApplyResolutionPatches(PatchResult& result) {
    Module game;
    if (!FindGame(game)) {
        hm::Logf("resolution: eboot.bin is not in the module list");
        return false;
    }
    const GameBuild* const build = FindBuild(kResolutionBuilds, kResolutionBuildCount, game.image);
    if (build == nullptr) {
        hm::Logf("resolution: no patch for this build of the game");
        return false;
    }
    LiveMemory memory;
    result = ApplyPatches(*build, game.image, memory);
    hm::Logf("resolution: %s, result %d (0 = applied)", build->label, static_cast<int>(result));
    return true;
}

bool HaveResolutionPatches() {
    Module game;
    return FindGame(game) && FindBuild(kResolutionBuilds, kResolutionBuildCount, game.image) != nullptr;
}

SaveState GameCodeState() {
    const auto exists = [](const char* name) {
        char path[128];
        std::snprintf(path, sizeof(path), "%s/%s", kDumpFolder, name);
        const std::int32_t fd = sceKernelOpen(path, kOpenReadOnly, 0);
        if (fd < 0) return false;
        (void)sceKernelClose(fd);
        return true;
    };
    if (exists("info.txt")) return SaveState::Saved;
    return exists("info.partial") ? SaveState::Unfinished : SaveState::None;
}

bool SaveGameCode() {
    Module modules[kMaxSavedModules];
    const std::size_t count = ListModules(modules, kMaxSavedModules);
    if (count == 0) {
        hm::Logf("dump: no module list");
        return false;
    }
    (void)sceKernelMkdir(kDumpFolder, kMode);  // fails when it exists already, which is fine

    // info.txt gets its final name only after everything is written, so a cut-off run is repeated.
    char partial[128];
    char final[128];
    std::snprintf(partial, sizeof(partial), "%s/info.partial", kDumpFolder);
    std::snprintf(final, sizeof(final), "%s/info.txt", kDumpFolder);
    const std::int32_t info = sceKernelOpen(partial, kOpenWriteOnly | kOpenCreate | kOpenTruncate, kMode);
    if (info < 0) {
        hm::Logf("dump: cannot create %s (0x%x)", partial, static_cast<unsigned>(info));
        return false;
    }

    char game[48];
    DescribeGame(game, sizeof(game));
    char line[256];
    std::snprintf(line, sizeof(line), "game %s\n", game);
    bool ok = WriteText(info, line) && WriteImports(info);

    for (std::size_t m = 0; ok && m < count; ++m) {
        const Module& module = modules[m];
        char print[kFingerprintBytes * 2 + 1] = {};
        for (std::size_t i = 0; i < kFingerprintBytes; ++i) {
            std::snprintf(print + i * 2, 3, "%02x", static_cast<unsigned>(module.image.fingerprint[i]));
        }
        std::snprintf(line, sizeof(line), "module %zu %s fingerprint %s\n", m, module.name, print);
        ok = WriteText(info, line);
        for (std::size_t s = 0; ok && s < module.image.segmentCount; ++s) {
            const ImageSegment& segment = module.image.segments[s];
            if (segment.address == 0 || segment.size == 0) continue;
            char path[128];
            std::snprintf(path, sizeof(path), "%s/m%zu_s%zu.bin", kDumpFolder, m, s);
            const std::int32_t fd = sceKernelOpen(path, kOpenWriteOnly | kOpenCreate | kOpenTruncate, kMode);
            if (fd < 0) {
                hm::Logf("dump: cannot create %s (0x%x)", path, static_cast<unsigned>(fd));
                ok = false;
                break;
            }
            FileSink sink(fd);
            const CaptureResult result = CaptureSegment(segment, sink);
            (void)sceKernelClose(fd);
            std::snprintf(line, sizeof(line), "segment m%zu_s%zu address 0x%llx size 0x%x prot %d unreadable %u\n", m, s,
                          static_cast<unsigned long long>(segment.address), static_cast<unsigned>(segment.size),
                          static_cast<int>(segment.prot), static_cast<unsigned>(result.unreadableBlocks));
            hm::Logf("dump: %s", line);
            ok = result.ok && WriteText(info, line);
        }
    }
    (void)sceKernelClose(info);
    if (!ok) {
        hm::Logf("dump: failed (is there enough free space?)");
        return false;
    }
    const int renamed = sceKernelRename(partial, final);
    if (renamed != 0) hm::Logf("dump: cannot rename info.partial (0x%x)", static_cast<unsigned>(renamed));
    return renamed == 0;
}

}  // namespace hm::orbis
