#include "activation.hpp"
#include "test_framework.hpp"

using namespace hm;

namespace {

constexpr std::uint64_t kSec = 1'000'000;

}  // namespace

TEST(activation_vr_module_names) {
    CHECK(IsVrModuleName("libSceHmd.sprx"));
    CHECK(IsVrModuleName("libSceHmd"));
    CHECK(IsVrModuleName("libSceHmdSetupDialog.sprx"));
    CHECK(IsVrModuleName("libSceHmd3da.sprx"));
    CHECK(!IsVrModuleName("libScePad.sprx"));
    CHECK(!IsVrModuleName("libSceMove.sprx"));
    CHECK(!IsVrModuleName("eboot.bin"));
    CHECK(!IsVrModuleName(""));
    CHECK(!IsVrModuleName(nullptr));
}

TEST(activation_vr_mode_waits_for_the_module_then_for_the_delay) {
    ActivationSettings s;
    s.mode = ActivateMode::Vr;
    s.delaySeconds = 10;
    s.fallbackSeconds = 0;  // never fall back: this test is about waiting for the module
    ActivationGate gate(s, 100 * kSec);

    CHECK(gate.phase() == ActivationGate::Phase::Waiting);
    CHECK(gate.Update(105 * kSec, false) == ActivationGate::Phase::Waiting);
    CHECK(gate.Update(900 * kSec, false) == ActivationGate::Phase::Waiting);  // no time limit while waiting
    CHECK(gate.RemainingUs(900 * kSec) == 0);

    CHECK(gate.Update(1000 * kSec, true) == ActivationGate::Phase::Counting);  // the module appeared
    CHECK(gate.RemainingUs(1000 * kSec) == 10 * kSec);
    CHECK(gate.Update(1009 * kSec, false) == ActivationGate::Phase::Counting);  // it vanishing again changes nothing
    CHECK(gate.RemainingUs(1009 * kSec) == 1 * kSec);
    CHECK(gate.Update(1010 * kSec, false) == ActivationGate::Phase::Open);
    CHECK(gate.RemainingUs(1010 * kSec) == 0);
    CHECK(gate.Update(5000 * kSec, false) == ActivationGate::Phase::Open);  // stays open
}

TEST(activation_vr_mode_with_zero_delay_opens_on_the_same_update) {
    ActivationSettings s;
    s.mode = ActivateMode::Vr;
    s.delaySeconds = 0;
    s.fallbackSeconds = 0;
    ActivationGate gate(s, 0);
    CHECK(gate.Update(50 * kSec, false) == ActivationGate::Phase::Waiting);
    CHECK(gate.Update(60 * kSec, true) == ActivationGate::Phase::Open);
}

TEST(activation_delay_mode_ignores_the_vr_module) {
    ActivationSettings s;
    s.mode = ActivateMode::Delay;
    s.delaySeconds = 60;
    ActivationGate gate(s, 20 * kSec);
    CHECK(gate.phase() == ActivationGate::Phase::Counting);
    CHECK(gate.Update(30 * kSec, true) == ActivationGate::Phase::Counting);
    CHECK(gate.Update(79 * kSec, false) == ActivationGate::Phase::Counting);
    CHECK(gate.RemainingUs(79 * kSec) == 1 * kSec);
    CHECK(gate.Update(80 * kSec, false) == ActivationGate::Phase::Open);
}

TEST(activation_now_mode_is_open_on_the_first_update) {
    ActivationSettings s;
    s.mode = ActivateMode::Now;
    s.delaySeconds = 600;  // not used in this mode
    ActivationGate gate(s, 7 * kSec);
    CHECK(gate.Update(7 * kSec, false) == ActivationGate::Phase::Open);
}

TEST(activation_vr_fallback_defaults) {
    const ActivationSettings s;
    CHECK(s.mode == ActivateMode::Vr);
    CHECK(s.fallbackSeconds == 45);
}

TEST(activation_vr_fallback_opens_when_no_module_is_ever_seen) {
    ActivationSettings s;
    s.mode = ActivateMode::Vr;
    s.delaySeconds = 10;
    s.fallbackSeconds = 45;
    ActivationGate gate(s, 100 * kSec);

    CHECK(gate.Update(120 * kSec, false) == ActivationGate::Phase::Waiting);
    CHECK(gate.Update(144 * kSec, false) == ActivationGate::Phase::Waiting);  // 44 s in, not yet
    CHECK(!gate.viaFallback());
    CHECK(gate.Update(145 * kSec, false) == ActivationGate::Phase::Open);  // 45 s in: opens at once, no extra delay
    CHECK(gate.viaFallback());
    CHECK(gate.RemainingUs(145 * kSec) == 0);
    CHECK(gate.Update(9000 * kSec, true) == ActivationGate::Phase::Open);  // stays open, still reports the fallback
    CHECK(gate.viaFallback());
}

TEST(activation_vr_module_before_the_fallback_wins) {
    ActivationSettings s;
    s.mode = ActivateMode::Vr;
    s.delaySeconds = 10;
    s.fallbackSeconds = 45;
    ActivationGate gate(s, 0);

    CHECK(gate.Update(30 * kSec, true) == ActivationGate::Phase::Counting);
    CHECK(gate.RemainingUs(30 * kSec) == 10 * kSec);
    CHECK(gate.Update(40 * kSec, false) == ActivationGate::Phase::Open);
    CHECK(!gate.viaFallback());
    CHECK(gate.Update(500 * kSec, false) == ActivationGate::Phase::Open);
    CHECK(!gate.viaFallback());
}

TEST(activation_vr_fallback_of_zero_never_falls_back) {
    ActivationSettings s;
    s.mode = ActivateMode::Vr;
    s.fallbackSeconds = 0;
    ActivationGate gate(s, 0);
    CHECK(gate.Update(100000 * kSec, false) == ActivationGate::Phase::Waiting);
    CHECK(!gate.viaFallback());
}

TEST(activation_fallback_does_not_touch_delay_and_now_modes) {
    ActivationSettings d;
    d.mode = ActivateMode::Delay;
    d.delaySeconds = 100;
    d.fallbackSeconds = 5;
    ActivationGate delayGate(d, 0);
    CHECK(delayGate.Update(50 * kSec, false) == ActivationGate::Phase::Counting);
    CHECK(delayGate.Update(100 * kSec, false) == ActivationGate::Phase::Open);
    CHECK(!delayGate.viaFallback());

    ActivationSettings n;
    n.mode = ActivateMode::Now;
    n.fallbackSeconds = 5;
    ActivationGate nowGate(n, 0);
    CHECK(nowGate.Update(0, false) == ActivationGate::Phase::Open);
    CHECK(!nowGate.viaFallback());
}
