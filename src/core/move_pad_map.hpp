#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include "aim.hpp"
#include "fusion.hpp"
#include "math3d.hpp"
#include "swing.hpp"

namespace hm {

// The bit/enum layouts below are this project's own abstract layouts. The platform adapters translate
// SDK values to and from them, so nothing in src/core depends on SDK constants.

// The physical PS Move has no PS button in the data libSceMove reports; the T button is handled as the analog trigger.
enum class MoveButton : std::uint8_t { Select, Start, Triangle, Circle, Cross, Square, Move };
inline constexpr std::size_t kMoveButtonCount = 7;

enum class PadButton : std::uint8_t {
    Cross, Circle, Square, Triangle, L1, R1, L2, R2, L3, R3, Options, TouchPad, Up, Right, Down, Left
};
inline constexpr std::size_t kPadButtonCount = 16;

constexpr std::uint16_t MoveButtonBit(MoveButton b) { return static_cast<std::uint16_t>(1u << static_cast<unsigned>(b)); }
constexpr std::uint32_t PadButtonBit(PadButton b) { return 1u << static_cast<unsigned>(b); }
inline constexpr std::uint16_t kAllMoveButtons = static_cast<std::uint16_t>((1u << kMoveButtonCount) - 1u);

[[nodiscard]] std::string_view Name(MoveButton b);
[[nodiscard]] std::string_view Name(PadButton b);
[[nodiscard]] std::optional<MoveButton> ParseMoveButton(std::string_view lowerCase);
[[nodiscard]] std::optional<PadButton> ParsePadButton(std::string_view lowerCase);

// TurnLeft / TurnRight push the right stick fully to that side (the Move has no stick of its own).
// Walk pushes the left stick forward while held. Run pushes it fully and also holds `pad`, the game's run button.
enum class ActionKind : std::uint8_t { None, Pad, Recenter, TurnLeft, TurnRight, Walk, Run };
inline constexpr float kButtonWalk = 0.6f;  // UNCALIBRATED: left stick deflection of the walk button

struct Action {
    ActionKind kind = ActionKind::None;
    PadButton pad = PadButton::Cross;  // only meaningful when kind == Pad or Run
};

// L2 / R2 are analog (plus the digital bit past the threshold). R1 is a plain button pressed past the threshold.
enum class TriggerTarget : std::uint8_t { None, L2, R2, R1 };

struct ControllerProfile {
    std::array<Action, kMoveButtonCount> buttons{};
    TriggerTarget trigger = TriggerTarget::None;
    float triggerDigitalThreshold = 0.8f;  // UNCALIBRATED: analog level at which the digital L2/R2 bit is also set
    bool hairTrigger = false;  // true: nothing below the threshold, a full pull as soon as it is reached
    bool aimEnabled = false;
    AimSettings aim{};
    float turnStrength = 1.0f;  // right-stick deflection sent by the turn buttons, 0..1
};

// Defaults are routine choices, not checked against the game's own binding screen.
[[nodiscard]] ControllerProfile DefaultPrimaryProfile();
[[nodiscard]] ControllerProfile DefaultSecondaryProfile();

// What a MoveSource reports. `accel`/`gyro` are the raw sensor readings in the controller's own axes and units
// (G, rad/s); the runtime maps them into the internal coordinate system and fuses them into `orientation`
// before BuildOverlay sees the sample. BuildOverlay itself only looks at `orientation`.
struct MoveSample {
    bool connected = false;
    std::uint16_t buttons = 0;  // bit i set = MoveButton i is down
    float trigger = 0.0f;       // 0..1
    Vec3 accel{};               // raw, G
    Vec3 gyro{};                // raw, rad/s
    bool imuValid = false;      // accel and gyro were read completely and are finite
    Quat orientation{};         // output of the fusion step, in the internal coordinate system
    bool orientationValid = false;
};

struct PadOverlay {
    std::uint32_t pressMask = 0;  // bit i set = PadButton i should read as pressed
    bool l2Active = false;
    float l2 = 0.0f;
    bool r2Active = false;
    float r2 = 0.0f;
    bool stickActive = false;
    Vec2 stick{};  // right stick, normalized, +x right, +y up
    bool walkActive = false;
    float walkForward = 0.0f;  // left stick forward deflection (0..1; -1..1 once steered)
    bool walkSteered = false;  // true: (walkSide, walkForward) is a direction and both left stick axes are written
    float walkSide = 0.0f;     // +right
    bool moveConnected = false;  // at least one Move is reporting (used to stand in for a switched-off DualShock)
    bool motionValid = false;  // the three below replace the pad's motion sensor readings
    Quat motionOrientation{};
    Vec3 motionAccel{};  // G
    Vec3 motionGyro{};   // rad/s
    bool recentered = false;
};

struct ControllerRuntime {
    AimState aim{};
    FusionState fusion{};
    SwingState swing{};
    std::uint16_t prevButtons = 0;
    bool triggerHeld = false;  // hair trigger state (released a little below where it engages)
};

// A disconnected sample contributes nothing and resets the per-controller state.
[[nodiscard]] PadOverlay BuildOverlay(const MoveSample& sample, const ControllerProfile& profile,
                                      ControllerRuntime& runtime, float dtSeconds);

// true if applying the overlay would visibly change the pad: a button, a pulled trigger, a deflected aim stick or
// forward walking. A controller that is connected but idle (triggers at 0, stick near 0) gives false.
[[nodiscard]] bool HasInput(const PadOverlay& overlay);

// Turns a straight-ahead walk into a walk toward `yaw` radians (positive = left of the body's forward).
void SteerWalk(PadOverlay& overlay, float yaw);

// While walking with the head turned away from straight ahead, turns the body that way with the right stick: a
// little at the edge of the dead zone, fully from kTurnFullRad. Standing still never turns. `yaw` as for SteerWalk.
inline constexpr float kTurnDeadzoneRad = DegToRad(20.0f);  // UNCALIBRATED
inline constexpr float kTurnFullRad = DegToRad(60.0f);      // UNCALIBRATED
inline constexpr float kTurnMinStick = 0.35f;               // UNCALIBRATED: past the game's own stick dead zone
void TurnWithHead(PadOverlay& overlay, float yaw);

// Buttons OR together, triggers take the larger value, the stick with the larger magnitude wins, the larger
// forward walk value wins.
[[nodiscard]] PadOverlay Combine(const PadOverlay& a, const PadOverlay& b);

}  // namespace hm
