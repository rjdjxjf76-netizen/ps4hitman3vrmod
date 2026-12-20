#pragma once

#include <array>
#include <cstdint>

namespace hm {

// Arm-swing locomotion. The swing speed of each Move (its gyroscope magnitude, which does not depend on how the
// sensor axes are mapped) is smoothed into an envelope, and the envelope becomes a forward left-stick deflection:
// slow swing = slow walk, fast swing = fast run.
//
// Every number below is an UNCALIBRATED estimate, not a measurement. The defaults come from a rough pendulum
// estimate of a relaxed arm swing (about 2.5 rad/s for a lazy swing, about 8 rad/s for a hard run swing) and have not
// been checked against a real controller. The `swing_debug` option in the INI logs the live numbers for tuning.

enum class SwingCombine : std::uint8_t {
    Mean,  // average of the connected hands: both arms swinging = full speed, one arm = about half
    Max    // the faster hand alone decides
};

struct SwingSettings {
    bool enabled = true;
    float minRadPerSec = 2.5f;   // envelope at or below this = standing still (also the dead band)
    float fullRadPerSec = 8.0f;  // envelope at or above this = full deflection
    float attackMs = 60.0f;      // smoothing time constant while the swing is speeding up
    float releaseMs = 300.0f;    // while it is slowing down; must bridge the zero-crossings at the ends of each swing
    float stickMax = 1.0f;       // cap on the forward deflection (0..1)
    float curveExponent = 1.0f;  // 1 = linear speed, >1 = gentler at low swing speed, <1 = more eager
    SwingCombine combine = SwingCombine::Mean;
    bool debugLog = false;       // log peak and envelope about once per second
};

struct SwingState {
    float envelope = 0.0f;  // smoothed rad/s
};

// A step longer than this is a gap (menu, pause, hitch), not a measurement: the envelope resets to zero.
inline constexpr float kSwingMaxStepSeconds = 0.25f;

// Feeds one gyroscope magnitude (rad/s, must be finite and >= 0; anything else is ignored) and returns the envelope.
// dt <= 0 leaves the envelope unchanged.
float UpdateSwingEnvelope(SwingState& state, float omegaMagnitude, float dtSeconds, const SwingSettings& s);

// Combines the envelopes of the hands that are present. No hand present gives 0.
[[nodiscard]] float CombineSwingEnvelopes(const std::array<float, 2>& envelope, const std::array<bool, 2>& present,
                                          SwingCombine mode);

// Envelope (rad/s) -> forward deflection 0..stickMax. Non-finite input gives 0.
[[nodiscard]] float SwingToForward(float envelope, const SwingSettings& s);

}  // namespace hm
