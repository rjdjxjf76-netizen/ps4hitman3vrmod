#include "runtime.hpp"

#include <algorithm>
#include <utility>

#include "log.hpp"

namespace hm {

Runtime::Runtime(const Config& config, MoveSource* source) : config_(config), source_(source) {}

Runtime::~Runtime() { Stop(); }

bool Runtime::Start() {
    SpinGuard guard(lock_);
    return StartLocked();
}

bool Runtime::StartLocked() {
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
    lastPollUs_.reset();
    lastOverlay_.reset();
    debugPeakOmega_ = 0.0f;
    debugLastLogUs_ = 0;
    active_.store(true, std::memory_order_release);
    return true;
}

bool Runtime::ArmLazyStart() {
    if (!config_.enabled || !config_.moveEnabled) return false;
    lazyAttemptsLeft_.store(kLazyMaxAttempts, std::memory_order_relaxed);
    lazyDueUs_.store(kNotScheduled, std::memory_order_relaxed);
    lazyArmed_.store(true, std::memory_order_release);
    return true;
}

void Runtime::MaybeLazyStart(std::uint64_t nowUs) {
    std::uint64_t due = lazyDueUs_.load(std::memory_order_acquire);
    if (due == kNotScheduled) {
        // The first pad read starts the countdown. Nothing Move-related runs on this call.
        const std::uint64_t first = nowUs + static_cast<std::uint64_t>(config_.moveStartDelayMs) * 1000ull;
        lazyDueUs_.compare_exchange_strong(due, first, std::memory_order_acq_rel);
        return;
    }
    if (nowUs < due) return;
    // Exactly one thread wins an attempt; the others keep passing through while it runs.
    if (!lazyDueUs_.compare_exchange_strong(due, nowUs + kLazyRetryUs, std::memory_order_acq_rel)) return;
    LazyStartAttempt();
}

void Runtime::LazyStartAttempt() {
    SpinGuard guard(lock_);
    if (!lazyArmed_.load(std::memory_order_acquire)) return;  // Stop() or an earlier success got here first

    const int left = lazyAttemptsLeft_.fetch_sub(1, std::memory_order_acq_rel);
    if (left <= 0) {
        lazyArmed_.store(false, std::memory_order_release);
        return;
    }
    Logf("starting the Move source (attempt %d of %d)", kLazyMaxAttempts - left + 1, kLazyMaxAttempts);
    if (StartLocked()) {
        lazyArmed_.store(false, std::memory_order_release);
        Logf("Move source running");
        return;
    }
    if (left == 1) {
        lazyArmed_.store(false, std::memory_order_release);
        Logf("Move source did not start after %d attempts: giving up, the pad passes through unchanged", kLazyMaxAttempts);
    }
}

void Runtime::Stop() {
    lazyArmed_.store(false, std::memory_order_release);
    active_.store(false, std::memory_order_release);
    SpinGuard guard(lock_);
    active_.store(false, std::memory_order_release);  // a start that finished while we waited must not leave injection on
    if (sourceStarted_ && source_ != nullptr) source_->Stop();
    sourceStarted_ = false;
}

std::optional<PadOverlay> Runtime::OverlayFor(std::int32_t padHandle, bool padConnected, std::uint64_t nowUs) {
    if (!active_.load(std::memory_order_acquire)) {
        if (lazyArmed_.load(std::memory_order_acquire)) MaybeLazyStart(nowUs);
        return std::nullopt;
    }

    SpinGuard guard(lock_);
    if (!active_.load(std::memory_order_acquire)) return std::nullopt;
    if (!padConnected) return std::nullopt;

    if (!config_.injectAllHandles) {
        if (!trackedHandle_) trackedHandle_ = padHandle;
        else if (*trackedHandle_ != padHandle) return std::nullopt;
    }

    float dt = 0.0f;
    if (lastPollUs_ && nowUs > *lastPollUs_) {
        const std::uint64_t delta = nowUs - *lastPollUs_;
        if (delta < kMinPollIntervalUs && lastOverlay_) return lastOverlay_;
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

    if (config_.swing.enabled && (swingPresent[0] || swingPresent[1])) {
        const float level = CombineSwingEnvelopes(swingEnvelope, swingPresent, config_.swing.combine);
        combined.walkActive = true;
        combined.walkForward = SwingToForward(level, config_.swing);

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
