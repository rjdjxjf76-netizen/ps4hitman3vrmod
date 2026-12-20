#include "swing.hpp"

#include <algorithm>
#include <cmath>

namespace hm {

float UpdateSwingEnvelope(SwingState& state, float omega, float dt, const SwingSettings& s) {
    if (!std::isfinite(dt) || dt <= 0.0f) return state.envelope;
    if (dt > kSwingMaxStepSeconds) {
        state.envelope = 0.0f;
        return state.envelope;
    }
    if (!std::isfinite(omega) || omega < 0.0f) return state.envelope;

    const float tauMs = omega > state.envelope ? s.attackMs : s.releaseMs;
    if (!(tauMs > 0.0f)) {
        state.envelope = omega;
    } else {
        const float alpha = 1.0f - std::exp(-dt / (tauMs * 0.001f));
        state.envelope += (omega - state.envelope) * alpha;
    }
    return state.envelope;
}

float CombineSwingEnvelopes(const std::array<float, 2>& envelope, const std::array<bool, 2>& present,
                            SwingCombine mode) {
    float sum = 0.0f;
    float peak = 0.0f;
    int count = 0;
    for (std::size_t i = 0; i < envelope.size(); ++i) {
        if (!present[i]) continue;
        sum += envelope[i];
        peak = std::max(peak, envelope[i]);
        ++count;
    }
    if (count == 0) return 0.0f;
    return mode == SwingCombine::Max ? peak : sum / static_cast<float>(count);
}

float SwingToForward(float envelope, const SwingSettings& s) {
    if (!std::isfinite(envelope)) return 0.0f;
    const float span = std::max(s.fullRadPerSec - s.minRadPerSec, 1e-3f);
    const float t = std::clamp((envelope - s.minRadPerSec) / span, 0.0f, 1.0f);
    const float shaped = std::pow(t, s.curveExponent);
    return std::clamp(shaped, 0.0f, 1.0f) * std::clamp(s.stickMax, 0.0f, 1.0f);
}

}  // namespace hm
