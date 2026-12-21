#pragma once

#include "common/protocol/messages.hpp"
#include "common/types.hpp"
#include "net/snapshot_buffer.hpp"

#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>

namespace ivcoop::features::world_sync {

// Client side of the host world mirror. Reliable rosters own entity lifetimes; periodic pose
// batches update motion on the host's clock and can be lost without deleting actors.
class WorldSyncService {
public:
    void ApplyBatch(const common::protocol::WorldEntityBatchMsg& batch, uint64_t receive_time_ms);
    std::vector<uint16_t> ApplyRoster(const common::protocol::WorldRosterMsg& roster);
    void UpdateInterpolation(uint64_t now_ms, uint64_t interp_delay_ms = common::kDefaultInterpolationDelayMs);
    void Clear();
    void Discard(uint16_t id) { entities_.erase(id); }
    // Interpolated states, vehicles first (peds may sit in them).
    std::vector<common::protocol::WorldEntityState> Current() const;
    bool HasRoster() const noexcept { return roster_timestamp_ms_.has_value(); }
    size_t Size() const noexcept { return entities_.size(); }

    // Host side: the entities a client at `focus` should see (closest first, at most `max`),
    // plus the vehicles their peds sit in.
    static std::vector<common::protocol::WorldEntityState> SelectFor(
        const std::vector<common::protocol::WorldEntityState>& all, const common::Vec3& focus, float radius, size_t max);

    void Tick(float) {}
    void ApplyGlobalCheatPolicy(bool) {}

private:
    struct Entity {
        common::protocol::WorldEntityState state;  // latest flags/model/seat + interpolated motion
        // Shown at the present (sa-coop): batches come ~20x/s; up to 350 ms of dead reckoning covers lost ones.
        net::SnapshotBuffer ped_buffer{16, 350};
        net::VehicleSnapshotBuffer vehicle_buffer{16, 350};
    };
    std::unordered_map<uint16_t, Entity> entities_;
    net::RemoteClock clock_;
    std::optional<uint64_t> roster_timestamp_ms_;
    std::vector<uint16_t> roster_ids_;
};

} // namespace ivcoop::features::world_sync
