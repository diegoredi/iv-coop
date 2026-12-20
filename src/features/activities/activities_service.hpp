#pragma once
#include "common/types.hpp"
#include <string>

namespace ivcoop::features::activities {
class ActivitiesService {
public:
    bool IsSupportedForEpisode(common::Episode ep, const std::string& activity_id) const;
};
} // namespace ivcoop::features::activities
