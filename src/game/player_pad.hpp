#pragma once

#include "game/signatures/ce_1_2_0_59.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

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

} // namespace ivcoop::game
