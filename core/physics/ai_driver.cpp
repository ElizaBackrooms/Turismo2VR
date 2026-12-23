#include "physics_internal.hpp"

#include <algorithm>
#include <cmath>

namespace turismo::phys_detail {

namespace {

struct SampledTarget {
    Vec3 pos;
    Vec3 nearestPos;
    Vec3 tangent{0.0f, 0.0f, -1.0f};
    float immediateTargetSpeedMps = 80.0f;
    float maxSafeEntrySpeedMps = 80.0f;
    float minUpcomingSpeedMps = 45.0f;
    float distToSlowestM = 100.0f;
    size_t nearestIdx = 0;
    bool valid = false;
};

SampledTarget sampleCourseLine(const CourseModel& course,
                               const CarDynamicsInternal& car,
                               const Vec3& carFwd,
                               uint8_t lineIdx,
                               float lookaheadMeters) {
    SampledTarget out;

    if (lineIdx < course.racingLines.size() && !course.racingLines[lineIdx].empty()) {
        const auto& line = course.racingLines[lineIdx];
        const size_t n = line.size();
        if (n == 1) {
            out.pos = line[0].pos;
            out.nearestPos = line[0].pos;
            out.tangent = line[0].tangent;
            out.immediateTargetSpeedMps = line[0].targetSpeedMps;
            out.minUpcomingSpeedMps = line[0].targetSpeedMps;
            out.nearestIdx = 0;
            out.valid = true;
            return out;
        }

        // Project continuously onto nearest forward-aligned XZ polyline segment so sparse straight/curve
        // waypoints never cause 10-30m step jumps in target or cross-track error.
        float bestForwardD2 = 1e18f;
        size_t bestForwardSeg = 0;
        float bestForwardT = 0.0f;
        Vec3 bestForwardProj = line[0].pos;
        bool foundForward = false;

        float bestAnyD2 = 1e18f;
        size_t bestAnySeg = 0;
        float bestAnyT = 0.0f;
        Vec3 bestAnyProj = line[0].pos;

        for (size_t k = 0; k < n; ++k) {
            const size_t nextK = (k + 1) % n;
            const Vec3& a = line[k].pos;
            const Vec3& b = line[nextK].pos;
            const float vx = b.x - a.x;
            const float vz = b.z - a.z;
            const float vv = vx * vx + vz * vz;
            const float t = (vv > 1e-6f)
                                ? clampf(((car.pos.x - a.x) * vx + (car.pos.z - a.z) * vz) / vv, 0.0f, 1.0f)
                                : 0.0f;
            const Vec3 proj{a.x + vx * t, a.y + (b.y - a.y) * t, a.z + vz * t};
            const float dx = proj.x - car.pos.x;
            const float dz = proj.z - car.pos.z;
            const float d2 = dx * dx + dz * dz;
            if (d2 < bestAnyD2) {
                bestAnyD2 = d2;
                bestAnySeg = k;
                bestAnyT = t;
                bestAnyProj = proj;
            }
            const float segLen = std::sqrt(vv);
            const Vec3 segTan = (segLen > 1e-4f) ? Vec3{vx / segLen, 0.0f, vz / segLen} : line[k].tangent;
            const float fwdDot = segTan.x * carFwd.x + segTan.z * carFwd.z;
            if (fwdDot > -0.3f && d2 < bestForwardD2) {
                bestForwardD2 = d2;
                bestForwardSeg = k;
                bestForwardT = t;
                bestForwardProj = proj;
                foundForward = true;
            }
        }
        const size_t startIdx = foundForward ? bestForwardSeg : bestAnySeg;
        const float startT = foundForward ? bestForwardT : bestAnyT;
        out.nearestIdx = startIdx;
        out.nearestPos = foundForward ? bestForwardProj : bestAnyProj;

        // Walk forward along line by lookaheadMeters starting smoothly from out.nearestPos
        float accum = 0.0f;
        size_t idx = startIdx;
        out.pos = out.nearestPos;
        {
            const size_t firstNext = (startIdx + 1) % n;
            const Vec3 seg = line[firstNext].pos - line[startIdx].pos;
            const float segLen = std::sqrt(seg.x * seg.x + seg.z * seg.z);
            const float remLen = segLen * (1.0f - startT);
            out.tangent = (segLen > 1e-4f) ? (seg / segLen) : line[startIdx].tangent;
            if (remLen >= lookaheadMeters && segLen > 1e-4f) {
                const float t = startT + lookaheadMeters / segLen;
                out.pos = line[startIdx].pos + seg * t;
                accum = lookaheadMeters;
            } else {
                accum = remLen;
                idx = firstNext;
                out.pos = line[idx].pos;
                for (size_t step = 0; step < n; ++step) {
                    const size_t next = (idx + 1) % n;
                    const Vec3 nSeg = line[next].pos - line[idx].pos;
                    const float nSegLen = std::sqrt(nSeg.x * nSeg.x + nSeg.z * nSeg.z);
                    if (accum + nSegLen >= lookaheadMeters && nSegLen > 1e-4f) {
                        const float t = (lookaheadMeters - accum) / nSegLen;
                        out.pos = line[idx].pos + nSeg * t;
                        out.tangent = nSeg / nSegLen;
                        break;
                    }
                    accum += nSegLen;
                    idx = next;
                    out.pos = line[idx].pos;
                    if (nSegLen > 1e-4f) out.tangent = nSeg / nSegLen;
                }
            }
        }

        // Scan braking horizon ahead (up to 240m) using calibrated lateral grip & slope-adjusted braking decel
        const float peakTireMuF = std::max(1.0f, car.tires.slipAngleCurveF.eval(0.18f));
        const bool onGrass = (car.wheels[0].surface == SurfaceType::DeepGrass || car.wheels[0].surface == SurfaceType::Sand ||
                              car.wheels[1].surface == SurfaceType::DeepGrass || car.wheels[1].surface == SurfaceType::Sand);
        const bool onDirt = !onGrass && ((car.wheels[0].surface >= SurfaceType::OffTrackDirt && car.wheels[0].surface <= SurfaceType::OffTrackFlat) ||
                                         (car.wheels[1].surface >= SurfaceType::OffTrackDirt && car.wheels[1].surface <= SurfaceType::OffTrackFlat));
        const float surfScale = onGrass ? 0.78f : (onDirt ? 0.85f : 1.0f);
        const float tireGripBaseG = peakTireMuF * 0.77f * surfScale;
        const float maxGripBaseAccel = 9.8f * tireGripBaseG * (car.wheels[0].wearGrip + car.wheels[2].wearGrip) * 0.5f;
        const float slopeAdjust = clampf(carFwd.y * 9.8f, -2.5f, 1.5f);
        const float planDecel = std::max(6.8f, clampf(peakTireMuF * 6.7f * surfScale, 8.6f, 10.9f) + slopeAdjust);
        const float catchupScale = clampf(car.ai.catchupSpeedScale, 0.90f, 1.15f);
        float scanAccum = -(startT * std::hypot(line[(startIdx + 1) % n].pos.x - line[startIdx].pos.x,
                                                line[(startIdx + 1) % n].pos.z - line[startIdx].pos.z));
        size_t scanIdx = startIdx;
        bool hasParsedCurv = false;
        for (size_t k = 0; k < n; ++k) {
            if (std::abs(line[k].curvature) > 1e-4f) {
                hasParsedCurv = true;
                break;
            }
        }
        out.immediateTargetSpeedMps = car.topSpeedMps;
        out.maxSafeEntrySpeedMps = car.topSpeedMps * 1.15f;
        out.minUpcomingSpeedMps = car.topSpeedMps;
        out.distToSlowestM = 240.0f;
        for (size_t step = 0; step < n && scanAccum < 240.0f; ++step) {
            const auto& wp = line[scanIdx];
            const size_t next = (scanIdx + 1) % n;
            const size_t prev = (scanIdx + n - 1) % n;

            float curvature = std::abs(wp.curvature);
            if (!hasParsedCurv && curvature < 1e-4f) {
                const Vec3 d0{wp.pos.x - line[prev].pos.x, 0.0f, wp.pos.z - line[prev].pos.z};
                const Vec3 d1{line[next].pos.x - wp.pos.x, 0.0f, line[next].pos.z - wp.pos.z};
                const float l0 = std::sqrt(d0.x * d0.x + d0.z * d0.z);
                const float l1 = std::sqrt(d1.x * d1.x + d1.z * d1.z);
                if (l0 > 0.5f && l1 > 0.5f) {
                    const float cosA = clampf((d0.x * d1.x + d0.z * d1.z) / (l0 * l1), -1.0f, 1.0f);
                    const float dAng = std::acos(cosA);
                    curvature = std::max(curvature, dAng / (0.5f * (l0 + l1)));
                }
            }

            float cornerV = (wp.targetSpeedMps > 1.0f) ? wp.targetSpeedMps : car.topSpeedMps;
            // Apply catchup scaling to straight-line pace only, BEFORE clamping by tire lateral grip limit!
            const float straightFrac = clampf((cornerV - 28.0f) / 30.0f, 0.0f, 1.0f);
            const float localScale = 1.0f + (catchupScale - 1.0f) * (0.20f + 0.80f * straightFrac);
            cornerV *= localScale;
            if (curvature > 5e-4f) {
                const float r = 1.0f / curvature;
                const float bankTerm = std::max(0.60f, 1.0f - std::abs(std::sin(wp.bankingRad)));
                const float baseCornerV = std::sqrt(std::max(1.0f, r * maxGripBaseAccel / bankTerm));
                // Speed-sensitive maxSteerRad reduces achievable lateral G in fast sweepers (> 130 km/h);
                // keep full grip factor on slow/medium corners while giving fast sweepers stable margin.
                const float hiSpdFrac = clampf((baseCornerV - 36.0f) / 16.0f, 0.0f, 1.0f);
                const float gripScaleEff = 1.0f - 0.06f * hiSpdFrac;
                const float physCornerV = baseCornerV * std::sqrt(gripScaleEff);
                cornerV = std::min(cornerV, physCornerV);
            }
            cornerV = clampf(cornerV, 11.0f, car.topSpeedMps * 1.12f);

            if (scanAccum < 30.0f) {
                out.immediateTargetSpeedMps = std::min(out.immediateTargetSpeedMps, cornerV);
            }
            const float dBrake = std::max(0.0f, scanAccum - 7.0f);
            const float vAllow = std::sqrt(cornerV * cornerV + 2.0f * planDecel * dBrake);
            if (vAllow < out.maxSafeEntrySpeedMps) {
                out.maxSafeEntrySpeedMps = vAllow;
                out.minUpcomingSpeedMps = cornerV;
                out.distToSlowestM = std::max(0.0f, scanAccum);
            }
            const Vec3 seg = line[next].pos - wp.pos;
            scanAccum += std::sqrt(seg.x * seg.x + seg.z * seg.z);
            scanIdx = next;
        }
        out.valid = true;
        return out;
    }

    // Fallback: derive racing line from CourseSector centers
    if (!course.sectors.empty()) {
        const size_t n = course.sectors.size();
        uint16_t sec = (car.currentSector < n) ? car.currentSector : 0;
        float accum = 0.0f;
        for (size_t step = 0; step < n && accum < lookaheadMeters; ++step) {
            const uint16_t next = (course.sectors[sec].nextIndex < n) ? course.sectors[sec].nextIndex : 0;
            accum += (course.sectors[next].center - course.sectors[sec].center).length();
            sec = next;
        }
        out.pos = course.sectors[sec].center;
        out.nearestPos = course.sectors[(car.currentSector < n) ? car.currentSector : 0].center;
        out.tangent = course.sectors[sec].normal;
        out.immediateTargetSpeedMps = car.topSpeedMps * 0.85f;
        out.maxSafeEntrySpeedMps = car.topSpeedMps * 0.85f;
        out.minUpcomingSpeedMps = car.topSpeedMps * 0.85f;
        out.distToSlowestM = 80.0f;
        out.nearestIdx = sec;
        out.valid = true;
    }
    return out;
}

}  // namespace

void initAiDriver(CarDynamicsInternal& car, const CourseModel& course) {
    // Preserve initialized AI pace parity & rubberbanding across reset/initAiDriver
    const float savedParity = car.ai.powerParityScale;
    const float savedRbTorque = car.ai.rubberbandTorqueScale;
    const float savedCatchup = car.ai.catchupSpeedScale;
    car.ai = AiDriverInternal{};
    car.ai.powerParityScale = savedParity;
    car.ai.rubberbandTorqueScale = savedRbTorque;
    car.ai.catchupSpeedScale = savedCatchup;
    const size_t usableRaceLines = std::min<size_t>(course.racingLines.size(), 3);
    // Spread starting grid slots across available racing lines so AI cars don't funnel into each other off the line
    if (usableRaceLines >= 3 && !course.racingLines[1].empty() && !course.racingLines[2].empty()) {
        car.ai.activeLine = static_cast<uint8_t>((car.exportedState.slotIndex % 2 == 0) ? 2 : 1);
    } else {
        car.ai.activeLine = 0;
    }
    car.ai.graceTimerSec = 1.5f;  // smooth start grace (1.5s)
    if (car.ai.activeLine < course.racingLines.size() && !course.racingLines[car.ai.activeLine].empty()) {
        const auto& line = course.racingLines[car.ai.activeLine];
        float bestD2 = 1e18f;
        for (size_t i = 0; i < line.size(); ++i) {
            const float dx = line[i].pos.x - car.pos.x;
            const float dz = line[i].pos.z - car.pos.z;
            const float d2 = dx * dx + dz * dz;
            if (d2 < bestD2) {
                bestD2 = d2;
                car.ai.waypointIdx = static_cast<uint16_t>(i);
            }
        }
    }
}

CarControlInput computeAiControl(CarDynamicsInternal& car,
                                 const CourseModel& course,
                                 const CourseSpatialIndex& spatial,
                                 float dt) {
    CarControlInput cmd;
    cmd.autoTransmission = true;
    cmd.absEnabled = true;
    cmd.tcsEnabled = true;

    if (car.ai.graceTimerSec > 0.0f) {
        car.ai.graceTimerSec = std::max(0.0f, car.ai.graceTimerSec - dt);
    }

    Vec3 fwdAxis, rightAxis, upAxis;
    computeBasisFromEuler(car.pitchRad, car.rollRad, car.yawRad, fwdAxis, rightAxis, upAxis);

    const float absSpeed = std::abs(car.fwdSpeedMps);
    const float lookahead = clampf(8.0f + absSpeed * 0.26f, 8.0f, 25.0f);

    // Keep overtaking cleanly within the asphalt corridor around racing line 0 after launch
    const bool sideBlockedL = (car.ai.zones[3] != 0 || car.ai.zones[5] != 0);
    const bool sideBlockedR = (car.ai.zones[4] != 0 || car.ai.zones[6] != 0);
    const bool frontBlocked = (car.ai.threat > 0.15f || car.ai.zones[0] != 0);
    const bool touchingOffTrack =
        (car.wheels[0].surface >= SurfaceType::OffTrackDirt && car.wheels[0].surface <= SurfaceType::OffTrackFlat) ||
        (car.wheels[1].surface >= SurfaceType::OffTrackDirt && car.wheels[1].surface <= SurfaceType::OffTrackFlat) ||
        (car.wheels[2].surface >= SurfaceType::OffTrackDirt && car.wheels[2].surface <= SurfaceType::OffTrackFlat) ||
        (car.wheels[3].surface >= SurfaceType::OffTrackDirt && car.wheels[3].surface <= SurfaceType::OffTrackFlat);
    const bool pastGridMerge = (car.ai.graceTimerSec <= 0.0f &&
                                car.totalRaceTimeSec > 1.0 + 0.25 * static_cast<double>(car.exportedState.slotIndex));

    if (pastGridMerge) {
        car.ai.activeLine = 0;
    }

    if (touchingOffTrack && car.ai.graceTimerSec <= 0.0f) {
        car.ai.activeLine = 0;
        car.ai.laneOffsetMeters += clampf(-car.ai.laneOffsetMeters, -4.5f * dt, 4.5f * dt);
    } else if (frontBlocked && pastGridMerge) {
        const bool canLeft = (car.ai.zones[1] == 0 && !sideBlockedL);
        const bool canRight = (car.ai.zones[2] == 0 && !sideBlockedR);
        float targetOffset = 0.0f;
        if (canLeft && !canRight) {
            targetOffset = -1.75f;
        } else if (canRight && !canLeft) {
            targetOffset = 1.75f;
        } else if (canLeft && canRight) {
            targetOffset = (car.ai.laneOffsetMeters <= 0.0f) ? -1.75f : 1.75f;
        }
        car.ai.laneOffsetMeters += clampf(targetOffset - car.ai.laneOffsetMeters, -3.0f * dt, 3.0f * dt);
    } else if (pastGridMerge && sideBlockedL && !sideBlockedR) {
        car.ai.laneOffsetMeters += clampf(1.2f - car.ai.laneOffsetMeters, -2.2f * dt, 2.2f * dt);
    } else if (pastGridMerge && sideBlockedR && !sideBlockedL) {
        car.ai.laneOffsetMeters += clampf(-1.2f - car.ai.laneOffsetMeters, -2.2f * dt, 2.2f * dt);
    } else if (pastGridMerge) {
        car.ai.laneOffsetMeters += clampf(-car.ai.laneOffsetMeters, -2.6f * dt, 2.6f * dt);
    }

    SampledTarget target = sampleCourseLine(course, car, fwdAxis, car.ai.activeLine, lookahead);
    if (!target.valid) {
        cmd.throttle = 0.8f;
        cmd.steer = 0.0f;
        return cmd;
    }
    car.ai.waypointIdx = static_cast<uint16_t>(target.nearestIdx);

    // Tight bumper-corridor wall whiskers (avoid triggering falsely on inside corners)
    float wallAvoidSteer = 0.0f;
    float wallThrottleCap = 1.0f;
    if (!course.walls.empty()) {
        const Vec2 posXZ{car.pos.x, car.pos.z};
        const Vec2 fwdXZ{fwdAxis.x, fwdAxis.z};
        const Vec2 rightXZ{rightAxis.x, rightAxis.z};
        const float probeDist = clampf(9.0f + absSpeed * 0.26f, 9.0f, 20.0f);

        const Vec2 dirLeft = (fwdXZ * 0.985f - rightXZ * 0.16f);
        const Vec2 dirRight = (fwdXZ * 0.985f + rightXZ * 0.16f);
        const WallHitResult hitFL = spatial.probeWallSweep(course, posXZ - rightXZ * 0.70f, posXZ - rightXZ * 0.70f + dirLeft * probeDist, car.currentSector);
        const WallHitResult hitFR = spatial.probeWallSweep(course, posXZ + rightXZ * 0.70f, posXZ + rightXZ * 0.70f + dirRight * probeDist, car.currentSector);
        const WallHitResult hitSideL = spatial.probeWallSweep(course, posXZ, posXZ - rightXZ * 2.2f, car.currentSector);
        const WallHitResult hitSideR = spatial.probeWallSweep(course, posXZ, posXZ + rightXZ * 2.2f, car.currentSector);

        if (hitFL.hit && hitFL.hitFraction < 0.75f) {
            const float urgency = (0.75f - hitFL.hitFraction) / 0.75f;
            wallAvoidSteer += urgency * 0.75f;
            if (hitFL.hitFraction < 0.45f) wallThrottleCap = std::min(wallThrottleCap, 0.60f);
        }
        if (hitFR.hit && hitFR.hitFraction < 0.75f) {
            const float urgency = (0.75f - hitFR.hitFraction) / 0.75f;
            wallAvoidSteer -= urgency * 0.75f;
            if (hitFR.hitFraction < 0.45f) wallThrottleCap = std::min(wallThrottleCap, 0.60f);
        }
        if (hitSideL.hit) {
            wallAvoidSteer += (1.0f - hitSideL.hitFraction) * 0.65f;
        }
        if (hitSideR.hit) {
            wallAvoidSteer -= (1.0f - hitSideR.hitFraction) * 0.65f;
        }
    }

    // Offset target point laterally if avoiding traffic on single-line track
    const Vec3 tangNorm = target.tangent.lengthSq() > 1e-4f ? target.tangent.normalized() : fwdAxis;
    const Vec3 lineRight{-tangNorm.z, 0.0f, tangNorm.x};
    const Vec3 aimPoint = target.pos + lineRight * car.ai.laneOffsetMeters;

    const Vec3 toAim{aimPoint.x - car.pos.x, 0.0f, aimPoint.z - car.pos.z};
    const float localRight = toAim.x * rightAxis.x + toAim.z * rightAxis.z;
    const float localFwd = toAim.x * fwdAxis.x + toAim.z * fwdAxis.z;
    const float angleErr = std::atan2(localRight, localFwd);  // + = target is to the right
    const float absAngle = std::abs(angleErr);

    // 3-state spin/wall recovery FSM + stall detector so AI never stays pinned against walls
    constexpr float k75Deg = kPi * 75.0f / 180.0f;
    constexpr float k35Deg = kPi * 35.0f / 180.0f;
    if (car.ai.graceTimerSec <= 0.0f && absSpeed < 2.2f && car.ai.recoveryState != 2) {
        car.ai.stuckTimerSec += dt;
    } else {
        car.ai.stuckTimerSec = std::max(0.0f, car.ai.stuckTimerSec - dt * 2.0f);
    }

    switch (car.ai.recoveryState) {
        case 0:
            if ((absAngle >= k75Deg && absSpeed < 12.0f) || car.ai.stuckTimerSec >= 1.1f) {
                car.ai.recoveryState = (car.ai.stuckTimerSec >= 1.1f) ? 2 : 1;
                car.ai.reverseTimerSec = 1.40f;
                car.ai.stuckTimerSec = 0.0f;
            }
            break;
        case 1:
            if (absAngle < k35Deg && car.fwdSpeedMps >= 1.0f) {
                car.ai.recoveryState = 0;
            } else if (car.ai.stuckTimerSec >= 0.8f || absSpeed < 0.6f) {
                car.ai.recoveryState = 2;
                car.ai.reverseTimerSec = 1.40f;
                car.ai.stuckTimerSec = 0.0f;
            }
            break;
        case 2:
            car.ai.reverseTimerSec = std::max(0.0f, car.ai.reverseTimerSec - dt);
            if (absAngle < k35Deg) {
                car.ai.recoveryState = 0;
            } else if (car.ai.reverseTimerSec <= 0.0f && absAngle < k75Deg) {
                car.ai.recoveryState = 0;
            } else if (car.ai.reverseTimerSec <= 0.0f && car.fwdSpeedMps > 3.5f) {
                car.ai.recoveryState = 0;
            }
            break;
    }

    // Smooth start grace (1.5s): steer gently parallel to road tangent without swerving,
    // while still dodging/braking if a car ahead is stationary on the grid.
    if (car.ai.graceTimerSec > 0.0f) {
        const float tangRight = tangNorm.x * rightAxis.x + tangNorm.z * rightAxis.z;
        const float tangFwd = tangNorm.x * fwdAxis.x + tangNorm.z * fwdAxis.z;
        const float tangErr = std::atan2(tangRight, tangFwd);
        const bool dodging = (car.ai.zones[0] != 0 && car.ai.threat >= 0.30f);
        const float steerLim = dodging ? 0.85f : 0.35f;
        cmd.steer = clampf((dodging ? angleErr * 0.90f : tangErr * 0.60f + angleErr * 0.25f) + wallAvoidSteer * 0.5f,
                           -steerLim, steerLim);
        if (car.ai.zones[0] != 0 && car.ai.threat >= 0.90f && absSpeed > 6.0f) {
            cmd.throttle = 0.0f;
            cmd.brake = 0.50f;
        } else {
            cmd.throttle = (car.ai.zones[0] != 0 && car.ai.threat >= 0.65f && absSpeed > 4.0f) ? 0.70f : 1.0f;
            cmd.brake = 0.0f;
        }
        return cmd;
    }

    if (car.ai.recoveryState == 1) {
        if (car.fwdSpeedMps >= 0.6f) {
            cmd.steer = clampf(angleErr / 0.5f, -1.0f, 1.0f);
            cmd.throttle = 0.0f;
            cmd.brake = 1.0f;
            return cmd;
        }
    }
    if (car.ai.recoveryState == 2 && (absAngle >= k35Deg || car.ai.reverseTimerSec > 0.0f)) {
        // Steer rear toward track center without wrap sign flip at +-180 deg, capping reverse speed smoothly
        const float revSteer = (absAngle >= k35Deg)
                                   ? ((absAngle > 2.4f) ? (wallAvoidSteer >= 0.0f ? -0.85f : 0.85f)
                                                        : clampf(-angleErr / 0.45f, -1.0f, 1.0f))
                                   : (wallAvoidSteer >= 0.0f ? -0.65f : 0.65f);
        cmd.steer = revSteer;
        if (car.gear == 0) {
            cmd.throttle = (car.fwdSpeedMps < -3.8f) ? 0.0f : 0.72f;
            cmd.brake = 0.0f;
        } else {
            cmd.throttle = 0.0f;
            cmd.brake = 1.0f;
        }
        return cmd;
    }

    // Pure-pursuit Ackermann curvature + cross-track centering + heading alignment + yaw damping
    const float distSq = std::max(4.0f, toAim.x * toAim.x + toAim.z * toAim.z);
    const float speed2D = std::sqrt(car.vel.x * car.vel.x + car.vel.z * car.vel.z);
    Vec2 velDir{fwdAxis.x, fwdAxis.z};
    if (speed2D > 1.39f) {
        velDir = {car.vel.x / speed2D, car.vel.z / speed2D};
    }
    const float crossRight = velDir.x * toAim.z - velDir.y * toAim.x;
    const float kappaPP = (2.0f * crossRight) / distSq;
    const float yawRateRightReq = kappaPP * speed2D;
    const float curYawRateRight = -car.yawVelRad;
    const float yawErr = yawRateRightReq - curYawRateRight;

    const float tangRight = tangNorm.x * rightAxis.x + tangNorm.z * rightAxis.z;
    const float tangFwd = tangNorm.x * fwdAxis.x + tangNorm.z * fwdAxis.z;
    const float tangErr = std::atan2(tangRight, tangFwd);

    const Vec3 desiredLinePos = target.nearestPos + lineRight * car.ai.laneOffsetMeters;
    const float latOffRight = (desiredLinePos.x - car.pos.x) * rightAxis.x + (desiredLinePos.z - car.pos.z) * rightAxis.z;
    const float safeMaxSteer = std::max(0.06f, car.maxSteerRad);
    const float ackermannRad = car.wheelbase * kappaPP * (1.05f + 0.011f * speed2D);
    const float stanleyRad = std::atan2(1.10f * latOffRight, speed2D + 8.0f);
    const float hybridSteerNorm = (ackermannRad + tangErr * 0.45f + stanleyRad) / safeMaxSteer;

    float steerNorm = clampf(hybridSteerNorm * 0.85f + angleErr * 0.75f + yawErr * 0.25f + wallAvoidSteer, -1.0f, 1.0f);
    steerNorm = clampf(steerNorm + (car.slipAngleRad[1] * 0.25f), -1.0f, 1.0f);
    cmd.steer = steerNorm;

    // Corner speed & braking calculation:
    // Use per-waypoint safe entry envelope while gently easing brake if rear begins to oversteer
    const float v = std::max(0.0f, car.fwdSpeedMps);
    float targetBrake = 0.0f;
    if (v > target.maxSafeEntrySpeedMps + 0.4f) {
        targetBrake = clampf((v - target.maxSafeEntrySpeedMps - 0.1f) / 3.8f, 0.12f, 1.0f);
        const float rearSlipAbs = std::abs(car.slipAngleRad[1]);
        if (rearSlipAbs > 0.14f) {
            const float stabFade = clampf(1.0f - (rearSlipAbs - 0.14f) * 3.5f, 0.45f, 1.0f);
            targetBrake *= stabFade;
        }
    }
    if (car.ai.zones[0] != 0 && car.ai.threat >= 0.80f && absSpeed > 8.0f) {
        targetBrake = std::max(targetBrake, (car.ai.threat >= 0.90f) ? 0.85f : 0.60f);
    }

    if (targetBrake > 0.0f) {
        cmd.throttle = 0.0f;
        cmd.brake = targetBrake;
    } else {
        const float speedDiff = target.immediateTargetSpeedMps - v;
        float throttle = clampf(0.92f + speedDiff * 0.25f, 0.0f, wallThrottleCap);
        // Gentle pack traffic pacing: ease off slightly only when closely boxed in front
        if (car.ai.zones[0] != 0 && car.ai.threat >= 0.35f) {
            throttle = std::min(throttle, (car.ai.threat > 0.60f) ? 0.35f : 0.68f);
        }
        // Modulate throttle smoothly when off-track at speed so reentry doesn't overshoot across track
        if (touchingOffTrack && absSpeed > 22.0f) {
            throttle = std::min(throttle, 0.45f);
        }
        // Modulate throttle smoothly if car is already sliding heavily in a corner
        const float maxSlip = std::max(std::abs(car.slipAngleRad[0]), std::abs(car.slipAngleRad[1]));
        if (maxSlip > 0.24f && absSpeed > 12.0f) {
            throttle *= clampf(1.0f - (maxSlip - 0.24f) * 1.5f, 0.35f, 1.0f);
        }
        // Lift throttle when counter-steering hard on RWD
        if ((steerNorm > 0.12f && car.yawVelRad > 0.40f) ||
            (steerNorm < -0.12f && car.yawVelRad < -0.40f)) {
            throttle *= (1.0f - 0.35f * std::abs(steerNorm));
        }
        cmd.throttle = throttle;
        cmd.brake = 0.0f;
    }

    return cmd;
}

}  // namespace turismo::phys_detail
