#include <cmath>

#include "aim.hpp"
#include "test_framework.hpp"
#include "test_util.hpp"

using namespace hm;
using namespace testutil;

TEST(aim_forward_angles_recover_yaw_and_pitch) {
    const AimAngles a = ForwardAngles(YawPitch(30.0f, 10.0f));
    CHECK(a.valid);
    CHECK_NEAR(RadToDeg(a.yaw), 30.0, 1e-3);
    CHECK_NEAR(RadToDeg(a.pitch), 10.0, 1e-3);
}

TEST(aim_forward_angles_invalid_near_vertical_or_bad_quat) {
    CHECK(!ForwardAngles(YawPitch(0.0f, 89.0f)).valid);
    CHECK(!ForwardAngles(YawPitch(0.0f, -89.0f)).valid);
    CHECK(!ForwardAngles(Quat{0, 0, 0, 2}).valid);
}

TEST(aim_first_sample_becomes_reference) {
    AimState s;
    const Vec2 v = UpdateAim(s, YawPitch(40.0f, 5.0f), 0.016f, Plain());
    CHECK_NEAR(v.x, 0.0, 1e-5);
    CHECK_NEAR(v.y, 0.0, 1e-5);
    CHECK(s.hasReference);
}

TEST(aim_deflection_is_proportional_to_angle) {
    AimState s;
    const AimSettings cfg = Plain();
    (void)UpdateAim(s, YawPitch(0.0f, 0.0f), 0.016f, cfg);

    const Vec2 yaw = UpdateAim(s, YawPitch(17.5f, 0.0f), 0.016f, cfg);  // half of maxYawDeg (35)
    CHECK_NEAR(yaw.x, 0.5, 1e-3);
    CHECK_NEAR(yaw.y, 0.0, 1e-3);

    const Vec2 pitch = UpdateAim(s, YawPitch(0.0f, 12.5f), 0.016f, cfg);  // half of maxPitchDeg (25)
    CHECK_NEAR(pitch.x, 0.0, 1e-3);
    CHECK_NEAR(pitch.y, 0.5, 1e-3);
}

TEST(aim_deflection_clamps_at_full_stick) {
    AimState s;
    const AimSettings cfg = Plain();
    (void)UpdateAim(s, YawPitch(0.0f, 0.0f), 0.016f, cfg);
    const Vec2 v = UpdateAim(s, YawPitch(120.0f, 0.0f), 0.016f, cfg);
    CHECK_NEAR(v.x, 1.0, 1e-4);
    CHECK(Length(v) <= 1.0001f);
}

TEST(aim_deadzone_swallows_small_motion_and_rescales_the_rest) {
    AimSettings cfg = Plain();
    cfg.deadzone = 0.1f;
    AimState s;
    (void)UpdateAim(s, YawPitch(0.0f, 0.0f), 0.016f, cfg);

    const Vec2 tiny = UpdateAim(s, YawPitch(2.0f, 0.0f), 0.016f, cfg);  // 2/35 = 0.057 < 0.1
    CHECK_NEAR(tiny.x, 0.0, 1e-6);

    const Vec2 mid = UpdateAim(s, YawPitch(19.25f, 0.0f), 0.016f, cfg);  // 0.55 -> (0.55-0.1)/0.9 = 0.5
    CHECK_NEAR(mid.x, 0.5, 1e-3);
}

TEST(aim_curve_softens_small_deflection) {
    AimSettings cfg = Plain();
    cfg.curveExponent = 2.0f;
    AimState s;
    (void)UpdateAim(s, YawPitch(0.0f, 0.0f), 0.016f, cfg);
    const Vec2 v = UpdateAim(s, YawPitch(17.5f, 0.0f), 0.016f, cfg);
    CHECK_NEAR(v.x, 0.25, 1e-3);
}

TEST(aim_recenter_moves_the_neutral_direction) {
    AimState s;
    const AimSettings cfg = Plain();
    (void)UpdateAim(s, YawPitch(0.0f, 0.0f), 0.016f, cfg);

    Recenter(s, YawPitch(40.0f, 0.0f));
    const Vec2 same = UpdateAim(s, YawPitch(40.0f, 0.0f), 0.016f, cfg);
    CHECK_NEAR(same.x, 0.0, 1e-4);

    const Vec2 off = UpdateAim(s, YawPitch(57.5f, 0.0f), 0.016f, cfg);
    CHECK_NEAR(off.x, 0.5, 1e-3);
}

TEST(aim_recenter_with_bad_orientation_clears_reference) {
    AimState s;
    (void)UpdateAim(s, YawPitch(0.0f, 0.0f), 0.016f, Plain());
    Recenter(s, Quat{0, 0, 0, 0});
    CHECK(!s.hasReference);
    const Vec2 v = UpdateAim(s, YawPitch(70.0f, 0.0f), 0.016f, Plain());  // becomes the new reference
    CHECK_NEAR(v.x, 0.0, 1e-4);
}

TEST(aim_yaw_wraps_across_the_180_boundary) {
    AimState s;
    const AimSettings cfg = Plain();
    Recenter(s, YawPitch(179.0f, 0.0f));
    const Vec2 v = UpdateAim(s, YawPitch(-179.0f, 0.0f), 0.016f, cfg);  // +2 degrees, not -358
    CHECK_NEAR(v.x, 2.0 / 35.0, 1e-3);
}

TEST(aim_invert_pitch_flips_vertical_axis) {
    AimSettings cfg = Plain();
    cfg.invertPitch = true;
    AimState s;
    (void)UpdateAim(s, YawPitch(0.0f, 0.0f), 0.016f, cfg);
    const Vec2 v = UpdateAim(s, YawPitch(0.0f, 12.5f), 0.016f, cfg);
    CHECK_NEAR(v.y, -0.5, 1e-3);
}

TEST(aim_bad_orientation_gives_neutral_stick) {
    AimState s;
    const AimSettings cfg = Plain();
    (void)UpdateAim(s, YawPitch(0.0f, 0.0f), 0.016f, cfg);
    const Vec2 v = UpdateAim(s, Quat{0, 0, 0, 2}, 0.016f, cfg);
    CHECK_NEAR(v.x, 0.0, 1e-6);
    CHECK_NEAR(v.y, 0.0, 1e-6);
}

TEST(aim_rate_mode_follows_angular_speed) {
    AimSettings cfg = Plain();
    cfg.mode = AimMode::Rate;  // maxRate 180 deg/s

    AimState s;
    const Vec2 first = UpdateAim(s, YawPitch(0.0f, 0.0f), 0.1f, cfg);  // no previous sample yet
    CHECK_NEAR(first.x, 0.0, 1e-6);

    const Vec2 turning = UpdateAim(s, YawPitch(9.0f, 0.0f), 0.1f, cfg);  // 90 deg/s -> 0.5
    CHECK_NEAR(turning.x, 0.5, 1e-3);

    const Vec2 still = UpdateAim(s, YawPitch(9.0f, 0.0f), 0.1f, cfg);
    CHECK_NEAR(still.x, 0.0, 1e-4);
}

TEST(aim_rate_mode_ignores_unusable_dt) {
    AimSettings cfg = Plain();
    cfg.mode = AimMode::Rate;
    AimState s;
    (void)UpdateAim(s, YawPitch(0.0f, 0.0f), 0.1f, cfg);
    const Vec2 zeroDt = UpdateAim(s, YawPitch(30.0f, 0.0f), 0.0f, cfg);
    CHECK_NEAR(zeroDt.x, 0.0, 1e-6);
    (void)UpdateAim(s, YawPitch(30.0f, 0.0f), 0.1f, cfg);
    const Vec2 stall = UpdateAim(s, YawPitch(60.0f, 0.0f), 5.0f, cfg);  // a 5 s gap is a stall, not motion
    CHECK_NEAR(stall.x, 0.0, 1e-6);
}

TEST(aim_smoothing_follows_exponential_curve) {
    AimSettings cfg = Plain();
    cfg.smoothingMs = 100.0f;
    AimState s;
    Recenter(s, YawPitch(0.0f, 0.0f));
    const Vec2 v = UpdateAim(s, YawPitch(120.0f, 0.0f), 0.1f, cfg);  // target 1.0, alpha = 1 - e^-1
    CHECK_NEAR(v.x, 1.0 - std::exp(-1.0), 1e-3);
}

TEST(aim_sanitized_repairs_nonsense_settings) {
    AimSettings bad;
    bad.maxYawDeg = -5.0f;
    bad.maxPitchDeg = std::nanf("");
    bad.deadzone = 7.0f;
    bad.curveExponent = 0.0f;
    bad.smoothingMs = -1.0f;
    const AimSettings ok = Sanitized(bad);
    CHECK(ok.maxYawDeg >= 1.0f);
    CHECK(std::isfinite(ok.maxPitchDeg));
    CHECK(ok.deadzone <= 0.95f);
    CHECK(ok.curveExponent >= 0.25f);
    CHECK(ok.smoothingMs >= 0.0f);
}
