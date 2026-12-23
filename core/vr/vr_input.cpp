#include "turismo/vr_input.h"

#include <algorithm>
#include <cmath>

namespace turismo {

namespace {

constexpr float kTwoPi = 2.0f * kPi;
constexpr float kThumbstickDeadzone = 0.06f;
constexpr float kMaxSeatHeightMeters = 0.25f;
constexpr float kMaxSeatForeAftMeters = 0.35f;
constexpr float kWheelGrabEngage = 0.50f;
constexpr float kWheelGrabRelease = 0.28f;
constexpr float kWheelGrabRadiusMargin = 0.18f;
constexpr float kWheelGrabMaxZDelta = 0.26f;
constexpr float kWheelMaxLockRad = 2.15f;  // ~123 deg each way (246 deg lock-to-lock)
constexpr float kWheelFilterRate = 38.0f;
constexpr float kWheelCenterDeadzone = 0.015f;
constexpr float kWheelDeltaMaxPerFrame = 0.35f;
constexpr float kThumbstickWheelMaxRad = 1.65f;
constexpr float kThumbstickWheelFollowRate = 16.0f;
constexpr float kWheelCenterDecayRate = 6.0f;
constexpr float kRimHoverHapticSec = 0.025f;
constexpr float kRimGrabHapticSec = 0.045f;
constexpr float kManualRecenterCooldownSec = 0.40f;
constexpr float kLeftPrimaryMaxTapSec = 0.40f;

float wrapAnglePi(float angle) {
    while (angle > kPi) {
        angle -= kTwoPi;
    }
    while (angle < -kPi) {
        angle += kTwoPi;
    }
    return angle;
}

float applyDeadzone(float value, float deadzone) {
    const float absVal = std::abs(value);
    if (absVal <= deadzone || !std::isfinite(value)) {
        return 0.0f;
    }
    const float scaled = (absVal - deadzone) / (1.0f - deadzone);
    return std::copysign(std::clamp(scaled, 0.0f, 1.0f), value);
}

Pose extractYawOrigin(const Pose& headPose) {
    const Vec3 fwd = headPose.orientation.rotate({0.0f, 0.0f, -1.0f});
    const float horizSq = fwd.x * fwd.x + fwd.z * fwd.z;
    float yawRad = 0.0f;
    if (horizSq > 1e-6f) {
        yawRad = std::atan2(-fwd.x, -fwd.z);
    }
    return {Quat::fromAxisAngle({0.0f, 1.0f, 0.0f}, yawRad), headPose.position};
}

}  // namespace

void VrInputProcessor::setVirtualWheelSensitivity(float sens) {
    if (std::isfinite(sens)) {
        virtualWheelSensitivity_ = std::clamp(sens, 0.5f, 1.8f);
    }
}

float VrInputProcessor::virtualWheelSensitivity() const {
    return virtualWheelSensitivity_;
}

void VrInputProcessor::configureWheel(const Vec3& hubCarLocal, float radiusMeters, float tiltRad) {
    wheel_.hubCarLocal = hubCarLocal;
    wheel_.radiusMeters = std::max(0.08f, radiusMeters);
    wheel_.wheelTiltRad = std::isfinite(tiltRad) ? std::clamp(tiltRad, -1.0f, 1.0f) : 0.34f;
    wheel_.maxLockAngleRad = kWheelMaxLockRad;
}

void VrInputProcessor::configureShifter(const Vec3& baseCarLocal, bool sequential) {
    shifter_.baseCarLocal = baseCarLocal;
    shifter_.sequentialMode = sequential;
}

void VrInputProcessor::recenter(const Pose& headPose) {
    seat_.recenterOrigin = headPose;
    const Vec3 fwd = headPose.orientation.rotate({0.0f, 0.0f, -1.0f});
    const float horizSq = fwd.x * fwd.x + fwd.z * fwd.z;
    seat_.yawOffsetRad = (horizSq > 1e-6f) ? std::atan2(-fwd.x, -fwd.z) : 0.0f;
    recenterCooldownSec_ = kManualRecenterCooldownSec;
}

bool VrInputProcessor::tryManualRecenter(const Pose& headPose) {
    if (recenterCooldownSec_ > 0.0f) {
        return false;
    }
    recenter(headPose);
    return true;
}

void VrInputProcessor::tickTimers(float dtSec) {
    if (std::isfinite(dtSec) && dtSec > 0.0f) {
        recenterCooldownSec_ = std::max(0.0f, recenterCooldownSec_ - std::min(dtSec, 1.0f));
    }
}

void VrInputProcessor::cancelPendingLeftPrimaryRecenter() {
    leftPrimaryUsedOrCancelled_ = true;
}

void VrInputProcessor::adjustSeat(float deltaForeAftMeters, float deltaHeightMeters) {
    if (std::isfinite(deltaForeAftMeters)) {
        seat_.seatOffsetMeters.z = std::clamp(
            seat_.seatOffsetMeters.z + deltaForeAftMeters,
            -kMaxSeatForeAftMeters,
            kMaxSeatForeAftMeters);
    }
    if (std::isfinite(deltaHeightMeters)) {
        seat_.seatOffsetMeters.y = std::clamp(
            seat_.seatOffsetMeters.y + deltaHeightMeters,
            -kMaxSeatHeightMeters,
            kMaxSeatHeightMeters);
    }
}

void VrInputProcessor::resetSeat() {
    seat_.seatOffsetMeters = {0.0f, 0.0f, 0.0f};
    seat_.yawOffsetRad = 0.0f;
}

float VrInputProcessor::computeWheelPlaneAngle(const Vec3& wheelHubCarLocal,
                                               const Vec3& handCarLocal) {
    const float dx = handCarLocal.x - wheelHubCarLocal.x;
    const float dy = handCarLocal.y - wheelHubCarLocal.y;
    if (!std::isfinite(dx) || !std::isfinite(dy) || (dx * dx + dy * dy) < 1e-6f) {
        return 0.0f;
    }
    // 12 o'clock (+Y) = 0 rad; clockwise toward +X = positive (right turn).
    return std::atan2(dx, dy);
}

CarControlInput VrInputProcessor::updateDrivingInput(const VrRawInput& raw,
                                                     const Pose& carBodyPose,
                                                     const Pose& cameraAnchorPose,
                                                     float dtSec) {
    const float safeDt = (std::isfinite(dtSec) && dtSec > 0.0f) ? std::min(dtSec, 0.1f) : kPhysicsDt;
    (void)prevStickClick_;
    wheel_.maxLockAngleRad = kWheelMaxLockRad;

    // Transform controller grip poses from OpenXR tracker space into car-local space.
    const Pose yawOriginInv = extractYawOrigin(seat_.recenterOrigin).inverse();
    const Pose carWorldInv = carBodyPose.inverse();

    auto toCarLocalPose = [&](const Pose& trackerPose) -> Pose {
        const Pose recentered = yawOriginInv * trackerPose;
        const Pose worldPose = cameraAnchorPose * recentered;
        return carWorldInv * worldPose;
    };

    const float ct = std::cos(wheel_.wheelTiltRad);
    const float st = std::sin(wheel_.wheelTiltRad);
    auto toTiltedWheelPlane = [&](const Vec3& delta) -> Vec3 {
        // Wheel model rotates by +wheelTiltRad around +X, so inverse rotation is -wheelTiltRad around +X.
        return {
            delta.x,
            delta.y * ct + delta.z * st,
            -delta.y * st + delta.z * ct
        };
    };
    auto tiltedAngle = [&](const Vec3& handLocal) -> float {
        const Vec3 p = toTiltedWheelPlane(handLocal - wheel_.hubCarLocal);
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || (p.x * p.x + p.y * p.y) < 1e-6f) {
            return 0.0f;
        }
        return std::atan2(p.x, p.y);
    };

    const bool allowVirtualWheel = (steeringMode_ != SteeringMode::ThumbstickOnly);
    const bool allowThumbstick = (steeringMode_ != SteeringMode::VirtualWheelOnly);

    auto updateHandGrab = [&](const HandState& hand,
                              bool& grabbed,
                              float& prevHandAngle,
                              float& startWheelAngle,
                              bool& outHandActive,
                              bool& outNearRim,
                              Vec3& outHandLocal,
                              Pose& outHandPoseLocal,
                              float& outGrabRelAngle,
                              bool& outActive,
                              float& outDelta) {
        outActive = false;
        outDelta = 0.0f;
        outHandActive = hand.active;
        outNearRim = false;
        if (!hand.active) {
            grabbed = false;
            return;
        }

        const Pose handPoseLocal = toCarLocalPose(hand.gripPose);
        const Vec3 handLocal = handPoseLocal.position;
        outHandLocal = handLocal;
        outHandPoseLocal = handPoseLocal;
        if (!allowVirtualWheel) {
            grabbed = false;
            return;
        }

        const Vec3 knobCenterPre = shifter_.baseCarLocal + Vec3{0.0f, 0.14f, 0.0f};
        const bool nearShifterKnob = ((handLocal - knobCenterPre).length() <= 0.17f);
        const Vec3 planeDelta = toTiltedWheelPlane(handLocal - wheel_.hubCarLocal);
        const float xyDist = std::hypot(planeDelta.x, planeDelta.y);
        const float maxGrabDist = wheel_.radiusMeters + kWheelGrabRadiusMargin;
        const bool nearRim = !nearShifterKnob &&
            (xyDist <= maxGrabDist) && (std::abs(planeDelta.z) <= kWheelGrabMaxZDelta);
        outNearRim = nearRim;

        if (!grabbed) {
            if (hand.grip >= kWheelGrabEngage && nearRim) {
                grabbed = true;
                prevHandAngle = tiltedAngle(handLocal);
                startWheelAngle = wheel_.wheelAngleRad;
                outGrabRelAngle = wrapAnglePi(prevHandAngle - wheel_.wheelAngleRad);
            }
        } else {
            if (hand.grip < kWheelGrabRelease) {
                grabbed = false;
            } else {
                const float curAngle = tiltedAngle(handLocal);
                float rawDelta = wrapAnglePi(curAngle - prevHandAngle);
                prevHandAngle = curAngle;

                const float hubAtten = std::clamp((xyDist - 0.03f) / 0.06f, 0.15f, 1.0f);
                rawDelta *= hubAtten * virtualWheelSensitivity_;
                outDelta = std::clamp(rawDelta, -kWheelDeltaMaxPerFrame, kWheelDeltaMaxPerFrame);
                outActive = true;
            }
        }
    };

    bool leftActive = false;
    bool rightActive = false;
    float leftDelta = 0.0f;
    float rightDelta = 0.0f;
    updateHandGrab(raw.leftHand, wheel_.leftGrabbed,
                   wheel_.leftGrabStartHandAngle, wheel_.leftGrabStartWheelAngle,
                   wheel_.leftHandActive, wheel_.leftNearRim, wheel_.leftHandCarLocal, wheel_.leftHandPoseCarLocal,
                   wheel_.leftGrabRelAngle,
                   leftActive, leftDelta);
    updateHandGrab(raw.rightHand, wheel_.rightGrabbed,
                   wheel_.rightGrabStartHandAngle, wheel_.rightGrabStartWheelAngle,
                   wheel_.rightHandActive, wheel_.rightNearRim, wheel_.rightHandCarLocal, wheel_.rightHandPoseCarLocal,
                   wheel_.rightGrabRelAngle,
                   rightActive, rightDelta);

    float stickSteer = 0.0f;
    if (allowThumbstick) {
        float rawStick = 0.0f;
        if (raw.leftHand.active) {
            rawStick = applyDeadzone(raw.leftHand.thumbstick.x, kThumbstickDeadzone);
        }
        if (rawStick == 0.0f && raw.rightHand.active) {
            rawStick = applyDeadzone(raw.rightHand.thumbstick.x, kThumbstickDeadzone);
        }
        const float absS = std::abs(rawStick);
        stickSteer = std::copysign(0.65f * absS + 0.35f * absS * absS * absS, rawStick);
    }

    if (leftActive && rightActive) {
        const Vec3 leftPlane = toTiltedWheelPlane(wheel_.leftHandCarLocal - wheel_.hubCarLocal);
        const Vec3 rightPlane = toTiltedWheelPlane(wheel_.rightHandCarLocal - wheel_.hubCarLocal);
        const float chordDx = rightPlane.x - leftPlane.x;
        const float chordDy = rightPlane.y - leftPlane.y;
        if ((chordDx * chordDx + chordDy * chordDy) > 1e-5f) {
            // atan2(dy, dx): clockwise (right turn) decreases angle, so negate delta to match +wheelAngleRad = right.
            const float chordAngle = std::atan2(chordDy, chordDx);
            if (prevBothGrabbed_) {
                const float chordDelta = wrapAnglePi(prevChordAngle_ - chordAngle) * virtualWheelSensitivity_;
                wheel_.wheelAngleRad += std::clamp(chordDelta, -kWheelDeltaMaxPerFrame, kWheelDeltaMaxPerFrame);
            }
            prevChordAngle_ = chordAngle;
            prevBothGrabbed_ = true;
        } else {
            wheel_.wheelAngleRad += 0.5f * (leftDelta + rightDelta);
            prevBothGrabbed_ = false;
        }
    } else {
        prevBothGrabbed_ = false;
        if (leftActive) {
            wheel_.wheelAngleRad += leftDelta;
        } else if (rightActive) {
            wheel_.wheelAngleRad += rightDelta;
        } else if (!wheel_.leftGrabbed && !wheel_.rightGrabbed) {
            if (allowThumbstick) {
                const float targetAngle = stickSteer * kThumbstickWheelMaxRad;
                const float alpha = 1.0f - std::exp(-kThumbstickWheelFollowRate * safeDt);
                wheel_.wheelAngleRad += (targetAngle - wheel_.wheelAngleRad) * alpha;
                if (stickSteer == 0.0f && std::abs(wheel_.wheelAngleRad) < 1e-4f) {
                    wheel_.wheelAngleRad = 0.0f;
                }
            } else {
                wheel_.wheelAngleRad *= std::exp(-kWheelCenterDecayRate * safeDt);
                if (std::abs(wheel_.wheelAngleRad) < 1e-4f) {
                    wheel_.wheelAngleRad = 0.0f;
                }
            }
        }
    }

    // Update rim-hover and grab haptic pulse timers on rising edges.
    leftHoverHapticTimer_ = std::max(0.0f, leftHoverHapticTimer_ - safeDt);
    rightHoverHapticTimer_ = std::max(0.0f, rightHoverHapticTimer_ - safeDt);
    leftGrabHapticTimer_ = std::max(0.0f, leftGrabHapticTimer_ - safeDt);
    rightGrabHapticTimer_ = std::max(0.0f, rightGrabHapticTimer_ - safeDt);
    if (wheel_.leftNearRim && !prevLeftNearRim_ && !wheel_.leftGrabbed) {
        leftHoverHapticTimer_ = kRimHoverHapticSec;
    }
    if (wheel_.rightNearRim && !prevRightNearRim_ && !wheel_.rightGrabbed) {
        rightHoverHapticTimer_ = kRimHoverHapticSec;
    }
    if (wheel_.leftGrabbed && !prevLeftGrabbed_) {
        leftGrabHapticTimer_ = kRimGrabHapticSec;
    }
    if (wheel_.rightGrabbed && !prevRightGrabbed_) {
        rightGrabHapticTimer_ = kRimGrabHapticSec;
    }
    prevLeftNearRim_ = wheel_.leftNearRim;
    prevRightNearRim_ = wheel_.rightNearRim;
    prevLeftGrabbed_ = wheel_.leftGrabbed;
    prevRightGrabbed_ = wheel_.rightGrabbed;

    wheel_.wheelAngleRad = std::clamp(
        wheel_.wheelAngleRad, -wheel_.maxLockAngleRad, wheel_.maxLockAngleRad);
    const float rawWheelNorm = (wheel_.maxLockAngleRad > 1e-4f)
        ? std::clamp(wheel_.wheelAngleRad / wheel_.maxLockAngleRad, -1.0f, 1.0f)
        : 0.0f;

    if (allowVirtualWheel && (wheel_.leftGrabbed || wheel_.rightGrabbed)) {
        const float lpAlpha = 1.0f - std::exp(-kWheelFilterRate * safeDt);
        filteredWheelSteer_ += (rawWheelNorm - filteredWheelSteer_) * lpAlpha;
        const float absF = std::abs(filteredWheelSteer_);
        float u = 0.0f;
        if (absF > kWheelCenterDeadzone) {
            u = std::copysign(
                std::clamp((absF - kWheelCenterDeadzone) / (1.0f - kWheelCenterDeadzone), 0.0f, 1.0f),
                filteredWheelSteer_);
        }
        const float absU = std::abs(u);
        wheel_.normalizedSteer = std::copysign(
            0.78f * absU + 0.22f * absU * absU,
            u);
    } else {
        filteredWheelSteer_ = rawWheelNorm;
        wheel_.normalizedSteer = rawWheelNorm;
    }

    CarControlInput input{};
    if (allowVirtualWheel && (wheel_.leftGrabbed || wheel_.rightGrabbed)) {
        input.steer = wheel_.normalizedSteer;
    } else if (allowThumbstick) {
        input.steer = stickSteer;
    } else if (steeringMode_ == SteeringMode::VirtualWheelOnly) {
        input.steer = wheel_.normalizedSteer;
    }

    if (raw.rightHand.active && std::isfinite(raw.rightHand.trigger)) {
        const float trig = std::clamp(raw.rightHand.trigger, 0.0f, 1.0f);
        input.throttle = (trig > 0.02f) ? std::clamp((trig - 0.02f) / 0.96f, 0.0f, 1.0f) : 0.0f;
    }
    if (raw.leftHand.active && std::isfinite(raw.leftHand.trigger)) {
        const float trig = std::clamp(raw.leftHand.trigger, 0.0f, 1.0f);
        input.brake = (trig > 0.02f) ? std::clamp((trig - 0.02f) / 0.96f, 0.0f, 1.0f) : 0.0f;
    }

    // X (left primary) short-tap recenter (without disturbing X+stick seat tuning, steering, or Y/Menu pause).
    const bool nowLeftA = raw.leftHand.active && raw.leftHand.primaryButton;
    if (nowLeftA) {
        if (!prevLeftA_) {
            leftPrimaryUsedOrCancelled_ = false;
            leftPrimaryHoldSec_ = 0.0f;
        }
        leftPrimaryHoldSec_ += safeDt;
        if (leftPrimaryHoldSec_ > kLeftPrimaryMaxTapSec ||
            std::abs(raw.leftHand.thumbstick.x) > 0.15f ||
            std::abs(raw.leftHand.thumbstick.y) > 0.15f ||
            std::abs(raw.rightHand.thumbstick.x) > 0.15f ||
            std::abs(raw.rightHand.thumbstick.y) > 0.15f ||
            raw.leftHand.secondaryButton ||
            raw.leftHand.menuButton ||
            raw.rightHand.menuButton) {
            leftPrimaryUsedOrCancelled_ = true;
        }
    } else if (prevLeftA_ && !leftPrimaryUsedOrCancelled_) {
        tryManualRecenter(raw.headPose);
    }
    prevLeftA_ = nowLeftA;

    // Shift Up (A / right primary) and Shift Down (B / right secondary) on rising edge.
    const bool rightARising = raw.rightHand.active && raw.rightHand.primaryButton && !prevRightA_;
    const bool rightBRising = raw.rightHand.active && raw.rightHand.secondaryButton && !prevRightB_;
    prevRightA_ = raw.rightHand.active && raw.rightHand.primaryButton;
    prevRightB_ = raw.rightHand.active && raw.rightHand.secondaryButton;

    input.shiftUp = rightARising;
    input.shiftDown = rightBRising;

    // Physical VR Shifter + Clutch (Manual mode or anytime player grabs the shifter)
    shifterHoverHapticTimer_ = std::max(0.0f, shifterHoverHapticTimer_ - safeDt);
    shifterGrabHapticTimer_ = std::max(0.0f, shifterGrabHapticTimer_ - safeDt);
    shifter_.grindHapticTimer = std::max(0.0f, shifter_.grindHapticTimer - safeDt);

    const Vec3 knobCenter = shifter_.baseCarLocal + Vec3{0.0f, 0.14f, 0.0f};
    const float distLeftKnob = raw.leftHand.active && !wheel_.leftGrabbed
        ? (wheel_.leftHandCarLocal - knobCenter).length()
        : 10.0f;
    const float distRightKnob = raw.rightHand.active && !wheel_.rightGrabbed
        ? (wheel_.rightHandCarLocal - knobCenter).length()
        : 10.0f;
    const float kShifterGrabRadius = 0.17f;
    const bool leftNearKnob = (distLeftKnob <= kShifterGrabRadius);
    const bool rightNearKnob = (distRightKnob <= kShifterGrabRadius);
    shifter_.nearKnob = leftNearKnob || rightNearKnob;

    if (shifter_.grabbed) {
        const bool stillHolding = shifter_.grabbedByLeft
            ? (raw.leftHand.active && !wheel_.leftGrabbed && raw.leftHand.grip > kWheelGrabRelease && distLeftKnob <= 0.28f)
            : (raw.rightHand.active && !wheel_.rightGrabbed && raw.rightHand.grip > kWheelGrabRelease && distRightKnob <= 0.28f);
        if (!stillHolding) {
            shifter_.grabbed = false;
            prevSeqShiftDir_ = 0;
        }
    }
    if (!shifter_.grabbed) {
        if (rightNearKnob && raw.rightHand.grip >= kWheelGrabEngage) {
            shifter_.grabbed = true;
            shifter_.grabbedByLeft = false;
            prevSeqShiftDir_ = 0;
        } else if (leftNearKnob && raw.leftHand.grip >= kWheelGrabEngage) {
            shifter_.grabbed = true;
            shifter_.grabbedByLeft = true;
            prevSeqShiftDir_ = 0;
        }
    }

    if (shifter_.nearKnob && !prevShifterNear_ && !shifter_.grabbed) {
        shifterHoverHapticTimer_ = kRimHoverHapticSec;
    }
    if (shifter_.grabbed && !prevShifterGrabbed_) {
        shifterGrabHapticTimer_ = kRimGrabHapticSec;
    }
    prevShifterNear_ = shifter_.nearKnob;
    prevShifterGrabbed_ = shifter_.grabbed;

    // Clutch input:
    // - Left Grip when left hand is not gripping the steering wheel
    // - Opposite hand's Trigger while holding the shifter knob (so trigger or grip works as clutch)
    float clutch = 0.0f;
    if (manualTransmission_) {
        if (raw.leftHand.active && !wheel_.leftGrabbed && !(shifter_.grabbed && shifter_.grabbedByLeft)) {
            clutch = std::max(clutch, std::clamp(raw.leftHand.grip, 0.0f, 1.0f));
        }
        if (shifter_.grabbed) {
            const float oppTrigger = shifter_.grabbedByLeft
                ? (raw.rightHand.active ? raw.rightHand.trigger : 0.0f)
                : (raw.leftHand.active ? raw.leftHand.trigger : 0.0f);
            clutch = std::max(clutch, std::clamp(oppTrigger, 0.0f, 1.0f));
        }
    }
    input.clutch = clutch;
    shifter_.clutchAmount = clutch;

    if (shifter_.grabbed) {
        const Vec3 handLocal = shifter_.grabbedByLeft ? wheel_.leftHandCarLocal : wheel_.rightHandCarLocal;
        const Vec3 rel = handLocal - knobCenter;
        if (shifter_.sequentialMode) {
            // Pull back (+Z) = shift up, Push forward (-Z) = shift down
            int8_t seqDir = 0;
            if (rel.z > 0.055f) seqDir = 1;
            else if (rel.z < -0.055f) seqDir = -1;
            if (seqDir != 0 && seqDir != prevSeqShiftDir_) {
                if (seqDir > 0) input.shiftUp = true;
                else input.shiftDown = true;
                shifterGrabHapticTimer_ = kRimGrabHapticSec;
            }
            prevSeqShiftDir_ = seqDir;
            shifter_.leverPitchRad = std::clamp(rel.z * 3.5f, -0.26f, 0.26f);
            shifter_.leverRollRad = 0.0f;
        } else {
            // 6-speed + Reverse H-pattern gate:
            // Columns: Left (x < -0.032: 1/2), Mid (|x| <= 0.032: 3/4), Right (0.032 < x <= 0.085: 5/6), Far-Right (x > 0.085: R)
            int8_t gateGear = -1;
            if (rel.z < -0.038f) {
                if (rel.x < -0.032f) gateGear = 1;
                else if (rel.x <= 0.032f) gateGear = 3;
                else gateGear = 5;
            } else if (rel.z > 0.038f) {
                if (rel.x < -0.032f) gateGear = 2;
                else if (rel.x <= 0.032f) gateGear = 4;
                else if (rel.x <= 0.085f) gateGear = 6;
                else gateGear = 0;
            }
            if (gateGear >= 0 && gateGear != shifter_.currentGear) {
                if (!manualTransmission_ || clutch >= 0.30f) {
                    input.directTargetGear = gateGear;
                    shifterGrabHapticTimer_ = kRimGrabHapticSec;
                } else {
                    shifter_.grindHapticTimer = 0.08f;
                }
            }
            shifter_.leverPitchRad = std::clamp(rel.z * 3.2f, -0.26f, 0.26f);
            shifter_.leverRollRad = std::clamp(-rel.x * 2.8f, -0.24f, 0.24f);
        }
    } else {
        // Rest lever pose reflects engaged gear gate
        float targetPitch = 0.0f;
        float targetRoll = 0.0f;
        if (!shifter_.sequentialMode) {
            switch (shifter_.currentGear) {
                case 1: targetPitch = -0.18f; targetRoll = 0.14f; break;
                case 2: targetPitch = 0.18f;  targetRoll = 0.14f; break;
                case 3: targetPitch = -0.18f; targetRoll = 0.0f;  break;
                case 4: targetPitch = 0.18f;  targetRoll = 0.0f;  break;
                case 5: targetPitch = -0.18f; targetRoll = -0.14f; break;
                case 6: targetPitch = 0.18f;  targetRoll = -0.14f; break;
                case 0: targetPitch = 0.18f;  targetRoll = -0.22f; break;
                default: break;
            }
        }
        const float a = 1.0f - std::exp(-16.0f * safeDt);
        shifter_.leverPitchRad += (targetPitch - shifter_.leverPitchRad) * a;
        shifter_.leverRollRad += (targetRoll - shifter_.leverRollRad) * a;
    }

    const bool gripHandbrake =
        raw.rightHand.active && !wheel_.rightGrabbed && !wheel_.rightNearRim &&
        !(shifter_.grabbed && !shifter_.grabbedByLeft) && raw.rightHand.grip > 0.75f;
    input.handbrake = ((raw.rightHand.active && raw.rightHand.thumbstickClick) || gripHandbrake) ? 1.0f : 0.0f;

    input.steer = std::clamp(input.steer, -1.0f, 1.0f);
    return input;
}

HapticPulse VrInputProcessor::computeDrivingHaptics(const CarPhysicsState& carState,
                                                   bool gearShifted) const {
    HapticPulse pulse{};
    float leftAmp = 0.0f;
    float rightAmp = 0.0f;
    float freq = 160.0f;
    float dur = 0.02f;

    // Kerb & surface slip rumble, weighted toward left/right wheels.
    const float rumble = std::isfinite(carState.rumbleIntensity)
        ? std::clamp(carState.rumbleIntensity, 0.0f, 1.0f)
        : 0.0f;
    const float leftWheelBias = std::max(carState.wheels[0].skidVolume, carState.wheels[2].skidVolume);
    const float rightWheelBias = std::max(carState.wheels[1].skidVolume, carState.wheels[3].skidVolume);
    leftAmp += rumble * (0.35f + 0.15f * std::clamp(leftWheelBias, 0.0f, 1.0f));
    rightAmp += rumble * (0.35f + 0.15f * std::clamp(rightWheelBias, 0.0f, 1.0f));

    // Directional left/right track curb vibration when riding painted rumble strips
    const float spdScale = std::clamp(std::abs(carState.forwardSpeedMps) / 28.0f, 0.0f, 1.0f);
    if (spdScale > 0.08f) {
        const bool curbL = (carState.wheels[0].grounded && carState.wheels[0].surface == SurfaceType::Curb) ||
                           (carState.wheels[2].grounded && carState.wheels[2].surface == SurfaceType::Curb);
        const bool curbR = (carState.wheels[1].grounded && carState.wheels[1].surface == SurfaceType::Curb) ||
                           (carState.wheels[3].grounded && carState.wheels[3].surface == SurfaceType::Curb);
        if (curbL) {
            leftAmp = std::max(leftAmp, 0.28f + 0.36f * spdScale);
        }
        if (curbR) {
            rightAmp = std::max(rightAmp, 0.28f + 0.36f * spdScale);
        }
    }

    // Rev-limiter buzz.
    if (carState.revLimiterActive) {
        leftAmp += 0.25f;
        rightAmp += 0.25f;
        freq = 220.0f;
    }

    // Gear-shift tactile kick.
    if (gearShifted) {
        leftAmp = std::max(leftAmp, 0.60f);
        rightAmp = std::max(rightAmp, 0.60f);
        dur = 0.045f;
        freq = 180.0f;
    }

    // Wall / car collision jolt.
    const float impact = std::isfinite(carState.impactImpulse)
        ? std::clamp(carState.impactImpulse, 0.0f, 1.0f)
        : 0.0f;
    if (impact > 0.05f) {
        const float jolt = std::clamp(impact * 0.95f, 0.0f, 1.0f);
        leftAmp = std::max(leftAmp, jolt);
        rightAmp = std::max(rightAmp, jolt);
        dur = std::max(dur, 0.06f);
        freq = 120.0f;
    }

    // Brief haptic feedback on rim hover and wheel grab engage.
    if (leftHoverHapticTimer_ > 0.0f) {
        leftAmp = std::max(leftAmp, 0.18f);
    }
    if (rightHoverHapticTimer_ > 0.0f) {
        rightAmp = std::max(rightAmp, 0.18f);
    }
    if (leftGrabHapticTimer_ > 0.0f) {
        leftAmp = std::max(leftAmp, 0.48f);
        dur = std::max(dur, 0.035f);
        freq = 180.0f;
    }
    if (rightGrabHapticTimer_ > 0.0f) {
        rightAmp = std::max(rightAmp, 0.48f);
        dur = std::max(dur, 0.035f);
        freq = 180.0f;
    }
    if (shifterHoverHapticTimer_ > 0.0f) {
        if (shifter_.grabbedByLeft) leftAmp = std::max(leftAmp, 0.20f);
        else rightAmp = std::max(rightAmp, 0.20f);
    }
    if (shifterGrabHapticTimer_ > 0.0f) {
        if (shifter_.grabbedByLeft) leftAmp = std::max(leftAmp, 0.52f);
        else rightAmp = std::max(rightAmp, 0.52f);
        dur = std::max(dur, 0.04f);
        freq = 190.0f;
    }
    if (shifter_.grindHapticTimer > 0.0f) {
        if (shifter_.grabbedByLeft) leftAmp = std::max(leftAmp, 0.70f);
        else rightAmp = std::max(rightAmp, 0.70f);
        dur = std::max(dur, 0.06f);
        freq = 85.0f;
    }

    pulse.leftAmplitude = std::clamp(leftAmp, 0.0f, 1.0f);
    pulse.rightAmplitude = std::clamp(rightAmp, 0.0f, 1.0f);
    pulse.durationSec = dur;
    pulse.frequencyHz = freq;
    return pulse;
}

}  // namespace turismo
