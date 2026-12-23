#include <limits>

#include "math3d.hpp"
#include "test_framework.hpp"
#include "test_util.hpp"

using namespace hm;
using namespace testutil;

TEST(math_rotate_yaw_right_points_forward_at_plus_x) {
    // Rotating by -90 degrees about +Y turns forward (-Z) toward +X.
    const Vec3 f = Rotate(AxisAngle({0, 1, 0}, DegToRad(-90.0f)), {0, 0, -1});
    CHECK_NEAR(f.x, 1.0, 1e-5);
    CHECK_NEAR(f.y, 0.0, 1e-5);
    CHECK_NEAR(f.z, 0.0, 1e-5);
}

TEST(math_rotate_pitch_up_raises_forward) {
    const Vec3 f = Rotate(AxisAngle({1, 0, 0}, DegToRad(30.0f)), {0, 0, -1});
    CHECK_NEAR(f.y, 0.5, 1e-5);
    CHECK_NEAR(f.z, -std::cos(DegToRad(30.0f)), 1e-5);
}

TEST(math_wrap_pi) {
    CHECK_NEAR(WrapPi(1.5f * kPi), -0.5 * kPi, 1e-5);
    CHECK_NEAR(WrapPi(-1.5f * kPi), 0.5 * kPi, 1e-5);
    CHECK_NEAR(WrapPi(0.25f), 0.25, 1e-6);
    CHECK_NEAR(WrapPi(std::numeric_limits<float>::quiet_NaN()), 0.0, 0.0);
}

TEST(math_unit_quat_rejects_bad_reads) {
    CHECK(IsUnitQuat({0, 0, 0, 1}));
    CHECK(!IsUnitQuat({0, 0, 0, 0}));
    CHECK(!IsUnitQuat({0, 0, 0, 2}));
    CHECK(!IsUnitQuat({std::numeric_limits<float>::quiet_NaN(), 0, 0, 1}));
    CHECK(!IsUnitQuat({std::numeric_limits<float>::infinity(), 0, 0, 1}));
}

TEST(math_axis_map_validation) {
    CHECK(IsValidAxisMap(AxisMap{}));
    CHECK(IsValidAxisMap(AxisMap{{0, 2, 1}, {1, 1, -1}}));
    CHECK(!IsValidAxisMap(AxisMap{{0, 0, 1}, {1, 1, 1}}));
    CHECK(!IsValidAxisMap(AxisMap{{0, 1, 3}, {1, 1, 1}}));
    CHECK(!IsValidAxisMap(AxisMap{{0, 1, 2}, {1, 0, 1}}));
}

TEST(math_determinant_of_axis_maps) {
    CHECK(Determinant(AxisMap{}) == 1);
    CHECK(Determinant(AxisMap{{0, 2, 1}, {1, 1, -1}}) == 1);   // swap (odd) times one flip (odd)
    CHECK(Determinant(AxisMap{{0, 1, 2}, {1, 1, -1}}) == -1);  // one flip
    CHECK(Determinant(AxisMap{{0, 2, 1}, {1, 1, 1}}) == -1);   // a bare swap
    CHECK(Determinant(AxisMap{{1, 2, 0}, {1, 1, 1}}) == 1);    // a cyclic permutation is even
}

TEST(math_remap_polar_follows_the_map) {
    // internal = (raw x, raw z, -raw y)
    const Vec3 out = RemapPolar({1.0f, 2.0f, 3.0f}, AxisMap{{0, 2, 1}, {1, 1, -1}});
    CHECK_NEAR(out.x, 1.0, 0.0);
    CHECK_NEAR(out.y, 3.0, 0.0);
    CHECK_NEAR(out.z, -2.0, 0.0);
}

TEST(math_remap_axial_equals_polar_for_proper_maps) {
    const AxisMap map{{0, 2, 1}, {1, 1, -1}};
    const Vec3 p = RemapPolar({0.3f, -0.5f, 0.9f}, map);
    const Vec3 a = RemapAxial({0.3f, -0.5f, 0.9f}, map);
    CHECK_NEAR(a.x, p.x, 0.0);
    CHECK_NEAR(a.y, p.y, 0.0);
    CHECK_NEAR(a.z, p.z, 0.0);
}

TEST(math_remap_axial_flips_for_improper_maps) {
    // Mirror the Z axis. A rotation about X reverses its sense under a mirror; a rotation about the mirrored axis
    // itself keeps its sense. The polar vector would get it backwards.
    const AxisMap mirrorZ{{0, 1, 2}, {1, 1, -1}};
    const Vec3 a = RemapAxial({1.0f, 2.0f, 3.0f}, mirrorZ);
    CHECK_NEAR(a.x, -1.0, 0.0);
    CHECK_NEAR(a.y, -2.0, 0.0);
    CHECK_NEAR(a.z, 3.0, 0.0);
    const Vec3 p = RemapPolar({1.0f, 2.0f, 3.0f}, mirrorZ);
    CHECK_NEAR(p.z, -3.0, 0.0);
}

TEST(math_remap_axial_matches_rotating_the_polar_vector_a_quarter_turn) {
    // Physical cross-check with a proper map: rotating polar vector v about axis w, then mapping, equals mapping
    // both first. d/dt v = w x v must commute with the map.
    const AxisMap map{{0, 2, 1}, {1, 1, -1}};
    const Vec3 v{0.2f, 0.7f, -0.4f};
    const Vec3 w{0.5f, -0.3f, 0.8f};
    const Vec3 rawRate = Cross(w, v);
    const Vec3 mappedRate = RemapPolar(rawRate, map);
    const Vec3 rateOfMapped = Cross(RemapAxial(w, map), RemapPolar(v, map));
    CHECK_NEAR(mappedRate.x, rateOfMapped.x, 1e-6);
    CHECK_NEAR(mappedRate.y, rateOfMapped.y, 1e-6);
    CHECK_NEAR(mappedRate.z, rateOfMapped.z, 1e-6);

    // Same identity for an improper map, which only holds because of the determinant factor.
    const AxisMap mirror{{0, 1, 2}, {1, -1, 1}};
    const Vec3 rate2 = RemapPolar(Cross(w, v), mirror);
    const Vec3 rate2b = Cross(RemapAxial(w, mirror), RemapPolar(v, mirror));
    CHECK_NEAR(rate2.x, rate2b.x, 1e-6);
    CHECK_NEAR(rate2.y, rate2b.y, 1e-6);
    CHECK_NEAR(rate2.z, rate2b.z, 1e-6);
}

TEST(math_remap_invalid_map_returns_input) {
    const AxisMap bad{{0, 0, 1}, {1, 1, 1}};
    const Vec3 p = RemapPolar({1.0f, 2.0f, 3.0f}, bad);
    const Vec3 a = RemapAxial({1.0f, 2.0f, 3.0f}, bad);
    CHECK_NEAR(p.y, 2.0, 0.0);
    CHECK_NEAR(a.z, 3.0, 0.0);
}

TEST(math_vec3_helpers) {
    CHECK_NEAR(Length(Vec3{3, 4, 12}), 13.0, 1e-6);
    CHECK_NEAR(Dot(Vec3{1, 2, 3}, Vec3{4, -5, 6}), 12.0, 1e-6);
    const Vec3 c = Cross({1, 0, 0}, {0, 1, 0});
    CHECK_NEAR(c.z, 1.0, 0.0);
    CHECK_NEAR(c.x, 0.0, 0.0);
}

TEST(math_quaternion_helpers) {
    const Quat a = AxisAngle({0, 1, 0}, DegToRad(30.0f));
    const Quat b = AxisAngle({0, 1, 0}, DegToRad(60.0f));
    const Quat ab = Mul(a, b);
    const Quat expected = AxisAngle({0, 1, 0}, DegToRad(90.0f));
    CHECK_NEAR(ab.y, expected.y, 1e-6);
    CHECK_NEAR(ab.w, expected.w, 1e-6);

    const Quat id = Mul(a, Conjugate(a));
    CHECK_NEAR(id.w, 1.0, 1e-6);
    CHECK_NEAR(id.y, 0.0, 1e-6);

    const Quat rv = FromRotationVector({0.0f, 0.0f, DegToRad(40.0f)});
    const Quat rvExpected = AxisAngle({0, 0, 1}, DegToRad(40.0f));
    CHECK_NEAR(rv.z, rvExpected.z, 1e-6);
    CHECK_NEAR(rv.w, rvExpected.w, 1e-6);

    const Quat zero = FromRotationVector({0, 0, 0});
    CHECK_NEAR(zero.w, 1.0, 0.0);

    const Quat n = Normalized(Quat{0, 0, 0, 0});
    CHECK_NEAR(n.w, 1.0, 0.0);
    const Quat scaled = Normalized(Quat{0, 0, 0, 5});
    CHECK_NEAR(scaled.w, 1.0, 1e-6);
}

TEST(math_yaw_of_orientation) {
    CHECK_NEAR(*hm::YawOf(hm::Quat{}), 0.0, 1e-6);
    const hm::Quat left = hm::FromRotationVector(hm::Vec3{0.0f, hm::DegToRad(30.0f), 0.0f});
    CHECK_NEAR(*hm::YawOf(left), hm::DegToRad(30.0f), 1e-5);
    // looking up or tilting the head does not change the heading
    const hm::Quat pitch = hm::FromRotationVector(hm::Vec3{hm::DegToRad(40.0f), 0.0f, 0.0f});
    const hm::Quat roll = hm::FromRotationVector(hm::Vec3{0.0f, 0.0f, hm::DegToRad(25.0f)});
    CHECK_NEAR(*hm::YawOf(hm::Mul(left, hm::Mul(pitch, roll))), hm::DegToRad(30.0f), 1e-4);
    // straight up: no heading
    CHECK(!hm::YawOf(hm::FromRotationVector(hm::Vec3{hm::DegToRad(90.0f), 0.0f, 0.0f})).has_value());
    CHECK(!hm::YawOf(hm::Quat{0.0f, 0.0f, 0.0f, 0.0f}).has_value());
}
