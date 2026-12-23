#pragma once

#include "common/types.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace ivcoop::game {

// Vehicle families that need their own replica physics (from the model on the receiving side).
enum class VehicleClass : uint8_t { Ground, Boat, Heli, Bike };

// Whether the replica takes the driver's pitch and roll as well as the heading. Its turn rate is written every frame, so
// "leaving them to the suspension" wrote zero over whatever the road did: cars stayed level on slopes (seen in the
// first two-player test) and bikes upright in turns. Boats and landed helicopters keep the water's or the skids'.
constexpr bool FollowsDriverTilt(VehicleClass kind, bool airborne) {
    return airborne || kind == VehicleClass::Bike || kind == VehicleClass::Ground;
}

// The AI driver given to a replica (so its wheels roll instead of skidding) would steer and lean a bike
// against the rider's motion; only cars get it.
constexpr bool DrivesReplicaWithAi(VehicleClass kind) {
    return kind == VehicleClass::Ground;
}

// Extra vehicles a mission vehicle gets for the partners: two of a bike, one of anything else.
constexpr int MissionExtrasFor(VehicleClass kind) {
    return kind == VehicleClass::Bike ? 2 : 1;
}

// Whether the replica's height and tilt follow the driver (true) or stay with the local simulation:
// wheels and suspension on the ground, buoyancy on the water. A flying helicopter follows the pilot in
// full; a boat always floats (even when the hull leaves the water on a wave).
constexpr bool FollowsDriverHeight(VehicleClass kind, bool airborne) {
    return kind != VehicleClass::Boat && airborne;
}

// Teleport placement: only ground vehicles are dropped onto the ground (a boat would land on the
// sea floor, a helicopter on whatever is below it).
constexpr bool PlaceOnGround(VehicleClass kind, bool airborne) {
    return (kind == VehicleClass::Ground || kind == VehicleClass::Bike) && !airborne;
}

// A driverless replica boat left stopped is anchored, so the current does not carry it away.
constexpr bool AnchorReplicaBoat(float speed, bool anchored) {
    return anchored ? speed < 1.0f : speed < 0.5f;
}

struct ReplicaCorrection {
    common::Vec3 position;
    common::Quat rotation;
    bool move;
    bool rotate;
    bool snap;
};

inline common::Vec3 VehicleForward(const common::Quat& rotation) {
    const auto [x, y, z, w] = rotation;
    return {2.0f * (x * y - w * z), 1.0f - 2.0f * (x * x + z * z), 2.0f * (y * z + w * x)};
}

// Turn about world Z while leaving the replica's suspension in charge of pitch and roll.
inline common::Quat MatchGroundVehicleHeading(const common::Quat& current, const common::Quat& target) {
    const auto from = VehicleForward(current);
    const auto to = VehicleForward(target);
    const float half = 0.5f * std::atan2(from.x * to.y - from.y * to.x, from.x * to.x + from.y * to.y);
    const float s = std::sin(half), c = std::cos(half);
    return {c * current.x - s * current.y, c * current.y + s * current.x,
            c * current.z + s * current.w, c * current.w - s * current.z};
}

inline ReplicaCorrection CorrectReplicaMotion(const common::Vec3& current, const common::Quat& current_rotation,
                                               const common::Vec3& target, const common::Quat& target_rotation,
                                               float frame_seconds) {
    const float alpha = 1.0f - std::exp(-std::clamp(frame_seconds, 0.0f, 0.05f) / 0.14f);
    const common::Vec3 delta{target.x - current.x, target.y - current.y, target.z - current.z};
    const float error = std::hypot(delta.x, delta.y, delta.z);
    if (error > 12.0f || std::fabs(delta.z) > 5.0f) return {target, target_rotation, true, true, true};

    const float dot = current_rotation.x * target_rotation.x + current_rotation.y * target_rotation.y +
                      current_rotation.z * target_rotation.z + current_rotation.w * target_rotation.w;
    const float a = 1.0f - alpha;
    const float b = dot < 0.0f ? -alpha : alpha;
    common::Quat rotation{a * current_rotation.x + b * target_rotation.x, a * current_rotation.y + b * target_rotation.y,
                          a * current_rotation.z + b * target_rotation.z, a * current_rotation.w + b * target_rotation.w};
    const float length = std::sqrt(rotation.x * rotation.x + rotation.y * rotation.y +
                                   rotation.z * rotation.z + rotation.w * rotation.w);
    if (length > 0.0f) rotation = {rotation.x / length, rotation.y / length, rotation.z / length, rotation.w / length};
    else rotation = target_rotation;
    return {{current.x + alpha * delta.x, current.y + alpha * delta.y, current.z + alpha * delta.z},
            rotation, alpha > 0.0f && error > 0.15f, alpha > 0.0f && std::fabs(dot) < 0.9999f, false};
}

// Absorb ordinary fore/aft error through speed. Reserve positional writes for lateral drift and large gaps.
inline float CorrectReplicaSpeed(float actual, float desired, float forward_error, float frame_seconds, bool snap) {
    if (snap) return desired;
    if (std::fabs(desired) > 1.0f) {
        desired += std::clamp(forward_error * 1.8f, -2.5f, 2.5f);
    }
    const float max_step = 18.0f * std::clamp(frame_seconds, 0.0f, 0.05f);
    return actual + std::clamp(desired - actual, -max_step, max_step);
}

inline bool NeedsNewPedTarget(const common::Vec3& current, const common::Vec3& previous_target,
                              const common::Vec3& target, const common::Vec3& velocity) {
    const float speed = std::hypot(velocity.x, velocity.y);
    if (speed < 0.25f) return false;
    const float x = velocity.x / speed, y = velocity.y / speed;
    const float distance_ahead = (previous_target.x - current.x) * x + (previous_target.y - current.y) * y;
    const float lateral_change = (target.x - previous_target.x) * y - (target.y - previous_target.y) * x;
    return distance_ahead < std::max(0.55f, speed * 0.25f) || std::fabs(lateral_change) > 0.8f ||
           std::fabs(target.z - previous_target.z) > 1.2f;
}

// Angle between two orientations, in degrees.
inline float QuatAngleDegrees(const common::Quat& a, const common::Quat& b) {
    const float dot = std::min(1.0f, std::fabs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w));
    return 2.0f * std::acos(dot) * (180.0f / 3.14159265358979f);
}

// GTA IV network-style blending (what its net blenders and IV-Network do): drive the replica by
// velocity through the physics engine, so suspension, wheels and ride height stay simulated, and
// absorb the position error over ~0.3 s. Teleport only past a large gap.
struct VehicleBlend {
    common::Vec3 velocity; // apply with CPhysical::SetMoveSpeed
    bool teleport = false; // gap too large to blend
    bool rotate = false;   // orientation error worth correcting
};

inline VehicleBlend BlendVehicleMotion(const common::Vec3& current, const common::Vec3& current_velocity,
                                       const common::Quat& current_rotation, const common::Vec3& target,
                                       const common::Vec3& target_velocity, const common::Quat& target_rotation,
                                       bool airborne) {
    constexpr float teleport_distance = 15.0f;
    constexpr float correction_seconds = 0.3f;
    constexpr float max_correction_speed = 10.0f;
    constexpr float rotate_degrees = 4.0f;
    common::Vec3 error{target.x - current.x, target.y - current.y, target.z - current.z};
    const float distance = std::sqrt(error.x * error.x + error.y * error.y + error.z * error.z);
    if (distance > teleport_distance) return {target_velocity, true, true};
    if (!airborne) error.z = 0.0f; // on the ground the height belongs to suspension and gravity

    common::Vec3 correction{error.x / correction_seconds, error.y / correction_seconds, error.z / correction_seconds};
    const float magnitude = std::sqrt(correction.x * correction.x + correction.y * correction.y + correction.z * correction.z);
    if (magnitude > max_correction_speed) {
        const float scale = max_correction_speed / magnitude;
        correction = {correction.x * scale, correction.y * scale, correction.z * scale};
    }
    common::Vec3 velocity{target_velocity.x + correction.x, target_velocity.y + correction.y,
                          target_velocity.z + correction.z};
    if (!airborne) velocity.z = current_velocity.z; // on the ground, gravity and suspension own the height
    return {velocity, false, QuatAngleDegrees(current_rotation, target_rotation) > rotate_degrees};
}

// A healthy copy absorbs a gap within ~0.3 s (BlendVehicleMotion). One that stays over a few metres behind
// without closing in is held by something the driver never hit (it went wide into a wall in a curve): place it
// at the target rather than keep pushing it into the obstacle until the 15 m teleport.
struct ReplicaGap {
    uint32_t since_ms = 0; // when the gap was last seen shrinking (0 = no gap)
    float best = 0.0f;     // gap at that moment: 0.5 m closer counts as progress
};

inline bool ReplicaStuck(ReplicaGap& state, float distance, uint32_t now_ms) {
    constexpr float kGap = 3.0f;
    constexpr float kProgress = 0.5f;
    constexpr uint32_t kWindowMs = 350;
    if (distance < kGap) {
        state = {};
        return false;
    }
    if (state.since_ms == 0 || now_ms < state.since_ms || distance < state.best - kProgress) {
        state.since_ms = now_ms;
        state.best = distance;
        return false;
    }
    return now_ms - state.since_ms >= kWindowMs;
}

// Nose up/down in degrees (0 = level): the slope a car stands on.
inline float VehiclePitchDegrees(const common::Quat& rotation) {
    return std::asin(std::clamp(VehicleForward(rotation).z, -1.0f, 1.0f)) * (180.0f / 3.14159265358979f);
}

// Vehicle heading (radians, 0 = +Y, counter-clockwise about +Z), from its forward axis.
inline float VehicleYaw(const common::Quat& rotation) {
    const auto forward = VehicleForward(rotation);
    return std::atan2(-forward.x, forward.y);
}

inline float WrapRadians(float angle) {
    constexpr float pi = 3.14159265358979f;
    angle = std::fmod(angle + pi, 2.0f * pi);
    if (angle < 0.0f) angle += 2.0f * pi;
    return angle - pi;
}

// Rotation counterpart of BlendVehicleMotion: an angular velocity for CPhysical::SetTurnSpeed (world
// axes, rad/s): heading only (target turn rate + error over 0.2 s, no pitch or roll), or the full orientation error.
struct VehicleSpin {
    common::Vec3 angular;
    bool snap = false; // too far off: set the orientation directly
};

// full_orientation: drive pitch and roll too (in the air, or a bike's lean); otherwise yaw only.
inline VehicleSpin BlendVehicleRotation(const common::Quat& current, const common::Quat& target,
                                        float target_yaw_rate, bool full_orientation) {
    constexpr float snap_degrees = 25.0f;
    constexpr float settle_seconds = 0.2f;
    constexpr float max_rate = 4.0f;
    if (QuatAngleDegrees(current, target) > snap_degrees) return {{0.0f, 0.0f, target_yaw_rate}, true};
    if (!full_orientation) {
        const float error = WrapRadians(VehicleYaw(target) - VehicleYaw(current));
        return {{0.0f, 0.0f, std::clamp(target_yaw_rate + error / settle_seconds, -max_rate, max_rate)}, false};
    }
    // error = target * conjugate(current): the world-space rotation still to do.
    const auto& t = target;
    const common::Quat c{-current.x, -current.y, -current.z, current.w};
    common::Quat e{t.w * c.x + t.x * c.w + t.y * c.z - t.z * c.y,
                   t.w * c.y - t.x * c.z + t.y * c.w + t.z * c.x,
                   t.w * c.z + t.x * c.y - t.y * c.x + t.z * c.w,
                   t.w * c.w - t.x * c.x - t.y * c.y - t.z * c.z};
    if (e.w < 0.0f) e = {-e.x, -e.y, -e.z, -e.w}; // shortest way round
    const float sin_half = std::sqrt(std::max(0.0f, 1.0f - e.w * e.w));
    if (sin_half < 1e-5f) return {{0.0f, 0.0f, target_yaw_rate}, false};
    const float rate = std::min(2.0f * std::acos(std::min(1.0f, e.w)) / settle_seconds, max_rate);
    // Feed-forward the driver's own turn rate (as sa-coop does with the owner's angular velocity): with the
    // error alone a steady turn always lagged ~rate x 0.2 s behind, and a bike's copy pointed outside the
    // curve while it moved along it, sliding sideways.
    return {{e.x / sin_half * rate, e.y / sin_half * rate,
             std::clamp(e.z / sin_half * rate + target_yaw_rate, -max_rate - 3.0f, max_rate + 3.0f)}, false};
}

} // namespace ivcoop::game
