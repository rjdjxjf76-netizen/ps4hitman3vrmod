#include <cmath>
#include <limits>
#include <optional>

#include "move_abi.hpp"
#include "runtime.hpp"
#include "test_framework.hpp"

using namespace hm;
using namespace hm::orbis;

namespace {

constexpr float kNan = std::numeric_limits<float>::quiet_NaN();

MoveData Rest(std::int64_t ts = 1000, std::int32_t counter = 1) {
    MoveData d{};
    d.accelerometer[1] = 1.0f;
    d.timestamp = ts;
    d.counter = counter;
    return d;
}

}  // namespace

TEST(move_abi_layout_matches_the_documented_offsets) {
    CHECK(sizeof(MoveData) == 64);
    CHECK(offsetof(MoveData, gyro) == 12);
    CHECK(offsetof(MoveData, buttonData) == 24);
    CHECK(offsetof(MoveData, timestamp) == 48);
    CHECK(offsetof(MoveData, counter) == 56);
    CHECK(offsetof(MoveData, temperature) == 60);
}

TEST(move_abi_error_codes_are_the_documented_values) {
    CHECK(static_cast<std::uint32_t>(moveerr::kNotInit) == 0x80EE0001u);
    CHECK(static_cast<std::uint32_t>(moveerr::kAlreadyInit) == 0x80EE0002u);
    CHECK(static_cast<std::uint32_t>(moveerr::kInvalidHandle) == 0x80EE0004u);
    CHECK(static_cast<std::uint32_t>(moveerr::kAlreadyOpened) == 0x80EE0007u);
    CHECK(static_cast<std::uint32_t>(moveerr::kFatal) == 0x80EE00FFu);
    CHECK(moveerr::kNoControllerConnected == 1);
    CHECK(moveerr::kNotInit < 0);  // real errors are negative, "no controller" is not
}

TEST(move_abi_buttons_translate_one_to_one) {
    CHECK(ToInternalButtons(movebit::kSelect) == MoveButtonBit(MoveButton::Select));
    CHECK(ToInternalButtons(movebit::kStart) == MoveButtonBit(MoveButton::Start));
    CHECK(ToInternalButtons(movebit::kTriangle) == MoveButtonBit(MoveButton::Triangle));
    CHECK(ToInternalButtons(movebit::kCircle) == MoveButtonBit(MoveButton::Circle));
    CHECK(ToInternalButtons(movebit::kCross) == MoveButtonBit(MoveButton::Cross));
    CHECK(ToInternalButtons(movebit::kSquare) == MoveButtonBit(MoveButton::Square));
    CHECK(ToInternalButtons(movebit::kMove) == MoveButtonBit(MoveButton::Move));
    CHECK(ToInternalButtons(0) == 0);

    // T (handled as the analog trigger), the intercepted flag and unknown bits never become buttons.
    CHECK(ToInternalButtons(movebit::kT) == 0);
    CHECK(ToInternalButtons(movebit::kIntercepted) == 0);
    CHECK(ToInternalButtons(0x7F00) == 0);

    const std::uint16_t all = movebit::kSelect | movebit::kStart | movebit::kTriangle | movebit::kCircle |
                              movebit::kCross | movebit::kSquare | movebit::kMove;
    CHECK(ToInternalButtons(all) == kAllMoveButtons);
}

TEST(move_abi_sample_carries_buttons_trigger_and_sensors) {
    MoveData d = Rest();
    d.buttonData.buttons = movebit::kCross | movebit::kMove;
    d.buttonData.analogT = 255;
    d.gyro[0] = 1.5f;
    d.accelerometer[2] = -0.25f;
    const MoveSample s = ToSample(d, true);
    CHECK(s.connected);
    CHECK(s.imuValid);
    CHECK(s.buttons == (MoveButtonBit(MoveButton::Cross) | MoveButtonBit(MoveButton::Move)));
    CHECK_NEAR(s.trigger, 1.0, 1e-6);
    CHECK_NEAR(s.gyro.x, 1.5, 0.0);
    CHECK_NEAR(s.accel.y, 1.0, 0.0);
    CHECK_NEAR(s.accel.z, -0.25, 0.0);
}

TEST(move_abi_trigger_scales_and_clamps) {
    MoveData d = Rest();
    d.buttonData.analogT = 0;
    CHECK_NEAR(ToSample(d, true).trigger, 0.0, 0.0);
    d.buttonData.analogT = 51;
    CHECK_NEAR(ToSample(d, true).trigger, 0.2, 1e-6);
    d.buttonData.analogT = 4000;  // nonsense stays at full, it does not wrap around
    CHECK_NEAR(ToSample(d, true).trigger, 1.0, 1e-6);
}

TEST(move_abi_intercepted_means_connected_but_silent) {
    MoveData d = Rest();
    d.buttonData.buttons = movebit::kCross | movebit::kIntercepted;
    d.buttonData.analogT = 255;
    d.gyro[1] = 12.0f;
    const MoveSample s = ToSample(d, true);
    CHECK(s.connected);
    CHECK(s.buttons == 0);
    CHECK_NEAR(s.trigger, 0.0, 0.0);
    CHECK(!s.imuValid);  // no swing, no fusion update while the system UI is up
}

TEST(move_abi_stale_or_implausible_data_is_not_a_controller) {
    MoveData d = Rest();
    d.buttonData.buttons = movebit::kCross;
    CHECK(!ToSample(d, false).connected);

    MoveData nan = d;
    nan.gyro[2] = kNan;
    CHECK(!ToSample(nan, true).connected);

    MoveData inf = d;
    inf.accelerometer[0] = std::numeric_limits<float>::infinity();
    CHECK(!ToSample(inf, true).connected);

    MoveData huge = d;
    huge.gyro[0] = kMaxPlausibleGyroRadPerSec + 1.0f;
    CHECK(!ToSample(huge, true).connected);

    MoveData edge = d;
    edge.gyro[0] = kMaxPlausibleGyroRadPerSec;
    edge.accelerometer[1] = -kMaxPlausibleAccelG;
    CHECK(ToSample(edge, true).connected);
}

TEST(move_abi_snapshot_comparison_ignores_the_parts_that_do_not_matter) {
    MoveData a = Rest();
    MoveData b = a;
    b.temperature = 31.5f;
    b.extensionPort.status = 7;
    CHECK(SameSnapshot(a, b));

    b.counter = 2;
    CHECK(!SameSnapshot(a, b));
    b = a;
    b.timestamp = 1001;
    CHECK(!SameSnapshot(a, b));
    b = a;
    b.gyro[1] = 0.001f;
    CHECK(!SameSnapshot(a, b));
    b = a;
    b.buttonData.buttons = movebit::kCircle;
    CHECK(!SameSnapshot(a, b));

    a.gyro[0] = kNan;
    b = a;
    CHECK(SameSnapshot(a, b));  // bitwise, so a NaN pattern equals itself
}

TEST(move_abi_freshness_new_data_stays_fresh) {
    FreshnessTracker t;
    CHECK(t.Update(Rest(1000, 1), 0));
    CHECK(t.Update(Rest(1016, 2), 10000));
    CHECK(t.Update(Rest(1032, 3), 5000000));  // a long gap between snapshots is fine as long as each is new
}

TEST(move_abi_freshness_a_frozen_snapshot_goes_stale) {
    FreshnessTracker t;
    CHECK(t.Update(Rest(), 1000000));
    CHECK(t.Update(Rest(), 1000000 + kStaleTimeoutUs));       // exactly at the limit: still fresh
    CHECK(!t.Update(Rest(), 1000000 + kStaleTimeoutUs + 1));  // past it: stale
    CHECK(!t.Update(Rest(), 9000000));
    CHECK(t.Update(Rest(2000, 2), 9000100));                  // any change makes it fresh again
}

TEST(move_abi_freshness_counts_a_change_in_any_one_field) {
    FreshnessTracker t;
    (void)t.Update(Rest(1000, 1), 0);
    CHECK(!t.Update(Rest(1000, 1), 400000));
    CHECK(t.Update(Rest(1000, 2), 400001));  // counter only
    CHECK(!t.Update(Rest(1000, 2), 800000));
    CHECK(t.Update(Rest(1001, 2), 800001));  // timestamp only

    MoveData moved = Rest(1001, 2);
    moved.gyro[0] = 0.01f;
    CHECK(t.Update(moved, 1200000));  // sensors only, e.g. a source with a constant counter
}

TEST(move_abi_freshness_survives_a_clock_that_steps_back_and_resets) {
    FreshnessTracker t;
    CHECK(t.Update(Rest(), 5000000));
    CHECK(t.Update(Rest(), 1000));  // now < lastChange must not underflow into "stale"
    t.Reset();
    CHECK(t.Update(Rest(), 0));
}

namespace {

// A MoveSource that serves MoveData through the same translation the PS4 source uses.
class DataSource final : public MoveSource {
public:
    std::array<std::optional<MoveData>, 2> data{};
    std::array<FreshnessTracker, 2> fresh{};
    std::uint64_t nowUs = 0;

    bool Start() override { return true; }
    void Poll(std::array<MoveSample, 2>& out) override {
        out = {};
        for (std::size_t i = 0; i < 2; ++i) {
            if (!data[i]) continue;
            out[i] = ToSample(*data[i], fresh[i].Update(*data[i], nowUs));
        }
    }
    void Stop() override {}
};

}  // namespace

TEST(move_abi_end_to_end_buttons_through_the_runtime) {
    Config cfg;
    DataSource src;
    Runtime rt(cfg, &src);
    CHECK(rt.Start());

    std::int32_t counter = 0;
    const auto step = [&](float gyroY, std::uint16_t buttons, std::uint16_t analogT) {
        src.nowUs += 10000;
        MoveData d = Rest(static_cast<std::int64_t>(src.nowUs), ++counter);
        d.gyro[1] = gyroY;
        d.buttonData.buttons = buttons;
        d.buttonData.analogT = analogT;
        src.data[0] = d;
        return rt.OverlayFor(5, true, src.nowUs);
    };

    std::optional<PadOverlay> o;
    for (int i = 0; i < 100; ++i) o = step(10.0f, movebit::kCross, 255);
    CHECK(o.has_value());
    CHECK(!o->walkActive);  // this is the right hand: its X is a button, and waving it does not walk
    CHECK((o->pressMask & PadButtonBit(PadButton::Cross)) != 0);
    CHECK(o->r2Active);
    CHECK_NEAR(o->r2, 1.0, 1e-6);

    // The Move goes quiet and keeps returning the very same snapshot (buttons held, gyro high). After the stale
    // timeout it must release the buttons instead of holding them forever.
    const MoveData frozen = *src.data[0];
    for (int i = 0; i < 40; ++i) {  // 400 ms with no new data
        src.nowUs += 10000;
        src.data[0] = frozen;
        o = rt.OverlayFor(5, true, src.nowUs);
    }
    CHECK(o.has_value());
    CHECK(!o->walkActive);
    CHECK(o->pressMask == 0);
    CHECK(!o->r2Active);
}
