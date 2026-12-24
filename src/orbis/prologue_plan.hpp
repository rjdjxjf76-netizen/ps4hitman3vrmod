#pragma once

// Decides, BEFORE anything is written, how a function whose bytes we can read can be hooked.
//
//   X64        The GoldHEN SDK's Detour: a 14-byte absolute jump. The SDK copies the overwritten instructions into
//              a stub byte for byte, so it is only used when none of them depends on its own address.
//   Near       Our own hook for everything else (BuildNearHook): a 5-byte jump to a page allocated close to the
//              function, and a stub whose relative branches, calls and RIP-relative operands are re-aimed.
//   Forwarder  Seen on a console (build-13 log): the libScePad exports are `xor r32,r32 ; jmp rel32 ; nop...`,
//              which zero one extra argument and tail-call the real function. The hook calls that function itself
//              with the argument set to 0.
//
// Instruction lengths come from the SDK's own HDE64 disassembler.
//
// The SDK's x32 mode is not used (commit bcea3c7ef01dac6d7f9f49ebf9e90fe66d86f5f7, source/Detour.c): it jumps to a
// malloc'd trampoline through a 32-bit offset that is cut off silently when the heap is more than 2 GiB from the
// library, which is the usual case for a system library.

#include <cstddef>
#include <cstdint>

namespace hm::orbis {

enum class HookMode {
    None,
    X64,
    Near,       // BuildNearHook + WriteNearPatch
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
    std::size_t stolen = 0;           // bytes moved away from the function (X64, Forwarder: overwritten)
    std::uint64_t forwardTarget = 0;  // Forwarder only: the function the export jumps to
    int zeroedArg = -1;               // Forwarder only: index (0-based) of the integer argument the export sets to 0
    const char* reason = "";          // for None: why; otherwise a short note
};

[[nodiscard]] HookChoice ChooseHook(std::uint64_t function, const CodeReader& reader);

inline constexpr std::size_t kNearPageBytes = 64;   // what BuildNearHook fills at the start of the new page
inline constexpr std::size_t kNearStubOffset = 16;  // where in it the callable original starts

struct NearHook {
    bool ok = false;
    std::size_t stolen = 0;
    std::uint8_t page[kNearPageBytes] = {};  // a jump to the hook, then the moved instructions and a jump back
    std::uint8_t patch[5] = {};              // jmp rel32 to the start of the page, for the function's first bytes
    const char* reason = "";
};

// `code` is the first kPlanWindow bytes of `function`; `page` is where NearHook::page will be copied to.
[[nodiscard]] NearHook BuildNearHook(const std::uint8_t* code, std::uint64_t function, std::uint64_t page,
                                     std::uint64_t hook);

// Writes the 5-byte jump over a function, as one 8-byte store when the function is 8-byte aligned.
void WriteNearPatch(std::uint8_t* code, const std::uint8_t (&patch)[5]);

// Replaces the first 14 bytes of a forwarder with `jmp qword [rip+0]` + `hook`, as ONE atomic 16-byte store, so a
// thread calling the function sees either the old forwarder or the whole new jump. `code` must be 16-byte aligned
// and writable. Returns false (nothing written) if it is unaligned or changed underneath us.
[[nodiscard]] bool WriteForwarderPatch(std::uint8_t* code, std::uint64_t hook);

}  // namespace hm::orbis
