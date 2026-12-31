#pragma once

#include <cstddef>

#include "game_patch.hpp"

// The render resolution patches, one GameBuild per build of the game. Everything here is build dependent: each patch
// address is a runtime offset from the start of the game's first segment (not a file offset, not an absolute address).
//
// What is patched: the two floats the game's headset class copies into its render scale when it is created,
// {PS4, PS4 Pro}. Every headset render target is this scale times a fixed base size (672x756 per view when it draws
// four views, 1344x1512 when it draws two; some helper targets use 480x540 and 960x1080).

namespace hm {

inline constexpr float kOriginalScalePs4 = 1.4f;
inline constexpr float kOriginalScalePro = 2.0f;
// 2.83 gives 1904x2144 per view when four views are drawn: the pixel count of one PSVR2 eye (2000x2040).
inline constexpr float kPatchedScalePs4 = 2.83f;  // UNTUNED: about 4 times the pixels of 1.4
inline constexpr float kPatchedScalePro = 2.83f;  // UNTUNED: about 2 times the pixels of 2.0

// CUSA18201 01.13, read from that build's loaded code (hitman3_dump, 2026-12-30; address 0x1FE88F8 with the game at
// 0x400000). The bytes are the little-endian floats named above.
inline constexpr BytePatch kPatchesCusa18201v0113[] = {
    {0x1BE88F8,
     8,
     {0x33, 0x33, 0xB3, 0x3F, 0x00, 0x00, 0x00, 0x40},
     {0xB8, 0x1E, 0x35, 0x40, 0xB8, 0x1E, 0x35, 0x40}},
};

inline constexpr GameBuild kResolutionBuilds[] = {
    {"CUSA18201 01.13",
     {0x6f, 0x67, 0x4e, 0xf7, 0x17, 0x8a, 0x2b, 0xe5, 0xb9, 0x85, 0xaf, 0x54, 0x32, 0xdd, 0x0b, 0x32},
     0x2204000,
     kPatchesCusa18201v0113,
     1},
};
inline constexpr std::size_t kResolutionBuildCount = 1;

}  // namespace hm
