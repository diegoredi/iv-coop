#include "features/player_sync/player_sync_service.hpp"

#include <algorithm>

namespace ivcoop::features::player_sync {

void PlayerSyncService::Tick(float /*dt_sec*/) {}

void PlayerSyncService::UpdateInterpolation(uint64_t now_ms, uint64_t interp_delay_ms) {
    const uint64_t render_time_ms = now_ms > interp_delay_ms ? (now_ms - interp_delay_ms) : 0;
    for (auto& [id, p] : remote_players_) {
        if (!p.active) continue;
        const auto sample = p.buffer.Sample(render_time_ms);
        if (!sample.has_value()) continue;
        p.position = sample->position;
        p.velocity = sample->velocity;
        p.heading_rad = sample->heading_rad;
        p.pitch_rad = sample->pitch_rad;
        p.anim_flags = sample->anim_flags;
        p.cinematic_vehicle = sample->cinematic_vehicle;
        if (sample->extrapolation_exhausted) {
            namespace PlayerAnimFlag = common::protocol::PlayerAnimFlag;
            p.anim_flags &= ~(PlayerAnimFlag::Moving | PlayerAnimFlag::Sprinting);
            if (now_ms > p.last_rx_ms + 600) p.anim_flags &= ~(PlayerAnimFlag::Aiming | PlayerAnimFlag::Shooting);
        }
    }
}

void PlayerSyncService::ApplyRemoteSnapshot(const common::protocol::PlayerSnapshotMsg& msg, uint64_t receive_time_ms) {
    if (msg.player_id >= common::kMaxPlayers) {
        return;
    }
    RemotePlayerState& p = remote_players_[msg.player_id];
    p.player_id = msg.player_id;
    p.active = true;
    p.health = msg.health;
    p.armor = msg.armor;
    p.weapon_id = msg.weapon_id;
    p.vehicle_net_id = msg.vehicle_net_id;
    p.seat_index = msg.seat_index;
    // Sender timestamps (mapped to our clock) keep the sender's cadence; arrival jitter is dropped.
    if (p.buffer.Size() == 0) p.clock.Reset();
    p.last_rx_ms = p.clock.ToLocal(msg.timestamp_ms, receive_time_ms);

    net::MotionSnapshot sample;
    sample.timestamp_ms = p.last_rx_ms;
    sample.position = msg.position;
    sample.velocity = msg.velocity;
    sample.heading_rad = msg.heading_rad;
    sample.pitch_rad = msg.pitch_rad;
    sample.anim_flags = msg.anim_flags;
    if (msg.seat_index == 0 && (msg.anim_flags & common::protocol::PlayerAnimFlag::VehicleCinematic)) {
        sample.cinematic_vehicle = msg.vehicle_net_id;
    }
    p.buffer.Push(sample);

    if (p.buffer.Size() == 1) {
        p.position = msg.position;
        p.velocity = msg.velocity;
        p.heading_rad = msg.heading_rad;
        p.pitch_rad = msg.pitch_rad;
        p.anim_flags = msg.anim_flags;
        p.cinematic_vehicle = sample.cinematic_vehicle;
    }
}

bool PlayerSyncService::SetRemoteSkin(common::PlayerId id, const std::string& skin_model) {
    if (id >= common::kMaxPlayers || skin_model.empty()) return false;
    RemotePlayerState& p = remote_players_[id];
    p.player_id = id;
    if (p.skin_model == skin_model) return false;
    const bool respawn = p.spawned; // a copy already in the game wears the old skin: spawn it again
    p.skin_model = skin_model;
    if (respawn) p.spawned = false;
    return respawn;
}

void PlayerSyncService::MarkSpawned(common::PlayerId id, bool spawned) {
    auto it = remote_players_.find(id);
    if (it != remote_players_.end()) {
        it->second.spawned = spawned;
    }
}

void PlayerSyncService::RemovePlayer(common::PlayerId id) {
    remote_players_.erase(id);
}

void PlayerSyncService::ClearAll() {
    remote_players_.clear();
    next_local_send_ms_.reset();
}

std::optional<RemotePlayerState> PlayerSyncService::GetRemotePlayer(common::PlayerId id) const {
    if (const auto* state = FindRemotePlayer(id)) return *state;
    return std::nullopt;
}

const RemotePlayerState* PlayerSyncService::FindRemotePlayer(common::PlayerId id) const noexcept {
    const auto it = remote_players_.find(id);
    return it == remote_players_.end() ? nullptr : &it->second;
}

std::vector<common::PlayerId> PlayerSyncService::ActiveRemotePlayerIds() const {
    std::vector<common::PlayerId> ids;
    ids.reserve(remote_players_.size());
    for (const auto& [id, p] : remote_players_) {
        if (p.active) ids.push_back(id);
    }
    return ids;
}

bool PlayerSyncService::ShouldSendLocalSnapshot(uint64_t now_ms, uint32_t interval_ms) {
    if (next_local_send_ms_ && now_ms < *next_local_send_ms_) return false;
    // Keep the cadence between frames. After a long pause send once and restart the schedule.
    const auto due = next_local_send_ms_.value_or(now_ms);
    next_local_send_ms_ = (now_ms - due >= interval_ms ? now_ms : due) + interval_ms;
    return true;
}

bool PlayerSyncService::ShouldApplyDamage(bool friendly_fire_enabled, bool source_is_player, bool is_remote_event) const noexcept {
    if (is_remote_event) return false; // Prevent damage echo loops
    if (source_is_player && !friendly_fire_enabled) return false;
    return true;
}

void PlayerSyncService::RequestRevive(common::PlayerId /*id*/) {}

} // namespace ivcoop::features::player_sync
