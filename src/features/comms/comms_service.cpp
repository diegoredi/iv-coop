#include "features/comms/comms_service.hpp"
#include <cmath>

namespace ivcoop::features::comms {
float CommsService::ComputeProximityGain(const common::Vec3& listener, int listener_interior,
                                         const common::Vec3& speaker, int speaker_interior,
                                         float max_distance) const noexcept {
    if (listener_interior != speaker_interior) return 0.0f; // Isolated across interiors
    if (max_distance <= 0.0f) return 0.0f;
    const float dx = speaker.x - listener.x;
    const float dy = speaker.y - listener.y;
    const float dz = speaker.z - listener.z;
    const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (dist >= max_distance) return 0.0f;
    return 1.0f - (dist / max_distance);
}
} // namespace ivcoop::features::comms
