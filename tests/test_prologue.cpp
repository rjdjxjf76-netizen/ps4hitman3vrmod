// Built only when HM_GOLDHEN_SDK points at a checkout of GoldHEN_Plugins_SDK: the planner is tested against that
// SDK's own HDE64 disassembler, the same one Detour uses to size the bytes it overwrites.

#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <map>
#include <vector>

#include "prologue_plan.hpp"
#include "test_framework.hpp"

using namespace hm::orbis;

namespace {

class FakeCode {
public:
    // Places `bytes` at `address`, followed by 0x90 padding so reads past the end stay deterministic.
    void Put(std::uint64_t address, std::initializer_list<std::uint8_t> bytes) { Put(address, std::vector<std::uint8_t>(bytes)); }
    void Put(std::uint64_t address, std::vector<std::uint8_t> bytes) {
        bytes.resize(bytes.size() + 64, 0x90);
        regions_[address] = std::move(bytes);
    }
    [[nodiscard]] CodeReader Reader() { return CodeReader{this, &Read}; }

private:
    static bool Read(void* self, std::uint64_t address, std::uint8_t* out, std::size_t count) {
        auto* me = static_cast<FakeCode*>(self);
        // The most specific region wins: the last one that starts at or before `address`.
        auto it = me->regions_.upper_bound(address);
        if (it == me->regions_.begin()) return false;
        --it;
        const std::uint64_t base = it->first;
        const std::vector<std::uint8_t>& bytes = it->second;
        if (address + count > base + bytes.size()) return false;
        std::memcpy(out, bytes.data() + (address - base), count);
        return true;
    }
    std::map<std::uint64_t, std::vector<std::uint8_t>> regions_;
};

constexpr std::uint64_t kFn = 0x800000000;

}  // namespace

TEST(plan_typical_frame_prologue_uses_x64) {
    FakeCode code;
    // push rbp; mov rbp,rsp; push r15; push r14; push rbx; push rax; sub rsp,0x18
    code.Put(kFn, {0x55, 0x48, 0x89, 0xE5, 0x41, 0x57, 0x41, 0x56, 0x53, 0x50, 0x48, 0x83, 0xEC, 0x18});
    const HookChoice c = ChooseHook(kFn, code.Reader());
    CHECK(c.mode == HookMode::X64);
    CHECK(c.stolen == 14);
    CHECK(!c.chained);
}

TEST(plan_x64_stolen_length_covers_whole_instructions) {
    FakeCode code;
    // 13 bytes of simple instructions, then a 7-byte mov rax,[rbx+0x10] style op that ends at byte 20
    code.Put(kFn, {0x55, 0x48, 0x89, 0xE5, 0x41, 0x57, 0x41, 0x56, 0x53, 0x50, 0x41, 0x55, 0x52,
                   0x48, 0x8B, 0x83, 0x10, 0x00, 0x00, 0x00});
    const HookChoice c = ChooseHook(kFn, code.Reader());
    CHECK(c.mode == HookMode::X64);
    CHECK(c.stolen == 20);
}

TEST(plan_rip_relative_in_first_bytes_rejects_both_modes) {
    FakeCode code;
    code.Put(kFn, {0x48, 0x8B, 0x05, 0x10, 0x00, 0x00, 0x00});  // mov rax,[rip+0x10]
    const HookChoice c = ChooseHook(kFn, code.Reader());
    CHECK(c.mode == HookMode::None);
}

TEST(plan_rip_relative_after_five_bytes_falls_back_to_x32) {
    FakeCode code;
    // push rbp; mov rbp,rsp; push rbx (5 bytes, clean) then mov rax,[rip+0x10] inside the x64 window
    code.Put(kFn, {0x55, 0x48, 0x89, 0xE5, 0x53, 0x48, 0x8B, 0x05, 0x10, 0x00, 0x00, 0x00});
    const HookChoice c = ChooseHook(kFn, code.Reader());
    CHECK(c.mode == HookMode::X32);
    CHECK(c.stolen == 5);
    CHECK(!c.chained);
}

TEST(plan_relative_call_is_rejected) {
    FakeCode code;
    code.Put(kFn, {0xE8, 0x00, 0x00, 0x00, 0x00});  // call rel32
    CHECK(ChooseHook(kFn, code.Reader()).mode == HookMode::None);
}

TEST(plan_short_function_never_uses_x64) {
    FakeCode code;
    // push rbp; mov rbp,rsp; ret ... only 5 bytes before the function ends
    code.Put(kFn, {0x55, 0x48, 0x89, 0xE5, 0xC3});
    const HookChoice c = ChooseHook(kFn, code.Reader());
    CHECK(c.mode == HookMode::X32);
    CHECK(c.stolen == 5);
}

TEST(plan_function_shorter_than_five_bytes_is_rejected) {
    FakeCode code;
    code.Put(kFn, {0x31, 0xC0, 0xC3});  // xor eax,eax; ret
    CHECK(ChooseHook(kFn, code.Reader()).mode == HookMode::None);
}

TEST(plan_leading_forward_jmp_is_chained_through_x64_at_the_destination) {
    FakeCode code;
    code.Put(kFn, {0xE9, 0x10, 0x00, 0x00, 0x00});  // jmp +0x10 -> kFn + 5 + 0x10
    code.Put(kFn + 0x15, {0x55, 0x48, 0x89, 0xE5, 0x41, 0x57, 0x41, 0x56, 0x53, 0x50, 0x48, 0x83, 0xEC, 0x18});
    const HookChoice c = ChooseHook(kFn, code.Reader());
    CHECK(c.mode == HookMode::X32);  // the SDK is asked for x32 and switches itself
    CHECK(c.chained);
    CHECK(c.chainTarget == kFn + 0x15);
}

TEST(plan_chained_destination_must_itself_be_hookable) {
    FakeCode code;
    code.Put(kFn, {0xE9, 0x10, 0x00, 0x00, 0x00});
    code.Put(kFn + 0x15, {0xE8, 0x00, 0x00, 0x00, 0x00});  // starts with a call rel32
    CHECK(ChooseHook(kFn, code.Reader()).mode == HookMode::None);
}

TEST(plan_backward_chain_is_refused_because_the_sdk_target_math_is_wrong) {
    FakeCode code;
    code.Put(kFn, {0xE9, 0xF0, 0xFF, 0xFF, 0xFF});  // jmp -0x10
    const HookChoice c = ChooseHook(kFn, code.Reader());
    CHECK(c.mode == HookMode::None);
}

TEST(plan_unreadable_memory_is_a_failure) {
    FakeCode code;
    CHECK(ChooseHook(kFn, code.Reader()).mode == HookMode::None);
    CHECK(ChooseHook(0, code.Reader()).mode == HookMode::None);
}

TEST(plan_indirect_jmp_and_int3_end_the_function) {
    FakeCode a;
    a.Put(kFn, {0x55, 0x48, 0x89, 0xE5, 0xFF, 0xE0});  // ... jmp rax (6 bytes in)
    CHECK(ChooseHook(kFn, a.Reader()).mode == HookMode::X32);  // x64 impossible, 5 bytes fine
    FakeCode b;
    b.Put(kFn, {0x55, 0xCC, 0x90, 0x90, 0x90});  // push rbp; int3
    CHECK(ChooseHook(kFn, b.Reader()).mode == HookMode::None);
}

TEST(plan_every_relative_form_at_the_start_is_rejected) {
    const std::vector<std::vector<std::uint8_t>> forms = {
        {0xEB, 0x05},                                  // jmp rel8
        {0x74, 0x05},                                  // jz rel8
        {0x0F, 0x84, 0x10, 0x00, 0x00, 0x00},          // jz rel32
        {0x48, 0x8D, 0x05, 0x10, 0x00, 0x00, 0x00},    // lea rax,[rip+0x10]
        {0xFF, 0x15, 0x10, 0x00, 0x00, 0x00},          // call [rip+0x10]
        {0x8B, 0x05, 0x10, 0x00, 0x00, 0x00},          // mov eax,[rip+0x10]
    };
    for (const auto& form : forms) {
        FakeCode code;
        code.Put(kFn, form);
        CHECK(ChooseHook(kFn, code.Reader()).mode == HookMode::None);
    }
}

TEST(plan_sib_absolute_operand_is_not_mistaken_for_rip_relative) {
    FakeCode code;
    // mov rax,[0x10] via SIB (mod=0, rm=4, base=5): position independent
    code.Put(kFn, {0x48, 0x8B, 0x04, 0x25, 0x10, 0x00, 0x00, 0x00, 0x55, 0x48, 0x89, 0xE5, 0x53, 0x50});
    const HookChoice c = ChooseHook(kFn, code.Reader());
    CHECK(c.mode == HookMode::X64);
    CHECK(c.stolen == 14);
}
