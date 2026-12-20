#pragma once
#include "common/types.hpp"
#include <string>

namespace ivcoop::features::animations {
class AnimationsService {
public:
    void RequestSoloAnimation(const std::string& dict, const std::string& anim, const std::string& prop = "");
    void RequestDualAnimation(common::PlayerId target, const std::string& interaction_id);
};
} // namespace ivcoop::features::animations
