#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "move_pad_map.hpp"

namespace hm {

// Contract for whatever reads the physical Move controllers (the platform adapter implements it).
//   Start(): bring the Move stack up. false = unavailable; the caller must not call Poll afterwards.
//   Poll():  fill out[0] (primary) and out[1] (secondary). A controller with no complete, plausible read
//            must come back with connected == false. A partial read is a failure, never zeros.
//            Orientation is raw here; the runtime applies Config::orientationAxes.
//   Stop():  release everything Start() acquired. Must be safe to call more than once.
//
// The destructor is protected and non-virtual on purpose: objects are never deleted through this interface, and a
// trivial destructor lets the PS4 build keep its source object in constant-initialized static storage (no
// atexit registration, no global constructor to run).
class MoveSource {
public:
    virtual bool Start() = 0;
    virtual void Poll(std::array<MoveSample, 2>& out) = 0;
    virtual void Stop() = 0;
    // The open device handle of slot 0 or 1 (-1 = none). Safe to call from any thread.
    [[nodiscard]] virtual std::int32_t DeviceHandle(std::size_t /*slot*/) const { return -1; }
    // Sets the sphere colour of slot 0 or 1. 0 = done, 1 = no controller there, anything else = not possible.
    // Safe to call from a thread other than the polling one.
    virtual std::int32_t SetSphere(std::size_t /*slot*/, std::uint8_t /*r*/, std::uint8_t /*g*/, std::uint8_t /*b*/) {
        return -1;
    }

protected:
    MoveSource() = default;
    ~MoveSource() = default;
};

}  // namespace hm
