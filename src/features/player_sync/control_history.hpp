#pragma once

#include "common/protocol/messages.hpp"

#include <cstdint>
#include <deque>

namespace ivcoop::features::player_sync {

// The local player's latest control frames, ready to send. Game frames closer than kStepMs are joined into one
// (a press shorter than that still counts), so a packet covers the same time at any frame rate.
class ControlHistory {
public:
    static constexpr uint32_t kStepMs = 16;

    void Add(const common::protocol::PlayerControlFrame& frame) {
        if (frames_.empty() || frame.time_ms - frames_.back().time_ms >= kStepMs) {
            auto next = frame;
            next.buttons |= pending_buttons_;
            pending_buttons_ = 0;
            frames_.push_back(next);
            while (frames_.size() > common::protocol::kMaxControlFrames) frames_.pop_front();
        } else {
            pending_buttons_ |= frame.buttons & ~frames_.back().buttons; // goes with the next one
        }
    }

    bool Due(uint64_t now_ms) {
        if (frames_.empty() || (next_ms_ != 0 && now_ms < next_ms_)) return false;
        next_ms_ = (next_ms_ != 0 && now_ms - next_ms_ < common::kPlayerSnapshotIntervalMs ? next_ms_ : now_ms) +
                   common::kPlayerSnapshotIntervalMs;
        return true;
    }

    common::protocol::PlayerControlsMsg Build(common::PlayerId id) const {
        return {id, {frames_.begin(), frames_.end()}};
    }

    void Clear() { *this = {}; }

private:
    std::deque<common::protocol::PlayerControlFrame> frames_;
    uint32_t pending_buttons_ = 0;
    uint64_t next_ms_ = 0;
};

} // namespace ivcoop::features::player_sync
