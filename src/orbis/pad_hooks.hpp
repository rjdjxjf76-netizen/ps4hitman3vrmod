#pragma once

#include "runtime.hpp"

namespace hm::orbis {

// Hooks scePadReadState and scePadRead of libScePad with the GoldHEN SDK's Detour. The game uses one or the other
// and which one is not known, so both are attempted. Returns how many hooks are live (0..2).
//
// `runtime` must live for the rest of the process (a game thread can be inside a detour at any moment, so the
// object is never destroyed). It may be inactive (Move source not started yet, or move_enabled = off): the hooks
// then pass straight through, and a runtime with a lazy start armed starts its Move source from the hook.
[[nodiscard]] int InstallPadHooks(Runtime* runtime);

// Detours stay installed as pass-through (nothing here can prove no thread is inside them), but stop touching
// pad data. Call from plugin_unload.
void DeactivatePadHooks();

// The pad handle the game last read as connected, or -1. The VR tracker knows the DualShock by this handle.
[[nodiscard]] std::int32_t CurrentPadHandle();

// true while the DualShock reads as not connected and the Moves are being presented as the pad in its place.
[[nodiscard]] bool StandingInForPad();

}  // namespace hm::orbis
