#include "pad_apply.hpp"

#include <algorithm>
#include <cmath>

namespace hm {

std::uint8_t StickToByte(float normalized) {
    if (!std::isfinite(normalized)) return 128;
    const float v = std::clamp(normalized, -1.0f, 1.0f);
    const long r = std::lround(127.5f + v * 127.5f);
    return static_cast<std::uint8_t>(std::clamp(r, 0L, 255L));
}

float ByteToStick(std::uint8_t byte) { return (static_cast<float>(byte) - 127.5f) / 127.5f; }

std::uint8_t TriggerToByte(float normalized) {
    if (!std::isfinite(normalized)) return 0;
    const long r = std::lround(std::clamp(normalized, 0.0f, 1.0f) * 255.0f);
    return static_cast<std::uint8_t>(std::clamp(r, 0L, 255L));
}

}  // namespace hm
