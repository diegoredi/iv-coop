#pragma once
#include "common/types.hpp"
#include <unordered_set>

namespace ivcoop::features::mission_sync {
class MissionSyncService {
public:
    void SetState(common::MissionFlowState state) noexcept { state_ = state; }
    common::MissionFlowState State() const noexcept { return state_; }
    void MarkPlayerInMarker(common::PlayerId id);
    void ClearMarkers();
    bool AllPlayersInMarker(uint8_t total_players) const noexcept;
    void ForceStartByHost();
private:
    common::MissionFlowState state_ = common::MissionFlowState::FreeRoam;
    std::unordered_set<common::PlayerId> in_marker_;
};
} // namespace ivcoop::features::mission_sync
