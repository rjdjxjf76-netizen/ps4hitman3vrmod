#include "math3d.hpp"

#include <cmath>

namespace hm {

bool IsFinite(Vec2 v) { return std::isfinite(v.x) && std::isfinite(v.y); }
bool IsFinite(Vec3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
bool IsFinite(Quat q) {
    return std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z) && std::isfinite(q.w);
}

float Length(Vec2 v) { return std::sqrt(v.x * v.x + v.y * v.y); }

float Norm(Quat q) { return std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w); }

bool IsUnitQuat(Quat q, float tolerance) {
    if (!IsFinite(q)) return false;
    return std::fabs(Norm(q) - 1.0f) <= tolerance;
}

Vec3 Rotate(Quat q, Vec3 v) {
    // v' = v + w*t + u x t, with u = (x, y, z) and t = 2 * (u x v)
    const Vec3 t{2.0f * (q.y * v.z - q.z * v.y),
                 2.0f * (q.z * v.x - q.x * v.z),
                 2.0f * (q.x * v.y - q.y * v.x)};
    return {v.x + q.w * t.x + (q.y * t.z - q.z * t.y),
            v.y + q.w * t.y + (q.z * t.x - q.x * t.z),
            v.z + q.w * t.z + (q.x * t.y - q.y * t.x)};
}

float WrapPi(float radians) {
    if (!std::isfinite(radians)) return 0.0f;
    constexpr float kTwoPi = 2.0f * kPi;
    float a = std::fmod(radians + kPi, kTwoPi);
    if (a < 0.0f) a += kTwoPi;
    return a - kPi;
}

bool IsValidAxisMap(const AxisMap& map) {
    std::array<bool, 3> seen{};
    for (std::size_t i = 0; i < 3; ++i) {
        const int f = map.from[i];
        if (f < 0 || f > 2 || seen[static_cast<std::size_t>(f)]) return false;
        seen[static_cast<std::size_t>(f)] = true;
        if (map.sign[i] != 1 && map.sign[i] != -1) return false;
    }
    return true;
}

int Determinant(const AxisMap& map) {
    int inversions = 0;
    for (std::size_t i = 0; i < 3; ++i) {
        for (std::size_t j = i + 1; j < 3; ++j) {
            if (map.from[i] > map.from[j]) ++inversions;
        }
    }
    int det = (inversions % 2 == 0) ? 1 : -1;
    for (std::size_t i = 0; i < 3; ++i) det *= map.sign[i];
    return det;
}

namespace {
Vec3 ApplyMap(Vec3 raw, const AxisMap& map, int extraSign) {
    const float u[3] = {raw.x, raw.y, raw.z};
    float out[3];
    for (std::size_t i = 0; i < 3; ++i) {
        out[i] = static_cast<float>(extraSign * map.sign[i]) * u[map.from[i]];
    }
    return {out[0], out[1], out[2]};
}
}  // namespace

Vec3 RemapPolar(Vec3 raw, const AxisMap& map) {
    if (!IsValidAxisMap(map)) return raw;
    return ApplyMap(raw, map, 1);
}

Vec3 RemapAxial(Vec3 raw, const AxisMap& map) {
    if (!IsValidAxisMap(map)) return raw;
    return ApplyMap(raw, map, Determinant(map));
}

float Length(Vec3 v) { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }

Vec3 Cross(Vec3 a, Vec3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

float Dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

Quat Mul(Quat a, Quat b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
            a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

Quat Conjugate(Quat q) { return {-q.x, -q.y, -q.z, q.w}; }

Quat FromRotationVector(Vec3 v) {
    const float angle = Length(v);
    if (!(angle > 1e-12f) || !std::isfinite(angle)) return {};
    // Separate floats: with the OpenOrbis libc++ std::cos(float) may resolve to the double overload, which cannot
    // be narrowed inside a braced initializer (found by the first CI build).
    const float half = angle * 0.5f;
    const float s = static_cast<float>(std::sin(half)) / angle;
    const float c = static_cast<float>(std::cos(half));
    return {v.x * s, v.y * s, v.z * s, c};
}

Quat Normalized(Quat q) {
    const float n = Norm(q);
    if (!(n > 1e-12f) || !std::isfinite(n)) return {};
    const float inv = 1.0f / n;
    return {q.x * inv, q.y * inv, q.z * inv, q.w * inv};
}

std::optional<float> YawOf(Quat q) {
    if (!IsUnitQuat(q, 0.1f)) return std::nullopt;
    const Vec3 forward = Rotate(q, Vec3{0.0f, 0.0f, -1.0f});
    constexpr float kMinHorizontal = 0.3f;  // about 72 degrees up or down
    if (!(std::sqrt(forward.x * forward.x + forward.z * forward.z) >= kMinHorizontal)) return std::nullopt;
    return std::atan2(-forward.x, -forward.z);
}

}  // namespace hm
