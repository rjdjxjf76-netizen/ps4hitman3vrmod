#pragma once

#include <array>
#include <cstdint>

#include "activation.hpp"
#include "math3d.hpp"
#include "move_pad_map.hpp"
#include "swing.hpp"
#include "fusion.hpp"

namespace hm {

// Where arm-swing walking goes: where the headset looks, the same with left and right swapped (in case the
// tracker's axes turn out mirrored), or wherever the game itself takes "stick forward".
enum class WalkDirection : std::uint8_t { Head, HeadMirrored, Game };

// Every setting is built into the plugin: these defaults are the only values it runs with.
struct Config {
    bool enabled = true;
    bool injectAllHandles = false;  // false: inject only into the first pad handle that reads as connected
    bool notifications = true;      // on-screen stage markers (plugin loaded, hooks installed, Move started...)
    bool moveEnabled = true;        // false: install the pad hooks as pass-through and never start the Move source
    std::int32_t moveStartDelayMs = 3000;  // the Move source starts this long after the pad hooks are installed
    ActivationSettings activation;         // when the plugin may start working at all (VR detected, or a delay)
    AxisMap orientationAxes{};      // raw Move sensor axes -> internal coordinate system (identity = UNVERIFIED)
    std::int32_t moveUserId = -1;   // user id to open the Move controllers for; -1 = ask the system for the initial user
    bool swapMoves = false;         // true: the second Move the system lists is the primary (aim + fire) one
    bool trackWithMove = true;      // give the game the primary Move's tracked pose in place of the DualShock's
    float trackingPitchOffsetDeg = 0.0f;  // tilts that pose up (+) or down (-); untuned
    WalkDirection walkDirection = WalkDirection::Head;
    bool sensorLog = false;         // log the raw Move sensor values about once per second (for checking axes)
    FusionSettings fusion{};
    SwingSettings swing{};
    std::array<ControllerProfile, 2> profiles{DefaultPrimaryProfile(), DefaultSecondaryProfile()};
};

}  // namespace hm
