#include <limits>

#include "move_pad_map.hpp"
#include "test_framework.hpp"
#include "test_util.hpp"

using namespace hm;
using namespace testutil;

namespace {

MoveSample Sample(std::uint16_t buttons, float trigger, Quat orientation = YawPitch(0.0f, 0.0f)) {
    MoveSample s;
    s.connected = true;
    s.buttons = buttons;
    s.trigger = trigger;
    s.orientation = orientation;
    s.orientationValid = true;
    return s;
}

bool Pressed(const PadOverlay& o, PadButton b) { return (o.pressMask & PadButtonBit(b)) != 0; }

}  // namespace

TEST(map_face_buttons_and_start_follow_the_profile) {
    const ControllerProfile p = DefaultPrimaryProfile();
    ControllerRuntime rt;
    const PadOverlay o = BuildOverlay(
        Sample(MoveButtonBit(MoveButton::Cross) | MoveButtonBit(MoveButton::Start), 0.0f), p, rt, 0.016f);
    CHECK(Pressed(o, PadButton::Cross));
    CHECK(Pressed(o, PadButton::Options));
    CHECK(!Pressed(o, PadButton::Circle));
}

TEST(map_trigger_sets_analog_always_and_digital_past_threshold) {
    ControllerProfile p = DefaultPrimaryProfile();  // trigger -> R2, here as a plain analog trigger
    p.hairTrigger = false;
    p.triggerDigitalThreshold = 0.8f;
    ControllerRuntime rt;

    const PadOverlay light = BuildOverlay(Sample(0, 0.5f), p, rt, 0.016f);
    CHECK(light.r2Active);
    CHECK_NEAR(light.r2, 0.5, 1e-6);
    CHECK(!Pressed(light, PadButton::R2));

    const PadOverlay full = BuildOverlay(Sample(0, 0.9f), p, rt, 0.016f);
    CHECK(Pressed(full, PadButton::R2));
    CHECK(!full.l2Active);
}

TEST(map_trigger_ignores_garbage_values) {
    const ControllerProfile p = DefaultPrimaryProfile();
    ControllerRuntime rt;
    const PadOverlay nan = BuildOverlay(Sample(0, std::numeric_limits<float>::quiet_NaN()), p, rt, 0.016f);
    CHECK_NEAR(nan.r2, 0.0, 0.0);
    const PadOverlay big = BuildOverlay(Sample(0, 7.0f), p, rt, 0.016f);
    CHECK_NEAR(big.r2, 1.0, 0.0);
}

TEST(map_recenter_fires_once_per_press_and_is_not_forwarded) {
    const ControllerProfile p = DefaultPrimaryProfile();  // Select = recenter
    ControllerRuntime rt;
    const std::uint16_t select = MoveButtonBit(MoveButton::Select);

    const PadOverlay first = BuildOverlay(Sample(select, 0.0f), p, rt, 0.016f);
    CHECK(first.recentered);
    CHECK(first.pressMask == 0);

    const PadOverlay held = BuildOverlay(Sample(select, 0.0f), p, rt, 0.016f);
    CHECK(!held.recentered);

    (void)BuildOverlay(Sample(0, 0.0f), p, rt, 0.016f);
    const PadOverlay again = BuildOverlay(Sample(select, 0.0f), p, rt, 0.016f);
    CHECK(again.recentered);
}

TEST(map_recenter_makes_current_pose_neutral) {
    ControllerProfile p = DefaultPrimaryProfile();
    p.aimEnabled = true;  // stick aim is opt-in
    p.aim = Plain();
    ControllerRuntime rt;
    (void)BuildOverlay(Sample(0, 0.0f, YawPitch(0.0f, 0.0f)), p, rt, 0.016f);

    const PadOverlay off = BuildOverlay(Sample(0, 0.0f, YawPitch(20.0f, 0.0f)), p, rt, 0.016f);
    CHECK(off.stick.x > 0.3f);

    const PadOverlay centered = BuildOverlay(
        Sample(MoveButtonBit(MoveButton::Select), 0.0f, YawPitch(20.0f, 0.0f)), p, rt, 0.016f);
    CHECK_NEAR(centered.stick.x, 0.0, 1e-4);
}

TEST(map_disconnected_controller_contributes_nothing_and_resets_state) {
    const ControllerProfile p = DefaultPrimaryProfile();
    ControllerRuntime rt;
    (void)BuildOverlay(Sample(MoveButtonBit(MoveButton::Cross), 0.0f), p, rt, 0.016f);
    CHECK(rt.prevButtons != 0);

    MoveSample gone;
    gone.connected = false;
    gone.buttons = 0xFFFF;
    const PadOverlay o = BuildOverlay(gone, p, rt, 0.016f);
    CHECK(o.pressMask == 0);
    CHECK(!o.stickActive && !o.l2Active && !o.r2Active);
    CHECK(rt.prevButtons == 0);
    CHECK(!rt.aim.hasReference);
}

TEST(map_bad_orientation_disables_stick_but_keeps_buttons) {
    const ControllerProfile p = DefaultPrimaryProfile();
    ControllerRuntime rt;
    MoveSample s = Sample(MoveButtonBit(MoveButton::Cross), 0.0f);
    s.orientation = Quat{0, 0, 0, 3};
    const PadOverlay o = BuildOverlay(s, p, rt, 0.016f);
    CHECK(!o.stickActive);
    CHECK(Pressed(o, PadButton::Cross));

    s.orientation = YawPitch(0.0f, 0.0f);
    s.orientationValid = false;
    CHECK(!BuildOverlay(s, p, rt, 0.016f).stickActive);
}

TEST(map_secondary_profile_has_no_aim_by_default) {
    const ControllerProfile p = DefaultSecondaryProfile();
    ControllerRuntime rt;
    const PadOverlay o = BuildOverlay(Sample(MoveButtonBit(MoveButton::Move), 1.0f), p, rt, 0.016f);
    CHECK(!o.stickActive);
    CHECK(Pressed(o, PadButton::L1));
    CHECK(Pressed(o, PadButton::R1));
}

TEST(map_combine_merges_both_controllers) {
    PadOverlay a;
    a.pressMask = PadButtonBit(PadButton::Cross);
    a.r2Active = true;
    a.r2 = 0.3f;
    a.stickActive = true;
    a.stick = {0.2f, 0.0f};

    PadOverlay b;
    b.pressMask = PadButtonBit(PadButton::L1);
    b.r2Active = true;
    b.r2 = 0.7f;
    b.stickActive = true;
    b.stick = {0.0f, -0.6f};
    b.recentered = true;

    const PadOverlay c = Combine(a, b);
    CHECK(Pressed(c, PadButton::Cross) && Pressed(c, PadButton::L1));
    CHECK_NEAR(c.r2, 0.7, 1e-6);
    CHECK_NEAR(c.stick.y, -0.6, 1e-6);
    CHECK(c.recentered);
    CHECK(!c.l2Active);

    CHECK(!Combine(PadOverlay{}, PadOverlay{}).stickActive);
}

TEST(map_name_tables_round_trip) {
    for (std::size_t i = 0; i < kMoveButtonCount; ++i) {
        const auto b = static_cast<MoveButton>(i);
        const auto parsed = ParseMoveButton(Name(b));
        CHECK(parsed.has_value() && *parsed == b);
    }
    for (std::size_t i = 0; i < kPadButtonCount; ++i) {
        const auto b = static_cast<PadButton>(i);
        const auto parsed = ParsePadButton(Name(b));
        CHECK(parsed.has_value() && *parsed == b);
    }
    CHECK(!ParsePadButton("nonsense").has_value());
}

TEST(map_combine_keeps_the_larger_walk_value) {
    PadOverlay a;
    a.walkActive = true;
    a.walkForward = 0.3f;
    PadOverlay b;
    b.walkActive = true;
    b.walkForward = 0.7f;
    const PadOverlay c = Combine(a, b);
    CHECK(c.walkActive);
    CHECK_NEAR(c.walkForward, 0.7, 1e-6);

    const PadOverlay none = Combine(PadOverlay{}, PadOverlay{});
    CHECK(!none.walkActive);

    PadOverlay stale;  // an inactive overlay's leftover value must not leak through
    stale.walkActive = false;
    stale.walkForward = 0.9f;
    const PadOverlay d = Combine(stale, a);
    CHECK_NEAR(d.walkForward, 0.3, 1e-6);
}

TEST(map_build_overlay_never_produces_a_walk_value) {
    // Walking comes from the runtime, which sees both hands; a single controller's overlay has none.
    const ControllerProfile p = DefaultPrimaryProfile();
    ControllerRuntime rt;
    MoveSample s;
    s.connected = true;
    s.gyro = {0.0f, 20.0f, 0.0f};
    s.imuValid = true;
    const PadOverlay o = BuildOverlay(s, p, rt, 0.01f);
    CHECK(!o.walkActive);
}

TEST(map_right_hand_keeps_all_four_face_buttons) {
    const ControllerProfile p = DefaultPrimaryProfile();
    ControllerRuntime rt;
    const std::uint16_t all = MoveButtonBit(MoveButton::Cross) | MoveButtonBit(MoveButton::Circle) |
                              MoveButtonBit(MoveButton::Square) | MoveButtonBit(MoveButton::Triangle);
    const PadOverlay o = BuildOverlay(Sample(all, 0.0f), p, rt, 0.016f);
    CHECK(Pressed(o, PadButton::Cross));
    CHECK(Pressed(o, PadButton::Circle));
    CHECK(Pressed(o, PadButton::Square));
    CHECK(Pressed(o, PadButton::Triangle));
}

TEST(map_has_input_ignores_an_idle_connected_controller) {
    const ControllerProfile p = DefaultPrimaryProfile();  // trigger -> R2, aim on
    ControllerRuntime rt;
    const PadOverlay idle = BuildOverlay(Sample(0, 0.0f), p, rt, 0.016f);
    CHECK(idle.r2Active);  // active at 0 and an aim stick near 0, yet nothing to see
    CHECK(!HasInput(idle));
    CHECK(!HasInput(PadOverlay{}));
}

TEST(map_has_input_sees_buttons_triggers_sticks_and_walking) {
    PadOverlay button;
    button.pressMask = PadButtonBit(PadButton::Cross);
    CHECK(HasInput(button));

    PadOverlay trigger;
    trigger.r2Active = true;
    trigger.r2 = 0.3f;
    CHECK(HasInput(trigger));
    trigger.r2 = 0.01f;
    CHECK(!HasInput(trigger));

    PadOverlay l2;
    l2.l2Active = true;
    l2.l2 = 1.0f;
    CHECK(HasInput(l2));

    PadOverlay stick;
    stick.stickActive = true;
    stick.stick = Vec2{0.5f, 0.0f};
    CHECK(HasInput(stick));
    stick.stick = Vec2{0.01f, 0.01f};
    CHECK(!HasInput(stick));

    PadOverlay walk;
    walk.walkActive = true;
    walk.walkForward = 0.4f;
    CHECK(HasInput(walk));
    walk.walkForward = 0.0f;
    CHECK(!HasInput(walk));

    PadOverlay garbage;
    garbage.r2Active = true;
    garbage.r2 = std::numeric_limits<float>::quiet_NaN();
    CHECK(!HasInput(garbage));
}

TEST(map_has_input_follows_a_real_cross_press_through_build_overlay) {
    const ControllerProfile p = DefaultPrimaryProfile();
    ControllerRuntime rt;
    const PadOverlay pressed = BuildOverlay(Sample(MoveButtonBit(MoveButton::Cross), 0.0f), p, rt, 0.016f);
    CHECK(HasInput(pressed));
    CHECK(Pressed(pressed, PadButton::Cross));
}

TEST(map_left_hand_covers_the_dpad_and_crouch_by_default) {
    const ControllerProfile p = DefaultSecondaryProfile();
    ControllerRuntime rt;
    const struct {
        MoveButton from;
        PadButton to;
    } wanted[] = {{MoveButton::Square, PadButton::Left},  {MoveButton::Circle, PadButton::Right},
                  {MoveButton::Triangle, PadButton::Up},  {MoveButton::Start, PadButton::Down},
                  {MoveButton::Select, PadButton::R3}};
    for (const auto& w : wanted) {
        const PadOverlay o = BuildOverlay(Sample(MoveButtonBit(w.from), 0.0f), p, rt, 0.016f);
        CHECK(o.pressMask == PadButtonBit(w.to));
        CHECK(!o.stickActive && !o.walkActive);
    }
}

TEST(map_left_x_walks_and_the_big_button_runs) {
    const ControllerProfile p = DefaultSecondaryProfile();
    ControllerRuntime rt;
    const PadOverlay walk = BuildOverlay(Sample(MoveButtonBit(MoveButton::Cross), 0.0f), p, rt, 0.016f);
    CHECK(walk.walkActive && walk.walkForward == kButtonWalk);
    CHECK(walk.pressMask == 0);  // X itself is not passed on to the game from this hand
    CHECK(HasInput(walk));

    const PadOverlay run = BuildOverlay(Sample(MoveButtonBit(MoveButton::Move), 0.0f), p, rt, 0.016f);
    CHECK(run.walkActive && run.walkForward == 1.0f);
    CHECK(run.pressMask == PadButtonBit(PadButton::L1));

    const auto both = static_cast<std::uint16_t>(MoveButtonBit(MoveButton::Cross) | MoveButtonBit(MoveButton::Move));
    CHECK(BuildOverlay(Sample(both, 0.0f), p, rt, 0.016f).walkForward == 1.0f);

    const PadOverlay released = BuildOverlay(Sample(0, 0.0f), p, rt, 0.016f);
    CHECK(!released.walkActive && !HasInput(released));
}

TEST(map_right_x_and_big_button_keep_their_pad_buttons) {
    const ControllerProfile p = DefaultPrimaryProfile();
    ControllerRuntime rt;
    const PadOverlay x = BuildOverlay(Sample(MoveButtonBit(MoveButton::Cross), 0.0f), p, rt, 0.016f);
    CHECK(x.pressMask == PadButtonBit(PadButton::Cross) && !x.walkActive);
    const PadOverlay big = BuildOverlay(Sample(MoveButtonBit(MoveButton::Move), 0.0f), p, rt, 0.016f);
    CHECK(Pressed(big, PadButton::L2) && !big.walkActive);
}

TEST(map_turn_actions_still_push_the_stick_and_cancel_each_other) {
    ControllerProfile p;
    p.buttons[static_cast<std::size_t>(MoveButton::Square)] = {ActionKind::TurnLeft, PadButton::Cross};
    p.buttons[static_cast<std::size_t>(MoveButton::Circle)] = {ActionKind::TurnRight, PadButton::Cross};
    ControllerRuntime rt;
    CHECK(BuildOverlay(Sample(MoveButtonBit(MoveButton::Square), 0.0f), p, rt, 0.016f).stick.x == -1.0f);
    const PadOverlay both = BuildOverlay(
        Sample(static_cast<std::uint16_t>(MoveButtonBit(MoveButton::Square) | MoveButtonBit(MoveButton::Circle)), 0.0f),
        p, rt, 0.016f);
    CHECK(both.stick.x == 0.0f);
}

TEST(map_right_trigger_fires_fully_on_a_light_squeeze_without_chatter) {
    const ControllerProfile p = DefaultPrimaryProfile();
    ControllerRuntime rt;
    const auto at = [&](float t) { return BuildOverlay(Sample(0, t), p, rt, 0.016f); };
    CHECK(at(0.2f).r2 == 0.0f);
    CHECK(!Pressed(at(0.2f), PadButton::R2));
    const PadOverlay shot = at(0.3f);
    CHECK(shot.r2 == 1.0f && Pressed(shot, PadButton::R2));
    CHECK(Pressed(at(0.2f), PadButton::R2));   // still held just below the threshold
    CHECK(!Pressed(at(0.1f), PadButton::R2));  // released
    CHECK(!Pressed(at(0.2f), PadButton::R2));
}

TEST(map_turn_with_head_only_while_walking_and_past_the_dead_zone) {
    const auto walking = [](float speed) {
        PadOverlay o;
        o.walkActive = true;
        o.walkForward = speed;
        return o;
    };
    PadOverlay ahead = walking(1.0f);
    TurnWithHead(ahead, DegToRad(10.0f));
    CHECK(!ahead.stickActive);

    PadOverlay still = walking(0.0f);
    TurnWithHead(still, DegToRad(90.0f));
    CHECK(!still.stickActive);

    PadOverlay left = walking(0.8f);
    SteerWalk(left, DegToRad(90.0f));  // forward is now zero, but he is still walking
    TurnWithHead(left, DegToRad(90.0f));
    CHECK(left.stickActive && left.stick.x == -1.0f && left.stick.y == 0.0f);

    PadOverlay right = walking(0.8f);
    TurnWithHead(right, DegToRad(-40.0f));  // halfway between the dead zone and full
    CHECK_NEAR(right.stick.x, 0.35 + 0.65 * 0.5, 1e-5);

    PadOverlay held = walking(0.8f);
    held.stickActive = true;
    held.stick = {1.0f, 0.0f};
    TurnWithHead(held, DegToRad(90.0f));
    CHECK(held.stick.x == 1.0f);
}

TEST(map_left_trigger_is_r1_past_the_threshold_only) {
    const ControllerProfile p = DefaultSecondaryProfile();
    ControllerRuntime rt;
    CHECK(BuildOverlay(Sample(0, 0.5f), p, rt, 0.016f).pressMask == 0);
    const PadOverlay full = BuildOverlay(Sample(0, 1.0f), p, rt, 0.016f);
    CHECK(full.pressMask == PadButtonBit(PadButton::R1));
    CHECK(!full.l2Active && !full.r2Active);
}

TEST(map_steer_walk_follows_the_heading) {
    PadOverlay ahead;
    ahead.walkActive = true;
    ahead.walkForward = 0.8f;
    SteerWalk(ahead, 0.0f);
    CHECK(ahead.walkSteered);
    CHECK_NEAR(ahead.walkForward, 0.8, 1e-6);
    CHECK_NEAR(ahead.walkSide, 0.0, 1e-6);

    PadOverlay left;
    left.walkActive = true;
    left.walkForward = 0.8f;
    SteerWalk(left, DegToRad(90.0f));  // looking left walks left (negative stick x)
    CHECK_NEAR(left.walkSide, -0.8, 1e-5);
    CHECK_NEAR(left.walkForward, 0.0, 1e-5);
    CHECK(HasInput(left));

    PadOverlay back;
    back.walkActive = true;
    back.walkForward = 0.5f;
    SteerWalk(back, DegToRad(180.0f));
    CHECK_NEAR(back.walkForward, -0.5, 1e-5);
    CHECK(HasInput(back));

    SteerWalk(back, DegToRad(90.0f));  // steering twice does nothing
    CHECK_NEAR(back.walkForward, -0.5, 1e-5);

    PadOverlay still;
    still.walkActive = true;
    SteerWalk(still, 1.0f);
    CHECK(!HasInput(still));
}

TEST(map_right_hand_no_longer_steers_the_stick_by_pointing) {
    const ControllerProfile p = DefaultPrimaryProfile();
    CHECK(!p.aimEnabled);
    ControllerRuntime rt;
    const PadOverlay o = BuildOverlay(Sample(0, 0.0f), p, rt, 0.016f);
    CHECK(!o.stickActive);
}

TEST(map_turn_strength_scales_the_stick) {
    ControllerProfile p = DefaultSecondaryProfile();
    p.turnStrength = 0.5f;
    p.buttons[static_cast<std::size_t>(MoveButton::Start)] = {ActionKind::TurnRight, PadButton::Cross};
    ControllerRuntime rt;
    const PadOverlay o = BuildOverlay(Sample(MoveButtonBit(MoveButton::Start), 0.0f), p, rt, 0.016f);
    CHECK(o.stick.x == 0.5f);
}
