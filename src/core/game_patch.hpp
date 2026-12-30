#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

// Byte patches to the game itself (the render resolution), and copying its loaded code out so the addresses for those
// patches can be found. No SDK here: memory and files are reached through the two small interfaces below.

namespace hm {

inline constexpr std::size_t kMaxPatchBytes = 16;
inline constexpr std::size_t kFingerprintBytes = 20;
inline constexpr std::size_t kMaxSegments = 4;
inline constexpr std::size_t kCaptureBlock = 64 * 1024;

struct ImageSegment {
    std::uint64_t address = 0;  // runtime virtual address
    std::uint32_t size = 0;
    std::int32_t prot = 0;
};

// One loaded module as the kernel describes it.
struct GameImage {
    std::array<std::uint8_t, kFingerprintBytes> fingerprint{};
    std::array<ImageSegment, kMaxSegments> segments{};
    std::size_t segmentCount = 0;
};

struct BytePatch {
    std::uint64_t rva;  // runtime offset from the start of segment 0, not a file offset
    std::uint8_t length;
    std::array<std::uint8_t, kMaxPatchBytes> expected;
    std::array<std::uint8_t, kMaxPatchBytes> replacement;
};

// The patches for one build of the game. A build is recognised by the module fingerprint and the size of segment 0.
struct GameBuild {
    const char* label;  // for the log, for example the title id and version
    std::array<std::uint8_t, kFingerprintBytes> fingerprint;
    std::uint32_t codeSize;
    const BytePatch* patches;
    std::size_t patchCount;
};

[[nodiscard]] const GameBuild* FindBuild(const GameBuild* builds, std::size_t count, const GameImage& image);

class PatchMemory {
public:
    virtual bool MakeWritable(std::uint64_t address, std::size_t length) = 0;
    virtual void Read(std::uint64_t address, std::uint8_t* out, std::size_t length) = 0;
    virtual void Write(std::uint64_t address, const std::uint8_t* in, std::size_t length) = 0;

protected:
    ~PatchMemory() = default;
};

enum class PatchResult { Applied, NothingToDo, OutOfRange, ProtectFailed, BytesDiffer };

// All or nothing: every patch is range checked, made writable and compared with its expected bytes before the first
// one is written.
PatchResult ApplyPatches(const GameBuild& build, const GameImage& image, PatchMemory& memory);

class CaptureSink {
public:
    // Writes `length` bytes of memory at `address` into the file at `offset`. True only when all of it was written.
    virtual bool WriteFrom(std::uint64_t offset, std::uint64_t address, std::size_t length) = 0;
    virtual bool MakeReadable(std::uint64_t address, std::size_t length) = 0;
    virtual bool WriteZeros(std::uint64_t offset, std::size_t length) = 0;

protected:
    ~CaptureSink() = default;
};

struct CaptureResult {
    bool ok = true;                      // false: the file could not be written
    std::uint32_t unreadableBlocks = 0;  // filled with zeros in the file
};

// Copies one segment in blocks of kCaptureBlock. A block that cannot be read becomes zeros, so file offsets stay
// equal to offsets inside the segment.
CaptureResult CaptureSegment(const ImageSegment& segment, CaptureSink& sink);

}  // namespace hm
