#pragma once

#include "common/protocol/messages.hpp"
#include "game/player_pad.hpp"
#include "game/timeline_record.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <numbers>

// Keeps a player character on the path of the player it copies. Repeating the buttons alone drifts (another
// starting point, camera and obstacles), so the walking stick is re-aimed at where the leader was: the game still
// moves and animates the character. Only one that is stuck or far away is placed. Pure code, unit-tested.
namespace ivcoop::game {

// Where the leader was, and what it was doing, when a pad frame was recorded.
struct PathSample {
    common::Vec3 position{};
    float heading_deg = 0.0f; // GTA IV: 0 = north, counter-clockwise
    float speed = 0.0f;       // horizontal, m/s
    float camera_deg = 0.0f;  // the stick is relative to the camera
    bool has_camera = false;
    uint32_t states = 0;      // timeline::PedState
    uint32_t room_key = 0;    // 0 = outside
};

struct ControlFrame {
    PadFrame pad{};
    PathSample path;
};

class PathFollower {
public:
    struct Self {
        common::Vec3 position{};
        float speed = 0.0f;
        uint32_t states = 0;
        float camera_deg = 0.0f; // the camera the game will use for this character
        bool has_camera = false;
        common::Vec3 leader_now{};
    };
    enum class Place { No, Stuck, Far };
    struct Result {
        PadFrame pad{};
        Place place = Place::No; // put the character at the sample's position
        float gap = 0.0f;        // horizontal distance to the sample
        float wanted_deg = 0.0f; // where the stick was aimed, when wanted_speed > 0
        float wanted_speed = 0.0f;
    };

    Result Step(const ControlFrame& frame, const Self& self, uint32_t now_ms) {
        using namespace timeline;
        constexpr uint32_t kVehicle = InCar | GettingIn;
        constexpr uint32_t kBusy = InAir | Climbing | Ragdoll | GettingUp | Injured | Dead;
        const PathSample& leader = frame.path;
        Result out;
        out.pad = frame.pad;
        const float ex = leader.position.x - self.position.x;
        const float ey = leader.position.y - self.position.y;
        out.gap = std::hypot(ex, ey);
        FollowTrail(leader, self, out.gap);

        if ((self.states & InCar) != 0) return Free(out);
        if (((leader.states | self.states) & kVehicle) != 0) {
            // The leader's keys drive a car, and walking cancels getting into one.
            // ENTER to get out would send this one, on foot, to the nearest car.
            SetStick(out.pad, 0.0f, 0.0f);
            if ((leader.states & InCar) != 0) out.pad[kEnter] = out.pad[kJump] = out.pad[kSprint] = 0;
            return Free(out);
        }
        if (Hanging(leader, self, ex, ey, now_ms, out)) return out;
        if (!leader.has_camera || !self.has_camera) return Free(out);

        // The leader's stick as a direction in the world.
        const float right = static_cast<float>(frame.pad[kRight]) - static_cast<float>(frame.pad[kLeft]);
        const float up = static_cast<float>(frame.pad[kUp]) - static_cast<float>(frame.pad[kDown]);
        const float push = std::min(1.0f, std::hypot(right, up) / 127.0f);
        float vx = 0.0f, vy = 0.0f; // wanted velocity
        if (push > 0.1f) {
            const float angle = Radians(leader.camera_deg) + std::atan2(-right, up);
            const float speed = std::max(leader.speed, push); // pushing against a wall counts too (climbing)
            vx = -std::sin(angle) * speed;
            vy = std::cos(angle) * speed;
        }
        // A fight is left alone only while they are close together (rev. 63 test: 2-10 m apart for half a minute).
        const bool fighting = ((leader.states | self.states) & Melee) != 0;
        const bool busy = ((leader.states | self.states) & (kBusy | Cover)) != 0 || (fighting && out.gap < kFightSpace);
        bool correcting = false, slow_down = false;
        if (!busy) {
            const bool standing = push <= 0.1f;
            // Do not walk into the leader standing at the end of the path.
            const bool leader_there = Flat(leader.position, self.leader_now) < kPersonalSpace;
            if (standing && (leader_there ? out.gap < kPersonalSpace * 1.5f : out.gap < (closing_ ? 0.3f : 0.7f))) {
                closing_ = false;
            } else {
                closing_ = standing;
                correcting = out.gap > 0.15f;
            }
            if (float behind = 0.0f; correcting && TrailTarget(self, vx, vy, behind)) {
                // Well behind: round the corners the leader went round, not straight at them (rev. 61 test: it cut
                // the turn of a staircase and got caught on its side).
                const float speed = std::max(leader.speed, push) + std::min(kMaxPull, behind * kPullPerSecond);
                vx *= speed;
                vy *= speed;
                if (speed > 3.2f && ((leader.states | self.states) & (Ducking | Swimming)) == 0) out.pad[kSprint] = 255;
            } else if (correcting) {
                const float pull = std::min(kMaxPull, out.gap * kPullPerSecond) / out.gap;
                const float ahead = -(ex * vx + ey * vy) / std::max(0.01f, std::hypot(vx, vy));
                vx += ex * pull;
                vy += ey * pull;
                if (out.gap > 0.5f && ((leader.states | self.states) & (Ducking | Swimming)) == 0) {
                    slow_down = !standing && ahead > 1.0f;
                    if (slow_down) out.pad[kSprint] = 0;
                    else if (std::hypot(vx, vy) > 3.2f) out.pad[kSprint] = 255;
                }
            }
        }
        const float wanted = std::hypot(vx, vy);
        // Holding SPRINT only runs; the game sprints on the energy each new press adds (the sprint energy function, see
        // the research notes). The leader's own taps do not survive the trip, so the copy taps for itself.
        if (!busy && !slow_down && ((leader.states | self.states) & (Ducking | Swimming)) == 0 &&
            (correcting ? wanted : std::min(wanted, leader.speed)) > kRunSpeed) {
            sprint_down_ = !sprint_down_;
            out.pad[kSprint] = sprint_down_ ? 255 : 0;
            tapped_ms_ = std::max<uint32_t>(1, now_ms);
        } else if (tapped_ms_ != 0) {
            // Holding it burns what is left three times faster than letting go: stops sprinting with the leader.
            if (now_ms - tapped_ms_ < 180) out.pad[kSprint] = 255;
            else tapped_ms_ = 0;
        }
        if (wanted < 0.3f) {
            SetStick(out.pad, 0.0f, 0.0f);
        } else {
            out.wanted_speed = wanted;
            out.wanted_deg = std::atan2(-vx, vy) * 180.0f / std::numbers::pi_v<float>;
            const float relative = std::atan2(-vx, vy) - Radians(self.camera_deg);
            const float size = correcting ? 1.0f : std::max(push, 0.3f);
            SetStick(out.pad, -std::sin(relative) * size, std::cos(relative) * size);
        }

        const bool landing_free = Flat(leader.position, self.leader_now) > kPersonalSpace;
        const bool far_away = out.gap > kFar || std::fabs(leader.position.z - self.position.z) > kFarHeight;
        // By the ground it covers: pushing against a wall makes the speed flicker.
        if (Flat(self.position, stuck_at_) > 0.4f) {
            stuck_at_ = self.position;
            stuck_since_ms_ = 0;
        }
        const bool stuck = out.gap > 1.0f && wanted > 1.0f;
        // Lost for good (it was moved, or the copy went another way in a fight): no action is worth keeping.
        const bool lost = out.gap > kLost && (leader.states & (InAir | Ragdoll)) == 0;
        if (landing_free && Lasted(lost, lost_since_ms_, now_ms, 1500)) {
            out.place = Place::Far;
            lost_since_ms_ = 0;
            trail_.clear();
            return Free(out);
        }
        // The leader is up again and gone while this one still lies there or gets up (rev. 63 test: 4-5 s, 17 m).
        const bool left_lying = (self.states & (Ragdoll | GettingUp)) != 0 && (leader.states & kBusy) == 0 && out.gap > kLeftLying;
        if (landing_free && Lasted(left_lying, lying_since_ms_, now_ms, 400)) {
            out.place = Place::Far;
            lying_since_ms_ = 0;
            trail_.clear();
            return Free(out);
        }
        if (busy || !landing_free) return Free(out);
        if (Lasted(far_away || (fighting && out.gap > kFightFar), far_since_ms_, now_ms, 700)) out.place = Place::Far;
        else if (Lasted(stuck, stuck_since_ms_, now_ms, 1000)) out.place = Place::Stuck;
        if (out.place != Place::No) {
            far_since_ms_ = stuck_since_ms_ = 0;
            trail_.clear();
        }
        return out;
    }

private:
    static constexpr size_t kSprint = 1, kJump = 2, kEnter = 3, kLeft = 12, kRight = 13, kUp = 14, kDown = 15;
    static constexpr float kPullPerSecond = 1.5f;
    static constexpr float kMaxPull = 3.0f;
    static constexpr float kPersonalSpace = 1.0f;
    static constexpr float kFar = 6.0f;
    static constexpr float kFightSpace = 1.2f;
    static constexpr float kFightFar = 3.0f;
    static constexpr float kLeftLying = 2.5f;
    static constexpr float kRunSpeed = 5.8f; // faster than this is a sprint
    static constexpr float kFarHeight = 2.5f;
    static constexpr float kLost = 12.0f;
    static constexpr size_t kMaxTrail = 200; // ~30 m

    static float Radians(float degrees) { return degrees * std::numbers::pi_v<float> / 180.0f; }
    static float Flat(const common::Vec3& a, const common::Vec3& b) { return std::hypot(a.x - b.x, a.y - b.y); }

    // Each direction is its own control, 128 (off) to 255.
    static void SetStick(PadFrame& pad, float right, float up) {
        const auto half = [](float v) { return static_cast<uint8_t>(128 + std::lround(std::clamp(v, 0.0f, 1.0f) * 127.0f)); };
        pad[kLeft] = half(-right);
        pad[kRight] = half(right);
        pad[kUp] = half(up);
        pad[kDown] = half(-up);
    }
    static float Apart(const common::Vec3& a, const common::Vec3& b) { return std::hypot(a.x - b.x, a.y - b.y, a.z - b.z); }

    // Where the leader walked, from the spot nearest to the character on. The search only goes a few metres forward, so
    // a path that crosses itself is not cut short.
    void FollowTrail(const PathSample& leader, const Self& self, float gap) {
        if ((leader.states & timeline::InCar) != 0 || gap < 0.5f ||
            (!trail_.empty() && Apart(trail_.back(), leader.position) > 5.0f)) trail_.clear(); // caught up, or moved away
        if (trail_.empty() || Apart(trail_.back(), leader.position) > 0.15f) trail_.push_back(leader.position);
        if (trail_.size() > kMaxTrail) trail_.pop_front();
        size_t nearest = 0;
        float walked = 0.0f;
        for (size_t i = 1; i < trail_.size() && walked < 3.0f; ++i) {
            walked += Apart(trail_[i - 1], trail_[i]);
            if (Apart(trail_[i], self.position) <= Apart(trail_[nearest], self.position)) nearest = i;
        }
        trail_.erase(trail_.begin(), trail_.begin() + static_cast<std::ptrdiff_t>(nearest));
    }
    // The direction to the trail a little ahead of the character; false when it is close behind the leader.
    bool TrailTarget(const Self& self, float& x, float& y, float& behind) const {
        if (Apart(trail_.front(), self.position) > 3.0f) return false;
        const float ahead = std::clamp(self.speed * 0.25f, 0.7f, 1.5f);
        const common::Vec3* target = nullptr;
        behind = 0.0f;
        for (size_t i = 1; i < trail_.size(); ++i) {
            behind += Apart(trail_[i - 1], trail_[i]);
            if (!target && behind >= ahead) target = &trail_[i];
        }
        if (!target) return false;
        const float dx = target->x - self.position.x, dy = target->y - self.position.y;
        const float length = std::hypot(dx, dy);
        if (length < 0.1f) return false;
        x = dx / length;
        y = dy / length;
        return true;
    }
    static bool Lasted(bool condition, uint32_t& since, uint32_t now, uint32_t ms) {
        if (!condition) since = 0;
        else if (since == 0) since = std::max<uint32_t>(1, now);
        return condition && now - since >= ms;
    }
    // Left hanging on a ledge the leader is done with (rev. 58 test: it hung there for 3 s). Pull it up; if that does
    // not help, or the leader is down below, place it.
    bool Hanging(const PathSample& leader, const Self& self, float ex, float ey, uint32_t now, Result& out) {
        using namespace timeline;
        const bool hanging = (self.states & Climbing) != 0 && (leader.states & (Climbing | InAir)) == 0;
        if (!hanging) {
            hanging_since_ms_ = 0;
            return false;
        }
        if (hanging_since_ms_ == 0) hanging_since_ms_ = std::max<uint32_t>(1, now);
        const uint32_t hung = now - hanging_since_ms_;
        if (hung < 500) return false;
        const bool below = leader.position.z < self.position.z - 1.5f;
        if (hung >= (below ? 1000u : 2500u) && Flat(leader.position, self.leader_now) > kPersonalSpace) {
            out.place = Place::Stuck;
            trail_.clear();
            hanging_since_ms_ = 0;
            return true;
        }
        if (below) return false;
        if (self.has_camera && out.gap > 0.3f) {
            const float relative = std::atan2(-ex, ey) - Radians(self.camera_deg);
            SetStick(out.pad, -std::sin(relative), std::cos(relative));
        }
        out.pad[kJump] = (hung / 150) % 2 == 0 ? 255 : 0;
        return true;
    }
    Result Free(const Result& result) {
        far_since_ms_ = stuck_since_ms_ = 0;
        return result;
    }

    uint32_t far_since_ms_ = 0;
    uint32_t stuck_since_ms_ = 0;
    uint32_t lost_since_ms_ = 0;
    uint32_t hanging_since_ms_ = 0;
    uint32_t lying_since_ms_ = 0;
    uint32_t tapped_ms_ = 0;
    bool sprint_down_ = false;
    std::deque<common::Vec3> trail_;
    common::Vec3 stuck_at_{};
    bool closing_ = false; // walking up to a leader who stopped
};

} // namespace ivcoop::game
