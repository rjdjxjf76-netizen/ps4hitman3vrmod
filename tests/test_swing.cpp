#include <algorithm>
#include <cmath>
#include <limits>

#include "math3d.hpp"
#include "swing.hpp"
#include "test_framework.hpp"

using namespace hm;

namespace {

constexpr float kInf = std::numeric_limits<float>::infinity();
constexpr float kNan = std::numeric_limits<float>::quiet_NaN();

}  // namespace

TEST(swing_attack_follows_a_first_order_response) {
    SwingSettings s;
    SwingState st;
    // One time constant of attack: 1 - 1/e of the way to the input.
    const float env = UpdateSwingEnvelope(st, 10.0f, s.attackMs * 0.001f, s);
    CHECK_NEAR(env, 10.0 * (1.0 - std::exp(-1.0)), 1e-4);
}

TEST(swing_release_is_slower_than_attack) {
    SwingSettings s;
    SwingState st;
    st.envelope = 10.0f;
    // One release time constant (300 ms) as thirty 10 ms steps; a single 300 ms step would count as a gap.
    for (int i = 0; i < 30; ++i) (void)UpdateSwingEnvelope(st, 0.0f, 0.01f, s);
    CHECK_NEAR(st.envelope, 10.0 * std::exp(-1.0), 1e-3);

    SwingState up;
    SwingState down;
    down.envelope = 10.0f;
    (void)UpdateSwingEnvelope(up, 10.0f, 0.05f, s);
    (void)UpdateSwingEnvelope(down, 0.0f, 0.05f, s);
    CHECK(up.envelope > 10.0f - down.envelope);  // the rise covers more ground than the fall in the same time
}

TEST(swing_zero_time_constant_follows_instantly) {
    SwingSettings s;
    s.attackMs = 0.0f;
    s.releaseMs = 0.0f;
    SwingState st;
    CHECK_NEAR(UpdateSwingEnvelope(st, 7.0f, 0.01f, s), 7.0, 0.0);
    CHECK_NEAR(UpdateSwingEnvelope(st, 1.0f, 0.01f, s), 1.0, 0.0);
}

TEST(swing_ignores_bad_input_and_zero_steps) {
    SwingSettings s;
    SwingState st;
    st.envelope = 5.0f;
    CHECK_NEAR(UpdateSwingEnvelope(st, kNan, 0.01f, s), 5.0, 0.0);
    CHECK_NEAR(UpdateSwingEnvelope(st, kInf, 0.01f, s), 5.0, 0.0);
    CHECK_NEAR(UpdateSwingEnvelope(st, -3.0f, 0.01f, s), 5.0, 0.0);
    CHECK_NEAR(UpdateSwingEnvelope(st, 9.0f, 0.0f, s), 5.0, 0.0);
    CHECK_NEAR(UpdateSwingEnvelope(st, 9.0f, -0.01f, s), 5.0, 0.0);
    CHECK_NEAR(UpdateSwingEnvelope(st, 9.0f, kNan, s), 5.0, 0.0);
}

TEST(swing_a_long_gap_resets_instead_of_snapping_to_one_sample) {
    SwingSettings s;
    SwingState st;
    st.envelope = 6.0f;
    CHECK_NEAR(UpdateSwingEnvelope(st, 12.0f, kSwingMaxStepSeconds + 0.01f, s), 0.0, 0.0);
    CHECK_NEAR(st.envelope, 0.0, 0.0);
}

TEST(swing_forward_maps_linearly_between_min_and_full) {
    SwingSettings s;  // min 2.5, full 8.0
    CHECK_NEAR(SwingToForward(0.0f, s), 0.0, 0.0);
    CHECK_NEAR(SwingToForward(2.5f, s), 0.0, 1e-6);
    CHECK_NEAR(SwingToForward(2.5f + 5.5f * 0.5f, s), 0.5, 1e-5);
    CHECK_NEAR(SwingToForward(8.0f, s), 1.0, 1e-6);
    CHECK_NEAR(SwingToForward(40.0f, s), 1.0, 0.0);
}

TEST(swing_forward_is_monotonic_in_swing_speed) {
    SwingSettings s;
    float prev = -1.0f;
    for (float env = 0.0f; env <= 12.0f; env += 0.25f) {
        const float f = SwingToForward(env, s);
        CHECK(f >= prev);
        prev = f;
    }
}

TEST(swing_forward_honours_cap_and_curve) {
    SwingSettings s;
    s.stickMax = 0.6f;
    CHECK_NEAR(SwingToForward(100.0f, s), 0.6, 1e-6);

    s.stickMax = 1.0f;
    s.curveExponent = 2.0f;
    CHECK_NEAR(SwingToForward(2.5f + 5.5f * 0.5f, s), 0.25, 1e-5);
}

TEST(swing_forward_survives_bad_input_and_a_degenerate_range) {
    SwingSettings s;
    CHECK_NEAR(SwingToForward(kNan, s), 0.0, 0.0);
    CHECK_NEAR(SwingToForward(kInf, s), 0.0, 0.0);  // a bad value fails safe: no movement

    s.minRadPerSec = 5.0f;
    s.fullRadPerSec = 5.0f;  // zero-width range must not divide by zero
    const float f = SwingToForward(5.5f, s);
    CHECK(std::isfinite(f));
    CHECK(f >= 0.0f && f <= 1.0f);
}

TEST(swing_combine_counts_only_present_hands) {
    CHECK_NEAR(CombineSwingEnvelopes({10.0f, 0.0f}, {true, true}, SwingCombine::Mean), 5.0, 1e-6);
    CHECK_NEAR(CombineSwingEnvelopes({10.0f, 0.0f}, {true, true}, SwingCombine::Max), 10.0, 1e-6);
    CHECK_NEAR(CombineSwingEnvelopes({10.0f, 99.0f}, {true, false}, SwingCombine::Mean), 10.0, 1e-6);
    CHECK_NEAR(CombineSwingEnvelopes({99.0f, 4.0f}, {false, true}, SwingCombine::Max), 4.0, 1e-6);
    CHECK_NEAR(CombineSwingEnvelopes({9.0f, 9.0f}, {false, false}, SwingCombine::Mean), 0.0, 0.0);
}

namespace {

// Synthetic pendulum-like swing: |omega| = peak * |sin(2*pi*f*t)|, sampled at `hz`. Returns the forward values over
// the last `tailSeconds`. This exercises the filter only; it says nothing about what a real arm produces.
struct SwingRun {
    float minForward = 1.0f;
    float maxForward = 0.0f;
    float meanForward = 0.0f;
};

SwingRun Simulate(float peakRadPerSec, float swingHz, float seconds, float tailSeconds, float hz = 90.0f) {
    SwingSettings s;
    SwingState st;
    const float dt = 1.0f / hz;
    SwingRun run;
    double sum = 0.0;
    int n = 0;
    for (float t = 0.0f; t < seconds; t += dt) {
        const float omega = peakRadPerSec * std::fabs(std::sin(2.0f * kPi * swingHz * t));
        (void)UpdateSwingEnvelope(st, omega, dt, s);
        if (t >= seconds - tailSeconds) {
            const float f = SwingToForward(st.envelope, s);
            run.minForward = std::min(run.minForward, f);
            run.maxForward = std::max(run.maxForward, f);
            sum += f;
            ++n;
        }
    }
    run.meanForward = n > 0 ? static_cast<float>(sum / n) : 0.0f;
    return run;
}

}  // namespace

TEST(swing_slower_swing_means_slower_and_faster_swing_means_faster) {
    const SwingRun lazy = Simulate(5.0f, 2.0f, 4.0f, 2.0f);
    const SwingRun brisk = Simulate(9.0f, 2.5f, 4.0f, 2.0f);
    const SwingRun hard = Simulate(15.0f, 3.0f, 4.0f, 2.0f);
    CHECK(lazy.meanForward < brisk.meanForward);
    CHECK(brisk.meanForward < hard.meanForward);
    CHECK(lazy.meanForward > 0.0f);   // even a lazy swing moves you
    CHECK(hard.meanForward > 0.95f);  // a hard swing reaches full deflection
}

TEST(swing_envelope_rides_through_the_zero_crossings_of_each_swing) {
    // |omega| touches zero at both ends of every swing. The stick must not stutter between 0 and full.
    const SwingRun brisk = Simulate(9.0f, 2.5f, 4.0f, 2.0f);
    CHECK(brisk.minForward > 0.0f);
    CHECK(brisk.maxForward - brisk.minForward < 0.4f);
}

TEST(swing_standing_still_gives_no_movement) {
    const SwingRun still = Simulate(0.0f, 2.0f, 3.0f, 1.0f);
    CHECK_NEAR(still.maxForward, 0.0, 0.0);

    // Small jitter well under the threshold stays inside the dead band.
    const SwingRun jitter = Simulate(1.2f, 4.0f, 3.0f, 1.0f);
    CHECK_NEAR(jitter.maxForward, 0.0, 0.0);
}

TEST(swing_stopping_the_swing_stops_the_walk) {
    SwingSettings s;
    SwingState st;
    const float dt = 1.0f / 90.0f;
    for (int i = 0; i < 180; ++i) (void)UpdateSwingEnvelope(st, 10.0f, dt, s);
    CHECK_NEAR(SwingToForward(st.envelope, s), 1.0, 1e-3);
    for (int i = 0; i < 90; ++i) (void)UpdateSwingEnvelope(st, 0.0f, dt, s);  // one second of stillness
    CHECK_NEAR(SwingToForward(st.envelope, s), 0.0, 1e-6);
}
