#pragma once

#include <cstddef>

#include "game_patch.hpp"

// The render resolution patches, one GameBuild per build of the game. Everything here is build dependent: each patch
// address is a runtime offset from the start of the game's first segment.
//
// UNSET: no address is known for any build yet, so the game's resolution is not changed. The plugin saves the game's
// loaded code (/data/GoldHEN/hitman3_dump) so the addresses can be found in it.

namespace hm {

inline constexpr const GameBuild* kResolutionBuilds = nullptr;
inline constexpr std::size_t kResolutionBuildCount = 0;

}  // namespace hm
