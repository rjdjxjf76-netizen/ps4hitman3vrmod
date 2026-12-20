#include "aim.hpp"

#include <algorithm>
#include <cmath>

namespace hm {

namespace {

constexpr float kMinHorizontal = 0.05f;  // |forward| projected on the ground plane; below this yaw is undefined
constexpr float kMaxDt = 0.25f;          // a frame gap longer than this is a stall, not motion

float ClampOr(float value, float lo, float hi, float fallback) {
    if (!std::isfinite(value)) return fallback;
    return std::clamp(value, lo, hi);
}

bool DtUsable(float dt) { return std::isfinite(dt) && dt > 0.0f && dt <= kMaxDt; }

}  // namespace

AimAngles ForwardAngles(const Quat& orientation) {
    AimAngles out;
    if (!IsUnitQuat(orientation)) return out;

    const Vec3 f = Rotate(orientation, {0.0f, 0.0f, -1.0f});
    const float horizontal = std::sqrt(f.x * f.x + f.z * f.z);
    if (horizontal < kMinHorizontal) return out;

    out.yaw = std::atan2(f.x, -f.z);
    out.pitch = std::atan2(f.y, horizontal);
    out.valid = true;
    return out;
}

AimSettings Sanitized(AimSettings s) {
    const AimSettings d{};
    s.maxYawDeg = ClampOr(s.maxYawDeg, 1.0f, 180.0f, d.maxYawDeg);
    s.maxPitchDeg = ClampOr(s.maxPitchDeg, 1.0f, 89.0f, d.maxPitchDeg);
    s.maxRateDegPerSec = ClampOr(s.maxRateDegPerSec, 10.0f, 2000.0f, d.maxRateDegPerSec);
    s.deadzone = ClampOr(s.deadzone, 0.0f, 0.95f, d.deadzone);
    s.curveExponent = ClampOr(s.curveExponent, 0.25f, 4.0f, d.curveExponent);
    s.smoothingMs = ClampOr(s.smoothingMs, 0.0f, 500.0f, d.smoothingMs);
    return s;
}

Vec2 ClampMagnitude(Vec2 v, float maxLength) {
    const float m = Length(v);
    if (m <= maxLength || m <= 0.0f) return v;
    const float s = maxLength / m;
    return {v.x * s, v.y * s};
}

Vec2 ApplyRadialDeadzone(Vec2 v, float deadzone) {
    const float dz = std::clamp(deadzone, 0.0f, 0.99f);
    const float m = Length(v);
    if (m <= dz || m <= 0.0f) return {};
    const float rescaled = (std::min(m, 1.0f) - dz) / (1.0f - dz);
    const float s = rescaled / m;
    return {v.x * s, v.y * s};
}

Vec2 ApplyCurve(Vec2 v, float exponent) {
    const float m = Length(v);
    if (m <= 0.0f) return {};
    const float shaped = std::pow(std::min(m, 1.0f), exponent);
    const float s = shaped / m;
    return {v.x * s, v.y * s};
}

Vec2 SmoothTowards(Vec2 current, Vec2 target, float dtSeconds, float tauMs) {
    if (!(tauMs > 0.0f) || !DtUsable(dtSeconds)) return target;
    const float alpha = 1.0f - std::exp(-dtSeconds / (tauMs * 0.001f));
    return {current.x + (target.x - current.x) * alpha, current.y + (target.y - current.y) * alpha};
}

void Recenter(AimState& state, const Quat& orientation) {
    state = AimState{};
    const AimAngles a = ForwardAngles(orientation);
    if (!a.valid) return;
    state.hasReference = true;
    state.refYaw = a.yaw;
    state.refPitch = a.pitch;
}

Vec2 UpdateAim(AimState& state, const Quat& orientation, float dtSeconds, const AimSettings& rawSettings) {
    const AimSettings cfg = Sanitized(rawSettings);
    const AimAngles a = ForwardAngles(orientation);
    const bool dtOk = DtUsable(dtSeconds);

    Vec2 target{};
    if (a.valid) {
        if (!state.hasReference) {
            state.hasReference = true;
            state.refYaw = a.yaw;
            state.refPitch = a.pitch;
        }

        if (cfg.mode == AimMode::Deflection) {
            target.x = WrapPi(a.yaw - state.refYaw) / DegToRad(cfg.maxYawDeg);
            target.y = (a.pitch - state.refPitch) / DegToRad(cfg.maxPitchDeg);
        } else if (state.hasPrev && dtOk) {
            const float maxRate = DegToRad(cfg.maxRateDegPerSec);
            target.x = WrapPi(a.yaw - state.prevYaw) / dtSeconds / maxRate;
            target.y = (a.pitch - state.prevPitch) / dtSeconds / maxRate;
        }

        state.prevYaw = a.yaw;
        state.prevPitch = a.pitch;
        state.hasPrev = true;
    } else {
        state.hasPrev = false;
    }

    if (cfg.invertPitch) target.y = -target.y;

    target = ClampMagnitude(target, 1.0f);
    target = ApplyRadialDeadzone(target, cfg.deadzone);
    target = ApplyCurve(target, cfg.curveExponent);

    state.smoothed = SmoothTowards(state.smoothed, target, dtSeconds, cfg.smoothingMs);
    return state.smoothed;
}

}  // namespace hm
