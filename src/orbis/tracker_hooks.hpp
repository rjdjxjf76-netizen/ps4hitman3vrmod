#pragma once

// Hooks libSceVrTracker for two things: (1) make the game's "tracked DualShock" follow a PS Move, by registering
// the Move with the tracker and answering the game's question about the pad with the Move's pose, and (2) listen to
// the headset's results to know which way the player is looking. Layouts: src/core/tracker.hpp.

#include <cstddef>
#include <cstdint>

#include "move_source.hpp"

namespace hm::orbis {

struct TrackerOptions {
    const hm::MoveSource* source = nullptr;  // must live for the rest of the process
    std::size_t moveSlot = 0;                // which Move takes the DualShock's place
    float pitchOffsetDeg = 0.0f;
    bool substitutePose = true;  // (1) above
    bool observeHead = true;     // (2) above
};

// Call once, after the game has loaded libSceVrTracker. Returns how many hooks went in (up to 3 with
// substitutePose, 1 without); 0 = nothing was changed (GetResult is the one that matters and is tried first).
[[nodiscard]] int InstallTrackerHooks(const TrackerOptions& options);

// true while the game is actually being given the Move's pose (within the last half second).
[[nodiscard]] bool FollowingMove(std::uint64_t nowMicroseconds);

// How far the headset is turned from the reference heading, radians, positive = left. false if no headset
// orientation has been seen in the last half second. The reference starts as the tracker's own forward.
[[nodiscard]] bool RelativeHeadYaw(std::uint64_t nowMicroseconds, float& yaw);

// Makes where the headset currently looks the new "straight ahead".
void RecenterHeading(std::uint64_t nowMicroseconds);

void DeactivateTrackerHooks();

}  // namespace hm::orbis
