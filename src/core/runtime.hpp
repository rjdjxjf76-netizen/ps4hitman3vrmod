#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <optional>

#include "config.hpp"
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
    Runtime(const Config& config, MoveSource* source);
    ~Runtime();

    Runtime(const Runtime&) = delete;
    Runtime& operator=(const Runtime&) = delete;

    // Starts the Move source. false = feature gated (disabled in config, move_enabled = off, or the Move source is
    // unavailable). Nothing else is affected. The PS4 plugin calls this from its start-up thread, never from the
    // game's pad thread; a failed call may be repeated.
    [[nodiscard]] bool Start();

    // Idempotent. After Stop() OverlayFor() returns nullopt, so any hook that is still installed passes through.
    void Stop();

    [[nodiscard]] bool active() const { return active_.load(std::memory_order_acquire); }
    [[nodiscard]] const Config& config() const { return config_; }

    // nullopt = leave the pad data untouched.
    [[nodiscard]] std::optional<PadOverlay> OverlayFor(std::int32_t padHandle, bool padConnected,
                                                       std::uint64_t nowMicroseconds);

private:
    // Pad reads closer together than this reuse the previous overlay instead of polling the Move again.
    static constexpr std::uint64_t kMinPollIntervalUs = 2000;

    Config config_;
    MoveSource* source_;

    SpinLock lock_;
    std::atomic<bool> active_{false};
    bool sourceStarted_ = false;
    std::array<ControllerRuntime, 2> controllers_{};
    std::optional<std::int32_t> trackedHandle_;
    bool trackedConnected_ = false;  // the tracked handle has been seen connected
    std::optional<std::uint64_t> lastPollUs_;
    std::optional<PadOverlay> lastOverlay_;

    // swing_debug bookkeeping
    float debugPeakOmega_ = 0.0f;
    std::uint64_t debugLastLogUs_ = 0;
};

}  // namespace hm
