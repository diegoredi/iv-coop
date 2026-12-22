#pragma once

#include "common/types.hpp"
#include "features/player_sync/control_history.hpp"
#include "features/player_sync/player_sync_service.hpp"
#include "features/session/session_service.hpp"
#include "features/vehicle_sync/vehicle_sync_service.hpp"
#include "features/world_sync/world_sync_service.hpp"
#include "features/mission_sync/mission_sync_service.hpp"
#include "features/cutscene_sync/cutscene_sync_service.hpp"
#include "game/episode_guard.hpp"
#include "game/game_bridge.hpp"
#include "game/main_thread_queue.hpp"
#include "net/lan_discovery.hpp"
#include "net/steam/steam_link.hpp"
#include "net/transport.hpp"
#include "ui/overlay_manager.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace ivcoop::client {

class CoopRuntime {
public:
    CoopRuntime();

    void Initialize(std::shared_ptr<game::IGameBridge> bridge = nullptr);
    void TickMainThread();
    // Second-by-second timeline (ivcoop-timeline.log, when open): one block per second with the session
    // (players, ping, snapshots received) and what the game bridge saw. Called every game frame.
    void TickTimeline();
    void TickTimeline(uint64_t now_ms);
    void Shutdown();

    bool HostSession(
        const std::string& host_name,
        const std::array<uint8_t, 4>& advertise_ipv4 = {127, 0, 0, 1},
        uint16_t port = common::kDefaultPort,
        uint32_t session_token = 0
    );
    // An empty skin keeps the one chosen in the F4 menu.
    bool JoinByInviteCode(const std::string& invite_code, const std::string& player_name, const std::string& skin_model = {});
    bool JoinDirect(const std::string& host_ip, uint16_t port, uint32_t session_token, const std::string& player_name, const std::string& skin_model = {});
    // F4 menu: choose the local player's skin (a name from the episode's skins). Worn at once, in a session
    // or not, and shown on the partners' screens; PLAYER brings the protagonist back.
    bool ChooseSkin(const std::string& model);
    const std::string& LocalSkin() const noexcept { return local_skin_model_; }
    bool CanReconnect() const noexcept;
    // Steam way: the game's Steam session (dllmain sets it when there is one). A hosted session gets a private
    // Steam lobby; InviteSteamFriends opens Steam's invite dialog for it ("" = opened, else a feedback key). An
    // invite accepted in Steam comes back from TakeSteamJoin, to be joined with JoinThroughSteam.
    void SetSteamLink(std::shared_ptr<net::steam::SteamLink> link) { steam_ = std::move(link); }
    std::string InviteSteamFriends();
    std::optional<net::steam::SteamJoin> TakeSteamJoin();
    bool JoinThroughSteam(const net::steam::SteamJoin& join, const std::string& player_name);
    bool ReconnectLastSession();
    bool StartLanDiscovery() { return lan_discovery_.OpenListener(); }
    void StopLanDiscovery() { lan_discovery_.Close(); }
    std::vector<net::LanServerBeacon> PollLanSessions() { return lan_discovery_.PollBeacons(); }
    void Disconnect();

    // Optional IV-COOP UDP relay used when hosting, so friends can join without any port
    // forwarding or firewall rule on the host. Empty host disables it (direct hosting).
    void SetRelayEndpoint(std::string host, uint16_t control_port);
    net::RelayStatus RelayStatus() const noexcept { return relay_status_; }

    // Host only: flip the session's friendly-fire rule and send it to everyone.
    bool ToggleFriendlyFire();
    bool ToggleAutoRevive();
    bool ToggleBlockCheats();
    // Local experiment: draw partners as real player peds (CREATE_PLAYER) instead of NPC peds.
    // Prototype test player (works with or without a session). False when it could not be switched on.
    bool ToggleTestPlayer();
    // Enter-vehicle key pressed: ride along in a nearby car another player is driving.
    bool TryEnterPartnerVehicle();

    // Phase 3 (Y key): during the host's cutscene, vote to skip it (skips when everyone voted);
    // host during a mission (no cutscene): bring the partners next to the host.
    bool OnMissionKey();
    // Mission line for the HUD while the host is in a mission or cutscene.
    struct MissionHud {
        std::string message_key; // status.mission_* locale key
        std::string mission;
        uint8_t votes = 0;
        uint8_t players = 1;
        int32_t amount = 0; // mission reward ($) for status.mission_reward*
    };
    std::optional<MissionHud> ActiveMissionHud() const;
    const common::protocol::MissionStateMsg& HostMission() const noexcept { return host_mission_; }

    // On-screen notice (e.g. "Roman used a cheat"), shown for a few seconds.
    struct Notice {
        std::string player_name;
        std::string message_key;
    };
    std::optional<Notice> ActiveNotice() const;
    // Client: showing only the population authorized by the host for its area.
    bool IsMirroringHostWorld() const noexcept { return world_mirror_on_; }

    void NotifyLocalVehicleOccupancy(
        common::EntityNetId vehicle_net_id,
        const std::string& model_name,
        int8_t seat_index,
        common::protocol::VehicleOccupancyAction action
    );

    const features::session::SessionService& Session() const noexcept { return session_; }
    const features::player_sync::PlayerSyncService& Players() const noexcept { return player_sync_; }
    const features::vehicle_sync::VehicleSyncService& Vehicles() const noexcept { return vehicle_sync_; }
    const ui::OverlayManager& Overlay() const noexcept { return overlay_; }
    uint16_t BoundPort() const noexcept { return transport_.BoundPort(); }

private:
    struct JoinTarget {
        std::string host_ip;
        uint16_t port;
        uint32_t session_token;
        std::string player_name;
        std::string skin_model;
        uint64_t steam_host = 0; // joined through Steam: the host's Steam id
    };
    bool StartJoin(JoinTarget target);
    std::shared_ptr<net::steam::SteamLink> steam_;

    void BindTransportCallbacks();
    void HandlePeerEventOnMainThread(const net::PeerEvent& ev);
    void HandlePacketOnMainThread(const net::RawPacket& pkt, uint64_t receive_time_ms);
    void HandleVehicleOccupancy(const common::protocol::VehicleOccupancyEventMsg& event, const net::RawPacket& packet);
    void LeaveRejectedVehicleSeat(common::EntityNetId vehicle, int8_t seat);
    void SyncLocalVehicle(uint64_t now_ms);
    void PruneEmptyVehicles();
    void SendToSession(common::protocol::NetChannel channel, const std::vector<uint8_t>& bytes, uint8_t exclude_peer = 0);
    void BroadcastParkedPose(const std::optional<std::pair<common::EntityNetId, int8_t>>& previous_seat);
    void BroadcastRoster();
    void SyncOverlayState();

    static uint64_t SteadyNowMs();
    static uint32_t GenerateSessionToken();

    std::shared_ptr<game::IGameBridge> bridge_;
    game::EpisodeGuard episode_guard_;
    game::MainThreadQueue main_queue_;
    net::Transport transport_;
    net::LanDiscovery lan_discovery_;

    features::session::SessionService session_;
    features::player_sync::PlayerSyncService player_sync_;
    features::player_sync::ControlHistory local_controls_; // to send: drives our character in the partners' games
    features::vehicle_sync::VehicleSyncService vehicle_sync_;
    ui::OverlayManager overlay_;

    std::string local_player_name_ = "Player";
    std::string local_skin_model_ = "player";
    uint64_t last_lan_beacon_ms_ = 0;
    uint64_t last_roster_sync_ms_ = 0;
    uint64_t last_environment_sync_ms_ = 0;
    uint64_t timeline_start_ms_ = 0;
    uint64_t timeline_next_ms_ = 0;
    uint64_t timeline_last_ms_ = 0;
    uint64_t timeline_stall_ms_ = 0;
    std::array<uint32_t, common::kMaxPlayers> timeline_player_snapshots_{};
    uint32_t timeline_vehicle_snapshots_ = 0;
    bool environment_applied_ = false;
    std::optional<common::protocol::SpawnPointMsg> pending_spawn_;
    bool spawn_handled_ = false;
    uint64_t join_deadline_ms_ = 0;
    std::optional<JoinTarget> pending_join_;
    std::optional<JoinTarget> last_join_;
    std::array<uint64_t, net::Transport::kPeerSlotCount> peer_handshake_deadlines_{};
    std::array<uint64_t, net::Transport::kPeerSlotCount> peer_connections_{};
    std::array<bool, net::Transport::kPeerSlotCount> peer_rejected_{};
    std::optional<std::pair<common::EntityNetId, int8_t>> rejected_vehicle_seat_;
    std::string relay_host_;
    uint16_t relay_port_ = 0;
    net::RelayStatus relay_status_ = net::RelayStatus::Disabled;
    std::array<uint8_t, 4> direct_invite_ipv4_{};
    uint64_t next_relay_check_ms_ = 0;
    void UpdateRelayInvite(uint64_t now_ms);
    void SendDamageDealt(common::PlayerId target, uint32_t amount, uint32_t weapon);
    void BroadcastRules();
    // Point ~2 m beside the nearest partner who is still up (and their heading), if any.
    std::optional<std::pair<common::Vec3, float>> ReviveAnchor() const;
    void TickRevive(uint64_t now_ms);
    void TickWanted(uint64_t now_ms);
    void TickWorldMirror(uint64_t now_ms);
    void TickCheats(uint64_t now_ms);
    void TickMission(uint64_t now_ms);
    // Explosions: send the ones we caused (host: any in its world near the players) and reproduce others'.
    void TickExplosions(uint64_t now_ms);
    void BroadcastMission();
    features::mission_sync::MissionSyncService mission_;
    features::cutscene_sync::CutsceneSyncService cutscene_;
    common::protocol::MissionStateMsg host_mission_; // host: what we broadcast; client: last from the host
    uint64_t next_mission_check_ms_ = 0;
    uint64_t last_mission_broadcast_ms_ = 0;
    uint64_t last_mission_pull_ms_ = 0;
    bool voted_this_cutscene_ = false;
    // Mission start/end bookkeeping (host): cash when the mission started, the automatic
    // "come to me" once the mission is playable, and the last reward (both sides, for the HUD).
    std::optional<int32_t> mission_start_money_;
    bool auto_pull_done_ = false;
    uint64_t auto_pull_due_ms_ = 0;
    // Host scripted scenes (player controls off during a mission): treated like a cutscene.
    uint64_t control_off_since_ms_ = 0;
    uint64_t control_on_since_ms_ = 0;
    bool host_scene_ = false;
    common::protocol::MissionRewardMsg last_reward_;
    uint64_t reward_hud_until_ms_ = 0;
    bool cutscene_mode_ = false; // partners hidden / client protected for the host's cutscene
    bool PullPartnersToHost(uint64_t now_ms);
    void SetCutsceneMode(bool host_in_cutscene);
    void OnHostMissionTransition(common::MissionFlowState previous, common::MissionFlowState state, uint64_t now_ms);
    // Crash breadcrumbs: logs a step the first time it runs in a session (the log is flushed per line,
    // so the last step written before a crash points at the culprit).
    void TraceOnce(const char* step);
    std::vector<const char*> traced_steps_;
    void ShowCheatNotice(const common::protocol::CheatNoticeMsg& notice);
    std::optional<Notice> notice_;
    uint64_t notice_until_ms_ = 0;
    features::world_sync::WorldSyncService world_sync_;
    std::array<std::optional<std::vector<uint16_t>>, net::Transport::kPeerSlotCount> peer_world_rosters_{};
    bool world_mirror_on_ = false;
    uint64_t next_world_batch_ms_ = 0;
    uint64_t next_world_diag_ms_ = 0;
    int shared_wanted_ = -1; // host: last broadcast level; client: last level from the host (-1 unknown)
    uint64_t next_wanted_check_ms_ = 0;
    uint64_t last_wanted_broadcast_ms_ = 0;
    bool reviving_ = false;
    uint64_t next_respawn_fallback_ms_ = 0;
};

} // namespace ivcoop::client
