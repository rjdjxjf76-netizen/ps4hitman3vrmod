#include "runtime.hpp"

#include <algorithm>
#include <utility>

#include "log.hpp"

namespace hm {

Runtime::Runtime(const Config& config, MoveSource* source) : config_(config), source_(source) {}

Runtime::~Runtime() { Stop(); }

bool Runtime::Start() {
    SpinGuard guard(lock_);
    if (active_.load(std::memory_order_acquire)) return true;

    if (!config_.enabled) {
        Logf("disabled in config");
        return false;
    }
    if (!config_.moveEnabled) {
        Logf("move_enabled = off: the Move source is not started");
        return false;
    }
    if (source_ == nullptr) {
        Logf("no Move source");
        return false;
    }
    if (!source_->Start()) {
        Logf("Move source unavailable, feature gated");
        return false;
    }

    sourceStarted_ = true;
    controllers_ = {};
    trackedHandle_.reset();
    trackedConnected_ = false;
    lastPollUs_.reset();
    lastOverlay_.reset();
    debugPeakOmega_ = 0.0f;
    debugLastLogUs_ = 0;
    active_.store(true, std::memory_order_release);
    return true;
}

void Runtime::Stop() {
    active_.store(false, std::memory_order_release);
    SpinGuard guard(lock_);
    active_.store(false, std::memory_order_release);  // a start that finished while we waited must not leave injection on
    if (sourceStarted_ && source_ != nullptr) source_->Stop();
    sourceStarted_ = false;
}

std::optional<PadOverlay> Runtime::OverlayFor(std::int32_t padHandle, bool padConnected, std::uint64_t nowUs) {
    if (!active_.load(std::memory_order_acquire)) return std::nullopt;

    SpinGuard guard(lock_);
    if (!active_.load(std::memory_order_acquire)) return std::nullopt;
    // A pad that reads as not connected still gets an overlay while a Move is reporting, so that the Moves can be
    // used with the DualShock switched off. A connected pad always wins over such a stand-in.
    if (!config_.injectAllHandles && trackedHandle_ && *trackedHandle_ != padHandle) {
        if (!padConnected || trackedConnected_) return std::nullopt;
        trackedHandle_.reset();
        lastOverlay_.reset();
    }

    float dt = 0.0f;
    if (lastPollUs_ && nowUs > *lastPollUs_) {
        const std::uint64_t delta = nowUs - *lastPollUs_;
        if (delta < kMinPollIntervalUs && lastOverlay_) {
            if (!padConnected && !lastOverlay_->moveConnected) return std::nullopt;
            return lastOverlay_;
        }
        dt = static_cast<float>(static_cast<double>(delta) * 1e-6);
    }
    lastPollUs_ = nowUs;

    std::array<MoveSample, 2> samples{};
    source_->Poll(samples);
    if (config_.swapMoves) std::swap(samples[0], samples[1]);

    PadOverlay combined;
    std::array<float, 2> swingEnvelope{};
    std::array<bool, 2> swingPresent{};
    float peakOmega = 0.0f;

    for (std::size_t i = 0; i < samples.size(); ++i) {
        MoveSample& s = samples[i];
        ControllerRuntime& rt = controllers_[i];

        const bool imuOk = s.connected && s.imuValid && IsFinite(s.accel) && IsFinite(s.gyro);
        if (imuOk) {
            const Vec3 accel = RemapPolar(s.accel, config_.orientationAxes);
            const Vec3 gyro = RemapAxial(s.gyro, config_.orientationAxes);

            s.orientationValid = UpdateFusion(rt.fusion, accel, gyro, dt, config_.fusion);
            if (s.orientationValid) s.orientation = rt.fusion.q;

            // The swing measure uses the rate's magnitude only, so it does not depend on the axis map or on the
            // fusion having started.
            const float omega = Length(gyro);
            UpdateSwingEnvelope(rt.swing, omega, dt, config_.swing);
            swingEnvelope[i] = rt.swing.envelope;
            swingPresent[i] = true;
            peakOmega = std::max(peakOmega, omega);
        } else {
            s.orientationValid = false;
            rt.swing = SwingState{};
        }

        combined = Combine(combined, BuildOverlay(s, config_.profiles[i], rt, dt));
    }

    combined.moveConnected = samples[0].connected || samples[1].connected;
    if (!padConnected && !combined.moveConnected) return std::nullopt;
    if (!trackedHandle_) trackedHandle_ = padHandle;
    if (padConnected) trackedConnected_ = true;

    // The tracked controller is the primary Move, so its motion sensors stand in for the pad's too.
    const MoveSample& primary = samples[0];
    if (config_.trackWithMove && primary.connected && primary.orientationValid) {
        combined.motionValid = true;
        combined.motionOrientation = primary.orientation;
        const Vec3 accel = RemapPolar(primary.accel, config_.orientationAxes);
        const float sign = config_.fusion.accelSign;  // at rest the pad reads +1 G upwards
        combined.motionAccel = Vec3{accel.x * sign, accel.y * sign, accel.z * sign};
        combined.motionGyro = RemapAxial(primary.gyro, config_.orientationAxes);
    }

    if (config_.swing.enabled && (swingPresent[0] || swingPresent[1])) {
        const float level = CombineSwingEnvelopes(swingEnvelope, swingPresent, config_.swing.combine);
        // The walk and run buttons stay in charge when they ask for more than the arms do.
        combined.walkForward = std::max(combined.walkActive ? combined.walkForward : 0.0f,
                                        SwingToForward(level, config_.swing));
        combined.walkActive = true;

        if (config_.swing.debugLog) {
            debugPeakOmega_ = std::max(debugPeakOmega_, peakOmega);
            if (nowUs - debugLastLogUs_ >= 1000000ull) {
                if (debugPeakOmega_ > 0.5f) {
                    Logf("swing: peak |w| %.2f rad/s, envelope %.2f rad/s, forward %.2f", static_cast<double>(debugPeakOmega_),
                         static_cast<double>(level), static_cast<double>(combined.walkForward));
                }
                debugPeakOmega_ = 0.0f;
                debugLastLogUs_ = nowUs;
            }
        }
    }

    lastOverlay_ = combined;
    return combined;
}

}  // namespace hm
