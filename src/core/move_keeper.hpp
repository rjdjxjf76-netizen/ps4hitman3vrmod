#pragma once

// Offers the primary Move to the game's VR tracker until it takes it, and lights the spheres so that how far that got
// can be seen with no log:
//   white            the plugin has the Move (on the primary one: the tracker has not taken it yet)
//   blinking white   the tracker refused it
//   any other colour the tracker took it
// Whether the library also lights the sphere of a registered Move is not known. So if it has one for a few seconds
// and still does not see it, the sphere is set to the colour the library reports for it (TrackView::ledColour).
// The other Move stays white: the game tracks one controller.

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

#include "move_source.hpp"

namespace hm {

// sceVrTrackerRegisterDevice(device type, handle). The type and error values are shadPS4's vr_tracker declarations.
using RegisterDeviceFn = std::int32_t (*)(std::int32_t, std::int32_t);
inline constexpr std::int32_t kTrackerDeviceMove = 2;
inline constexpr std::int32_t kTrackerNotInit = static_cast<std::int32_t>(0x81260801u);
inline constexpr std::int32_t kTrackerAlreadyRegistered = static_cast<std::int32_t>(0x81260804u);

inline constexpr std::uint8_t kSphereLevel = 64;          // dim, so it is unlikely to disturb the headset's tracking
inline constexpr std::uint32_t kKeeperRecheckTicks = 10;  // the game may restart its tracker: offer the Move again

inline constexpr std::uint32_t kUntrackedTicks = 10;      // unseen this long: show the tracker's colour ourselves

enum class KeeperEvent : std::uint8_t { None, Registered, Refused };

// What the library last said about the registered Move.
struct TrackView {
    std::int32_t ledColour = -1;  // -1 = nothing yet; 0 blue, 1 red, 2 cyan/green, 3 magenta, 4 yellow
    bool tracked = false;
};

struct Rgb {
    std::uint8_t r, g, b;
};

// The sphere colour for a library LED colour number (shadPS4's enum). The exact shades are an untested choice.
[[nodiscard]] constexpr Rgb TrackerColour(std::int32_t ledColour) {
    switch (ledColour) {
        case 0: return {0, 0, 255};
        case 1: return {255, 0, 0};
        case 2: return {0, 255, 255};
        case 3: return {255, 0, 255};
        case 4: return {255, 255, 0};
        default: return {0, 0, 0};
    }
}

// Tick() is meant to be called about twice a second, always from the same thread. RegisteredHandle() is safe from any.
class MoveKeeper {
public:
    MoveKeeper(MoveSource& source, std::size_t primarySlot) : source_(source), primary_(primarySlot) {}

    // registerDevice may be null (the tracker library is not there yet): the spheres are still lit.
    KeeperEvent Tick(RegisterDeviceFn registerDevice, const TrackView& view = {});

    [[nodiscard]] std::int32_t RegisteredHandle() const { return registered_.load(std::memory_order_acquire); }
    [[nodiscard]] bool Tried() const { return tried_; }                  // the tracker has been asked at least once
    [[nodiscard]] std::int32_t LastError() const { return lastError_; }  // 0 = none
    [[nodiscard]] int SpheresLit() const { return (lit_[0] ? 1 : 0) + (lit_[1] ? 1 : 0); }

private:
    MoveSource& source_;
    std::size_t primary_;
    std::atomic<std::int32_t> registered_{-1};
    std::int32_t lastError_ = 0;
    std::uint32_t tick_ = 0;
    bool tried_ = false;
    std::uint32_t untracked_ = 0;
    std::array<bool, 2> lit_{};  // the slot's sphere has accepted a colour from us
};

}  // namespace hm
