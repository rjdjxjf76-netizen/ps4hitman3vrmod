#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "activation.hpp"
#include "math3d.hpp"
#include "move_pad_map.hpp"
#include "swing.hpp"
#include "fusion.hpp"

namespace hm {

// Where arm-swing walking goes: where the headset looks, the same with left and right swapped (in case the
// tracker's axes turn out mirrored), or wherever the game itself takes "stick forward".
enum class WalkDirection : std::uint8_t { Head, HeadMirrored, Game };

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

struct ConfigWarning {
    int line = 0;
    char text[112] = {};
};

// Fixed capacity on purpose: the PS4 plugin links no C++ runtime library, so no std::string / std::vector here.
struct ParseResult {
    static constexpr std::size_t kMaxWarnings = 16;

    Config config;
    std::array<ConfigWarning, kMaxWarnings> warnings{};
    std::size_t warningCount = 0;     // entries filled in `warnings`
    std::size_t warningsDropped = 0;  // further problems that did not fit
};

// Never fails: bad lines are reported as warnings and the default (or clamped) value is kept.
[[nodiscard]] ParseResult ParseConfig(std::string_view text);

// The number grammar the INI uses: [+-] digits [. digits] [(e|E) [+-] digits]. Whole string must match,
// result must be finite. Pure and locale independent (no strtof).
[[nodiscard]] bool ParseFloatStrict(std::string_view text, float& out);

// [+-] decimal digits, whole string, must fit in int32. Pure and locale independent.
[[nodiscard]] bool ParseInt32Strict(std::string_view text, std::int32_t& out);

}  // namespace hm
