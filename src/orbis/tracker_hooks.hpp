#pragma once

// Hooks libSceVrTracker for two things: (1) make the game's "tracked DualShock" follow a PS Move, by answering the
// game's question about the pad with the pose of the Move that MoveKeeper registered, and (2) listen to the
// headset's results to know which way the player is looking. Layouts: src/core/tracker.hpp.

#include <cstddef>
#include <cstdint>

#include "move_keeper.hpp"

namespace hm::orbis {

struct TrackerOptions {
    const hm::MoveKeeper* keeper = nullptr;  // required; must live for the rest of the process
    float pitchOffsetDeg = 0.0f;
    bool substitutePose = true;  // (1) above
    bool observeHead = true;     // (2) above
};

// Loads libSceVrTracker (the game's copy, when it has loaded it). false = not possible right now. registerDevice gets
// sceVrTrackerRegisterDevice, or null if that one export cannot be resolved.
[[nodiscard]] bool OpenTrackerLibrary(hm::RegisterDeviceFn& registerDevice);

// Call once, after OpenTrackerLibrary() succeeded. Returns how many hooks went in (up to 3 with substitutePose, 1
// without); 0 = nothing was changed (GetResult is the one that matters and is tried first).
[[nodiscard]] int InstallTrackerHooks(const TrackerOptions& options);

struct TrackerStats {
    bool gameAsked = false;     // the hooked GetResult has been called
    bool headSeen = false;      // a headset result has been recognised
    bool padAsked = false;      // the game asked about the pad's own handle
    int moveState = -1;         // latest Move answer: 0 ok, 1 wrong handle, 2 not tracked, 3 bad pose, -1 none yet
    int ledColour = -1;         // sphere colour number the library reports for the Move, -1 none yet
};
[[nodiscard]] TrackerStats GetTrackerStats();

// true while the game is actually being given the Move's pose (within the last half second).
[[nodiscard]] bool FollowingMove(std::uint64_t nowMicroseconds);

// How far the headset is turned from the reference heading, radians, positive = left. false if no headset
// orientation has been seen in the last half second. The reference starts as the tracker's own forward.
[[nodiscard]] bool RelativeHeadYaw(std::uint64_t nowMicroseconds, float& yaw);

// Makes where the headset currently looks the new "straight ahead".
void RecenterHeading(std::uint64_t nowMicroseconds);

void DeactivateTrackerHooks();

}  // namespace hm::orbis
