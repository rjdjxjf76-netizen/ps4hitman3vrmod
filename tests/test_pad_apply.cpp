#include <cstdint>

#include "pad_abi.hpp"
#include "pad_apply.hpp"
#include "test_framework.hpp"

using namespace hm;

namespace {

// Mirrors the member names ApplyOverlay needs. The real struct comes from the SDK header on the PS4 build.
struct MockStick {
    std::uint8_t x = 128;
    std::uint8_t y = 128;
};
struct MockAnalog {
    std::uint8_t l2 = 0;
    std::uint8_t r2 = 0;
};
struct MockPad {
    std::uint32_t buttons = 0;
    MockStick leftStick;
    MockStick rightStick;
    MockAnalog analogButtons;
};

static_assert(PadDataLike<MockPad>);
static_assert(!PadMotionLike<MockPad>);

struct MockMotionPad : MockPad {
    float orientation[4] = {9, 9, 9, 9};
    float acceleration[3] = {9, 9, 9};
    float angularVelocity[3] = {9, 9, 9};
};

static_assert(PadMotionLike<MockMotionPad>);

// Arbitrary test bits, deliberately not DualShock values.
PadBitTable TestTable() {
    PadBitTable t;
    for (std::size_t i = 0; i < kPadButtonCount; ++i) t.bits[i] = 1u << (i + 4);
    return t;
}

std::uint32_t Bit(PadButton b) { return 1u << (static_cast<std::size_t>(b) + 4); }

}  // namespace

TEST(apply_buttons_are_ored_into_real_state) {
    MockPad pad;
    pad.buttons = 0x1;
    PadOverlay o;
    o.pressMask = PadButtonBit(PadButton::Cross) | PadButtonBit(PadButton::L1);
    const ApplyReport r = ApplyOverlay(pad, o, TestTable(), StickPolicy{});
    CHECK(pad.buttons == (0x1u | Bit(PadButton::Cross) | Bit(PadButton::L1)));
    CHECK(r.unsetButtons == 0);
}

TEST(apply_unset_table_entries_are_skipped_and_reported) {
    PadBitTable table = TestTable();
    table.bits[static_cast<std::size_t>(PadButton::L1)].reset();
    MockPad pad;
    PadOverlay o;
    o.pressMask = PadButtonBit(PadButton::Cross) | PadButtonBit(PadButton::L1);
    const ApplyReport r = ApplyOverlay(pad, o, table, StickPolicy{});
    CHECK(pad.buttons == Bit(PadButton::Cross));
    CHECK(r.unsetButtons == PadButtonBit(PadButton::L1));
}

TEST(apply_triggers_keep_the_larger_value) {
    MockPad pad;
    pad.analogButtons.l2 = 200;
    pad.analogButtons.r2 = 10;
    PadOverlay o;
    o.l2Active = true;
    o.l2 = 0.5f;  // 128
    o.r2Active = true;
    o.r2 = 0.5f;
    (void)ApplyOverlay(pad, o, TestTable(), StickPolicy{});
    CHECK(pad.analogButtons.l2 == 200);
    CHECK(pad.analogButtons.r2 == 128);
}

TEST(apply_stick_replaces_a_resting_real_stick) {
    MockPad pad;
    PadOverlay o;
    o.stickActive = true;
    o.stick = {1.0f, 0.0f};
    const ApplyReport r = ApplyOverlay(pad, o, TestTable(), StickPolicy{});
    CHECK(r.stickWritten);
    CHECK(pad.rightStick.x == 255);
    CHECK(pad.rightStick.y == 128);
}

TEST(apply_stick_y_follows_the_invert_flag) {
    PadOverlay o;
    o.stickActive = true;
    o.stick = {0.0f, 1.0f};  // up

    MockPad inverted;
    (void)ApplyOverlay(inverted, o, TestTable(), StickPolicy{true});
    CHECK(inverted.rightStick.y == 0);

    MockPad straight;
    (void)ApplyOverlay(straight, o, TestTable(), StickPolicy{false});
    CHECK(straight.rightStick.y == 255);
}

TEST(apply_stronger_real_stick_wins) {
    MockPad pad;
    pad.rightStick.x = 255;  // full right
    PadOverlay o;
    o.stickActive = true;
    o.stick = {0.5f, 0.0f};
    const ApplyReport r = ApplyOverlay(pad, o, TestTable(), StickPolicy{});
    CHECK(!r.stickWritten);
    CHECK(pad.rightStick.x == 255);
}

TEST(apply_empty_overlay_changes_nothing) {
    MockPad pad;
    pad.buttons = 0xABC0;
    pad.rightStick.x = 77;
    const MockPad before = pad;
    (void)ApplyOverlay(pad, PadOverlay{}, TestTable(), StickPolicy{});
    CHECK(pad.buttons == before.buttons);
    CHECK(pad.rightStick.x == before.rightStick.x);
    CHECK(pad.analogButtons.r2 == before.analogButtons.r2);
}

TEST(apply_byte_conversions) {
    CHECK(StickToByte(0.0f) == 128);
    CHECK(StickToByte(-1.0f) == 0);
    CHECK(StickToByte(1.0f) == 255);
    CHECK(StickToByte(9.0f) == 255);
    CHECK(StickToByte(std::nanf("")) == 128);
    CHECK(TriggerToByte(0.0f) == 0);
    CHECK(TriggerToByte(1.0f) == 255);
    CHECK(TriggerToByte(-2.0f) == 0);
    CHECK_NEAR(ByteToStick(StickToByte(0.5f)), 0.5, 0.01);
}

TEST(apply_walk_raises_the_forward_axis_and_leaves_strafing_alone) {
    MockPad pad;
    pad.leftStick.x = 200;  // strafing right on the real stick
    PadOverlay o;
    o.walkActive = true;
    o.walkForward = 0.5f;
    const ApplyReport r = ApplyOverlay(pad, o, TestTable(), StickPolicy{});  // invertY: forward is a LOW byte
    CHECK(r.walkWritten);
    CHECK(pad.leftStick.x == 200);
    CHECK(pad.leftStick.y == StickToByte(-0.5f));
    CHECK(pad.leftStick.y < 128);
}

TEST(apply_walk_respects_the_inverted_axis_policy) {
    MockPad pad;
    PadOverlay o;
    o.walkActive = true;
    o.walkForward = 1.0f;
    StickPolicy policy;
    policy.invertY = false;
    (void)ApplyOverlay(pad, o, TestTable(), policy);
    CHECK(pad.leftStick.y == 255);
}

TEST(apply_walk_never_lowers_a_real_forward_push) {
    MockPad pad;
    pad.leftStick.y = 0;  // real stick fully forward (inverted axis)
    PadOverlay o;
    o.walkActive = true;
    o.walkForward = 0.3f;
    const ApplyReport r = ApplyOverlay(pad, o, TestTable(), StickPolicy{});
    CHECK(!r.walkWritten);
    CHECK(pad.leftStick.y == 0);
}

TEST(apply_walk_does_not_override_walking_backwards) {
    // The player pulls the stick back: the overlay (forward only) wins only when it is larger than the real forward
    // component, which is negative here. Swinging while pulling back therefore moves you forward.
    MockPad pad;
    pad.leftStick.y = 255;
    PadOverlay o;
    o.walkActive = true;
    o.walkForward = 0.4f;
    (void)ApplyOverlay(pad, o, TestTable(), StickPolicy{});
    CHECK(pad.leftStick.y == StickToByte(-0.4f));
}

TEST(apply_zero_walk_and_inactive_walk_change_nothing) {
    MockPad pad;
    pad.leftStick.y = 100;
    PadOverlay active;
    active.walkActive = true;
    active.walkForward = 0.0f;
    const ApplyReport r = ApplyOverlay(pad, active, TestTable(), StickPolicy{});
    CHECK(!r.walkWritten);
    CHECK(pad.leftStick.y == 100);

    PadOverlay inactive;
    inactive.walkActive = false;
    inactive.walkForward = 1.0f;
    (void)ApplyOverlay(pad, inactive, TestTable(), StickPolicy{});
    CHECK(pad.leftStick.y == 100);
}

TEST(apply_steered_walk_writes_both_left_stick_axes) {
    MockPad pad;
    PadOverlay o;
    o.walkActive = true;
    o.walkSteered = true;
    o.walkSide = -1.0f;
    o.walkForward = 0.0f;
    const ApplyReport r = ApplyOverlay(pad, o, TestTable(), StickPolicy{});
    CHECK(r.walkWritten);
    CHECK(pad.leftStick.x == 0);
    CHECK(pad.leftStick.y == StickToByte(0.0f));
}

TEST(apply_steered_walk_never_overrides_a_harder_real_push) {
    MockPad pad;
    pad.leftStick.x = 255;
    PadOverlay o;
    o.walkActive = true;
    o.walkSteered = true;
    o.walkForward = 0.4f;
    CHECK(!ApplyOverlay(pad, o, TestTable(), StickPolicy{}).walkWritten);
    CHECK(pad.leftStick.x == 255 && pad.leftStick.y == 128);
}

TEST(apply_motion_replaces_the_pad_sensors_only_when_valid) {
    MockMotionPad pad;
    PadOverlay o;
    ApplyOverlay(pad, o, TestTable(), StickPolicy{});
    CHECK(pad.orientation[0] == 9 && pad.acceleration[1] == 9 && pad.angularVelocity[2] == 9);

    o.motionValid = true;
    o.motionOrientation = Quat{0.0f, 0.0f, 0.0f, 1.0f};
    o.motionAccel = Vec3{0.0f, 1.0f, 0.0f};
    o.motionGyro = Vec3{0.1f, 0.2f, 0.3f};
    ApplyOverlay(pad, o, TestTable(), StickPolicy{});
    CHECK(pad.orientation[0] == 0.0f && pad.orientation[3] == 1.0f);
    CHECK(pad.acceleration[1] == 1.0f);
    CHECK(pad.angularVelocity[2] == 0.3f);
}

TEST(apply_neutral_stand_in_pad_reads_as_an_idle_connected_controller) {
    orbis::PadData pad;
    pad.buttons = 0xFFFF;
    orbis::MakeNeutralPad(pad, 1234);
    CHECK(pad.connected == 1 && pad.buttons == 0 && pad.timestamp == 1234);
    CHECK(pad.leftStick.x == 128 && pad.leftStick.y == 128 && pad.rightStick.x == 128 && pad.rightStick.y == 128);
    CHECK(pad.analogButtons.l2 == 0 && pad.analogButtons.r2 == 0);
    CHECK(pad.orientation[3] == 1.0f && pad.acceleration[1] == 1.0f && pad.reserved2[16] == 1);
}
