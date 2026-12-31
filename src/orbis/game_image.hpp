#pragma once

// The running game as a target: recognising its build, patching its resolution and saving its loaded code.

#include "game_patch.hpp"

namespace hm::orbis {

inline constexpr const char* kDumpFolder = "/data/GoldHEN/hitman3_dump";

// Applies the patches for this build from resolution_table.hpp. False when the table has nothing for the running
// game; otherwise `result` says how it went.
bool ApplyResolutionPatches(PatchResult& result);

// True when the table has patches for the running build, so there is nothing to search for.
[[nodiscard]] bool HaveResolutionPatches();

// Saved: info.txt exists. Unfinished: a save began and never completed (the game was closed, or it crashed), so it
// is not repeated by itself.
enum class SaveState { None, Saved, Unfinished };
[[nodiscard]] SaveState GameCodeState();

// Writes every loaded segment of the game's modules to kDumpFolder, then info.txt. Takes a while.
bool SaveGameCode();

// Title id and version as GoldHEN reports them, or "unknown". For messages.
void DescribeGame(char* out, unsigned long size);

}  // namespace hm::orbis
