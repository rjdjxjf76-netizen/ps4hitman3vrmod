#include "game_patch.hpp"

#include <cstring>

namespace hm {

const GameBuild* FindBuild(const GameBuild* builds, std::size_t count, const GameImage& image) {
    if (builds == nullptr || image.segmentCount == 0) return nullptr;
    for (std::size_t i = 0; i < count; ++i) {
        if (builds[i].codeSize == image.segments[0].size && builds[i].fingerprint == image.fingerprint) return &builds[i];
    }
    return nullptr;
}

namespace {

bool InsideImage(const GameImage& image, std::uint64_t address, std::size_t length) {
    for (std::size_t i = 0; i < image.segmentCount && i < kMaxSegments; ++i) {
        const ImageSegment& s = image.segments[i];
        if (address >= s.address && length <= s.size && address - s.address <= s.size - length) return true;
    }
    return false;
}

}  // namespace

PatchResult ApplyPatches(const GameBuild& build, const GameImage& image, PatchMemory& memory) {
    if (build.patches == nullptr || build.patchCount == 0) return PatchResult::NothingToDo;
    if (image.segmentCount == 0) return PatchResult::OutOfRange;
    const std::uint64_t base = image.segments[0].address;

    for (std::size_t i = 0; i < build.patchCount; ++i) {
        const BytePatch& p = build.patches[i];
        if (p.length == 0 || p.length > kMaxPatchBytes) return PatchResult::OutOfRange;
        if (p.rva > UINT64_MAX - base || !InsideImage(image, base + p.rva, p.length)) return PatchResult::OutOfRange;
    }
    for (std::size_t i = 0; i < build.patchCount; ++i) {
        const BytePatch& p = build.patches[i];
        if (!memory.MakeWritable(base + p.rva, p.length)) return PatchResult::ProtectFailed;
    }
    for (std::size_t i = 0; i < build.patchCount; ++i) {
        const BytePatch& p = build.patches[i];
        std::array<std::uint8_t, kMaxPatchBytes> now{};
        memory.Read(base + p.rva, now.data(), p.length);
        if (std::memcmp(now.data(), p.expected.data(), p.length) != 0) return PatchResult::BytesDiffer;
    }
    for (std::size_t i = 0; i < build.patchCount; ++i) {
        const BytePatch& p = build.patches[i];
        memory.Write(base + p.rva, p.replacement.data(), p.length);
    }
    return PatchResult::Applied;
}

CaptureResult CaptureSegment(const ImageSegment& segment, CaptureSink& sink) {
    CaptureResult result;
    std::uint64_t offset = 0;
    while (offset < segment.size) {
        const std::uint64_t left = segment.size - offset;
        const std::size_t length = left < kCaptureBlock ? static_cast<std::size_t>(left) : kCaptureBlock;
        const std::uint64_t address = segment.address + offset;
        if (!sink.WriteFrom(offset, address, length) &&
            !(sink.MakeReadable(address, length) && sink.WriteFrom(offset, address, length))) {
            if (!sink.WriteZeros(offset, length)) {
                result.ok = false;
                return result;
            }
            ++result.unreadableBlocks;
        }
        offset += length;
    }
    return result;
}

}  // namespace hm
