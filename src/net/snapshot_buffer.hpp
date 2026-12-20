#pragma once

#include "common/types.hpp"

#include <cstdint>
#include <deque>
#include <optional>

namespace ivcoop::net {

struct MotionSnapshot {
    uint64_t timestamp_ms = 0;
    common::Vec3 position{};
    common::Vec3 velocity{};
    float heading_rad = 0.0f;
    uint16_t anim_flags = 0;
    bool extrapolation_exhausted = false;
    float pitch_rad = 0.0f;
    common::EntityNetId cinematic_vehicle = 0;
};

struct VehicleMotionSnapshot {
    uint64_t timestamp_ms = 0;
    common::Vec3 position{};
    common::Quat rotation{};
    common::Vec3 velocity{};
    common::Vec3 angular_velocity{};
    bool airborne = false;
};

// Maps a sender's steady-clock timestamps onto the local clock so interpolation keeps the
// sender's exact spacing instead of the network's arrival jitter. The offset follows the
// fastest delivery seen (min filter) and creeps up slowly to track clock drift and route
// changes. Timestamp 0 (unknown) falls back to the arrival time.
class RemoteClock {
public:
    uint64_t ToLocal(uint64_t sender_ms, uint64_t receive_ms);
    void Reset() { *this = RemoteClock{}; }

private:
    bool synced_ = false;
    int64_t offset_us_ = 0; // receive - sender, microseconds (sub-ms creep)
    uint64_t last_sender_ms_ = 0;
    uint64_t last_local_ms_ = 0;
};

// Bounded interpolation buffer with capped dead-reckoning extrapolation.
class SnapshotBuffer {
public:
    explicit SnapshotBuffer(size_t max_samples = 32, uint64_t max_extrapolation_ms = 150)
        : max_samples_(max_samples), max_extrapolation_ms_(max_extrapolation_ms) {}

    void Push(const MotionSnapshot& sample);
    std::optional<MotionSnapshot> Sample(uint64_t render_time_ms) const;
    std::optional<MotionSnapshot> Latest() const;
    size_t Size() const noexcept { return samples_.size(); }
    void Clear();

private:
    size_t max_samples_;
    uint64_t max_extrapolation_ms_;
    std::deque<MotionSnapshot> samples_;
};

// Bounded vehicle interpolation buffer with quaternion SLERP.
class VehicleSnapshotBuffer {
public:
    explicit VehicleSnapshotBuffer(size_t max_samples = 32, uint64_t max_extrapolation_ms = 150)
        : max_samples_(max_samples), max_extrapolation_ms_(max_extrapolation_ms) {}

    void Push(const VehicleMotionSnapshot& sample);
    std::optional<VehicleMotionSnapshot> Sample(uint64_t render_time_ms) const;
    std::optional<VehicleMotionSnapshot> Latest() const;
    size_t Size() const noexcept { return samples_.size(); }
    void Clear();

private:
    size_t max_samples_;
    uint64_t max_extrapolation_ms_;
    std::deque<VehicleMotionSnapshot> samples_;
};

} // namespace ivcoop::net
