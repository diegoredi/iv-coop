#include "features/session/session_service.hpp"

#include "common/protocol/invite_code.hpp"

namespace ivcoop::features::session {

common::PlayerColor SessionService::ColorForSlot(common::PlayerId player_id) noexcept {
    switch (player_id) {
        case 0: return {66, 165, 245, 255};  // Host: blue
        case 1: return {102, 187, 106, 255}; // P2: green
        case 2: return {255, 167, 38, 255};  // P3: amber
        case 3: return {239, 83, 80, 255};   // P4: red
        default: return {220, 220, 220, 255};
    }
}

bool SessionService::ValidatePeerHandshake(
    const HandshakeInfo& local,
    const HandshakeInfo& remote,
    std::string& out_error_key
) const {
    if (local.protocol_version != remote.protocol_version || local.game_version != remote.game_version) {
        out_error_key = "error.version_mismatch";
        return false;
    }
    if (common::EpisodeCode(local.episode) == "unknown" || local.episode != remote.episode) {
        out_error_key = "error.episode_mismatch";
        return false;
    }
    return true;
}

void SessionService::StartHost(
    const HandshakeInfo& local_info,
    const std::string& host_name,
    const std::string& host_skin,
    const std::array<uint8_t, 4>& advertise_ipv4,
    uint16_t port,
    uint32_t session_token
) {
    slots_ = {};
    local_info_ = local_info;
    local_player_id_ = 0;
    session_token_ = session_token;
    last_error_key_.clear();
    state_ = ConnectionState::Hosting;

    PlayerSlot& host = slots_[0];
    host.occupied = true;
    host.is_host = true;
    host.player_id = 0;
    host.peer_id = 0;
    host.name = host_name.empty() ? "Host" : host_name;
    host.skin_model = host_skin.empty() ? "player" : host_skin;
    host.color = ColorForSlot(0);
    host.ping_ms = 0;

    common::protocol::InviteEndpoint ep;
    ep.ipv4 = advertise_ipv4;
    ep.port = port;
    ep.session_token = session_token;
    invite_code_ = common::protocol::EncodeInviteCode(ep);
}

void SessionService::BeginClientConnecting(const HandshakeInfo& local_info, uint32_t expected_token) {
    slots_ = {};
    local_info_ = local_info;
    session_token_ = expected_token;
    local_player_id_ = 0;
    invite_code_.clear();
    last_error_key_.clear();
    state_ = ConnectionState::Connecting;
}

void SessionService::ApplyHandshakeResponse(const common::protocol::HandshakeResponseMsg& resp) {
    if (!resp.accepted) {
        state_ = ConnectionState::Rejected;
        last_error_key_ = resp.error_key.empty() ? "error.connection_failed" : resp.error_key;
        return;
    }
    const HandshakeInfo remote{resp.host_protocol_version, resp.host_episode, resp.host_game_version};
    if (!ValidatePeerHandshake(local_info_, remote, last_error_key_) ||
        resp.assigned_player_id == 0 || resp.assigned_player_id >= common::kMaxPlayers) {
        state_ = ConnectionState::Rejected;
        if (last_error_key_.empty()) last_error_key_ = "error.connection_failed";
        return;
    }
    local_player_id_ = resp.assigned_player_id;
    rules_ = resp.rules;
    last_error_key_.clear();
    state_ = ConnectionState::Connected;
}

void SessionService::ApplyRoster(const common::protocol::PlayerRosterMsg& roster) {
    slots_ = {};
    for (const auto& entry : roster.players) {
        if (entry.player_id >= common::kMaxPlayers) continue;
        PlayerSlot& slot = slots_[entry.player_id];
        slot.occupied = entry.connected;
        slot.is_host = entry.is_host;
        slot.player_id = entry.player_id;
        slot.peer_id = entry.player_id;
        slot.name = entry.name;
        slot.skin_model = entry.skin_model;
        slot.color = entry.color;
        slot.ping_ms = entry.ping_ms;
    }
}

bool SessionService::SetPlayerSkin(common::PlayerId player_id, const std::string& skin_model) {
    if (player_id >= common::kMaxPlayers || skin_model.empty() || skin_model.size() > 64) return false;
    PlayerSlot& slot = slots_[player_id];
    if (!slot.occupied || slot.skin_model == skin_model) return false;
    slot.skin_model = skin_model;
    return true;
}

void SessionService::SetInviteEndpoint(const std::array<uint8_t, 4>& ipv4, uint16_t port) {
    if (state_ != ConnectionState::Hosting) return;
    common::protocol::InviteEndpoint ep;
    ep.ipv4 = ipv4;
    ep.port = port;
    ep.session_token = session_token_;
    invite_code_ = common::protocol::EncodeInviteCode(ep);
}

void SessionService::SetDisconnected(const std::string& error_key) {
    slots_ = {};
    invite_code_.clear();
    last_error_key_ = error_key;
    state_ = ConnectionState::Disconnected;
}

common::protocol::HandshakeResponseMsg SessionService::HandleHandshakeRequest(
    uint8_t peer_id,
    const common::protocol::HandshakeRequestMsg& req
) {
    common::protocol::HandshakeResponseMsg resp;
    resp.host_episode = local_info_.episode;
    resp.host_protocol_version = local_info_.protocol_version;
    resp.host_game_version = local_info_.game_version;
    resp.rules = rules_;

    if (session_token_ != 0 && req.session_token != session_token_) {
        resp.accepted = false;
        resp.error_key = "error.invalid_token";
        return resp;
    }

    const HandshakeInfo remote_info{req.protocol_version, req.episode, req.game_version};
    std::string err;
    if (!ValidatePeerHandshake(local_info_, remote_info, err)) {
        resp.accepted = false;
        resp.error_key = err;
        return resp;
    }

    // Check if peer already occupies a slot (idempotent reconnect).
    for (size_t i = 1; i < slots_.size(); ++i) {
        if (slots_[i].occupied && slots_[i].peer_id == peer_id) {
            slots_[i].name = req.player_name.empty() ? ("Player " + std::to_string(i + 1)) : req.player_name;
            slots_[i].skin_model = req.skin_model.empty() ? "player" : req.skin_model;
            resp.accepted = true;
            resp.assigned_player_id = static_cast<common::PlayerId>(i);
            return resp;
        }
    }

    // Allocate first free remote slot (1..3).
    for (size_t i = 1; i < slots_.size(); ++i) {
        if (!slots_[i].occupied) {
            slots_[i].occupied = true;
            slots_[i].is_host = false;
            slots_[i].player_id = static_cast<common::PlayerId>(i);
            slots_[i].peer_id = peer_id;
            slots_[i].name = req.player_name.empty() ? ("Player " + std::to_string(i + 1)) : req.player_name;
            slots_[i].skin_model = req.skin_model.empty() ? "player" : req.skin_model;
            slots_[i].color = ColorForSlot(static_cast<common::PlayerId>(i));
            slots_[i].ping_ms = 0;

            resp.accepted = true;
            resp.assigned_player_id = static_cast<common::PlayerId>(i);
            return resp;
        }
    }

    resp.accepted = false;
    resp.error_key = "error.session_full";
    return resp;
}

std::optional<common::PlayerId> SessionService::HandlePeerDisconnected(uint8_t peer_id) {
    for (size_t i = 1; i < slots_.size(); ++i) {
        if (slots_[i].occupied && slots_[i].peer_id == peer_id) {
            const common::PlayerId id = slots_[i].player_id;
            slots_[i] = {};
            return id;
        }
    }
    return std::nullopt;
}

void SessionService::UpdatePeerPing(uint8_t peer_id, uint32_t ping_ms) {
    for (size_t i = 1; i < slots_.size(); ++i) {
        if (slots_[i].occupied && slots_[i].peer_id == peer_id) {
            slots_[i].ping_ms = ping_ms;
            return;
        }
    }
}

common::protocol::PlayerRosterMsg SessionService::BuildRoster() const {
    common::protocol::PlayerRosterMsg msg;
    msg.players.reserve(common::kMaxPlayers);
    for (const auto& s : slots_) {
        if (!s.occupied) continue;
        common::protocol::PlayerRosterEntry entry;
        entry.player_id = s.player_id;
        entry.is_host = s.is_host;
        entry.connected = s.occupied;
        entry.name = s.name;
        entry.skin_model = s.skin_model;
        entry.color = s.color;
        entry.ping_ms = s.ping_ms;
        msg.players.push_back(std::move(entry));
    }
    return msg;
}

std::optional<PlayerSlot> SessionService::GetSlotByPeer(uint8_t peer_id) const {
    for (const auto& s : slots_) {
        if (s.occupied && s.peer_id == peer_id) return s;
    }
    return std::nullopt;
}

std::optional<PlayerSlot> SessionService::GetSlotByPlayerId(common::PlayerId player_id) const {
    if (player_id >= slots_.size()) return std::nullopt;
    if (!slots_[player_id].occupied) return std::nullopt;
    return slots_[player_id];
}

uint8_t SessionService::ConnectedPlayerCount() const noexcept {
    uint8_t count = 0;
    for (const auto& s : slots_) {
        if (s.occupied) ++count;
    }
    return count;
}

} // namespace ivcoop::features::session
