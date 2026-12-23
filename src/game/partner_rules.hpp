#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

// Small decisions about a partner's character. Pure code, unit-tested.
namespace ivcoop::game {

// A player firing out of cover leans out of it. The copy leaves its cover to aim and fire, and goes back a moment
// after the last shot, so it does not duck between two bursts.
class CoverHold {
public:
    static constexpr uint32_t kReturnMs = 700;

    bool StayDown(bool in_cover, bool firing, uint32_t now_ms) {
        if (!in_cover) {
            fired_ = false;
            return false;
        }
        if (firing) {
            fired_ = true;
            last_fired_ms_ = now_ms;
        } else if (fired_ && now_ms - last_fired_ms_ >= kReturnMs) {
            fired_ = false;
        }
        return !fired_;
    }

private:
    bool fired_ = false;
    uint32_t last_fired_ms_ = 0;
};

// Degrees between two headings, 0..180.
inline float HeadingGap(float a, float b) { return std::fabs(std::remainder(a - b, 360.0f)); }

// For the timeline: does the character go where its stick was aimed? Averages over one second.
struct SteeringCheck {
    float off_sum = 0.0f;
    uint32_t off_count = 0;
    float camera_gap = 0.0f; // most the script camera was away from the one the game walks by

    void Moved(float wanted_deg, float dx, float dy) {
        off_sum += HeadingGap(wanted_deg, std::atan2(-dx, dy) * 57.29578f);
        ++off_count;
    }
    void Cameras(float game_deg, float script_deg) { camera_gap = std::max(camera_gap, HeadingGap(game_deg, script_deg)); }
    float AverageOff() const { return off_count ? off_sum / static_cast<float>(off_count) : 0.0f; }
};

} // namespace ivcoop::game
