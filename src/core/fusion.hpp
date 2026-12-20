#pragma once

#include "math3d.hpp"

namespace hm {

// IMU-only orientation (libSceMove reports acceleration and angular velocity, no orientation).
// Mahony-style complementary filter: gyroscope integration, with gravity from the accelerometer pulling roll and
// pitch back so they do not drift. Yaw has no reference and WILL drift; the Select button recenters it.
//
// Inputs are already in the internal coordinate system (math3d.hpp): +Y up, acceleration in G, rate in rad/s,
// both expressed in the controller's own (body) axes. The result is body -> world.
struct FusionSettings {
    float accelGain = 1.0f;        // 1/s, how fast gravity corrects tilt. UNCALIBRATED
    float accelTrustBandG = 0.2f;  // acceleration is ignored while | |a| - 1 G | exceeds this. UNCALIBRATED
    float accelSign = 1.0f;        // +1: a resting sensor reads +1 G toward "up". -1: it reads toward "down". UNVERIFIED
};

struct FusionState {
    Quat q{};
    bool initialized = false;
};

// A step longer than this is not integrated (the gyroscope has no data across the gap).
inline constexpr float kFusionMaxStepSeconds = 0.1f;

// Returns true when state.q is a valid orientation. The first call needs a trustworthy acceleration reading to
// start; until one arrives it returns false. Non-finite input leaves the state untouched.
bool UpdateFusion(FusionState& state, Vec3 accelG, Vec3 gyroRadPerSec, float dtSeconds, const FusionSettings& s);

}  // namespace hm
