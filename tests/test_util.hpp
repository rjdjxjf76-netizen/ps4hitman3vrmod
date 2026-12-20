#pragma once

#include <cmath>

#include "aim.hpp"
#include "math3d.hpp"

namespace testutil {

inline hm::Quat AxisAngle(hm::Vec3 unitAxis, float radians) {
    const float s = std::sin(radians * 0.5f);
    return {unitAxis.x * s, unitAxis.y * s, unitAxis.z * s, std::cos(radians * 0.5f)};
}

// Orientation whose forward (-Z) points at the given yaw (+ toward +X) and pitch (+ up), in degrees.
inline hm::Quat YawPitch(float yawDeg, float pitchDeg) {
    const hm::Quat pitch = AxisAngle({1.0f, 0.0f, 0.0f}, hm::DegToRad(pitchDeg));
    const hm::Quat yaw = AxisAngle({0.0f, 1.0f, 0.0f}, -hm::DegToRad(yawDeg));
    return hm::Mul(yaw, pitch);
}

// Settings with every shaping stage off, so tests see the raw angle-to-stick mapping.
inline hm::AimSettings Plain() {
    hm::AimSettings s;
    s.deadzone = 0.0f;
    s.curveExponent = 1.0f;
    s.smoothingMs = 0.0f;
    return s;
}

}  // namespace testutil
