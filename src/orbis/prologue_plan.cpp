#include "prologue_plan.hpp"

#include <cstring>

#include "HDE64.h"

namespace hm::orbis {

namespace {

constexpr std::size_t kNeedX64 = 14;  // sizeof(Detour::JumpInstructions64)
constexpr std::size_t kNeedX32 = 5;   // sizeof(Detour::JumpInstructions32)
constexpr std::size_t kForwarderCode = 7;  // xor r32,r32 (2 bytes) + jmp rel32 (5 bytes)
constexpr std::int64_t kForwarderReach = 0x100000;  // the target must be nearby, inside the same small library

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

// Recognizes `xor edx,edx | xor ecx,ecx ; jmp rel32` followed by enough padding for the SDK's 14-byte jump.
// Returns false if the bytes are something else (the caller then plans an ordinary hook).
bool PlanForwarder(std::uint64_t function, const std::uint8_t* code, HookChoice& out) {
    if (code[0] != 0x31 || (code[1] != 0xD2 && code[1] != 0xC9) || code[2] != 0xE9) return false;
    for (std::size_t i = kForwarderCode; i < kNeedX64; ++i) {
        // Anything but padding here belongs to someone else and must not be overwritten.
        if (code[i] != 0x90 && code[i] != 0xCC) {
            out = Fail("forwarder without enough padding after its jump");
            return true;
        }
    }
    std::uint32_t raw = 0;
    for (int i = 0; i < 4; ++i) raw |= static_cast<std::uint32_t>(code[3 + i]) << (8 * i);
    const std::int64_t rel = static_cast<std::int32_t>(raw);
    const std::int64_t distance = static_cast<std::int64_t>(kForwarderCode) + rel;  // target - function
    if (distance > kForwarderReach || distance < -kForwarderReach ||
        (distance >= 0 && distance < static_cast<std::int64_t>(kNeedX64))) {
        out = Fail("forwarder jump target is implausible");
        return true;
    }
    out = HookChoice{};
    out.mode = HookMode::Forwarder;
    out.stolen = kNeedX64;
    out.forwardTarget = function + static_cast<std::uint64_t>(distance);
    out.zeroedArg = code[1] == 0xD2 ? 2 : 3;  // edx is the third argument, ecx the fourth
    out.reason = "forwarder";
    return true;
}

}  // namespace

HookChoice ChooseHook(std::uint64_t function, const CodeReader& reader) {
    if (function == 0) return Fail("null function address");

    {
        std::uint8_t head[kPlanWindow];
        HookChoice forwarder;
        if (ReadWindow(reader, function, head) && PlanForwarder(function, head, forwarder)) return forwarder;
    }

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

bool WriteForwarderPatch(std::uint8_t* code, std::uint64_t hook) {
    if (code == nullptr || hook == 0 || (reinterpret_cast<std::uintptr_t>(code) & 15u) != 0) return false;
#if defined(__GNUC__) && defined(__x86_64__)
    std::uint8_t before[16];
    std::memcpy(before, code, sizeof(before));
    std::uint8_t after[16];
    std::memcpy(after, before, sizeof(after));  // bytes 14 and 15 stay as they were
    after[0] = 0xFF;
    after[1] = 0x25;
    for (int i = 2; i < 6; ++i) after[i] = 0;
    std::memcpy(after + 6, &hook, sizeof(hook));

    std::uint64_t expectedLow, expectedHigh, newLow, newHigh;
    std::memcpy(&expectedLow, before, 8);
    std::memcpy(&expectedHigh, before + 8, 8);
    std::memcpy(&newLow, after, 8);
    std::memcpy(&newHigh, after + 8, 8);
    unsigned char swapped = 0;
    __asm__ __volatile__("lock cmpxchg16b %1\n\tsete %0"
                         : "=q"(swapped), "+m"(*reinterpret_cast<unsigned __int128*>(code)), "+a"(expectedLow),
                           "+d"(expectedHigh)
                         : "b"(newLow), "c"(newHigh)
                         : "cc", "memory");
    return swapped != 0;
#else
    return false;
#endif
}

}  // namespace hm::orbis
