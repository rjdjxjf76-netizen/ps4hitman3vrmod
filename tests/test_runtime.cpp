#include <limits>
#include <memory>
#include <optional>

#include "runtime.hpp"
#include "test_framework.hpp"
#include "test_util.hpp"

using namespace hm;
using namespace testutil;

namespace {

class FakeMoveSource final : public MoveSource {
public:
    bool startResult = true;
    bool started = false;
    int polls = 0;
    int stops = 0;
    std::array<MoveSample, 2> samples{};

    bool Start() override {
        started = true;
        return startResult;
    }
    void Poll(std::array<MoveSample, 2>& out) override {
        ++polls;
        out = samples;
    }
    void Stop() override { ++stops; }
};

struct Rig {
    std::unique_ptr<FakeMoveSource> fake;  // the runtime only borrows it
    std::unique_ptr<Runtime> runtime;
};

Rig MakeRig(Config cfg = {}) {
    Rig rig;
    rig.fake = std::make_unique<FakeMoveSource>();
    rig.runtime = std::make_unique<Runtime>(cfg, rig.fake.get());
    return rig;
}

}  // namespace

TEST(runtime_is_inactive_until_started) {
    Rig rig = MakeRig();
    CHECK(!rig.runtime->active());
    CHECK(!rig.runtime->OverlayFor(1, true, 10000).has_value());
    CHECK(rig.fake->polls == 0);
}

TEST(runtime_start_failure_gates_the_feature) {
    Rig rig = MakeRig();
    rig.fake->startResult = false;
    CHECK(!rig.runtime->Start());
    CHECK(!rig.runtime->active());
    CHECK(!rig.runtime->OverlayFor(1, true, 10000).has_value());
    rig.runtime->Stop();
    CHECK(rig.fake->stops == 0);  // never started, so nothing to stop
}

TEST(runtime_disabled_config_never_touches_the_source) {
    Config cfg;
    cfg.enabled = false;
    Rig rig = MakeRig(cfg);
    CHECK(!rig.runtime->Start());
    CHECK(!rig.fake->started);
}

TEST(runtime_tracks_only_the_first_pad_handle) {
    Rig rig = MakeRig();
    CHECK(rig.runtime->Start());
    CHECK(rig.runtime->OverlayFor(5, true, 10000).has_value());
    CHECK(!rig.runtime->OverlayFor(7, true, 20000).has_value());
    CHECK(rig.runtime->OverlayFor(5, true, 30000).has_value());
}

TEST(runtime_inject_all_handles_option) {
    Config cfg;
    cfg.injectAllHandles = true;
    Rig rig = MakeRig(cfg);
    CHECK(rig.runtime->Start());
    CHECK(rig.runtime->OverlayFor(5, true, 10000).has_value());
    CHECK(rig.runtime->OverlayFor(7, true, 20000).has_value());
}

TEST(runtime_ignores_disconnected_pads_without_claiming_the_handle) {
    Rig rig = MakeRig();
    CHECK(rig.runtime->Start());
    CHECK(!rig.runtime->OverlayFor(3, false, 10000).has_value());
    CHECK(rig.runtime->OverlayFor(5, true, 20000).has_value());  // handle 3 was never claimed
}

TEST(runtime_reuses_the_overlay_for_back_to_back_reads) {
    Rig rig = MakeRig();
    CHECK(rig.runtime->Start());
    (void)rig.runtime->OverlayFor(5, true, 100000);
    (void)rig.runtime->OverlayFor(5, true, 100500);  // 0.5 ms later
    CHECK(rig.fake->polls == 1);
    (void)rig.runtime->OverlayFor(5, true, 110000);  // 10 ms later
    CHECK(rig.fake->polls == 2);
}

TEST(runtime_translates_move_buttons_into_an_overlay) {
    Rig rig = MakeRig();
    MoveSample s;
    s.connected = true;
    s.buttons = MoveButtonBit(MoveButton::Cross);
    s.trigger = 1.0f;
    s.orientation = YawPitch(0.0f, 0.0f);
    s.orientationValid = true;
    rig.fake->samples[0] = s;

    CHECK(rig.runtime->Start());
    const auto o = rig.runtime->OverlayFor(5, true, 10000);
    CHECK(o.has_value());
    CHECK((o->pressMask & PadButtonBit(PadButton::Cross)) != 0);
    CHECK((o->pressMask & PadButtonBit(PadButton::R2)) != 0);
}

namespace {

// A connected Move at rest, level, in the raw sensor frame of the identity axis map.
MoveSample Resting() {
    MoveSample s;
    s.connected = true;
    s.imuValid = true;
    s.accel = {0.0f, 1.0f, 0.0f};
    return s;
}

// Steps the runtime at 100 Hz and returns the last overlay. `rate` is applied to the primary Move each step.
std::optional<PadOverlay> RunSteps(Rig& rig, std::uint64_t& nowUs, int steps, Vec3 rate0, Vec3 rate1 = {},
                                   bool second = false) {
    std::optional<PadOverlay> last;
    for (int i = 0; i < steps; ++i) {
        rig.fake->samples[0].gyro = rate0;
        if (second) rig.fake->samples[1].gyro = rate1;
        nowUs += 10000;
        last = rig.runtime->OverlayFor(5, true, nowUs);
    }
    return last;
}

}  // namespace

TEST(runtime_fuses_the_imu_into_aim_through_the_configured_axis_map) {
    // Axes remapped by +x,+z,-y: the raw sensor is Z-up, so a raw rotation about +Z is an internal yaw.
    Config cfg;
    cfg.orientationAxes = AxisMap{{0, 2, 1}, {1, 1, -1}};
    cfg.profiles[0].aimEnabled = true;
    cfg.profiles[0].aim = Plain();
    Rig rig = MakeRig(cfg);

    MoveSample s = Resting();
    s.accel = {0.0f, 0.0f, 1.0f};  // raw +Z is up under that map
    rig.fake->samples[0] = s;

    CHECK(rig.runtime->Start());
    std::uint64_t now = 100000;
    (void)rig.runtime->OverlayFor(5, true, now);  // initializes the filter; this pose becomes the reference

    // Rotate -17.5 degrees about raw +Z over 20 steps of 10 ms. Internal yaw +17.5 toward +X is a -17.5 degree
    // rotation about internal +Y, which is the raw +Z axis under the map. Max yaw 35 degrees gives half a stick.
    const float rate = DegToRad(-17.5f) / 0.2f;
    const auto o = RunSteps(rig, now, 20, {0.0f, 0.0f, rate});
    CHECK(o.has_value());
    CHECK(o->stickActive);
    CHECK_NEAR(o->stick.x, 0.5, 0.02);
}

TEST(runtime_improper_axis_map_reverses_a_yaw_about_an_axis_across_the_mirror) {
    // Mirror X (a handedness flip): internal = (-raw x, raw y, raw z). Up is still raw +Y. A raw rotation about +Y
    // is perpendicular to the mirror, so its sense reverses: +17.5 degrees raw is -17.5 degrees about internal +Y,
    // which is a yaw of +17.5 toward +X. A polar (non-axial) remap of the rate would get this backwards.
    Config cfg;
    cfg.orientationAxes = AxisMap{{0, 1, 2}, {-1, 1, 1}};
    cfg.profiles[0].aimEnabled = true;
    cfg.profiles[0].aim = Plain();
    Rig rig = MakeRig(cfg);
    rig.fake->samples[0] = Resting();
    CHECK(rig.runtime->Start());
    std::uint64_t now = 100000;
    (void)rig.runtime->OverlayFor(5, true, now);

    const float rate = DegToRad(17.5f) / 0.2f;
    const auto o = RunSteps(rig, now, 20, {0.0f, rate, 0.0f});
    CHECK(o.has_value() && o->stickActive);
    CHECK_NEAR(o->stick.x, 0.5, 0.02);
}

TEST(runtime_proper_axis_map_keeps_the_yaw_direction) {
    // The same raw rotation with the identity map goes the other way, so the test above really discriminates.
    Config cfg;
    cfg.profiles[0].aimEnabled = true;
    cfg.profiles[0].aim = Plain();
    Rig rig = MakeRig(cfg);
    rig.fake->samples[0] = Resting();
    CHECK(rig.runtime->Start());
    std::uint64_t now = 100000;
    (void)rig.runtime->OverlayFor(5, true, now);

    const float rate = DegToRad(17.5f) / 0.2f;
    const auto o = RunSteps(rig, now, 20, {0.0f, rate, 0.0f});
    CHECK(o.has_value() && o->stickActive);
    CHECK_NEAR(o->stick.x, -0.5, 0.02);
}

TEST(runtime_aim_waits_for_a_usable_gravity_reading) {
    Config cfg;
    cfg.profiles[0].aimEnabled = true;
    Rig rig = MakeRig(cfg);
    MoveSample s = Resting();
    s.accel = {0.0f, 3.0f, 0.0f};  // shaken: not a gravity reading
    rig.fake->samples[0] = s;
    CHECK(rig.runtime->Start());
    const auto o = rig.runtime->OverlayFor(5, true, 10000);
    CHECK(o.has_value());
    CHECK(!o->stickActive);
}

TEST(runtime_swing_speed_sets_the_forward_walk) {
    Rig rig = MakeRig();
    rig.fake->samples[0] = Resting();
    CHECK(rig.runtime->Start());
    std::uint64_t now = 0;

    // A hard swing (10 rad/s, above the 8 rad/s that gives full speed) for 1 s.
    auto o = RunSteps(rig, now, 100, {0.0f, 10.0f, 0.0f});
    CHECK(o.has_value() && o->walkActive);
    CHECK_NEAR(o->walkForward, 1.0, 1e-3);

    // A slower swing (4 rad/s) settles at a proportionally lower speed: (4 - 2.5) / (8 - 2.5).
    o = RunSteps(rig, now, 300, {0.0f, 4.0f, 0.0f});
    CHECK_NEAR(o->walkForward, 1.5 / 5.5, 5e-3);

    // Stopping the swing stops the walk.
    o = RunSteps(rig, now, 300, {});
    CHECK_NEAR(o->walkForward, 0.0, 1e-6);
}

TEST(runtime_walk_and_run_buttons_move_without_swinging) {
    Rig rig = MakeRig();
    CHECK(rig.runtime->Start());
    rig.fake->samples[1].connected = true;
    rig.fake->samples[1].imuValid = true;
    rig.fake->samples[1].buttons = MoveButtonBit(MoveButton::Cross);
    auto o = rig.runtime->OverlayFor(1, true, 10000);
    CHECK(o.has_value() && o->walkActive);
    CHECK_NEAR(o->walkForward, kButtonWalk, 1e-6);

    rig.fake->samples[1].buttons = MoveButtonBit(MoveButton::Move);
    o = rig.runtime->OverlayFor(1, true, 20000);
    CHECK(o.has_value() && o->walkActive);
    CHECK_NEAR(o->walkForward, 1.0, 1e-6);

    rig.fake->samples[1].buttons = 0;
    o = rig.runtime->OverlayFor(1, true, 30000);
    CHECK(o.has_value());
    CHECK_NEAR(o->walkForward, 0.0, 1e-6);
}

TEST(runtime_swing_does_not_depend_on_the_axis_map_or_the_fusion) {
    Config cfg;
    cfg.orientationAxes = AxisMap{{2, 0, 1}, {-1, 1, 1}};
    Rig rig = MakeRig(cfg);
    MoveSample s = Resting();
    s.accel = {0.0f, 3.0f, 0.0f};  // fusion never starts
    rig.fake->samples[0] = s;
    CHECK(rig.runtime->Start());
    std::uint64_t now = 0;
    const auto o = RunSteps(rig, now, 100, {6.0f, 0.0f, 0.0f});
    CHECK(o.has_value() && o->walkActive);
    CHECK(o->walkForward > 0.5f);
}

TEST(runtime_swing_combines_both_hands) {
    Config cfg;  // mean by default
    Rig rig = MakeRig(cfg);
    rig.fake->samples[0] = Resting();
    rig.fake->samples[1] = Resting();
    CHECK(rig.runtime->Start());
    std::uint64_t now = 0;

    // One hand at 10 rad/s, the other still: the mean envelope is 5 rad/s.
    auto o = RunSteps(rig, now, 200, {0.0f, 10.0f, 0.0f}, {}, true);
    CHECK_NEAR(o->walkForward, (5.0 - 2.5) / 5.5, 5e-3);

    // Both hands swinging gives full speed.
    o = RunSteps(rig, now, 200, {0.0f, 10.0f, 0.0f}, {0.0f, 10.0f, 0.0f}, true);
    CHECK_NEAR(o->walkForward, 1.0, 1e-3);
}

TEST(runtime_swing_max_mode_lets_either_hand_decide) {
    Config cfg;
    cfg.swing.combine = SwingCombine::Max;
    Rig rig = MakeRig(cfg);
    rig.fake->samples[0] = Resting();
    rig.fake->samples[1] = Resting();
    CHECK(rig.runtime->Start());
    std::uint64_t now = 0;
    const auto o = RunSteps(rig, now, 200, {}, {0.0f, 10.0f, 0.0f}, true);
    CHECK_NEAR(o->walkForward, 1.0, 1e-3);
}

TEST(runtime_swing_with_only_one_hand_connected_uses_that_hand) {
    Rig rig = MakeRig();
    rig.fake->samples[0] = Resting();  // the second Move is not connected
    CHECK(rig.runtime->Start());
    std::uint64_t now = 0;
    const auto o = RunSteps(rig, now, 200, {0.0f, 10.0f, 0.0f});
    CHECK_NEAR(o->walkForward, 1.0, 1e-3);
}

TEST(runtime_swing_can_be_switched_off) {
    Config cfg;
    cfg.swing.enabled = false;
    Rig rig = MakeRig(cfg);
    rig.fake->samples[0] = Resting();
    CHECK(rig.runtime->Start());
    std::uint64_t now = 0;
    const auto o = RunSteps(rig, now, 100, {0.0f, 10.0f, 0.0f});
    CHECK(o.has_value());
    CHECK(!o->walkActive);
}

TEST(runtime_swing_needs_a_complete_imu_read) {
    Rig rig = MakeRig();
    MoveSample s = Resting();
    s.imuValid = false;  // the source could not read the sensors
    s.gyro = {0.0f, 10.0f, 0.0f};
    rig.fake->samples[0] = s;
    CHECK(rig.runtime->Start());
    std::uint64_t now = 0;
    const auto o = RunSteps(rig, now, 50, {0.0f, 10.0f, 0.0f});
    CHECK(o.has_value());
    CHECK(!o->walkActive);

    // Non-finite sensor values are rejected the same way.
    rig.fake->samples[0].imuValid = true;
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const auto bad = RunSteps(rig, now, 1, {nan, 0.0f, 0.0f});
    CHECK(!bad->walkActive);
}

TEST(runtime_swing_envelope_does_not_survive_a_disconnect) {
    Rig rig = MakeRig();
    rig.fake->samples[0] = Resting();
    CHECK(rig.runtime->Start());
    std::uint64_t now = 0;
    auto o = RunSteps(rig, now, 100, {0.0f, 10.0f, 0.0f});
    CHECK_NEAR(o->walkForward, 1.0, 1e-3);

    rig.fake->samples[0].connected = false;
    o = RunSteps(rig, now, 1, {});
    CHECK(!o->walkActive);

    rig.fake->samples[0].connected = true;  // comes back, held still
    o = RunSteps(rig, now, 1, {});
    CHECK(o->walkActive);
    CHECK_NEAR(o->walkForward, 0.0, 1e-6);  // not the stale full-speed envelope
}

TEST(runtime_swing_a_long_pause_in_pad_reads_resets_the_walk) {
    Rig rig = MakeRig();
    rig.fake->samples[0] = Resting();
    CHECK(rig.runtime->Start());
    std::uint64_t now = 0;
    auto o = RunSteps(rig, now, 100, {0.0f, 10.0f, 0.0f});
    CHECK_NEAR(o->walkForward, 1.0, 1e-3);

    now += 2000000;  // two seconds with no pad reads (a menu, a loading screen)
    rig.fake->samples[0].gyro = {0.0f, 10.0f, 0.0f};
    o = rig.runtime->OverlayFor(5, true, now);
    CHECK_NEAR(o->walkForward, 0.0, 1e-6);
}

TEST(runtime_swap_moves_exchanges_which_controller_aims_and_fires) {
    MoveSample second = Resting();
    second.trigger = 1.0f;  // only the second Move pulls its trigger

    Rig plain = MakeRig();
    plain.fake->samples[1] = second;
    CHECK(plain.runtime->Start());
    const auto a = plain.runtime->OverlayFor(5, true, 10000);
    CHECK(a.has_value() && !a->r2Active);  // the second Move's T is R1, not fire
    CHECK(a->pressMask == PadButtonBit(PadButton::R1));

    Config cfg;
    cfg.swapMoves = true;
    Rig swapped = MakeRig(cfg);
    swapped.fake->samples[1] = second;
    CHECK(swapped.runtime->Start());
    const auto b = swapped.runtime->OverlayFor(5, true, 10000);
    CHECK(b.has_value() && b->r2Active && b->r2 == 1.0f);  // now it is the primary one: T is R2 (fire)
}

TEST(runtime_stop_is_idempotent_and_passes_through_afterwards) {
    Rig rig = MakeRig();
    CHECK(rig.runtime->Start());
    rig.runtime->Stop();
    rig.runtime->Stop();
    CHECK(rig.fake->stops == 1);
    CHECK(!rig.runtime->active());
    CHECK(!rig.runtime->OverlayFor(5, true, 10000).has_value());
}

TEST(runtime_move_enabled_off_never_starts_the_source) {
    Config cfg;
    cfg.moveEnabled = false;
    Rig rig = MakeRig(cfg);
    CHECK(!rig.runtime->Start());
    for (std::uint64_t t = 0; t < 20'000'000; t += 500'000) CHECK(!rig.runtime->OverlayFor(1, true, t).has_value());
    CHECK(!rig.fake->started);
    CHECK(rig.fake->polls == 0);
}

TEST(runtime_a_failed_start_can_be_retried) {
    Rig rig = MakeRig(Config{});
    rig.fake->startResult = false;
    CHECK(!rig.runtime->Start());
    CHECK(!rig.runtime->active());
    rig.fake->startResult = true;
    CHECK(rig.runtime->Start());
    CHECK(rig.runtime->active());
    CHECK(rig.runtime->OverlayFor(1, true, 1000).has_value());
}

TEST(runtime_hands_the_primary_move_motion_to_the_pad_only_while_tracking) {
    for (const bool track : {true, false}) {
        Config cfg;
        cfg.trackWithMove = track;
        Rig rig = MakeRig(cfg);
        MoveSample& s = rig.fake->samples[0];
        s.connected = true;
        s.imuValid = true;
        s.accel = Vec3{0.0f, 1.0f, 0.0f};
        CHECK(rig.runtime->Start());
        const auto o = rig.runtime->OverlayFor(1, true, 10000);
        CHECK(o.has_value() && o->motionValid == track);
        if (track) CHECK_NEAR(o->motionAccel.y, 1.0, 1e-6);
    }
}

TEST(runtime_moves_stand_in_for_a_switched_off_pad_and_yield_to_a_real_one) {
    Rig rig = MakeRig();
    rig.fake->samples[0].connected = true;
    CHECK(rig.runtime->Start());
    const auto standIn = rig.runtime->OverlayFor(3, false, 10000);
    CHECK(standIn.has_value() && standIn->moveConnected);
    CHECK(rig.runtime->OverlayFor(3, false, 10500).has_value());  // reused overlay
    CHECK(rig.runtime->OverlayFor(5, true, 20000).has_value());   // a real pad takes over
    CHECK(!rig.runtime->OverlayFor(3, false, 30000).has_value());
    CHECK(rig.runtime->OverlayFor(5, false, 40000).has_value());  // that pad switched off: still served
    CHECK(!rig.runtime->OverlayFor(7, true, 50000).has_value());  // a second real pad is not
}
