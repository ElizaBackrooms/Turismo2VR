#pragma once

#include <cstdint>

#include "turismo/physics.h"
#include "turismo/types.h"

namespace turismo {

enum class SteeringMode : uint8_t {
    DualBoth = 0,
    ThumbstickOnly = 1,
    VirtualWheelOnly = 2
};

struct HandState {
    bool active = false;
    Pose aimPose;
    Pose gripPose;
    Vec2 thumbstick;       // x: [-1, 1] left/right, y: [-1, 1] down/up
    float trigger = 0.0f;  // [0, 1]
    float grip = 0.0f;     // [0, 1]
    bool primaryButton = false;    // A / X
    bool secondaryButton = false;  // B / Y
    bool thumbstickClick = false;
    bool menuButton = false;
};

struct VrRawInput {
    Pose headPose;
    HandState leftHand;
    HandState rightHand;
    double predictedDisplayTimeSec = 0.0;
};

struct SeatCalibration {
    Vec3 seatOffsetMeters{0.0f, 0.0f, 0.0f};  // +Y up, -Z forward
    float yawOffsetRad = 0.0f;
    Pose recenterOrigin;
};

struct VirtualWheelState {
    Vec3 hubCarLocal{-0.33f, 0.88f, -0.25f};
    float radiusMeters = 0.165f;
    float wheelTiltRad = 0.34f;
    float maxLockAngleRad = 2.15f;  // ~123 deg each way
    bool leftGrabbed = false;
    bool rightGrabbed = false;
    float wheelAngleRad = 0.0f;        // negative = left, positive = right
    float normalizedSteer = 0.0f;      // [-1, +1]
    float leftGrabStartHandAngle = 0.0f;
    float leftGrabStartWheelAngle = 0.0f;
    float rightGrabStartHandAngle = 0.0f;
    float rightGrabStartWheelAngle = 0.0f;
    bool leftHandActive = false;
    bool rightHandActive = false;
    bool leftNearRim = false;
    bool rightNearRim = false;
    Vec3 leftHandCarLocal{};
    Vec3 rightHandCarLocal{};
    Pose leftHandPoseCarLocal{};
    Pose rightHandPoseCarLocal{};
    float leftGrabRelAngle = 0.0f;
    float rightGrabRelAngle = 0.0f;
};

struct VirtualShifterState {
    Vec3 baseCarLocal{0.0f, 0.56f, -0.14f};
    float knobRadiusMeters = 0.14f;
    bool sequentialMode = false;
    bool nearKnob = false;
    bool grabbed = false;
    bool grabbedByLeft = false;
    float leverPitchRad = 0.0f;
    float leverRollRad = 0.0f;
    int8_t currentGear = 1;
    float clutchAmount = 0.0f;
    float grindHapticTimer = 0.0f;
};

struct HapticPulse {
    float leftAmplitude = 0.0f;
    float rightAmplitude = 0.0f;
    float durationSec = 0.02f;
    float frequencyHz = 160.0f;
};

class VrInputProcessor {
public:
    void setSteeringMode(SteeringMode mode) { steeringMode_ = mode; }
    SteeringMode steeringMode() const { return steeringMode_; }

    void setVirtualWheelSensitivity(float sens);
    float virtualWheelSensitivity() const;

    void configureWheel(const Vec3& hubCarLocal, float radiusMeters = 0.165f, float tiltRad = 0.34f);
    void configureShifter(const Vec3& baseCarLocal, bool sequential);
    void setManualTransmission(bool manual) { manualTransmission_ = manual; }
    void setCurrentGear(int8_t gear) { shifter_.currentGear = gear; }
    void recenter(const Pose& headPose);
    bool tryManualRecenter(const Pose& headPose);
    void tickTimers(float dtSec);
    void cancelPendingLeftPrimaryRecenter();
    void adjustSeat(float deltaForeAftMeters, float deltaHeightMeters);
    void resetSeat();

    const SeatCalibration& seatCalibration() const { return seat_; }
    const VirtualWheelState& virtualWheel() const { return wheel_; }
    const VirtualShifterState& virtualShifter() const { return shifter_; }

    CarControlInput updateDrivingInput(const VrRawInput& raw,
                                       const Pose& carBodyPose,
                                       const Pose& cameraAnchorPose,
                                       float dtSec);

    HapticPulse computeDrivingHaptics(const CarPhysicsState& carState,
                                      bool gearShifted) const;

    // Pure math helper: computes signed wheel-plane angle [-pi, pi] of hand relative to hub.
    static float computeWheelPlaneAngle(const Vec3& wheelHubCarLocal,
                                        const Vec3& handCarLocal);

private:
    SteeringMode steeringMode_ = SteeringMode::DualBoth;
    SeatCalibration seat_{};
    VirtualWheelState wheel_{};
    VirtualShifterState shifter_{};
    bool manualTransmission_ = false;
    int8_t prevSeqShiftDir_ = 0;
    bool prevShifterNear_ = false;
    bool prevShifterGrabbed_ = false;
    float shifterHoverHapticTimer_ = 0.0f;
    float shifterGrabHapticTimer_ = 0.0f;
    bool prevLeftA_ = false;
    bool prevRightA_ = false;
    bool prevLeftB_ = false;
    bool prevRightB_ = false;
    bool prevStickClick_ = false;
    bool leftPrimaryUsedOrCancelled_ = false;
    float leftPrimaryHoldSec_ = 0.0f;
    float recenterCooldownSec_ = 0.0f;
    float virtualWheelSensitivity_ = 1.0f;
    float filteredWheelSteer_ = 0.0f;
    bool prevBothGrabbed_ = false;
    float prevChordAngle_ = 0.0f;
    bool prevLeftNearRim_ = false;
    bool prevRightNearRim_ = false;
    bool prevLeftGrabbed_ = false;
    bool prevRightGrabbed_ = false;
    float leftHoverHapticTimer_ = 0.0f;
    float rightHoverHapticTimer_ = 0.0f;
    float leftGrabHapticTimer_ = 0.0f;
    float rightGrabHapticTimer_ = 0.0f;
};

}  // namespace turismo
