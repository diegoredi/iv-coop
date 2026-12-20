#include "features/mission_sync/mission_sync_service.hpp"

namespace ivcoop::features::mission_sync {
void MissionSyncService::MarkPlayerInMarker(common::PlayerId id) {
    in_marker_.insert(id);
    if (state_ == common::MissionFlowState::FreeRoam) state_ = common::MissionFlowState::WaitingInMarker;
}
void MissionSyncService::ClearMarkers() { in_marker_.clear(); }
bool MissionSyncService::AllPlayersInMarker(uint8_t total_players) const noexcept {
    return total_players > 0 && in_marker_.size() >= total_players;
}
void MissionSyncService::ForceStartByHost() {
    state_ = common::MissionFlowState::InCutscene;
    in_marker_.clear();
}
} // namespace ivcoop::features::mission_sync
