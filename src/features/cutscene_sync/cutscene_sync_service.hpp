#pragma once
#include "common/types.hpp"
#include <unordered_set>

namespace ivcoop::features::cutscene_sync {
class CutsceneSyncService {
public:
    void BeginCutscene();
    void RegisterSkipVote(common::PlayerId id);
    bool ShouldSkip(uint8_t total_players) const noexcept;
    uint8_t VoteCount() const noexcept { return static_cast<uint8_t>(skip_votes_.size()); }
    void EndCutscene();
private:
    bool active_ = false;
    std::unordered_set<common::PlayerId> skip_votes_;
};
} // namespace ivcoop::features::cutscene_sync
