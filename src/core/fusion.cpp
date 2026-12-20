#include "fusion.hpp"

#include <cmath>

namespace hm {

namespace {

// Quaternion rotating unit vector `from` onto unit vector `to`.
Quat ShortestArc(Vec3 from, Vec3 to) {
    const float d = Dot(from, to);
    if (d < -0.999999f) {
        // Opposite vectors: any perpendicular axis works.
        Vec3 axis = Cross(from, Vec3{1.0f, 0.0f, 0.0f});
        if (Length(axis) < 1e-3f) axis = Cross(from, Vec3{0.0f, 1.0f, 0.0f});
        const float n = Length(axis);
        return {axis.x / n, axis.y / n, axis.z / n, 0.0f};
    }
    const Vec3 c = Cross(from, to);
    return Normalized(Quat{c.x, c.y, c.z, 1.0f + d});
}

}  // namespace

bool UpdateFusion(FusionState& st, Vec3 accelG, Vec3 gyro, float dt, const FusionSettings& s) {
    if (!IsFinite(accelG) || !IsFinite(gyro) || !std::isfinite(dt)) return st.initialized;

    const Vec3 a{accelG.x * s.accelSign, accelG.y * s.accelSign, accelG.z * s.accelSign};
    const float magnitude = Length(a);
    const bool accelOk = magnitude > 1e-6f && std::fabs(magnitude - 1.0f) <= s.accelTrustBandG;
    const Vec3 up = accelOk ? Vec3{a.x / magnitude, a.y / magnitude, a.z / magnitude} : Vec3{};

    if (!st.initialized) {
        if (!accelOk) return false;
        st.q = ShortestArc(up, Vec3{0.0f, 1.0f, 0.0f});
        st.initialized = true;
        return true;
    }
    if (!(dt > 0.0f) || dt > kFusionMaxStepSeconds) return true;

    Vec3 w = gyro;
    if (accelOk) {
        // `estimated` is where the current orientation says "up" is, in body axes. The cross product is the
        // body-frame rotation that moves it toward the measured up.
        const Vec3 estimated = Rotate(Conjugate(st.q), Vec3{0.0f, 1.0f, 0.0f});
        const Vec3 err = Cross(up, estimated);
        w = {w.x + s.accelGain * err.x, w.y + s.accelGain * err.y, w.z + s.accelGain * err.z};
    }
    st.q = Normalized(Mul(st.q, FromRotationVector(Vec3{w.x * dt, w.y * dt, w.z * dt})));
    return true;
}

}  // namespace hm
