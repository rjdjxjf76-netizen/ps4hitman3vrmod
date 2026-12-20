#pragma once

#include "math3d.hpp"

namespace hm {

enum class AimMode {
    // Stick deflection is proportional to how far the controller points away from the recentered direction.
    Deflection,
    // Stick deflection is proportional to how fast the pointing direction is changing.
    Rate,
};

// Every numeric default below is UNCALIBRATED. They are starting points to tune in the INI, not measured values.
struct AimSettings {
    AimMode mode = AimMode::Deflection;
    float maxYawDeg = 35.0f;          // Deflection: yaw offset that gives full stick
    float maxPitchDeg = 25.0f;        // Deflection: pitch offset that gives full stick
    float maxRateDegPerSec = 180.0f;  // Rate: turn speed that gives full stick
    float deadzone = 0.08f;           // radial, in normalized stick units
    float curveExponent = 1.0f;       // 1 = linear, >1 = softer near center
    float smoothingMs = 30.0f;        // exponential smoothing time constant, 0 = off
    bool invertPitch = false;
};

struct AimState {
    bool hasReference = false;
    float refYaw = 0.0f;
    float refPitch = 0.0f;
    bool hasPrev = false;
    float prevYaw = 0.0f;
    float prevPitch = 0.0f;
    Vec2 smoothed{};
};

struct AimAngles {
    float yaw = 0.0f;    // radians, + toward +X
    float pitch = 0.0f;  // radians, + toward +Y
    bool valid = false;  // false for non-unit input or a pointing direction within ~3 degrees of vertical
};

[[nodiscard]] AimAngles ForwardAngles(const Quat& orientation);

// Clamps every field into a safe range; non-finite values fall back to the defaults.
[[nodiscard]] AimSettings Sanitized(AimSettings settings);

[[nodiscard]] Vec2 ClampMagnitude(Vec2 v, float maxLength);
[[nodiscard]] Vec2 ApplyRadialDeadzone(Vec2 v, float deadzone);
[[nodiscard]] Vec2 ApplyCurve(Vec2 v, float exponent);
[[nodiscard]] Vec2 SmoothTowards(Vec2 current, Vec2 target, float dtSeconds, float tauMs);

// Makes the current pointing direction the neutral one. An invalid orientation clears the reference,
// and the next valid sample becomes the reference.
void Recenter(AimState& state, const Quat& orientation);

// Returns the normalized stick (+x right, +y up, magnitude <= 1) for this frame.
// The first valid sample after construction or Recenter() becomes the reference if none is set.
[[nodiscard]] Vec2 UpdateAim(AimState& state, const Quat& orientation, float dtSeconds, const AimSettings& settings);

}  // namespace hm
