#pragma once

#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>

#include "move_pad_map.hpp"

namespace hm {

// Maps abstract PadButton -> the SDK's bit for that button. nullopt = not filled in; that button is skipped
// and reported, never guessed.
struct PadBitTable {
    std::array<std::optional<std::uint32_t>, kPadButtonCount> bits{};
};

struct StickPolicy {
    // ASSUMPTION (unverified): the DualShock stick Y byte is 0 at the top and 255 at the bottom.
    // If the first in-game test shows vertical aim inverted, flip this one flag.
    bool invertY = true;
};

struct ApplyReport {
    std::uint32_t unsetButtons = 0;  // PadButton bits that had no entry in the table
    bool stickWritten = false;
    bool walkWritten = false;
};

[[nodiscard]] std::uint8_t StickToByte(float normalized);  // [-1, 1] -> [0, 255], 0 -> 128
[[nodiscard]] float ByteToStick(std::uint8_t byte);        // (byte - 127.5) / 127.5
[[nodiscard]] std::uint8_t TriggerToByte(float normalized);  // [0, 1] -> [0, 255]

// The SDK's pad data struct must expose these members. A mismatch is a compile error, not a silent bug.
template <class P>
concept PadDataLike = requires(P p, std::uint32_t mask, std::uint8_t byte) {
    p.buttons |= mask;
    p.leftStick.y = byte;
    p.rightStick.x = byte;
    p.rightStick.y = byte;
    p.analogButtons.l2 = byte;
    p.analogButtons.r2 = byte;
};

// Merges the overlay into real pad data: buttons OR in, analog triggers take the larger value, the right stick is
// replaced only when the overlay's deflection is larger than the real stick's, and the left stick's forward axis
// is raised to the overlay's walk value when that is larger (its sideways axis is never touched).
template <PadDataLike P>
ApplyReport ApplyOverlay(P& data, const PadOverlay& overlay, const PadBitTable& table, const StickPolicy& policy) {
    ApplyReport report;

    for (std::size_t i = 0; i < kPadButtonCount; ++i) {
        if ((overlay.pressMask & (1u << i)) == 0) continue;
        if (table.bits[i].has_value()) {
            data.buttons |= *table.bits[i];
        } else {
            report.unsetButtons |= (1u << i);
        }
    }

    if (overlay.l2Active) {
        data.analogButtons.l2 = std::max<std::uint8_t>(data.analogButtons.l2, TriggerToByte(overlay.l2));
    }
    if (overlay.r2Active) {
        data.analogButtons.r2 = std::max<std::uint8_t>(data.analogButtons.r2, TriggerToByte(overlay.r2));
    }

    if (overlay.stickActive) {
        Vec2 real{ByteToStick(data.rightStick.x), ByteToStick(data.rightStick.y)};
        if (policy.invertY) real.y = -real.y;  // real is now +y up
        if (Length(overlay.stick) > Length(real)) {
            data.rightStick.x = StickToByte(overlay.stick.x);
            data.rightStick.y = StickToByte(policy.invertY ? -overlay.stick.y : overlay.stick.y);
            report.stickWritten = true;
        }
    }

    if (overlay.walkActive) {
        float realForward = ByteToStick(data.leftStick.y);
        if (policy.invertY) realForward = -realForward;  // +up
        if (overlay.walkForward > 0.0f && overlay.walkForward > realForward) {
            data.leftStick.y = StickToByte(policy.invertY ? -overlay.walkForward : overlay.walkForward);
            report.walkWritten = true;
        }
    }

    return report;
}

}  // namespace hm
