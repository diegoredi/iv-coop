#pragma once

#include "common/protocol/messages.hpp"
#include "common/types.hpp"
#include "net/snapshot_buffer.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace ivcoop::features::player_sync {

struct RemotePlayerState {
    common::PlayerId player_id = 0;
    bool active = false;
    bool spawned = false;
    std::string skin_model = "player";
    common::Vec3 position{};
    common::Vec3 velocity{};
    float heading_rad = 0.0f;
    float pitch_rad = 0.0f;
    float health = 200.0f;
    float armor = 0.0f;
    uint32_t weapon_id = 0;
    uint16_t anim_flags = common::protocol::PlayerAnimFlag::None;
    common::EntityNetId cinematic_vehicle = 0;
    common::EntityNetId vehicle_net_id = 0;
    int8_t seat_index = -1;
    uint64_t last_rx_ms = 0;
    net::RemoteClock clock;
    net::SnapshotBuffer buffer{32, 150};
};

class PlayerSyncService {
public:
    void Tick(float dt_sec);
    void UpdateInterpolation(uint64_t now_ms, uint64_t interp_delay_ms = common::kDefaultInterpolationDelayMs);

    void ApplyRemoteSnapshot(const common::protocol::PlayerSnapshotMsg& msg, uint64_t receive_time_ms);
    // True when a spawned copy now wears the wrong skin: the caller despawns it, and it is spawned again.
    bool SetRemoteSkin(common::PlayerId id, const std::string& skin_model);
    void MarkSpawned(common::PlayerId id, bool spawned);
    void RemovePlayer(common::PlayerId id);
    void ClearAll();

    std::optional<RemotePlayerState> GetRemotePlayer(common::PlayerId id) const;
    const RemotePlayerState* FindRemotePlayer(common::PlayerId id) const noexcept;
    std::vector<common::PlayerId> ActiveRemotePlayerIds() const;

    bool ShouldSendLocalSnapshot(uint64_t now_ms, uint32_t interval_ms = common::kPlayerSnapshotIntervalMs);
    bool ShouldApplyDamage(bool friendly_fire_enabled, bool source_is_player, bool is_remote_event) const noexcept;
    void RequestRevive(common::PlayerId id);

private:
    std::unordered_map<common::PlayerId, RemotePlayerState> remote_players_;
    std::optional<uint64_t> next_local_send_ms_;
};

} // namespace ivcoop::features::player_sync
