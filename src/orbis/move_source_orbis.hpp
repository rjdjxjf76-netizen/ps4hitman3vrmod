#pragma once

#include <cstdint>

#include "move_source.hpp"

namespace hm::orbis {

struct MoveSourceOptions {
    std::int32_t userId = -1;  // -1 = ask the system for the initial user when the source starts
    bool sensorLog = false;    // log raw sensor values about once per second
};

// Call before Start(). Plain assignment into static storage; not thread safe, the plugin calls it once from
// plugin_load.
void ConfigureMoveSource(const MoveSourceOptions& options);

// Never null, lives in static storage.
[[nodiscard]] hm::MoveSource* GetMoveSource();

}  // namespace hm::orbis
