#include <cmath>
#include <limits>

#include "fusion.hpp"
#include "test_framework.hpp"
#include "test_util.hpp"

using namespace hm;
using namespace testutil;

namespace {

constexpr Vec3 kUp{0.0f, 1.0f, 0.0f};

// What an ideal accelerometer reads at rest for a body whose body->world orientation is q: the world's up axis,
// expressed in body axes, in G.
Vec3 RestAccel(Quat q) { return Rotate(Conjugate(q), kUp); }

// Angle between two orientations in degrees.
float AngleBetweenDeg(Quat a, Quat b) {
    const Quat d = Mul(Conjugate(a), b);
    return RadToDeg(2.0f * std::acos(std::min(1.0f, std::fabs(d.w))));
}

// Drives the filter with a constant body-frame rate for `seconds`, generating the matching ideal accelerometer from
// a ground-truth orientation that is integrated exactly. Returns the ground truth.
Quat Drive(FusionState& st, Quat truth, Vec3 bodyRate, float seconds, float hz, const FusionSettings& s,
           Vec3 gyroBias = {}) {
    const float dt = 1.0f / hz;
    const int steps = static_cast<int>(std::lround(seconds * hz));
    for (int i = 0; i < steps; ++i) {
        truth = Normalized(Mul(truth, FromRotationVector({bodyRate.x * dt, bodyRate.y * dt, bodyRate.z * dt})));
        const Vec3 gyro{bodyRate.x + gyroBias.x, bodyRate.y + gyroBias.y, bodyRate.z + gyroBias.z};
        (void)UpdateFusion(st, RestAccel(truth), gyro, dt, s);
    }
    return truth;
}

}  // namespace

TEST(fusion_starts_from_gravity) {
    const Quat truth = Mul(AxisAngle({1, 0, 0}, DegToRad(30.0f)), AxisAngle({0, 0, 1}, DegToRad(-20.0f)));
    FusionState st;
    CHECK(UpdateFusion(st, RestAccel(truth), {}, 0.0f, FusionSettings{}));
    // Yaw is arbitrary, but "up" must come out as world up.
    const Vec3 up = Rotate(st.q, RestAccel(truth));
    CHECK_NEAR(up.x, 0.0, 1e-5);
    CHECK_NEAR(up.y, 1.0, 1e-5);
    CHECK_NEAR(up.z, 0.0, 1e-5);
}

TEST(fusion_level_start_is_the_identity) {
    FusionState st;
    CHECK(UpdateFusion(st, {0, 1, 0}, {}, 0.01f, FusionSettings{}));
    CHECK_NEAR(st.q.w, 1.0, 1e-6);
}

TEST(fusion_starts_from_an_upside_down_reading) {
    FusionState st;
    CHECK(UpdateFusion(st, {0, -1, 0}, {}, 0.01f, FusionSettings{}));
    const Vec3 up = Rotate(st.q, {0, -1, 0});
    CHECK_NEAR(up.y, 1.0, 1e-5);
    CHECK(IsUnitQuat(st.q, 1e-5f));
}

TEST(fusion_waits_for_a_trustworthy_acceleration_to_start) {
    FusionState st;
    CHECK(!UpdateFusion(st, {0, 2.5f, 0}, {}, 0.01f, FusionSettings{}));  // being shaken
    CHECK(!UpdateFusion(st, {0, 0, 0}, {}, 0.01f, FusionSettings{}));     // free fall / no data
    CHECK(!st.initialized);
    CHECK(UpdateFusion(st, {0, 1.0f, 0}, {}, 0.01f, FusionSettings{}));
}

TEST(fusion_integrates_a_pure_yaw) {
    const FusionSettings s;
    FusionState st;
    (void)UpdateFusion(st, {0, 1, 0}, {}, 0.0f, s);
    const Quat truth = Drive(st, Quat{}, {0.0f, DegToRad(90.0f), 0.0f}, 1.0f, 100.0f, s);
    CHECK(AngleBetweenDeg(st.q, truth) < 0.5f);
    // Forward (-Z) has turned 90 degrees about +Y: it now points at -X.
    const Vec3 f = Rotate(st.q, {0, 0, -1});
    CHECK_NEAR(f.x, -1.0, 0.01);
}

TEST(fusion_tracks_a_pitch_up) {
    const FusionSettings s;
    FusionState st;
    (void)UpdateFusion(st, {0, 1, 0}, {}, 0.0f, s);
    const Quat truth = Drive(st, Quat{}, {DegToRad(40.0f), 0.0f, 0.0f}, 1.0f, 100.0f, s);
    CHECK(AngleBetweenDeg(st.q, truth) < 1.0f);
    const Vec3 f = Rotate(st.q, {0, 0, -1});  // forward tipped up by 40 degrees
    CHECK_NEAR(f.y, std::sin(DegToRad(40.0f)), 0.02);
}

TEST(fusion_gravity_pulls_a_wrong_tilt_back) {
    const FusionSettings s;
    const Quat truth{};  // the controller sits level
    FusionState st;
    st.q = AxisAngle({1, 0, 0}, DegToRad(30.0f));  // the filter thinks it is tilted 30 degrees
    st.initialized = true;
    for (int i = 0; i < 600; ++i) (void)UpdateFusion(st, RestAccel(truth), {}, 0.01f, s);  // 6 s
    CHECK(AngleBetweenDeg(st.q, truth) < 1.0f);
}

TEST(fusion_gyro_bias_leaves_a_bounded_tilt_error) {
    // A constant bias on a level, still controller: the tilt error settles near bias / gain instead of growing.
    const FusionSettings s;  // gain 1/s
    FusionState st;
    (void)UpdateFusion(st, {0, 1, 0}, {}, 0.0f, s);
    const Quat truth = Drive(st, Quat{}, {}, 20.0f, 100.0f, s, Vec3{DegToRad(2.9f), 0.0f, 0.0f});  // ~0.05 rad/s
    const float err = AngleBetweenDeg(st.q, truth);
    CHECK(err < 3.5f);
    CHECK(err > 1.0f);  // and it is not magically zero: the bound is real
}

TEST(fusion_ignores_acceleration_while_the_controller_is_being_thrown_around) {
    const FusionSettings s;
    FusionState st;
    (void)UpdateFusion(st, {0, 1, 0}, {}, 0.0f, s);
    // A 2.5 G reading pointing sideways must not tilt the estimate, only the gyro does.
    for (int i = 0; i < 100; ++i) (void)UpdateFusion(st, {2.5f, 0, 0}, {}, 0.01f, s);
    CHECK(AngleBetweenDeg(st.q, Quat{}) < 0.01f);
}

TEST(fusion_accel_sign_flips_the_gravity_convention) {
    FusionSettings s;
    s.accelSign = -1.0f;
    FusionState st;
    const Quat truth = AxisAngle({1, 0, 0}, DegToRad(25.0f));
    const Vec3 up = RestAccel(truth);
    (void)UpdateFusion(st, {-up.x, -up.y, -up.z}, {}, 0.0f, s);  // this sensor reads toward "down"
    const Vec3 mapped = Rotate(st.q, up);
    CHECK_NEAR(mapped.y, 1.0, 1e-5);
}

TEST(fusion_does_not_integrate_across_a_gap_and_ignores_zero_steps) {
    const FusionSettings s;
    FusionState st;
    (void)UpdateFusion(st, {0, 1, 0}, {}, 0.0f, s);
    (void)UpdateFusion(st, {0, 1, 0}, {0, 5.0f, 0}, kFusionMaxStepSeconds + 0.05f, s);
    CHECK(AngleBetweenDeg(st.q, Quat{}) < 1e-4f);
    (void)UpdateFusion(st, {0, 1, 0}, {0, 5.0f, 0}, 0.0f, s);
    CHECK(AngleBetweenDeg(st.q, Quat{}) < 1e-4f);
}

TEST(fusion_non_finite_input_leaves_the_state_untouched) {
    const FusionSettings s;
    FusionState st;
    (void)UpdateFusion(st, {0, 1, 0}, {}, 0.0f, s);
    const Quat before = st.q;
    const float nan = std::numeric_limits<float>::quiet_NaN();
    CHECK(UpdateFusion(st, {nan, 1, 0}, {}, 0.01f, s));  // still valid, from the earlier good state
    CHECK(UpdateFusion(st, {0, 1, 0}, {0, nan, 0}, 0.01f, s));
    CHECK(UpdateFusion(st, {0, 1, 0}, {}, nan, s));
    CHECK_NEAR(st.q.w, before.w, 0.0);
    CHECK_NEAR(st.q.y, before.y, 0.0);

    FusionState fresh;
    CHECK(!UpdateFusion(fresh, {nan, 1, 0}, {}, 0.01f, s));  // never initialized from garbage
    CHECK(!fresh.initialized);
}

TEST(fusion_stays_a_unit_quaternion_over_a_long_run) {
    const FusionSettings s;
    FusionState st;
    (void)UpdateFusion(st, {0, 1, 0}, {}, 0.0f, s);
    (void)Drive(st, Quat{}, {0.7f, 1.3f, -0.9f}, 60.0f, 90.0f, s);
    CHECK(IsUnitQuat(st.q, 1e-4f));
}
