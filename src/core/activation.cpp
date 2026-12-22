#include "activation.hpp"

#include <cstring>

namespace hm {

bool IsVrModuleName(const char* name) {
    if (name == nullptr) return false;
    return std::strstr(name, "libSceHmd") != nullptr;
}

ActivationGate::ActivationGate(const ActivationSettings& settings, std::uint64_t startUs)
    : settings_(settings), startUs_(startUs) {
    const std::uint64_t delayUs = static_cast<std::uint64_t>(settings_.delaySeconds < 0 ? 0 : settings_.delaySeconds) * 1'000'000ull;
    switch (settings_.mode) {
        case ActivateMode::Vr:
            break;  // the trigger is the first VR module seen
        case ActivateMode::Delay:
            openAtUs_ = startUs + delayUs;
            phase_ = Phase::Counting;
            break;
        case ActivateMode::Now:
            openAtUs_ = startUs;
            phase_ = Phase::Counting;
            break;
    }
}

ActivationGate::Phase ActivationGate::Update(std::uint64_t nowUs, bool vrModuleLoaded) {
    if (phase_ == Phase::Waiting && vrModuleLoaded) {
        const std::uint64_t delayUs = static_cast<std::uint64_t>(settings_.delaySeconds < 0 ? 0 : settings_.delaySeconds) * 1'000'000ull;
        openAtUs_ = nowUs + delayUs;
        phase_ = Phase::Counting;
    } else if (phase_ == Phase::Waiting && settings_.mode == ActivateMode::Vr && settings_.fallbackSeconds > 0) {
        const std::uint64_t fallbackUs = static_cast<std::uint64_t>(settings_.fallbackSeconds) * 1'000'000ull;
        if (nowUs >= startUs_ + fallbackUs) {
            openAtUs_ = nowUs;  // no VR module was seen, so there is nothing to wait for any more
            viaFallback_ = true;
            phase_ = Phase::Counting;
        }
    }
    if (phase_ == Phase::Counting && nowUs >= openAtUs_) phase_ = Phase::Open;
    return phase_;
}

std::uint64_t ActivationGate::RemainingUs(std::uint64_t nowUs) const {
    if (phase_ != Phase::Counting || nowUs >= openAtUs_) return 0;
    return openAtUs_ - nowUs;
}

}  // namespace hm
