#pragma once

#include "common/protocol/messages.hpp"
#include "common/types.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>

namespace ivcoop::features::session {

enum class ConnectionState : uint8_t {
    Disconnected = 0,
    Hosting = 1,
    Connecting = 2,
    Handshaking = 3,
    Connected = 4,
    Rejected = 5
};

struct HandshakeInfo {
    uint16_t protocol_version = common::kProtocolVersion;
    common::Episode episode = common::Episode::Unknown;
    std::string game_version = "1.2.0.59";
};

struct PlayerSlot {
    bool occupied = false;
    bool is_host = false;
    common::PlayerId player_id = 0;
    uint8_t peer_id = 0; // 0 for host itself, 1..3 for remote peers on host
    std::string name;
    std::string skin_model = "player";
    common::PlayerColor color{};
    uint32_t ping_ms = 0;
};

class SessionService {
public:
    bool ValidatePeerHandshake(const HandshakeInfo& local, const HandshakeInfo& remote, std::string& out_error_key) const;

    void StartHost(
        const HandshakeInfo& local_info,
        const std::string& host_name,
        const std::string& host_skin,
        const std::array<uint8_t, 4>& advertise_ipv4,
        uint16_t port,
        uint32_t session_token
    );
    void BeginClientConnecting(const HandshakeInfo& local_info, uint32_t expected_token);
    void BeginHandshaking() noexcept { state_ = ConnectionState::Handshaking; }
    void ApplyHandshakeResponse(const common::protocol::HandshakeResponseMsg& resp);
    void ApplyRoster(const common::protocol::PlayerRosterMsg& roster);
    void SetDisconnected(const std::string& error_key = {});
    // Host only: re-point the invite code (e.g. to the relay) or clear it while it is not known yet.
    void SetInviteEndpoint(const std::array<uint8_t, 4>& ipv4, uint16_t port);
    void ClearInviteCode() { invite_code_.clear(); }

    common::protocol::HandshakeResponseMsg HandleHandshakeRequest(
        uint8_t peer_id,
        const common::protocol::HandshakeRequestMsg& req
    );
    std::optional<common::PlayerId> HandlePeerDisconnected(uint8_t peer_id);

    void UpdatePeerPing(uint8_t peer_id, uint32_t ping_ms);
    common::protocol::PlayerRosterMsg BuildRoster() const;

    std::optional<PlayerSlot> GetSlotByPeer(uint8_t peer_id) const;
    std::optional<PlayerSlot> GetSlotByPlayerId(common::PlayerId player_id) const;
    // Host: a player's skin changed (already validated); false if the slot is empty or nothing changed.
    bool SetPlayerSkin(common::PlayerId player_id, const std::string& skin_model);
    uint8_t ConnectedPlayerCount() const noexcept;

    ConnectionState State() const noexcept { return state_; }
    common::PlayerId LocalPlayerId() const noexcept { return local_player_id_; }
    const HandshakeInfo& LocalInfo() const noexcept { return local_info_; }
    uint32_t SessionToken() const noexcept { return session_token_; }
    const std::string& InviteCode() const noexcept { return invite_code_; }
    const std::string& LastErrorKey() const noexcept { return last_error_key_; }

    common::SessionRules& Rules() noexcept { return rules_; }
    const common::SessionRules& Rules() const noexcept { return rules_; }

    static common::PlayerColor ColorForSlot(common::PlayerId player_id) noexcept;

private:
    ConnectionState state_ = ConnectionState::Disconnected;
    HandshakeInfo local_info_{};
    common::PlayerId local_player_id_ = 0;
    uint32_t session_token_ = 0;
    std::string invite_code_;
    std::string last_error_key_;
    common::SessionRules rules_{};
    std::array<PlayerSlot, common::kMaxPlayers> slots_{};
};

} // namespace ivcoop::features::session
