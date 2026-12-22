#pragma once

#include "common/protocol/messages.hpp"
#include "game/control_codec.hpp"
#include "game/path_follower.hpp"
#include "game/timeline_record.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <limits>
#include <numbers>
#include <optional>
#include <vector>

// Plays a player's control frames on its copy, `delay_ms` after they happened, on the sender's own cadence whatever
// the two frame rates are. A jump pressed at a wall must not be spent on the way to it: while the copy is behind the
// spot where the jump was pressed, playback waits (a bounded time) and catches up later. Pure code, unit-tested.
namespace ivcoop::game {

class ControlPlayback {
public:
    using Frame = common::protocol::PlayerControlFrame;
    static constexpr uint32_t kMaxHoldMs = 700;
    static constexpr uint32_t kStaleMs = 400;

    explicit ControlPlayback(uint32_t delay_ms) : delay_ms_(delay_ms) {}

    // Frames oldest first; the ones already received are skipped. `receive_ms`: our clock.
    void Push(const std::vector<Frame>& frames, uint32_t receive_ms) {
        if (frames.empty()) return;
        const uint32_t sent = frames.back().time_ms;
        const int32_t step = Diff(sent, newest_ms_);
        if (!started_ || step > 5000 || step < -5000) { // first frames, or the sender's clock started again
            const auto delay = delay_ms_;
            *this = ControlPlayback(delay);
            started_ = true;
            clock_base_ = receive_ms - sent;
            newest_ms_ = frames.front().time_ms - 1;
        }
        // The fastest delivery of the last few seconds: later ones waited in the network.
        const int32_t travel = static_cast<int32_t>(receive_ms - sent - clock_base_);
        if (++window_packets_ >= kWindowPackets) {
            previous_fastest_ = fastest_;
            fastest_ = travel;
            window_packets_ = 0;
        }
        fastest_ = std::min(fastest_, travel);
        for (const auto& frame : frames) {
            if (Diff(frame.time_ms, newest_ms_) <= 0) continue;
            newest_ms_ = frame.time_ms;
            queue_.push_back(frame);
        }
        while (queue_.size() > kMaxQueue) queue_.pop_front();
    }

    // The controls for this game frame. `position`/`states`: the copy, now.
    std::optional<ControlFrame> Step(uint32_t now_ms, const common::Vec3& position, uint32_t states) {
        if (!started_) return std::nullopt;
        const uint32_t elapsed = last_step_ms_ == 0 ? 0 : std::min(now_ms - last_step_ms_, 100u);
        last_step_ms_ = std::max(1u, now_ms);
        const uint32_t play = now_ms - clock_base_ - static_cast<uint32_t>(std::min(fastest_, previous_fastest_)) - delay_ms_;
        const bool busy = (states & (timeline::InAir | timeline::Climbing)) != 0; // the next press belongs to this action
        if (!holding_ && !busy && extra_ms_ > 0 && last_ && (Standing(*last_) || Flat(last_->position, position) < 0.8f)) {
            extra_ms_ -= std::min(extra_ms_, std::max(1u, elapsed / 2)); // catch up at 1.5x
        }
        holding_ = false;
        uint32_t taps = 0; // pressed and maybe released again within one of our frames
        while (!queue_.empty()) {
            const Frame& next = queue_.front();
            const int32_t late = Diff(play, next.time_ms);
            if (late < static_cast<int32_t>(extra_ms_)) break;
            if (late < static_cast<int32_t>(kMaxHoldMs) && MustWait(next, position, states)) {
                extra_ms_ = static_cast<uint32_t>(late);
                holding_ = true;
                break;
            }
            taps |= next.buttons & ~(last_ ? last_->buttons : 0u);
            last_ = next;
            queue_.pop_front();
        }
        if (!last_) return std::nullopt;
        ControlFrame out;
        stale_ = queue_.empty() && Diff(play, last_->time_ms) > static_cast<int32_t>(kStaleMs + extra_ms_);
        if (stale_) { // paused or cut off: stand there
            extra_ms_ = 0;
            out.path = Path(*last_);
            out.path.speed = 0.0f;
            out.pad = NeutralPad();
            return out;
        }
        out.pad = UnpackControls(last_->buttons | taps, last_->axes);
        out.path = Path(*last_);
        if (holding_) { // run on to where the jump was pressed
            const Frame& next = queue_.front();
            out.pad = UnpackControls(last_->buttons, next.axes);
            out.path = Path(next);
            out.path.states &= ~static_cast<uint32_t>(timeline::InAir | timeline::Climbing);
        }
        return out;
    }

    bool Started() const noexcept { return started_; }
    bool Holding() const noexcept { return holding_; }
    bool Stale() const noexcept { return stale_; }
    uint32_t ExtraDelayMs() const noexcept { return extra_ms_; }
    void Clear() { *this = ControlPlayback(delay_ms_); }

private:
    static constexpr size_t kMaxQueue = 512;
    static constexpr uint32_t kWindowPackets = 90; // ~3 s

    static int32_t Diff(uint32_t a, uint32_t b) { return static_cast<int32_t>(a - b); }
    static float Flat(const common::Vec3& a, const common::Vec3& b) { return std::hypot(a.x - b.x, a.y - b.y); }
    static bool Standing(const Frame& f) { return f.speed < 0.3f && (f.states & (timeline::InAir | timeline::Climbing)) == 0; }
    static PathSample Path(const Frame& f) {
        return {f.position, f.heading_deg, f.speed, f.camera_deg, f.has_camera, f.states, f.room_key};
    }

    bool MustWait(const Frame& next, const common::Vec3& position, uint32_t states) const {
        using namespace timeline;
        const uint32_t pressed = next.buttons & ~(last_ ? last_->buttons : 0u);
        if ((pressed & control_codec::kJump) == 0 || (next.states & (InCar | GettingIn | Swimming)) != 0 ||
            (states & (InCar | GettingIn | Swimming | Ragdoll | GettingUp | Injured | Dead)) != 0) return false;
        // Pulling itself up from a ledge: the copy must be hanging there first.
        if ((next.states & Climbing) != 0) return (states & Climbing) == 0 && Flat(next.position, position) < 3.0f;
        if ((states & (InAir | Climbing)) != 0) return true; // still landing from the last one
        const float heading = next.heading_deg * std::numbers::pi_v<float> / 180.0f;
        const float ahead = -(next.position.x - position.x) * std::sin(heading) + (next.position.y - position.y) * std::cos(heading);
        return ahead > 0.15f && // a jump at the limit of its reach fails a little earlier
                Flat(next.position, position) < 6.0f;
    }

    uint32_t delay_ms_;
    std::deque<Frame> queue_;
    std::optional<Frame> last_; // the frame being played
    bool started_ = false;
    bool holding_ = false;
    bool stale_ = false;
    uint32_t newest_ms_ = 0;    // sender clock
    uint32_t clock_base_ = 0;   // our clock - sender clock, first packet
    int32_t fastest_ = std::numeric_limits<int32_t>::max();
    int32_t previous_fastest_ = std::numeric_limits<int32_t>::max();
    uint32_t window_packets_ = 0;
    uint32_t extra_ms_ = 0;     // behind the normal delay, from holding
    uint32_t last_step_ms_ = 0;
};

} // namespace ivcoop::game
