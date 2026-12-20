#pragma once

// libSceMove data as this plugin sees it, written out here (not taken from an SDK header) so the layout is pinned by
// static_assert and the translation to hm::MoveSample can be tested on a PC.
//
// PROVENANCE: ONE public source, not verified on hardware by me: the header remove/scemove.h and PROTOCOL.md of the
// public repository nekohaku/REMovePS4, commit 7ffbb45bb0d9aa48a8906ebccf735b7212f6f0da. That repository has no
// LICENSE file, so nothing here is copied from it: the offsets below are derived from its field list using natural
// C alignment, and the constants are facts (bit positions, error codes). OpenOrbis declares the libSceMove exports
// only as empty `void name();` stubs, so there is no second source for any of this.
//
// What the struct does NOT contain: an orientation. libSceMove reports acceleration and angular velocity only;
// src/core/fusion.hpp builds the orientation from them.
//
// UNVERIFIED on a real console: the sensor axes (and so the default axis map), the sign convention of gravity
// (Config accel_sign), the units (G and rad/s are what the source says), the update rate, and whether a read
// while no controller is paired returns the "no controller" code or an error.

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "move_pad_map.hpp"

namespace hm::orbis {

struct MoveButtonData {
    std::uint16_t buttons;  // sceMoveDigitalButton bits, see movebit::
    std::uint16_t analogT;  // 0 = released, 0xFF = fully pulled
};

// Deprecated accessory port block ("Sharp Shooter", racing wheel). Present only to keep the layout right.
struct MoveExtensionPortData {
    std::uint16_t status;
    std::uint16_t digital1;
    std::uint16_t digital2;
    std::uint16_t analogRightX;
    std::uint16_t analogRightY;
    std::uint16_t analogLeftX;
    std::uint16_t analogLeftY;
    std::uint8_t custom[5];
};

struct MoveData {
    float accelerometer[3];                // 0   G
    float gyro[3];                         // 12  rad/s
    MoveButtonData buttonData;             // 24
    MoveExtensionPortData extensionPort;   // 28  20 bytes with the tail padding
    std::int64_t timestamp;                // 48  microseconds, unique per snapshot
    std::int32_t counter;                  // 56  ticks by 1 per snapshot
    float temperature;                     // 60
};

static_assert(offsetof(MoveData, accelerometer) == 0);
static_assert(offsetof(MoveData, gyro) == 12);
static_assert(offsetof(MoveData, buttonData) == 24);
static_assert(offsetof(MoveData, extensionPort) == 28);
static_assert(sizeof(MoveExtensionPortData) == 20);
static_assert(offsetof(MoveData, timestamp) == 48);
static_assert(offsetof(MoveData, counter) == 56);
static_assert(offsetof(MoveData, temperature) == 60);
static_assert(sizeof(MoveData) == 64);

namespace movebit {
inline constexpr std::uint16_t kSelect = 1u << 0;
inline constexpr std::uint16_t kT = 1u << 1;  // digital T; the analog value is used instead
inline constexpr std::uint16_t kMove = 1u << 2;
inline constexpr std::uint16_t kStart = 1u << 3;
inline constexpr std::uint16_t kTriangle = 1u << 4;
inline constexpr std::uint16_t kCircle = 1u << 5;
inline constexpr std::uint16_t kCross = 1u << 6;
inline constexpr std::uint16_t kSquare = 1u << 7;
inline constexpr std::uint16_t kIntercepted = 1u << 15;  // not a button: the system UI is showing
}  // namespace movebit

namespace moveerr {
inline constexpr std::int32_t kOk = 0;
inline constexpr std::int32_t kNoControllerConnected = 1;  // a positive return, not an error
inline constexpr std::int32_t kNotInit = static_cast<std::int32_t>(0x80EE0001u);
inline constexpr std::int32_t kAlreadyInit = static_cast<std::int32_t>(0x80EE0002u);
inline constexpr std::int32_t kInvalidArg = static_cast<std::int32_t>(0x80EE0003u);
inline constexpr std::int32_t kInvalidHandle = static_cast<std::int32_t>(0x80EE0004u);
inline constexpr std::int32_t kMaxControllersExceeded = static_cast<std::int32_t>(0x80EE0005u);
inline constexpr std::int32_t kInvalidPort = static_cast<std::int32_t>(0x80EE0006u);
inline constexpr std::int32_t kAlreadyOpened = static_cast<std::int32_t>(0x80EE0007u);
inline constexpr std::int32_t kFatal = static_cast<std::int32_t>(0x80EE00FFu);
}  // namespace moveerr

// Raw button bits -> hm::MoveButton bits. Bits this project does not use (T, intercepted, unknown) are dropped.
[[nodiscard]] constexpr std::uint16_t ToInternalButtons(std::uint16_t raw) {
    std::uint16_t out = 0;
    const auto map = [&](std::uint16_t rawBit, hm::MoveButton to) {
        if ((raw & rawBit) != 0) out = static_cast<std::uint16_t>(out | hm::MoveButtonBit(to));
    };
    map(movebit::kSelect, hm::MoveButton::Select);
    map(movebit::kStart, hm::MoveButton::Start);
    map(movebit::kTriangle, hm::MoveButton::Triangle);
    map(movebit::kCircle, hm::MoveButton::Circle);
    map(movebit::kCross, hm::MoveButton::Cross);
    map(movebit::kSquare, hm::MoveButton::Square);
    map(movebit::kMove, hm::MoveButton::Move);
    return out;
}

// Limits that only exist to reject garbage (a non-finite or absurd reading); real motion stays far inside them.
// The numbers are generous guesses, not sensor specifications.
inline constexpr float kMaxPlausibleAccelG = 64.0f;
inline constexpr float kMaxPlausibleGyroRadPerSec = 200.0f;

[[nodiscard]] inline bool IsPlausible(const MoveData& d) {
    for (int i = 0; i < 3; ++i) {
        if (!std::isfinite(d.accelerometer[i]) || std::fabs(d.accelerometer[i]) > kMaxPlausibleAccelG) return false;
        if (!std::isfinite(d.gyro[i]) || std::fabs(d.gyro[i]) > kMaxPlausibleGyroRadPerSec) return false;
    }
    return true;
}

// Bitwise comparison of everything that changes from snapshot to snapshot (not the deprecated port block, not the
// temperature), so NaN patterns compare equal to themselves.
[[nodiscard]] inline bool SameSnapshot(const MoveData& a, const MoveData& b) {
    return std::memcmp(a.accelerometer, b.accelerometer, sizeof(a.accelerometer)) == 0 &&
           std::memcmp(a.gyro, b.gyro, sizeof(a.gyro)) == 0 &&
           a.buttonData.buttons == b.buttonData.buttons && a.buttonData.analogT == b.buttonData.analogT &&
           a.timestamp == b.timestamp && a.counter == b.counter;
}

// A Move that has gone quiet (battery, out of range, dropped link) may keep returning its last snapshot. Held
// buttons and a high gyro rate in that snapshot would then stay "pressed" or "swinging" forever, so a snapshot that
// has not changed for kStaleTimeoutUs is treated as no controller.
inline constexpr std::uint64_t kStaleTimeoutUs = 250000;

struct FreshnessTracker {
    MoveData last{};
    bool seen = false;
    std::uint64_t lastChangeUs = 0;

    // true = the snapshot is new, or unchanged for no longer than the timeout.
    [[nodiscard]] bool Update(const MoveData& d, std::uint64_t nowUs) {
        if (!seen || !SameSnapshot(last, d)) {
            last = d;
            seen = true;
            lastChangeUs = nowUs;
            return true;
        }
        return nowUs < lastChangeUs || nowUs - lastChangeUs <= kStaleTimeoutUs;
    }

    void Reset() { *this = FreshnessTracker{}; }
};

// Translates a snapshot returned with code 0 into a sample.
//   - not fresh or not plausible: connected = false (no stuck buttons, no phantom swing)
//   - system UI showing (intercepted bit): connected = true but no buttons, no trigger and no IMU data
//   - otherwise: buttons, trigger 0..1, and the raw IMU vectors
[[nodiscard]] inline hm::MoveSample ToSample(const MoveData& d, bool fresh) {
    hm::MoveSample s;
    if (!fresh || !IsPlausible(d)) return s;

    s.connected = true;
    if ((d.buttonData.buttons & movebit::kIntercepted) != 0) return s;

    s.buttons = ToInternalButtons(d.buttonData.buttons);
    const std::uint16_t t = d.buttonData.analogT > 255u ? std::uint16_t{255} : d.buttonData.analogT;
    s.trigger = static_cast<float>(t) / 255.0f;
    s.accel = {d.accelerometer[0], d.accelerometer[1], d.accelerometer[2]};
    s.gyro = {d.gyro[0], d.gyro[1], d.gyro[2]};
    s.imuValid = true;
    return s;
}

}  // namespace hm::orbis
