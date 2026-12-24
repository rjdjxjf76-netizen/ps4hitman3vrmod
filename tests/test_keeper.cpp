#include <array>
#include <cstdint>

#include "move_keeper.hpp"
#include "test_framework.hpp"

using namespace hm;

namespace {

class FakeMoves final : public MoveSource {
public:
    bool Start() override { return true; }
    void Poll(std::array<MoveSample, 2>& out) override { out = {}; }
    void Stop() override {}
    std::int32_t DeviceHandle(std::size_t slot) const override { return handles[slot]; }
    std::int32_t SetSphere(std::size_t slot, std::uint8_t r, std::uint8_t g, std::uint8_t b) override {
        ++writes[slot];
        level[slot] = r;
        last[slot] = {r, g, b};
        white = white && r == g && g == b;
        return result[slot];
    }

    std::array<std::int32_t, 2> handles{10, 11};
    std::array<std::int32_t, 2> result{0, 0};
    std::array<int, 2> writes{};
    std::array<int, 2> level{-1, -1};
    std::array<std::array<int, 3>, 2> last{};
    bool white = true;
};

std::int32_t g_answer = 0;
int g_calls = 0;
std::int32_t g_type = -1;
std::int32_t g_handle = -1;

std::int32_t FakeRegister(std::int32_t type, std::int32_t handle) {
    ++g_calls;
    g_type = type;
    g_handle = handle;
    return g_answer;
}

void Reset(std::int32_t answer) {
    g_answer = answer;
    g_calls = 0;
    g_type = g_handle = -1;
}

constexpr std::int32_t kDeviceLimit = static_cast<std::int32_t>(0x81260805u);

}  // namespace

TEST(keeper_lights_both_moves_and_registers_the_primary) {
    Reset(0);
    FakeMoves moves;
    MoveKeeper keeper(moves, 0);
    CHECK(keeper.RegisteredHandle() == -1);
    CHECK(!keeper.Tried());
    CHECK(keeper.Tick(&FakeRegister) == KeeperEvent::Registered);
    CHECK(keeper.RegisteredHandle() == 10);
    CHECK(g_type == kTrackerDeviceMove && g_handle == 10 && g_calls == 1);
    CHECK(moves.white && moves.level[0] == kSphereLevel && moves.level[1] == kSphereLevel);
    CHECK(keeper.SpheresLit() == 2);
    for (int i = 0; i < 5; ++i) CHECK(keeper.Tick(&FakeRegister) == KeeperEvent::None);
    CHECK(moves.writes[0] == 1);  // the tracker owns the primary light now
    CHECK(moves.writes[1] == 6);
    CHECK(g_calls == 1);
}

TEST(keeper_primary_can_be_the_second_move) {
    Reset(0);
    FakeMoves moves;
    MoveKeeper keeper(moves, 1);
    CHECK(keeper.Tick(&FakeRegister) == KeeperEvent::Registered);
    CHECK(keeper.RegisteredHandle() == 11);
}

TEST(keeper_blinks_when_refused_says_so_once_and_keeps_trying) {
    Reset(kDeviceLimit);
    FakeMoves moves;
    MoveKeeper keeper(moves, 0);
    CHECK(keeper.Tick(&FakeRegister) == KeeperEvent::Refused);
    CHECK(keeper.RegisteredHandle() == -1);
    CHECK(keeper.Tried() && keeper.LastError() == kDeviceLimit);
    CHECK(keeper.Tick(&FakeRegister) == KeeperEvent::None);
    CHECK(moves.level[0] == 0);
    CHECK(keeper.Tick(&FakeRegister) == KeeperEvent::None);
    CHECK(moves.level[0] == kSphereLevel);
    CHECK(moves.level[1] == kSphereLevel);  // the other hand stays steady
    CHECK(g_calls == 3);
    g_answer = 0;
    CHECK(keeper.Tick(&FakeRegister) == KeeperEvent::Registered);
    CHECK(keeper.LastError() == 0);
}

TEST(keeper_waits_for_the_tracker_to_start_without_blinking) {
    Reset(kTrackerNotInit);
    FakeMoves moves;
    MoveKeeper keeper(moves, 0);
    for (int i = 0; i < 4; ++i) {
        CHECK(keeper.Tick(&FakeRegister) == KeeperEvent::None);
        CHECK(moves.level[0] == kSphereLevel);
    }
    g_answer = 0;
    CHECK(keeper.Tick(&FakeRegister) == KeeperEvent::Registered);
}

TEST(keeper_lights_the_moves_with_no_tracker_library) {
    Reset(0);
    FakeMoves moves;
    MoveKeeper keeper(moves, 0);
    CHECK(keeper.Tick(nullptr) == KeeperEvent::None);
    CHECK(keeper.SpheresLit() == 2);
    CHECK(!keeper.Tried());
    CHECK(g_calls == 0);
}

TEST(keeper_does_not_register_a_move_that_is_not_there) {
    Reset(0);
    FakeMoves moves;
    moves.result = {1, 1};  // opened, but no controller connected
    MoveKeeper keeper(moves, 0);
    CHECK(keeper.Tick(&FakeRegister) == KeeperEvent::None);
    CHECK(g_calls == 0);
    CHECK(keeper.SpheresLit() == 0);

    moves.handles = {-1, -1};
    CHECK(keeper.Tick(&FakeRegister) == KeeperEvent::None);
    CHECK(g_calls == 0);
}

TEST(keeper_still_registers_when_the_sphere_cannot_be_set) {
    Reset(0);
    FakeMoves moves;
    moves.result = {-1, -1};  // no sceMoveSetLightSphere on this library
    MoveKeeper keeper(moves, 0);
    CHECK(keeper.Tick(&FakeRegister) == KeeperEvent::Registered);
}

TEST(keeper_treats_already_registered_as_success) {
    Reset(kTrackerAlreadyRegistered);
    FakeMoves moves;
    MoveKeeper keeper(moves, 0);
    CHECK(keeper.Tick(&FakeRegister) == KeeperEvent::Registered);
    CHECK(keeper.RegisteredHandle() == 10);
}

TEST(keeper_offers_the_move_again_after_the_tracker_restarts) {
    Reset(0);
    FakeMoves moves;
    MoveKeeper keeper(moves, 0);
    CHECK(keeper.Tick(&FakeRegister) == KeeperEvent::Registered);
    g_answer = kTrackerNotInit;
    for (std::uint32_t tick = 2; tick <= kKeeperRecheckTicks; ++tick) (void)keeper.Tick(&FakeRegister);
    CHECK(keeper.RegisteredHandle() == -1);
    g_answer = 0;
    CHECK(keeper.Tick(&FakeRegister) == KeeperEvent::Registered);
    CHECK(keeper.RegisteredHandle() == 10);
}

TEST(keeper_keeps_the_registration_on_any_other_answer_to_a_recheck) {
    Reset(0);
    FakeMoves moves;
    MoveKeeper keeper(moves, 0);
    CHECK(keeper.Tick(&FakeRegister) == KeeperEvent::Registered);
    g_answer = kDeviceLimit;
    for (std::uint32_t tick = 2; tick <= 3 * kKeeperRecheckTicks; ++tick) (void)keeper.Tick(&FakeRegister);
    CHECK(keeper.RegisteredHandle() == 10);
    CHECK(moves.writes[0] == 1);
}

TEST(keeper_shows_the_trackers_colour_only_for_a_move_it_does_not_see) {
    Reset(0);
    FakeMoves moves;
    MoveKeeper keeper(moves, 0);
    CHECK(keeper.Tick(&FakeRegister) == KeeperEvent::Registered);

    // nothing said yet, or tracked: the light is left alone for as long as it lasts
    for (std::uint32_t i = 0; i < 2 * kUntrackedTicks; ++i) (void)keeper.Tick(&FakeRegister, TrackView{-1, false});
    for (std::uint32_t i = 0; i < 2 * kUntrackedTicks; ++i) (void)keeper.Tick(&FakeRegister, TrackView{1, true});
    CHECK(moves.writes[0] == 1);

    for (std::uint32_t i = 1; i < kUntrackedTicks; ++i) (void)keeper.Tick(&FakeRegister, TrackView{3, false});
    CHECK(moves.writes[0] == 1);
    (void)keeper.Tick(&FakeRegister, TrackView{3, false});
    CHECK(moves.writes[0] == 2);
    CHECK(moves.last[0][0] == 255 && moves.last[0][1] == 0 && moves.last[0][2] == 255);
    CHECK(moves.last[1][0] == kSphereLevel);  // the other hand is untouched
}

TEST(keeper_ignores_a_colour_number_it_does_not_know) {
    Reset(0);
    FakeMoves moves;
    MoveKeeper keeper(moves, 0);
    CHECK(keeper.Tick(&FakeRegister) == KeeperEvent::Registered);
    for (std::uint32_t i = 0; i < 2 * kUntrackedTicks; ++i) (void)keeper.Tick(&FakeRegister, TrackView{99, false});
    CHECK(moves.writes[0] == 1);
}
