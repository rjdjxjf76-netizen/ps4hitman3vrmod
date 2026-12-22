#pragma once

#include <cstdint>

namespace hm {

// When the plugin may start doing real work (loading the Move library, installing the pad hooks). Until then the
// plugin does nothing but poll. Pure logic, so it is checkable without a console.
enum class ActivateMode : std::uint8_t {
    Vr,     // wait until the game has loaded a PSVR (libSceHmd...) module, then wait `delaySeconds` more
    Delay,  // wait `delaySeconds` after the plugin was loaded, whatever the game does
    Now,    // no waiting beyond the fixed boot grace the caller applies
};

struct ActivationSettings {
    ActivateMode mode = ActivateMode::Vr;
    std::int32_t delaySeconds = 10;  // 0..600
    // Vr mode only: if no VR module has been seen this many seconds after the gate was created, open anyway
    // (the VR module name is unverified on a console, so detection can fail). 0 = never fall back.
    std::int32_t fallbackSeconds = 45;  // 0..3600
};

// true if a loaded module's name is a PSVR (HMD) library: libSceHmd, libSceHmdSetupDialog, libSceHmd3da, ...
// The match is on the substring "libSceHmd"; the real module names on a console are not verified (the plugin
// logs every module name it sees so they can be checked).
[[nodiscard]] bool IsVrModuleName(const char* name);

// Feed it the clock and whether a VR module is loaded; it says when to go. Once open it stays open.
class ActivationGate {
public:
    enum class Phase : std::uint8_t { Waiting, Counting, Open };

    ActivationGate(const ActivationSettings& settings, std::uint64_t startUs);

    // Returns phase() after taking the observation into account.
    Phase Update(std::uint64_t nowUs, bool vrModuleLoaded);

    [[nodiscard]] Phase phase() const { return phase_; }
    // true if the gate opened because the fallback time ran out, not because a VR module was seen.
    [[nodiscard]] bool viaFallback() const { return viaFallback_; }
    // Microseconds from `nowUs` until the gate opens (0 when open or still waiting for the trigger).
    [[nodiscard]] std::uint64_t RemainingUs(std::uint64_t nowUs) const;

private:
    ActivationSettings settings_;
    Phase phase_ = Phase::Waiting;
    std::uint64_t startUs_ = 0;
    std::uint64_t openAtUs_ = 0;
    bool viaFallback_ = false;
};

}  // namespace hm
