#include "prologue_plan.hpp"

#include <cstring>

#include "HDE64.h"

namespace hm::orbis {

namespace {

constexpr std::size_t kNeedX64 = 14;  // sizeof(Detour::JumpInstructions64)
constexpr std::size_t kNeedNear = 5;  // jmp rel32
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

// Recognizes `xor esi,esi | xor edx,edx | xor ecx,ecx ; jmp rel32` followed by enough padding for the SDK's 14-byte jump.
// Returns false if the bytes are something else (the caller then plans an ordinary hook).
bool PlanForwarder(std::uint64_t function, const std::uint8_t* code, HookChoice& out) {
    if (code[0] != 0x31 || (code[1] != 0xF6 && code[1] != 0xD2 && code[1] != 0xC9) || code[2] != 0xE9) return false;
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
    out.zeroedArg = code[1] == 0xF6 ? 1 : code[1] == 0xD2 ? 2 : 3;  // esi is the second argument, edx, ecx
    out.reason = "forwarder";
    return true;
}

}  // namespace

HookChoice ChooseHook(std::uint64_t function, const CodeReader& reader) {
    if (function == 0) return Fail("null function address");

    std::uint8_t window[kPlanWindow];
    if (!ReadWindow(reader, function, window)) return Fail("cannot read the function's code");

    HookChoice forwarder;
    if (PlanForwarder(function, window, forwarder) && forwarder.mode == HookMode::Forwarder) return forwarder;

    const HookChoice x64 = PlanX64(function, reader);
    if (x64.mode == HookMode::X64) return x64;

    // A stand-in page right next to the function: the real one is checked again when it has been allocated.
    const NearHook near = BuildNearHook(window, function, function + 0x10000, function);
    if (!near.ok) return Fail(near.reason);
    HookChoice c;
    c.mode = HookMode::Near;
    c.stolen = near.stolen;
    c.reason = x64.reason;
    return c;
}

NearHook BuildNearHook(const std::uint8_t* code, std::uint64_t function, std::uint64_t page, std::uint64_t hook) {
    NearHook n;
    const std::uint64_t stub = page + kNearStubOffset;
    std::uint8_t* const out = n.page + kNearStubOffset;
    const auto fail = [&n](const char* why) {
        n.reason = why;
        return n;
    };

    std::size_t offset = 0;
    bool ended = false;
    while (offset < kNeedNear) {
        if (ended) return fail("function ends before the overwritten region does");
        hde64s hs;
        const unsigned length = hde64_disasm(code + offset, &hs);
        if ((hs.flags & F_ERROR) != 0 || length == 0) return fail("undecodable instruction in the prologue");
        std::memcpy(out + offset, code + offset, length);

        const std::size_t immediate = ((hs.flags & F_IMM8) != 0 ? 1u : 0u) + ((hs.flags & F_IMM16) != 0 ? 2u : 0u) +
                                      ((hs.flags & F_IMM32) != 0 ? 4u : 0u) + ((hs.flags & F_IMM64) != 0 ? 8u : 0u);
        std::size_t field = 0;  // where in the instruction a 32-bit distance sits (0 = it has none)
        if ((hs.flags & F_RELATIVE) != 0) {
            if ((hs.flags & F_IMM32) == 0) return fail("short relative branch in the overwritten bytes");
            field = length - 4;
        } else if ((hs.flags & F_MODRM) != 0 && hs.modrm_mod == 0 && hs.modrm_rm == 5) {
            if ((hs.flags & F_PREFIX_67) != 0) return fail("32-bit addressing in the overwritten bytes");
            field = length - immediate - 4;
        }
        if (field != 0) {
            std::int32_t distance = 0;
            std::memcpy(&distance, code + offset + field, 4);
            if ((hs.flags & F_RELATIVE) != 0) {
                const std::int64_t end = static_cast<std::int64_t>(offset + length);
                const std::int64_t lands = end + distance;  // from the start of the function
                const std::int64_t replaced = end > static_cast<std::int64_t>(kNeedNear) ? end : kNeedNear;
                if (lands >= 0 && lands < replaced) return fail("branch into the overwritten bytes");
            }
            // Counted from the end of the instruction, which sits at the same offset in the stub as in the function.
            const std::int64_t moved = static_cast<std::int64_t>(distance) + static_cast<std::int64_t>(function - stub);
            if (moved > INT32_MAX || moved < INT32_MIN) return fail("the new page is too far from what the code uses");
            const std::int32_t narrow = static_cast<std::int32_t>(moved);
            std::memcpy(out + offset + field, &narrow, 4);
        }
        ended = EndsFlow(hs) || hs.opcode == 0xE9;
        offset += length;
    }

    const auto absoluteJump = [](std::uint8_t* at, std::uint64_t to) {
        const std::uint8_t op[6] = {0xFF, 0x25, 0, 0, 0, 0};  // jmp qword [rip+0]
        std::memcpy(at, op, sizeof(op));
        std::memcpy(at + sizeof(op), &to, sizeof(to));
    };
    absoluteJump(n.page, hook);
    absoluteJump(out + offset, function + offset);

    const std::int64_t reach = static_cast<std::int64_t>(page - (function + kNeedNear));
    if (reach > INT32_MAX || reach < INT32_MIN) return fail("the new page is out of reach of a 5-byte jump");
    const std::int32_t narrow = static_cast<std::int32_t>(reach);
    n.patch[0] = 0xE9;
    std::memcpy(n.patch + 1, &narrow, 4);
    n.stolen = offset;
    n.reason = "ok";
    n.ok = true;
    return n;
}

void WriteNearPatch(std::uint8_t* code, const std::uint8_t (&patch)[5]) {
    if ((reinterpret_cast<std::uintptr_t>(code) & 7u) == 0) {
        std::uint64_t word = 0;
        std::memcpy(&word, code, sizeof(word));
        std::memcpy(&word, patch, sizeof(patch));
        __atomic_store_n(reinterpret_cast<std::uint64_t*>(code), word, __ATOMIC_SEQ_CST);
    } else {
        std::memcpy(code, patch, sizeof(patch));
    }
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
