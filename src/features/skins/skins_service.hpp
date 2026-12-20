#pragma once
#include "common/types.hpp"
#include <string>

namespace ivcoop::features::skins {
class SkinsService {
public:
    void SetLocalSkin(const std::string& model_name);
    const std::string& LocalSkin() const noexcept { return local_skin_; }
private:
    std::string local_skin_;
};
} // namespace ivcoop::features::skins
