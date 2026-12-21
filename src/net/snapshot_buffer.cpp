#include "net/snapshot_buffer.hpp"

#include <algorithm>
#include <cmath>

namespace ivcoop::net {
namespace {

template <typename Snapshot>
void PushMotionSample(std::deque<Snapshot>& samples, const Snapshot& sample, size_t max_samples) {
    constexpr uint64_t max_interpolation_gap_ms = 500;
    constexpr float position_slack_m = 25.0f;
    if (!samples.empty()) {
        const auto& previous = samples.back();
        if (sample.timestamp_ms <= previous.timestamp_ms) return;

        const auto elapsed_ms = sample.timestamp_ms - previous.timestamp_ms;
        const auto speed = [](const common::Vec3& velocity) { return std::hypot(velocity.x, velocity.y, velocity.z); };
        const float expected_travel = std::max(speed(previous.velocity), speed(sample.velocity)) *
                                      (static_cast<float>(elapsed_ms) / 1000.0f);
        const float distance = std::hypot(sample.position.x - previous.position.x, sample.position.y - previous.position.y,
                                          sample.position.z - previous.position.z);
        // Start at the new pose after a teleport or a gap too long to interpolate.
        if (elapsed_ms >= max_interpolation_gap_ms || distance > expected_travel + position_slack_m) samples.clear();
    }
    samples.push_back(sample);
    while (samples.size() > max_samples) samples.pop_front();
}

float Lerp(float a, float b, float t) noexcept {
    return a + (b - a) * t;
}

common::Vec3 LerpVec3(const common::Vec3& a, const common::Vec3& b, float t) noexcept {
    return {Lerp(a.x, b.x, t), Lerp(a.y, b.y, t), Lerp(a.z, b.z, t)};
}

float LerpAngleRad(float a, float b, float t) noexcept {
    constexpr float kPi = 3.14159265358979323846f;
    float diff = std::fmod(b - a + kPi, 2.0f * kPi);
    if (diff < 0.0f) diff += 2.0f * kPi;
    diff -= kPi;
    return a + diff * t;
}

common::Quat NormalizeQuat(const common::Quat& q) noexcept {
    const float len_sq = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
    if (len_sq <= 1e-8f || !std::isfinite(len_sq)) {
        return {0.0f, 0.0f, 0.0f, 1.0f};
    }
    const float inv = 1.0f / std::sqrt(len_sq);
    return {q.x * inv, q.y * inv, q.z * inv, q.w * inv};
}

common::Quat MultiplyQuat(const common::Quat& a, const common::Quat& b) noexcept {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
            a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

// Turned by a world-space rotation of axis*angle (radians).
common::Quat TurnQuat(const common::Quat& q, const common::Vec3& axis, float angle) noexcept {
    const float half = angle * 0.5f;
    const float s = std::sin(half);
    return MultiplyQuat({axis.x * s, axis.y * s, axis.z * s, std::cos(half)}, q);
}

common::Quat SlerpQuat(const common::Quat& raw_a, const common::Quat& raw_b, float t) noexcept {
    common::Quat a = NormalizeQuat(raw_a);
    common::Quat b = NormalizeQuat(raw_b);
    float dot = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    if (dot < 0.0f) {
        dot = -dot;
        b = {-b.x, -b.y, -b.z, -b.w};
    }
    if (dot > 0.9995f) {
        return NormalizeQuat({
            Lerp(a.x, b.x, t),
            Lerp(a.y, b.y, t),
            Lerp(a.z, b.z, t),
            Lerp(a.w, b.w, t)
        });
    }
    const float theta_0 = std::acos(std::clamp(dot, -1.0f, 1.0f));
    const float theta = theta_0 * t;
    const float sin_theta = std::sin(theta);
    const float sin_theta_0 = std::sin(theta_0);
    const float s0 = std::cos(theta) - dot * sin_theta / sin_theta_0;
    const float s1 = sin_theta / sin_theta_0;
    return NormalizeQuat({
        s0 * a.x + s1 * b.x,
        s0 * a.y + s1 * b.y,
        s0 * a.z + s1 * b.z,
        s0 * a.w + s1 * b.w
    });
}

} // namespace

uint64_t RemoteClock::ToLocal(uint64_t sender_ms, uint64_t receive_ms) {
    if (sender_ms == 0) { // no sender clock: arrival time, kept strictly increasing
        last_local_ms_ = std::max(receive_ms, last_local_ms_ + 1);
        return last_local_ms_;
    }
    const int64_t raw_us = (static_cast<int64_t>(receive_ms) - static_cast<int64_t>(sender_ms)) * 1000;
    constexpr uint64_t restart_ms = 5000; // sender clock jumped back: re-sync
    constexpr int64_t creep_us_per_ms = 5; // 0.5%: follows clock drift / slower routes, keeps cadence
    if (!synced_ || sender_ms + restart_ms < last_sender_ms_) {
        offset_us_ = raw_us;
        synced_ = true;
    } else if (sender_ms > last_sender_ms_) {
        const int64_t elapsed_ms = static_cast<int64_t>(sender_ms - last_sender_ms_);
        offset_us_ = std::min(raw_us, offset_us_ + elapsed_ms * creep_us_per_ms);
    } else {
        return static_cast<uint64_t>(static_cast<int64_t>(sender_ms) + offset_us_ / 1000); // late/duplicate
    }
    last_sender_ms_ = sender_ms;
    const int64_t local = static_cast<int64_t>(sender_ms) + offset_us_ / 1000;
    last_local_ms_ = local > 0 ? static_cast<uint64_t>(local) : 0;
    return last_local_ms_;
}

void SnapshotBuffer::Push(const MotionSnapshot& sample) {
    PushMotionSample(samples_, sample, max_samples_);
}

std::optional<MotionSnapshot> SnapshotBuffer::Sample(uint64_t render_time_ms) const {
    if (samples_.empty()) return std::nullopt;
    if (render_time_ms <= samples_.front().timestamp_ms) return samples_.front();

    if (render_time_ms >= samples_.back().timestamp_ms) {
        const auto& last = samples_.back();
        const uint64_t elapsed_ms = render_time_ms - last.timestamp_ms;
        const uint64_t dt_ms = std::min(elapsed_ms, max_extrapolation_ms_);
        const float dt = static_cast<float>(dt_ms) / 1000.0f;
        MotionSnapshot out = last;
        out.timestamp_ms = render_time_ms;
        out.position.x += last.velocity.x * dt;
        out.position.y += last.velocity.y * dt;
        out.position.z += last.velocity.z * dt;
        if (elapsed_ms > 0 && elapsed_ms >= max_extrapolation_ms_) {
            out.velocity = {};
            out.extrapolation_exhausted = true;
            out.cinematic_vehicle = 0;
        }
        return out;
    }

    for (size_t i = 1; i < samples_.size(); ++i) {
        const auto& a = samples_[i - 1];
        const auto& b = samples_[i];
        if (render_time_ms <= b.timestamp_ms) {
            const float span = static_cast<float>(b.timestamp_ms - a.timestamp_ms);
            const float t = span > 0.0f ? static_cast<float>(render_time_ms - a.timestamp_ms) / span : 0.0f;
            MotionSnapshot out;
            out.timestamp_ms = render_time_ms;
            out.position = LerpVec3(a.position, b.position, t);
            out.velocity = LerpVec3(a.velocity, b.velocity, t);
            out.heading_rad = LerpAngleRad(a.heading_rad, b.heading_rad, t);
            out.pitch_rad = Lerp(a.pitch_rad, b.pitch_rad, t);
            out.anim_flags = render_time_ms == b.timestamp_ms ? b.anim_flags : a.anim_flags;
            out.cinematic_vehicle = render_time_ms == b.timestamp_ms ? b.cinematic_vehicle : a.cinematic_vehicle;
            return out;
        }
    }

    return samples_.back();
}

std::optional<MotionSnapshot> SnapshotBuffer::Latest() const {
    if (samples_.empty()) return std::nullopt;
    return samples_.back();
}

void SnapshotBuffer::Clear() {
    samples_.clear();
}

void VehicleSnapshotBuffer::Push(const VehicleMotionSnapshot& sample) {
    PushMotionSample(samples_, sample, max_samples_);
}

std::optional<VehicleMotionSnapshot> VehicleSnapshotBuffer::Sample(uint64_t render_time_ms) const {
    if (samples_.empty()) return std::nullopt;
    if (render_time_ms <= samples_.front().timestamp_ms) {
        auto first = samples_.front();
        first.rotation = NormalizeQuat(first.rotation);
        return first;
    }

    if (render_time_ms >= samples_.back().timestamp_ms) {
        const auto& last = samples_.back();
        const uint64_t elapsed_ms = render_time_ms - last.timestamp_ms;
        const uint64_t dt_ms = std::min(elapsed_ms, max_extrapolation_ms_);
        const float dt = static_cast<float>(dt_ms) / 1000.0f;
        VehicleMotionSnapshot out = last;
        out.timestamp_ms = render_time_ms;
        out.position.x += last.velocity.x * dt;
        out.position.y += last.velocity.y * dt;
        out.position.z += last.velocity.z * dt;
        out.rotation = NormalizeQuat(last.rotation);
        // Turn on as far as the position moved on (sa-coop's Quat::Turned): by the sent angular velocity, or
        // else by the turn between the last two samples. Held at the last pose, a car in a curve pointed
        // backwards along it until the next sample.
        constexpr float kMaxTurnRate = 3.0f; // rad/s
        common::Vec3 axis{};
        float rate = 0.0f;
        const auto& w = last.angular_velocity;
        if (const float len = std::sqrt(w.x * w.x + w.y * w.y + w.z * w.z); len > 1e-4f) {
            axis = {w.x / len, w.y / len, w.z / len};
            rate = len;
        } else if (samples_.size() >= 2) {
            const auto& prev = samples_[samples_.size() - 2];
            const float span = static_cast<float>(last.timestamp_ms - prev.timestamp_ms) / 1000.0f;
            const auto a = NormalizeQuat(prev.rotation);
            auto d = MultiplyQuat(NormalizeQuat(last.rotation), {-a.x, -a.y, -a.z, a.w}); // last = d * prev
            if (d.w < 0.0f) d = {-d.x, -d.y, -d.z, -d.w};
            const float sin_half = std::sqrt(std::max(0.0f, 1.0f - d.w * d.w));
            if (span > 0.0f && span <= 0.5f && sin_half > 1e-5f) {
                axis = {d.x / sin_half, d.y / sin_half, d.z / sin_half};
                rate = 2.0f * std::acos(std::min(1.0f, d.w)) / span;
            }
        }
        if (rate > 0.0f) out.rotation = NormalizeQuat(TurnQuat(out.rotation, axis, std::min(rate, kMaxTurnRate) * dt));
        if (elapsed_ms > 0 && elapsed_ms >= max_extrapolation_ms_) {
            out.velocity = {};
            out.angular_velocity = {};
        }
        return out;
    }

    for (size_t i = 1; i < samples_.size(); ++i) {
        const auto& a = samples_[i - 1];
        const auto& b = samples_[i];
        if (render_time_ms <= b.timestamp_ms) {
            const float span = static_cast<float>(b.timestamp_ms - a.timestamp_ms);
            const float t = span > 0.0f ? static_cast<float>(render_time_ms - a.timestamp_ms) / span : 0.0f;
            VehicleMotionSnapshot out;
            out.timestamp_ms = render_time_ms;
            out.position = LerpVec3(a.position, b.position, t);
            out.rotation = SlerpQuat(a.rotation, b.rotation, t);
            out.velocity = LerpVec3(a.velocity, b.velocity, t);
            out.angular_velocity = LerpVec3(a.angular_velocity, b.angular_velocity, t);
            out.airborne = render_time_ms == b.timestamp_ms ? b.airborne : a.airborne;
            return out;
        }
    }

    return samples_.back();
}

std::optional<VehicleMotionSnapshot> VehicleSnapshotBuffer::Latest() const {
    if (samples_.empty()) return std::nullopt;
    return samples_.back();
}

void VehicleSnapshotBuffer::Clear() {
    samples_.clear();
}

} // namespace ivcoop::net
