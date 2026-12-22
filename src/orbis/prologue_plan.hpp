#pragma once

// Decides, BEFORE anything is written, whether the GoldHEN SDK's Detour can hook a function whose bytes we can
// read, and in which mode. The SDK copies the overwritten instructions into a stub byte for byte, so any
// instruction in that range that depends on its own address (relative branch or call, RIP-relative operand)
// would run wrongly from the stub. The SDK does not check this; this file does, using the SDK's own HDE64
// disassembler so both sides agree on instruction lengths.
//
// One exception, seen on a console (build-13 log): the libScePad exports scePadReadState and scePadRead are
// forwarders, `xor r32,r32 ; jmp rel32 ; nop...`, which zero one extra argument and tail-call the real function.
// Their jump cannot be relocated, but it does not have to be: the hook calls the jump target itself with that
// argument set to 0. See HookMode::Forwarder.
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

enum class HookMode {
    None,
    X64,
    X32,
    Forwarder,  // patch with WriteForwarderPatch and call `forwardTarget` as the original (no SDK Detour)
};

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
    std::uint64_t forwardTarget = 0;  // Forwarder only: the function the export jumps to
    int zeroedArg = -1;               // Forwarder only: index (0-based) of the integer argument the export sets to 0
    const char* reason = "";          // for None: why; otherwise a short note
};

[[nodiscard]] HookChoice ChooseHook(std::uint64_t function, const CodeReader& reader);

// Replaces the first 14 bytes of a forwarder with `jmp qword [rip+0]` + `hook`, as ONE atomic 16-byte store, so a
// thread calling the function sees either the old forwarder or the whole new jump. `code` must be 16-byte aligned
// and writable. Returns false (nothing written) if it is unaligned or changed underneath us.
[[nodiscard]] bool WriteForwarderPatch(std::uint8_t* code, std::uint64_t hook);

}  // namespace hm::orbis
