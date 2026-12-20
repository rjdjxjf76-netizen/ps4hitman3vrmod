#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <optional>

#include "ini_config.hpp"
#include "move_pad_map.hpp"
#include "move_source.hpp"
#include "spinlock.hpp"

namespace hm {

// SDK-free glue between the Move source and the pad hook. The hook asks OverlayFor() once per pad read
// and applies the result with ApplyOverlay().
//
// Ownership: `source` is borrowed and must outlive the Runtime (the PS4 plugin keeps both in static storage and
// never destroys either). No heap, no std::mutex: the PS4 plugin links no C++ runtime library.
class Runtime {
public:
    static constexpr std::uint64_t kLazyRetryUs = 5'000'000;
    static constexpr int kLazyMaxAttempts = 3;

    Runtime(const Config& config, MoveSource* source);
    ~Runtime();

    Runtime(const Runtime&) = delete;
    Runtime& operator=(const Runtime&) = delete;

    // Starts the Move source right now. false = feature gated (disabled in config, move_enabled = off, or the Move
    // source is unavailable). Nothing else is affected. The plugin itself does not call this at load time; it uses
    // ArmLazyStart() so that nothing Move-related runs before the game is reading pads.
    [[nodiscard]] bool Start();

    // Starts the Move source later, from OverlayFor(): config.moveStartDelayMs after the first call, then retried
    // every kLazyRetryUs, at most kLazyMaxAttempts times. false = nothing armed (disabled, or move_enabled = off).
    [[nodiscard]] bool ArmLazyStart();

    // Idempotent. After Stop() OverlayFor() returns nullopt, so any hook that is still installed passes through,
    // and a pending lazy start is cancelled.
    void Stop();

    [[nodiscard]] bool active() const { return active_.load(std::memory_order_acquire); }
    [[nodiscard]] const Config& config() const { return config_; }

    // nullopt = leave the pad data untouched.
    [[nodiscard]] std::optional<PadOverlay> OverlayFor(std::int32_t padHandle, bool padConnected,
                                                       std::uint64_t nowMicroseconds);

private:
    // Pad reads closer together than this reuse the previous overlay instead of polling the Move again.
    static constexpr std::uint64_t kMinPollIntervalUs = 2000;
    static constexpr std::uint64_t kNotScheduled = ~std::uint64_t{0};

    bool StartLocked();  // lock_ held
    void MaybeLazyStart(std::uint64_t nowUs);
    void LazyStartAttempt();

    Config config_;
    MoveSource* source_;

    SpinLock lock_;
    std::atomic<bool> active_{false};
    std::atomic<bool> lazyArmed_{false};
    std::atomic<std::uint64_t> lazyDueUs_{kNotScheduled};  // time of the next start attempt; kNotScheduled = no pad read yet
    std::atomic<int> lazyAttemptsLeft_{0};
    bool sourceStarted_ = false;
    std::array<ControllerRuntime, 2> controllers_{};
    std::optional<std::int32_t> trackedHandle_;
    std::optional<std::uint64_t> lastPollUs_;
    std::optional<PadOverlay> lastOverlay_;

    // swing_debug bookkeeping
    float debugPeakOmega_ = 0.0f;
    std::uint64_t debugLastLogUs_ = 0;
};

}  // namespace hm
