#pragma once

namespace hm::orbis {

// Shows a PS4 on-screen notification (the same kernel call GoldHEN's own NotifyStatic uses). Meant for the few
// stage markers that tell the user how far the plugin got before a crash; the log file cannot always be read.
// Text longer than 200 characters is cut. Never call it per frame.
void Notify(const char* text);

// false = Notify() does nothing. On by default.
void SetNotificationsEnabled(bool enabled);

}  // namespace hm::orbis
