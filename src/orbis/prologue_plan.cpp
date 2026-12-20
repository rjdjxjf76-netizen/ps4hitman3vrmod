#include "prologue_plan.hpp"

#include "HDE64.h"

namespace hm::orbis {

namespace {

constexpr std::size_t kNeedX64 = 14;  // sizeof(Detour::JumpInstructions64)
constexpr std::size_t kNeedX32 = 5;   // sizeof(Detour::JumpInstructions32)

struct Region {
    bool ok = false;
    std::size_t length = 0;
    const char* why = "";
};

// Instructions after which execution does not simply continue into the next byte.
bool EndsFlow(const hde64s& hs) {
    switch (hs.opcode) {
        case 0xC3: case 0xC2: case 0xCB: case 0xCA: case 0xCF:  // ret, retf, iret
        case 0xCC: case 0xF4:                                    // int3, hlt
            return true;
        case 0x0F:
            return hs.opcode2 == 0x0B;  // ud2
        case 0xFF:
            return (hs.flags & F_MODRM) != 0 && (hs.modrm_reg == 4 || hs.modrm_reg == 5);  // indirect jmp
        default:
            return false;
    }
}

// Walks whole instructions until at least `need` bytes are covered, rejecting anything position dependent.
Region WalkRegion(const std::uint8_t* code, std::size_t need) {
    std::size_t offset = 0;
    while (offset < need) {
        hde64s hs;
        const unsigned length = hde64_disasm(code + offset, &hs);
        if ((hs.flags & F_ERROR) != 0 || length == 0) return {false, 0, "undecodable instruction in the prologue"};
        if ((hs.flags & F_RELATIVE) != 0) return {false, 0, "relative branch or call in the overwritten bytes"};
        if ((hs.flags & F_MODRM) != 0 && hs.modrm_mod == 0 && hs.modrm_rm == 5) {
            return {false, 0, "RIP-relative operand in the overwritten bytes"};
        }
        offset += length;
        if (EndsFlow(hs) && offset < need) return {false, 0, "function ends before the overwritten region does"};
    }
    return {true, offset, ""};
}

bool ReadWindow(const CodeReader& reader, std::uint64_t address, std::uint8_t (&out)[kPlanWindow]) {
    return reader.read != nullptr && reader.read(reader.context, address, out, kPlanWindow);
}

HookChoice Fail(const char* reason) {
    HookChoice c;
    c.reason = reason;
    return c;
}

HookChoice PlanX64(std::uint64_t function, const CodeReader& reader) {
    std::uint8_t window[kPlanWindow];
    if (!ReadWindow(reader, function, window)) return Fail("cannot read the function's code");
    const Region r = WalkRegion(window, kNeedX64);
    if (!r.ok) return Fail(r.why);
    HookChoice c;
    c.mode = HookMode::X64;
    c.stolen = r.length;
    c.reason = "ok";
    return c;
}

}  // namespace

HookChoice ChooseHook(std::uint64_t function, const CodeReader& reader) {
    if (function == 0) return Fail("null function address");

    const HookChoice x64 = PlanX64(function, reader);
    if (x64.mode == HookMode::X64) return x64;

    std::uint8_t window[kPlanWindow];
    if (!ReadWindow(reader, function, window)) return Fail("cannot read the function's code");

    if (window[0] == 0xE9) {
        // The SDK follows this jump and hooks the destination in x64 mode.
        std::int32_t rel = 0;
        for (int i = 0; i < 4; ++i) rel |= static_cast<std::int32_t>(static_cast<std::uint32_t>(window[1 + i]) << (8 * i));
        if (rel < 0) return Fail("leading backward jmp: this SDK revision computes the chained target wrongly");
        const std::uint64_t target = function + 5 + static_cast<std::uint64_t>(static_cast<std::uint32_t>(rel));
        const HookChoice chained = PlanX64(target, reader);
        if (chained.mode != HookMode::X64) return Fail(chained.reason);
        HookChoice c;
        c.mode = HookMode::X32;  // the SDK is asked for x32 and switches itself
        c.chained = true;
        c.chainTarget = target;
        c.reason = "chained through an existing jmp";
        return c;
    }

    const Region r = WalkRegion(window, kNeedX32);
    if (!r.ok) {
        // Report the x64 reason too, since it is the first thing a reader of the log will ask about.
        return Fail(r.why);
    }
    HookChoice c;
    c.mode = HookMode::X32;
    c.stolen = r.length;
    c.reason = "ok";
    return c;
}

}  // namespace hm::orbis
