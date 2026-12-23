#pragma once

// Makes the game's "tracked DualShock" follow a PS Move: hooks libSceVrTracker, registers the Move with the
// tracker, and answers the game's question about the pad with the Move's pose. Layouts: src/core/tracker.hpp.

#include <cstddef>

#include "move_source.hpp"

namespace hm::orbis {

struct TrackerOptions {
    const hm::MoveSource* source = nullptr;  // must live for the rest of the process
    std::size_t moveSlot = 0;                // which Move takes the DualShock's place
    float pitchOffsetDeg = 0.0f;
};

// Call once, after the game has loaded libSceVrTracker. Returns how many of the 3 hooks went in; 0 = the game's
// tracking is untouched (GetResult is the one that matters and is tried first).
[[nodiscard]] int InstallTrackerHooks(const TrackerOptions& options);

void DeactivateTrackerHooks();

}  // namespace hm::orbis
