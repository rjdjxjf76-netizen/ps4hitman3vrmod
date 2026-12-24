#include "tracker.hpp"

#include <cmath>
#include <cstring>

namespace hm::vrt {

std::uint32_t ReadU32(const void* base, std::size_t offset) {
    std::uint32_t v = 0;
    std::memcpy(&v, static_cast<const std::uint8_t*>(base) + offset, sizeof(v));
    return v;
}

void WriteU32(void* base, std::size_t offset, std::uint32_t value) {
    std::memcpy(static_cast<std::uint8_t*>(base) + offset, &value, sizeof(value));
}

bool LooksLikeHeadset(const std::uint8_t* result) {
    // The headset's result has three more poses after the device pose: left eye, right eye, head.
    for (std::size_t i = 1; i <= 3; ++i) {
        Quat q;
        std::memcpy(&q.x, result + kResultPose + i * kPoseSize + 16, sizeof(float));
        std::memcpy(&q.y, result + kResultPose + i * kPoseSize + 20, sizeof(float));
        std::memcpy(&q.z, result + kResultPose + i * kPoseSize + 24, sizeof(float));
        std::memcpy(&q.w, result + kResultPose + i * kPoseSize + 28, sizeof(float));
        if (IsUnitQuat(q, 0.1f)) return true;
    }
    return false;
}

ResultKind ClassifyResult(const std::uint8_t* zeroedResult) {
    if (LooksLikeHeadset(zeroedResult)) return ResultKind::Headset;
    if (ReadU32(zeroedResult, kResultStatus) != kStatusTracking) return ResultKind::Unknown;
    Quat q;
    std::memcpy(&q.x, zeroedResult + kResultPose + 16, sizeof(float));
    std::memcpy(&q.y, zeroedResult + kResultPose + 20, sizeof(float));
    std::memcpy(&q.z, zeroedResult + kResultPose + 24, sizeof(float));
    std::memcpy(&q.w, zeroedResult + kResultPose + 28, sizeof(float));
    return IsUnitQuat(q, 0.1f) ? ResultKind::Controller : ResultKind::Unknown;
}

bool ReadHeadYaw(const std::uint8_t* result, float& yaw) {
    for (const std::size_t pose : {3u, 1u}) {  // head, else the left eye
        Quat q;
        std::memcpy(&q.x, result + kResultPose + pose * kPoseSize + 16, sizeof(float));
        std::memcpy(&q.y, result + kResultPose + pose * kPoseSize + 20, sizeof(float));
        std::memcpy(&q.z, result + kResultPose + pose * kPoseSize + 24, sizeof(float));
        std::memcpy(&q.w, result + kResultPose + pose * kPoseSize + 28, sizeof(float));
        if (const auto heading = YawOf(q)) {
            yaw = *heading;
            return true;
        }
    }
    return false;
}

PoseCheck SubstitutePose(const std::uint8_t* moveResult, std::int32_t moveHandle, std::uint8_t* gameResult,
                         float pitchOffsetDeg) {
    constexpr float kMaxMetres = 20.0f;  // far beyond what a PS Camera can see

    if (ReadU32(moveResult, kResultHandle) != static_cast<std::uint32_t>(moveHandle)) return PoseCheck::WrongHandle;
    if (ReadU32(moveResult, kResultStatus) != kStatusTracking) return PoseCheck::NotTracking;

    float position[3];
    Quat q;
    std::memcpy(position, moveResult + kResultPose, sizeof(position));
    std::memcpy(&q.x, moveResult + kResultPose + 16, sizeof(float));
    std::memcpy(&q.y, moveResult + kResultPose + 20, sizeof(float));
    std::memcpy(&q.z, moveResult + kResultPose + 24, sizeof(float));
    std::memcpy(&q.w, moveResult + kResultPose + 28, sizeof(float));
    for (const float p : position) {
        if (!std::isfinite(p) || std::fabs(p) > kMaxMetres) return PoseCheck::BadPose;
    }
    if (!IsUnitQuat(q, 0.1f)) return PoseCheck::BadPose;

    std::memcpy(gameResult + kResultConnected, moveResult + kResultConnected, kResultLedColor - kResultConnected);
    std::memcpy(gameResult + kResultStatus, moveResult + kResultStatus, kResultMotionEnd - kResultStatus);
    std::memcpy(gameResult + kResultPose, moveResult + kResultPose, kPoseSize);

    if (std::isfinite(pitchOffsetDeg) && pitchOffsetDeg != 0.0f) {
        // About the controller's own X axis, so it tilts the pointing direction whichever way it faces.
        const Quat tilted = Mul(q, FromRotationVector(Vec3{DegToRad(pitchOffsetDeg), 0.0f, 0.0f}));
        std::memcpy(gameResult + kResultPose + 16, &tilted.x, sizeof(float));
        std::memcpy(gameResult + kResultPose + 20, &tilted.y, sizeof(float));
        std::memcpy(gameResult + kResultPose + 24, &tilted.z, sizeof(float));
        std::memcpy(gameResult + kResultPose + 28, &tilted.w, sizeof(float));
    }
    return PoseCheck::Ok;
}

}  // namespace hm::vrt
