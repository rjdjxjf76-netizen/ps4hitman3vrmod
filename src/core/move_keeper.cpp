#include "move_keeper.hpp"

namespace hm {

KeeperEvent MoveKeeper::Tick(RegisterDeviceFn registerDevice, const TrackView& view) {
    ++tick_;
    KeeperEvent event = KeeperEvent::None;
    for (std::size_t slot = 0; slot < lit_.size(); ++slot) {
        const std::int32_t handle = source_.DeviceHandle(slot);
        if (handle < 0) {
            lit_[slot] = false;
            continue;
        }
        if (slot != primary_) {
            lit_[slot] = source_.SetSphere(slot, kSphereLevel, kSphereLevel, kSphereLevel) == 0;
            continue;
        }
        if (registered_.load(std::memory_order_relaxed) == handle) {
            // The light is left to the tracker while it sees the Move, or before it has said anything about it. Only a
            // tracker that has gone away gives the Move back: our white never overwrites a colour it may follow.
            if (view.tracked || view.ledColour < 0 || view.ledColour > 4) {
                untracked_ = 0;
            } else if (++untracked_ >= kUntrackedTicks) {
                const Rgb colour = TrackerColour(view.ledColour);
                (void)source_.SetSphere(slot, colour.r, colour.g, colour.b);
            }
            if (registerDevice != nullptr && tick_ % kKeeperRecheckTicks == 0) {
                const std::int32_t ret = registerDevice(kTrackerDeviceMove, handle);
                if (ret == kTrackerNotInit) {
                    registered_.store(-1, std::memory_order_release);
                    lastError_ = ret;
                }
            }
            continue;
        }
        const bool refused = lastError_ != 0 && lastError_ != kTrackerNotInit;
        const std::uint8_t level = refused && (tick_ & 1u) == 0 ? std::uint8_t{0} : kSphereLevel;
        const std::int32_t sphere = source_.SetSphere(slot, level, level, level);
        lit_[slot] = sphere == 0;
        if (registerDevice == nullptr || sphere == 1) continue;  // 1: no Move there yet

        const std::int32_t ret = registerDevice(kTrackerDeviceMove, handle);
        tried_ = true;
        if (ret == 0 || ret == kTrackerAlreadyRegistered) {
            registered_.store(handle, std::memory_order_release);
            lastError_ = 0;
            untracked_ = 0;
            event = KeeperEvent::Registered;
        } else {
            registered_.store(-1, std::memory_order_release);
            if (ret != lastError_ && ret != kTrackerNotInit) event = KeeperEvent::Refused;
            lastError_ = ret;
        }
    }
    return event;
}

}  // namespace hm
