#include "features/activities/activities_service.hpp"

namespace ivcoop::features::activities {
bool ActivitiesService::IsSupportedForEpisode(common::Episode ep, const std::string& activity_id) const {
    if (activity_id == "bowling") return ep == common::Episode::IV;
    if (activity_id == "gang_wars" || activity_id == "arm_wrestling") return ep == common::Episode::TLAD;
    if (activity_id == "base_jumping" || activity_id == "drug_wars" || activity_id == "cage_fighting") {
        return ep == common::Episode::TBoGT;
    }
    return ep != common::Episode::Unknown;
}
} // namespace ivcoop::features::activities
