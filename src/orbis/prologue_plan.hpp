#pragma once

// Decides, BEFORE anything is written, whether the GoldHEN SDK's Detour can hook a function whose bytes we can
// read, and in which mode. The SDK copies the overwritten instructions into a stub byte for byte, so any
// instruction in that range that depends on its own address (relative branch or call, RIP-relative operand)
// would run wrongly from the stub. The SDK does not check this; this file does, using the SDK's own HDE64
// disassembler so both sides agree on instruction lengths.
//
// Behaviours of the SDK revision this was written against (GoldHEN_Plugins_SDK commit
// bcea3c7ef01dac6d7f9f49ebf9e90fe66d86f5f7, source/Detour.c) that the rules below mirror:
//   - DetourMode_x64 overwrites >= 14 bytes (whole instructions) with an absolute jump. If the function is
//     shorter it overwrites its neighbour.
//   - DetourMode_x32 overwrites >= 5 bytes and jumps to a malloc'd trampoline through jmp rel32. The 32-bit
//     offset is truncated silently when the trampoline is more than 2 GiB away (pad_hooks.cpp checks this
//     after the fact).
//   - x32 special case: if the first byte is 0xE9 the SDK treats the function as already hooked, follows the
//     jump and hooks the destination in x64 mode instead. It computes the destination with a zero-extended
//     32-bit offset, which is only right for forward jumps.

#include <cstddef>
#include <cstdint>

namespace hm::orbis {

enum class HookMode { None, X64, X32 };

// Bytes readable at an address that the planner may look at.
inline constexpr std::size_t kPlanWindow = 32;

// Reads `count` bytes of code at `address`. false = cannot read.
struct CodeReader {
    void* context;
    bool (*read)(void* context, std::uint64_t address, std::uint8_t* out, std::size_t count);
};

struct HookChoice {
    HookMode mode = HookMode::None;
    std::size_t stolen = 0;           // bytes the SDK will overwrite at the function (0 when chained or None)
    bool chained = false;             // x32 only: the SDK will follow a leading jmp rel32 to `chainTarget`
    std::uint64_t chainTarget = 0;    // valid when chained
    const char* reason = "";          // for None: why; otherwise a short note
};

[[nodiscard]] HookChoice ChooseHook(std::uint64_t function, const CodeReader& reader);

}  // namespace hm::orbis
