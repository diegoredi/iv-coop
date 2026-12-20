#include "features/cutscene_sync/cutscene_sync_service.hpp"

namespace ivcoop::features::cutscene_sync {
void CutsceneSyncService::BeginCutscene() { active_ = true; skip_votes_.clear(); }
void CutsceneSyncService::RegisterSkipVote(common::PlayerId id) { if (active_) skip_votes_.insert(id); }
bool CutsceneSyncService::ShouldSkip(uint8_t total_players) const noexcept {
    return active_ && total_players > 0 && skip_votes_.size() >= total_players;
}
void CutsceneSyncService::EndCutscene() { active_ = false; skip_votes_.clear(); }
} // namespace ivcoop::features::cutscene_sync
