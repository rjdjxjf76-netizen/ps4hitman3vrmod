#pragma once

// Coordinate system used by everything in src/core:
//   right-handed, +X right, +Y up, +Z toward the player (forward is -Z)
//   angles in radians; yaw is positive toward +X, pitch is positive toward +Y
//   quaternions are Hamilton (x, y, z, w) and rotate a vector as q * v * q^-1
// Raw sensor vectors are converted into this system by RemapPolar() / RemapAxial().

#include <array>
#include <optional>

namespace hm {

inline constexpr float kPi = 3.14159265358979323846f;

struct Vec2 {
    float x = 0.0f;
    float y = 0.0f;
};

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

struct Quat {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 1.0f;
};

constexpr float DegToRad(float degrees) { return degrees * (kPi / 180.0f); }
constexpr float RadToDeg(float radians) { return radians * (180.0f / kPi); }

[[nodiscard]] bool IsFinite(Vec2 v);
[[nodiscard]] bool IsFinite(Vec3 v);
[[nodiscard]] bool IsFinite(Quat q);
[[nodiscard]] float Length(Vec2 v);
[[nodiscard]] float Norm(Quat q);

// Finite and within |norm - 1| <= tolerance. Anything else is a bad read, not something to renormalize.
[[nodiscard]] bool IsUnitQuat(Quat q, float tolerance = 0.05f);

[[nodiscard]] Vec3 Rotate(Quat q, Vec3 v);

// Maps any angle into [-pi, pi). Non-finite input gives 0.
[[nodiscard]] float WrapPi(float radians);

// Heading of an orientation: radians about +Y, 0 = facing -Z, positive = turned to the left. nullopt for a bad
// quaternion or when it faces so nearly straight up or down that the heading means nothing.
[[nodiscard]] std::optional<float> YawOf(Quat q);

// Signed axis permutation: internal axis i = sign[i] * raw axis from[i].
struct AxisMap {
    std::array<int, 3> from{0, 1, 2};
    std::array<int, 3> sign{1, 1, 1};
};

[[nodiscard]] bool IsValidAxisMap(const AxisMap& map);

// +1 for a proper (rotation) map, -1 for an improper one (the map flips handedness).
[[nodiscard]] int Determinant(const AxisMap& map);

// Re-expresses a raw polar vector (acceleration) in the internal coordinate system.
// An invalid map returns the input unchanged.
[[nodiscard]] Vec3 RemapPolar(Vec3 raw, const AxisMap& map);

// Re-expresses a raw axial vector (angular velocity) in the internal coordinate system. Differs from RemapPolar by
// the map's determinant, because the rotation sense of a pseudovector flips when handedness flips.
// An invalid map returns the input unchanged.
[[nodiscard]] Vec3 RemapAxial(Vec3 raw, const AxisMap& map);

[[nodiscard]] float Length(Vec3 v);
[[nodiscard]] Vec3 Cross(Vec3 a, Vec3 b);
[[nodiscard]] float Dot(Vec3 a, Vec3 b);

// Hamilton product a * b (apply b first, then a).
[[nodiscard]] Quat Mul(Quat a, Quat b);
[[nodiscard]] Quat Conjugate(Quat q);

// Unit quaternion for a rotation by |rotationVector| radians about rotationVector. Zero vector gives identity.
[[nodiscard]] Quat FromRotationVector(Vec3 rotationVector);

// Scales to unit length. A zero or non-finite quaternion becomes the identity.
[[nodiscard]] Quat Normalized(Quat q);

}  // namespace hm
