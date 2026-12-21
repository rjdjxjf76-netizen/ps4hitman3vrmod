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
