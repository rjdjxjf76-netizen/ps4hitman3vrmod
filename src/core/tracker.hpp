#pragma once

// Pure byte-level logic for handing the game a Move's tracked pose where it asked for the DualShock's.
//
// The struct layouts are those of libSceVrTracker as declared by the shadPS4 emulator project and its VR fork
// (src/core/libraries/vr_tracker/vr_tracker.h; offsets re-computed from those declarations). They are reverse
// engineered and have NOT been measured on a console, so every use is checked at run time and anything that does
// not look right leaves the game's own data untouched.

#include <cstddef>
#include <cstdint>

#include "math3d.hpp"

namespace hm::vrt {

inline constexpr std::uint32_t kGetResultParamSize = 56;     // u32 size; s32 handle; ...
inline constexpr std::uint32_t kUpdateSensorParamSize = 32;  // u32 size; u32 device_type; u32 operation_mode; s32 handle
inline constexpr std::uint32_t kCpuProcessParamSize = 32;    // u32 size; u32 operation_mode; s32 handle
inline constexpr std::size_t kResultSize = 1520;             // sizeof(OrbisVrTrackerResultData)

// A parameter struct of a size other than the declared one is passed on at its own size, within these limits: the
// declarations are reverse engineered, and only the leading fields are used.
inline constexpr std::uint32_t kMinParamBytes = 16;
inline constexpr std::uint32_t kMaxParamBytes = 256;
[[nodiscard]] constexpr bool PlausibleParamSize(std::uint32_t size) {
    return size >= kMinParamBytes && size <= kMaxParamBytes;
}

inline constexpr std::int32_t kDeviceHmd = 0;
inline constexpr std::int32_t kDeviceDualShock4 = 1;
inline constexpr std::int32_t kDeviceMove = 2;
inline constexpr std::uint32_t kModeByHandle = 1;  // both "operation_mode" enums use 1 for "this handle only"
inline constexpr std::uint32_t kStatusTracking = 1;

// Result offsets
inline constexpr std::size_t kResultHandle = 0;
inline constexpr std::size_t kResultConnected = 4;  // connected, timestamps and recalibration state run up to the LED
inline constexpr std::size_t kResultLedColor = 48;
inline constexpr std::size_t kResultStatus = 52;
inline constexpr std::size_t kResultQuality = 56;   // position quality, orientation quality, then velocities:
inline constexpr std::size_t kResultMotionEnd = 112;  // linear and angular velocity/acceleration end here
inline constexpr std::size_t kResultPose = 128;     // position xyz, pad, orientation xyzw, reserved (64 bytes)
inline constexpr std::size_t kPoseSize = 64;

[[nodiscard]] std::uint32_t ReadU32(const void* base, std::size_t offset);
void WriteU32(void* base, std::size_t offset, std::uint32_t value);

enum class PoseCheck {
    Ok,
    WrongHandle,  // the result does not echo the handle that was asked for: layout or library differs
    NotTracking,  // the library does not currently track the Move
    BadPose,      // position or orientation is not plausible
};

// true if a result (read into a zeroed buffer) carries eye and head poses, i.e. it is the headset's. A guard in
// case the headset's handle number equals the pad's: the head must never be replaced by a hand.
[[nodiscard]] bool LooksLikeHeadset(const std::uint8_t* result);

enum class ResultKind {
    Unknown,     // not tracked right now: cannot tell
    Headset,     // carries eye or head poses
    Controller,  // tracked, with a device pose only
};

// What a result is about. It must have been written by the library into a ZEROED buffer: a reused one can still hold
// the headset's poses.
[[nodiscard]] ResultKind ClassifyResult(const std::uint8_t* zeroedResult);

// Heading of the head from a headset result (see YawOf). false if it carries no usable head or eye orientation.
[[nodiscard]] bool ReadHeadYaw(const std::uint8_t* result, float& yaw);

// Checks `moveResult` (kResultSize bytes, as returned for the Move) and, only if it passes, copies its connected
// flag, timestamps, tracking status, qualities, motion and pose into `gameResult`. The handle, LED colour and camera
// data stay the DualShock's, so the game still sees the device it asked about.
[[nodiscard]] PoseCheck SubstitutePose(const std::uint8_t* moveResult, std::int32_t moveHandle,
                                       std::uint8_t* gameResult, float pitchOffsetDeg);

}  // namespace hm::vrt
