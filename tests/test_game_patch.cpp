#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

#include "game_patch.hpp"
#include "resolution_table.hpp"
#include "test_framework.hpp"

using namespace hm;

namespace {

constexpr std::uint64_t kBase = 0x400000;

class FakeMemory final : public PatchMemory {
public:
    std::vector<std::uint8_t> bytes = std::vector<std::uint8_t>(0x100, 0x90);
    bool protect = true;
    int writes = 0;

    bool MakeWritable(std::uint64_t, std::size_t) override { return protect; }
    void Read(std::uint64_t address, std::uint8_t* out, std::size_t length) override {
        std::memcpy(out, bytes.data() + (address - kBase), length);
    }
    void Write(std::uint64_t address, const std::uint8_t* in, std::size_t length) override {
        ++writes;
        std::memcpy(bytes.data() + (address - kBase), in, length);
    }
};

GameImage Image() {
    GameImage image;
    image.fingerprint[0] = 0xAB;
    image.segments[0] = {kBase, 0x100, 5};
    image.segmentCount = 1;
    return image;
}

GameBuild Build(const BytePatch* patches, std::size_t count) {
    GameBuild b{"test", {}, 0x100, patches, count};
    b.fingerprint[0] = 0xAB;
    return b;
}

// Memory is a buffer; blocks listed in `blocked` fail until made readable, those in `dead` always fail.
class FakeSink final : public CaptureSink {
public:
    std::vector<std::uint8_t> memory;
    std::vector<std::uint8_t> file;
    std::vector<std::uint64_t> blocked;
    std::vector<std::uint64_t> dead;
    bool diskFull = false;

    bool WriteFrom(std::uint64_t offset, std::uint64_t address, std::size_t length) override {
        const std::uint64_t at = address - kBase;
        if (diskFull || Has(blocked, at) || Has(dead, at)) return false;
        Grow(offset + length);
        std::copy_n(memory.begin() + static_cast<std::ptrdiff_t>(at), length,
                    file.begin() + static_cast<std::ptrdiff_t>(offset));
        return true;
    }
    bool MakeReadable(std::uint64_t address, std::size_t) override {
        blocked.erase(std::remove(blocked.begin(), blocked.end(), address - kBase), blocked.end());
        return true;
    }
    bool WriteZeros(std::uint64_t offset, std::size_t length) override {
        if (diskFull) return false;
        Grow(offset + length);
        std::fill_n(file.begin() + static_cast<std::ptrdiff_t>(offset), length, std::uint8_t{0});
        return true;
    }

private:
    static bool Has(const std::vector<std::uint64_t>& v, std::uint64_t x) {
        return std::find(v.begin(), v.end(), x) != v.end();
    }
    void Grow(std::uint64_t size) {
        if (file.size() < size) file.resize(static_cast<std::size_t>(size), 0xEE);
    }
};

}  // namespace

TEST(patch_build_needs_the_same_fingerprint_and_code_size) {
    const GameBuild b = Build(nullptr, 0);
    GameImage image = Image();
    CHECK(FindBuild(&b, 1, image) == &b);
    CHECK(FindBuild(nullptr, 0, image) == nullptr);
    image.fingerprint[19] = 1;
    CHECK(FindBuild(&b, 1, image) == nullptr);
    image = Image();
    image.segments[0].size = 0x101;
    CHECK(FindBuild(&b, 1, image) == nullptr);
}

TEST(patch_writes_every_change_when_all_bytes_match) {
    const BytePatch patches[] = {{0x10, 2, {0x90, 0x90}, {0x11, 0x22}}, {0xFE, 2, {0x90, 0x90}, {0x33, 0x44}}};
    FakeMemory memory;
    CHECK(ApplyPatches(Build(patches, 2), Image(), memory) == PatchResult::Applied);
    CHECK(memory.bytes[0x10] == 0x11 && memory.bytes[0x11] == 0x22 && memory.bytes[0xFF] == 0x44);
}

TEST(patch_table_bytes_are_the_scales_it_names) {
    for (std::size_t i = 0; i < kResolutionBuildCount; ++i) {
        CHECK(kResolutionBuilds[i].patchCount == 1);
        const BytePatch& p = kResolutionBuilds[i].patches[0];
        float before[2], after[2];
        CHECK(p.length == sizeof(before));
        std::memcpy(before, p.expected.data(), sizeof(before));
        std::memcpy(after, p.replacement.data(), sizeof(after));
        CHECK(before[0] == kOriginalScalePs4 && before[1] == kOriginalScalePro);
        CHECK(after[0] == kPatchedScalePs4 && after[1] == kPatchedScalePro);
        CHECK(p.rva + p.length <= kResolutionBuilds[i].codeSize);
    }
}

TEST(patch_writes_nothing_when_any_check_fails) {
    const BytePatch wrong[] = {{0x10, 1, {0x90}, {0x11}}, {0x20, 1, {0x55}, {0x22}}};
    const BytePatch outside[] = {{0x10, 1, {0x90}, {0x11}}, {0xFF, 2, {0x90, 0x90}, {0x22, 0x22}}};
    const BytePatch empty[] = {{0x10, 0, {}, {}}};
    FakeMemory memory;
    CHECK(ApplyPatches(Build(wrong, 2), Image(), memory) == PatchResult::BytesDiffer);
    CHECK(ApplyPatches(Build(outside, 2), Image(), memory) == PatchResult::OutOfRange);
    CHECK(ApplyPatches(Build(empty, 1), Image(), memory) == PatchResult::OutOfRange);
    CHECK(ApplyPatches(Build(nullptr, 0), Image(), memory) == PatchResult::NothingToDo);
    memory.protect = false;
    CHECK(ApplyPatches(Build(wrong, 1), Image(), memory) == PatchResult::ProtectFailed);
    CHECK(memory.writes == 0);
}

TEST(capture_copies_a_segment_and_keeps_offsets_around_unreadable_blocks) {
    const std::uint32_t size = static_cast<std::uint32_t>(3 * kCaptureBlock + 100);
    FakeSink sink;
    sink.memory.assign(size, 0x5A);
    sink.blocked = {kCaptureBlock};   // readable after a protection change
    sink.dead = {2 * kCaptureBlock};  // never readable
    const CaptureResult result = CaptureSegment({kBase, size, 5}, sink);
    CHECK(result.ok);
    CHECK(result.unreadableBlocks == 1);
    CHECK(sink.file.size() == size);
    CHECK(sink.file[kCaptureBlock] == 0x5A);
    CHECK(sink.file[2 * kCaptureBlock] == 0 && sink.file[3 * kCaptureBlock - 1] == 0);
    CHECK(sink.file[3 * kCaptureBlock] == 0x5A && sink.file[size - 1] == 0x5A);
}

TEST(capture_reports_a_file_that_cannot_be_written) {
    FakeSink sink;
    sink.memory.assign(10, 1);
    sink.diskFull = true;
    CHECK(!CaptureSegment({kBase, 10, 5}, sink).ok);
}
