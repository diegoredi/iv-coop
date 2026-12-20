#pragma once
#include "common/types.hpp"

namespace ivcoop::features::comms {
class CommsService {
public:
    float ComputeProximityGain(const common::Vec3& listener, int listener_interior,
                               const common::Vec3& speaker, int speaker_interior,
                               float max_distance = common::kVoiceProximityMeters) const noexcept;
};
} // namespace ivcoop::features::comms
