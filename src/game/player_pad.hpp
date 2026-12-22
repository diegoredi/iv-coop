#pragma once

#include "game/signatures/ce_1_2_0_59.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>

namespace ivcoop::game {

// One frame of a player's controls: the current value (0..255) of every CPad control.
using PadFrame = std::array<uint8_t, signatures::kPadControlCount>;

inline void ReadPadFrame(const uint8_t* pad, PadFrame& out) {
    for (size_t i = 0; i < out.size(); ++i) {
        out[i] = pad[signatures::kPadControlsOffset + i * signatures::kPadControlStride + signatures::kPadCurrentValue];
    }
}

// Puts `current` in the pad as this frame's values and `previous` as the last frame's (the game tells a
// press from a hold by comparing the two).
inline void WritePadFrame(uint8_t* pad, const PadFrame& current, const PadFrame& previous) {
    for (size_t i = 0; i < current.size(); ++i) {
        auto* control = pad + signatures::kPadControlsOffset + i * signatures::kPadControlStride;
        control[signatures::kPadCurrentValue] = current[i];
        control[signatures::kPadPreviousValue] = previous[i];
    }
}

// Frames (pads, or pads with where they were pressed) played back after a fixed delay, one per game frame, in order, so a one-frame tap is
// never skipped. A backlog (a slow frame, a burst) is trimmed to the newest few frames. It is the
// shape of network input as well: frames from the sender, played back in order.
template <typename Frame>
class DelayedStream {
public:
    explicit DelayedStream(uint32_t delay_ms) : delay_ms_(delay_ms) {}

    void Push(uint32_t now_ms, const Frame& frame) {
        frames_.push_back({now_ms, frame});
        while (frames_.size() > kMaxFrames) frames_.pop_front();
    }

    // The next frame due at now_ms, if any.
    std::optional<Frame> Next(uint32_t now_ms) {
        size_t due = 0;
        for (const auto& entry : frames_) {
            if (now_ms - entry.ms < delay_ms_) break;
            ++due;
        }
        if (due == 0) return std::nullopt;
        while (due > kMaxBacklog) {
            frames_.pop_front();
            --due;
        }
        const Frame frame = frames_.front().frame;
        frames_.pop_front();
        return frame;
    }

    void Clear() { frames_.clear(); }
    size_t Size() const noexcept { return frames_.size(); }

private:
    static constexpr size_t kMaxFrames = 1024; // ~4 s at 240 FPS
    static constexpr size_t kMaxBacklog = 4;
    struct Entry {
        uint32_t ms;
        Frame frame;
    };
    uint32_t delay_ms_;
    std::deque<Entry> frames_;
};
using DelayedPadStream = DelayedStream<PadFrame>;

} // namespace ivcoop::game
