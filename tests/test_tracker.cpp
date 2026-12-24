#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>

#include "tracker.hpp"
#include "test_framework.hpp"

using namespace hm;
using namespace hm::vrt;

namespace {

using Result = std::array<std::uint8_t, kResultSize>;

void PutF(Result& r, std::size_t offset, float v) { std::memcpy(r.data() + offset, &v, sizeof(v)); }
float GetF(const Result& r, std::size_t offset) {
    float v = 0;
    std::memcpy(&v, r.data() + offset, sizeof(v));
    return v;
}

// A result for `handle` that is tracking at (0.1, 0.2, 1.5) with identity orientation.
Result Tracking(std::int32_t handle) {
    Result r{};
    WriteU32(r.data(), kResultHandle, static_cast<std::uint32_t>(handle));
    WriteU32(r.data(), kResultStatus, kStatusTracking);
    WriteU32(r.data(), kResultQuality, 9);
    PutF(r, 64, 0.5f);  // velocity x
    PutF(r, kResultPose, 0.1f);
    PutF(r, kResultPose + 4, 0.2f);
    PutF(r, kResultPose + 8, 1.5f);
    PutF(r, kResultPose + 28, 1.0f);
    return r;
}

Result DualShock() {
    Result r{};
    r.fill(0xAB);
    WriteU32(r.data(), kResultHandle, 7);
    return r;
}

}  // namespace

TEST(tracker_substitutes_the_move_pose_and_motion_only) {
    const Result move = Tracking(33);
    Result game = DualShock();
    const Result before = game;
    CHECK(SubstitutePose(move.data(), 33, game.data(), 0.0f) == PoseCheck::Ok);
    CHECK(ReadU32(game.data(), kResultHandle) == 7);  // still the device the game asked about
    CHECK(ReadU32(game.data(), kResultStatus) == kStatusTracking);
    CHECK(GetF(game, 64) == 0.5f);
    CHECK(GetF(game, kResultPose + 8) == 1.5f);
    CHECK(GetF(game, kResultPose + 28) == 1.0f);
    // connected and timestamps come from the Move; untouched: LED colour, camera orientation (112..128), everything after the pose
    CHECK(std::memcmp(game.data() + kResultConnected, move.data() + kResultConnected, 44) == 0);
    CHECK(std::memcmp(game.data() + kResultLedColor, before.data() + kResultLedColor, 4) == 0);
    CHECK(std::memcmp(game.data() + 112, before.data() + 112, 16) == 0);
    CHECK(std::memcmp(game.data() + 192, before.data() + 192, kResultSize - 192) == 0);
}

TEST(tracker_rejects_results_that_do_not_look_right) {
    Result game = DualShock();
    const Result before = game;

    CHECK(SubstitutePose(Tracking(34).data(), 33, game.data(), 0.0f) == PoseCheck::WrongHandle);

    Result notTracking = Tracking(33);
    WriteU32(notTracking.data(), kResultStatus, 2);
    CHECK(SubstitutePose(notTracking.data(), 33, game.data(), 0.0f) == PoseCheck::NotTracking);

    Result zeroQuat = Tracking(33);
    PutF(zeroQuat, kResultPose + 28, 0.0f);
    CHECK(SubstitutePose(zeroQuat.data(), 33, game.data(), 0.0f) == PoseCheck::BadPose);

    Result nan = Tracking(33);
    PutF(nan, kResultPose + 4, std::numeric_limits<float>::quiet_NaN());
    CHECK(SubstitutePose(nan.data(), 33, game.data(), 0.0f) == PoseCheck::BadPose);

    Result far = Tracking(33);
    PutF(far, kResultPose, 100.0f);
    CHECK(SubstitutePose(far.data(), 33, game.data(), 0.0f) == PoseCheck::BadPose);

    CHECK(game == before);  // nothing was written by any rejected result
}

TEST(tracker_pitch_offset_tilts_about_the_controllers_own_x_axis) {
    Result game = DualShock();
    CHECK(SubstitutePose(Tracking(33).data(), 33, game.data(), 90.0f) == PoseCheck::Ok);
    const Quat q{GetF(game, kResultPose + 16), GetF(game, kResultPose + 20), GetF(game, kResultPose + 24),
                 GetF(game, kResultPose + 28)};
    const Vec3 forward = Rotate(q, Vec3{0.0f, 0.0f, -1.0f});
    CHECK(std::fabs(forward.y - 1.0f) < 1e-4f);  // +90 degrees points straight up
    CHECK(std::fabs(forward.x) < 1e-4f);
}

TEST(tracker_tells_a_headset_result_from_a_controller_result) {
    CHECK(!LooksLikeHeadset(Tracking(33).data()));
    Result head = Tracking(2);
    PutF(head, kResultPose + 3 * kPoseSize + 28, 1.0f);  // head pose orientation
    CHECK(LooksLikeHeadset(head.data()));
    Result eye = Tracking(2);
    PutF(eye, kResultPose + kPoseSize + 16, 1.0f);  // left eye orientation
    CHECK(LooksLikeHeadset(eye.data()));
}

TEST(tracker_head_yaw_comes_from_the_head_then_the_eye) {
    Result r{};
    float yaw = 5.0f;
    CHECK(!ReadHeadYaw(r.data(), yaw));
    CHECK(yaw == 5.0f);

    // left eye pose turned 90 degrees left (rotation about +Y)
    PutF(r, kResultPose + kPoseSize + 20, 0.70710678f);
    PutF(r, kResultPose + kPoseSize + 28, 0.70710678f);
    CHECK(ReadHeadYaw(r.data(), yaw));
    CHECK_NEAR(yaw, kPi / 2.0f, 1e-4);

    PutF(r, kResultPose + 3 * kPoseSize + 28, 1.0f);  // head pose wins
    CHECK(ReadHeadYaw(r.data(), yaw));
    CHECK_NEAR(yaw, 0.0, 1e-4);
}

TEST(tracker_classifies_results_read_into_a_zeroed_buffer) {
    CHECK(ClassifyResult(Result{}.data()) == ResultKind::Unknown);
    CHECK(ClassifyResult(Tracking(33).data()) == ResultKind::Controller);
    Result head = Tracking(2);
    PutF(head, kResultPose + 3 * kPoseSize + 28, 1.0f);
    CHECK(ClassifyResult(head.data()) == ResultKind::Headset);
    WriteU32(head.data(), kResultStatus, 2);  // a headset that is momentarily not tracked is still the headset
    CHECK(ClassifyResult(head.data()) == ResultKind::Headset);
    Result lost = Tracking(33);
    WriteU32(lost.data(), kResultStatus, 2);
    CHECK(ClassifyResult(lost.data()) == ResultKind::Unknown);
    Result noPose = Tracking(33);
    PutF(noPose, kResultPose + 28, 0.0f);
    CHECK(ClassifyResult(noPose.data()) == ResultKind::Unknown);
}

TEST(tracker_accepts_parameter_sizes_near_the_declared_ones) {
    CHECK(PlausibleParamSize(kGetResultParamSize));
    CHECK(PlausibleParamSize(kUpdateSensorParamSize));
    CHECK(PlausibleParamSize(kMinParamBytes) && PlausibleParamSize(kMaxParamBytes));
    CHECK(!PlausibleParamSize(0));
    CHECK(!PlausibleParamSize(kMinParamBytes - 1));
    CHECK(!PlausibleParamSize(kMaxParamBytes + 1));
}
