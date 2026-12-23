#include "client/coop_runtime.hpp"

#include "common/logging/log.hpp"
#include "common/logging/timeline.hpp"
#include "common/protocol/invite_code.hpp"
#include "common/protocol/messages.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <random>

namespace ivcoop::client {
namespace {
using common::logging::LogError;
using common::logging::LogInfo;
using common::logging::LogWarn;

constexpr uint64_t kHandshakeTimeoutMs = 5000;

std::string DescribeHandshake(uint16_t protocol, common::Episode episode, const std::string& game_version) {
    return "protocol=" + std::to_string(protocol) + " episode=" + std::string(common::EpisodeCode(episode)) +
           " game=" + (game_version.empty() ? std::string("<unknown>") : game_version);
}
constexpr uint64_t kMaxQueuedSnapshotAgeMs = 500;

bool IsPassengerEntry(const common::protocol::VehicleOccupancyEventMsg& event) {
    using common::protocol::VehicleOccupancyAction;
    return event.seat_index > 0 && (event.action == VehicleOccupancyAction::Entering ||
                                    event.action == VehicleOccupancyAction::Entered);
}

bool IsWorldVehicleEntry(const common::protocol::VehicleOccupancyEventMsg& event) {
    using common::protocol::VehicleOccupancyAction;
    return common::WorldVehicleId(event.vehicle_net_id) &&
           (event.action == VehicleOccupancyAction::Entering || event.action == VehicleOccupancyAction::Entered);
}

bool IsValidMotion(const common::Vec3& pos, const common::Vec3& velocity) {
    constexpr float max_world_coordinate = 20000.0f;
    constexpr float max_speed = 500.0f;
    return std::abs(pos.x) <= max_world_coordinate && std::abs(pos.y) <= max_world_coordinate &&
           std::abs(pos.z) <= max_world_coordinate && std::hypot(velocity.x, velocity.y, velocity.z) <= max_speed;
}
}

CoopRuntime::CoopRuntime() : bridge_(std::make_shared<game::NullGameBridge>()) {}

uint64_t CoopRuntime::SteadyNowMs() {
    using namespace std::chrono;
    return static_cast<uint64_t>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

uint32_t CoopRuntime::GenerateSessionToken() {
    std::random_device rd;
    const uint32_t val = rd();
    return val == 0 ? 1u : val;
}

void CoopRuntime::Initialize(std::shared_ptr<game::IGameBridge> bridge) {
    if (bridge) {
        bridge_ = std::move(bridge);
    }
    episode_guard_.SetActiveEpisode(bridge_->GetCurrentEpisode());
    BindTransportCallbacks();
    SyncOverlayState();
}

void CoopRuntime::BindTransportCallbacks() {
    // Network thread MUST NEVER call RAGE/D3D9 directly — marshal everything to main_queue_.
    transport_.SetPeerEventHandler([this](const net::PeerEvent& ev) {
        main_queue_.Enqueue([this, ev]() {
            HandlePeerEventOnMainThread(ev);
        });
    });

    transport_.SetPacketHandler([this](const net::RawPacket& pkt) {
        const auto receive_time_ms = SteadyNowMs();
        auto handle_packet = [this, pkt, receive_time_ms]() {
            HandlePacketOnMainThread(pkt, receive_time_ms);
        };
        if (pkt.channel == common::protocol::NetChannel::UnreliableSequenced) {
            main_queue_.EnqueueTransient(std::move(handle_packet), receive_time_ms + kMaxQueuedSnapshotAgeMs);
        } else {
            main_queue_.Enqueue(std::move(handle_packet));
        }
    });
}

bool CoopRuntime::HostSession(
    const std::string& host_name,
    const std::array<uint8_t, 4>& advertise_ipv4,
    uint16_t port,
    uint32_t session_token
) {
    Disconnect();
    local_player_name_ = host_name.empty() ? "Host" : host_name;
    local_player_name_.resize(std::min<size_t>(local_player_name_.size(), 64));
    const common::Episode active_ep = bridge_->GetCurrentEpisode();
    episode_guard_.SetActiveEpisode(active_ep);
    LogInfo("Host requested on UDP port " + std::to_string(port) + " as '" + local_player_name_ + "' (" +
            DescribeHandshake(common::kProtocolVersion, active_ep, bridge_->GetExecutableVersion()) + ").");
    if (!episode_guard_.CanJoinHostEpisode(active_ep) || bridge_->GetExecutableVersion().empty()) {
        LogError("Host aborted: no compatible episode loaded or game version unknown (error.game_unavailable).");
        session_.SetDisconnected("error.game_unavailable");
        SyncOverlayState();
        return false;
    }

    // Reserve transport slots for pending handshakes and graceful rejections.
    if (!transport_.StartHost(port, net::Transport::kPeerSlotCount - 1)) {
        LogError("Host aborted: UDP transport could not start (error.connection_failed).");
        session_.SetDisconnected("error.connection_failed");
        SyncOverlayState();
        return false;
    }

    const uint32_t token = session_token == 0 ? GenerateSessionToken() : session_token;
    features::session::HandshakeInfo info;
    info.protocol_version = common::kProtocolVersion;
    info.episode = active_ep;
    info.game_version = bridge_->GetExecutableVersion();

    session_.StartHost(info, local_player_name_, local_skin_model_, advertise_ipv4, transport_.BoundPort(), token);
    LogInfo("Hosting on UDP port " + std::to_string(transport_.BoundPort()) + "; direct address " +
            std::to_string(advertise_ipv4[0]) + "." + std::to_string(advertise_ipv4[1]) + "." +
            std::to_string(advertise_ipv4[2]) + "." + std::to_string(advertise_ipv4[3]) + ":" +
            std::to_string(transport_.BoundPort()) +
            " (LAN, or internet with port forwarding; the relay below avoids that).");
    bridge_->SetFriendlyFire(session_.Rules().friendly_fire);
    direct_invite_ipv4_ = advertise_ipv4;
    relay_status_ = net::RelayStatus::Disabled;
    next_relay_check_ms_ = 0;
    if (!relay_host_.empty() && transport_.StartRelayHosting(relay_host_, relay_port_, token)) {
        // The invite stays empty until the relay assigns our public port (or is unreachable).
        relay_status_ = net::RelayStatus::Registering;
        session_.ClearInviteCode();
    } else if (relay_host_.empty()) {
        LogInfo("Relay disabled (IVCOOP_RELAY=off or not configured); hosting directly.");
    }
    if (steam_ && steam_->Available() && transport_.AttachTunnel(steam_.get())) {
        steam_->LeaveJoinedLobby();
        steam_->HostLobby(token, static_cast<int>(common::kProtocolVersion), static_cast<int>(active_ep));
    }
    BindTransportCallbacks();
    transport_.StartPollThread(5);
    last_lan_beacon_ms_ = 0;
    last_roster_sync_ms_ = SteadyNowMs();
    SyncOverlayState();
    return true;
}

bool CoopRuntime::ToggleFriendlyFire() {
    if (session_.State() != features::session::ConnectionState::Hosting) return false;
    auto& rules = session_.Rules();
    rules.friendly_fire = !rules.friendly_fire;
    bridge_->SetFriendlyFire(rules.friendly_fire);
    BroadcastRules();
    LogInfo(std::string("Friendly fire ") + (rules.friendly_fire ? "ON" : "OFF") + " (host rule, sent to all players).");
    return true;
}

bool CoopRuntime::ToggleAutoRevive() {
    if (session_.State() != features::session::ConnectionState::Hosting) return false;
    auto& rules = session_.Rules();
    rules.auto_revive = !rules.auto_revive;
    BroadcastRules();
    LogInfo(std::string("Auto revive ") + (rules.auto_revive ? "ON" : "OFF") + " (host rule, sent to all players).");
    return true;
}

bool CoopRuntime::TryEnterPartnerVehicle() {
    const auto state = session_.State();
    if (state != features::session::ConnectionState::Hosting && state != features::session::ConnectionState::Connected) {
        return false;
    }
    if (!bridge_->EnterNearestPartnerCarAsPassenger()) return false;
    LogInfo("Entering a partner's car as passenger (nearest free door).");
    return true;
}

bool CoopRuntime::ToggleTestPlayer() {
    const bool ok = bridge_->SetTestPlayer(!bridge_->TestPlayerActive());
    SyncOverlayState();
    return ok;
}

bool CoopRuntime::ToggleBlockCheats() {
    if (session_.State() != features::session::ConnectionState::Hosting) return false;
    auto& rules = session_.Rules();
    rules.block_cheats_globally = !rules.block_cheats_globally;
    BroadcastRules();
    LogInfo(std::string("Cheat blocking ") + (rules.block_cheats_globally ? "ON" : "OFF") + " (host rule, sent to all players).");
    return true;
}

std::optional<CoopRuntime::Notice> CoopRuntime::ActiveNotice() const {
    if (!notice_ || SteadyNowMs() >= notice_until_ms_) return std::nullopt;
    return notice_;
}

void CoopRuntime::ShowCheatNotice(const common::protocol::CheatNoticeMsg& notice) {
    std::string name = notice.player_id == session_.LocalPlayerId() ? local_player_name_ : std::string("?");
    if (const auto slot = session_.GetSlotByPlayerId(notice.player_id)) name = slot->name;
    notice_ = Notice{name, notice.blocked ? "status.cheat_blocked" : "status.cheat_used"};
    notice_until_ms_ = SteadyNowMs() + 6000;
    LogWarn("'" + name + "' used cheat #" + std::to_string(notice.cheat_id) + (notice.blocked ? " (blocked)." : "."));
}

void CoopRuntime::TraceOnce(const char* step) {
    if (std::find(traced_steps_.begin(), traced_steps_.end(), step) != traced_steps_.end()) return;
    traced_steps_.push_back(step);
    LogInfo(std::string("Step: ") + step + " (first time this session).");
}

void CoopRuntime::BroadcastMission() {
    host_mission_.state = mission_.State();
    host_mission_.skip_votes = cutscene_.VoteCount();
    host_mission_.players = std::max<uint8_t>(1, session_.ConnectedPlayerCount());
    SendToSession(common::protocol::NetChannel::ReliableOrdered, common::protocol::EncodeMissionState(host_mission_));
}

void CoopRuntime::TickExplosions(uint64_t) {
    const auto state = session_.State();
    if ((state != features::session::ConnectionState::Hosting && state != features::session::ConnectionState::Connected) ||
        session_.ConnectedPlayerCount() < 2) return;
    const bool hosting = transport_.IsHost();
    std::vector<common::Vec3> focus;
    if (hosting) {
        for (common::PlayerId id : player_sync_.ActiveRemotePlayerIds()) {
            if (const auto* rp = player_sync_.FindRemotePlayer(id)) focus.push_back(rp->position);
        }
    }
    // Clients only report explosions they caused; the host owns everything else in the world.
    const auto found = bridge_->DetectExplosion(focus, !hosting);
    if (!found || (!hosting && !found->by_local_player)) return;
    const common::protocol::ExplosionMsg msg{session_.LocalPlayerId(), found->type, found->position, found->by_local_player};
    if (hosting) {
        SendToSession(common::protocol::NetChannel::ReliableOrdered, common::protocol::EncodeExplosion(msg));
    } else if (transport_.IsConnectedToHost()) {
        transport_.Send(0, common::protocol::NetChannel::ReliableOrdered, common::protocol::EncodeExplosion(msg));
    }
    TraceOnce("explosion sent");
}

bool CoopRuntime::PullPartnersToHost(uint64_t now_ms) {
    if (now_ms - last_mission_pull_ms_ < 5000) return false; // no spamming teleports
    common::protocol::SpawnPointMsg spawn;
    if (!bridge_->ReadSpawnPointNearLocalPlayer(spawn)) return false;
    // Clients already within 25 m of the point ignore it (same rule as the join teleport).
    SendToSession(common::protocol::NetChannel::ReliableOrdered, common::protocol::EncodeMissionPull(spawn));
    last_mission_pull_ms_ = now_ms;
    return true;
}

void CoopRuntime::SetCutsceneMode(bool host_in_cutscene) {
    // Re-applied every call (the bridge ignores repeats) so a partner who joins mid-cutscene is hidden too.
    const bool hosting = transport_.IsHost();
    for (common::PlayerId id = 0; id < common::kMaxPlayers; ++id) {
        if (id == session_.LocalPlayerId()) continue;
        const auto slot = session_.GetSlotByPlayerId(id);
        // Host: partners must not stand inside its cutscene. Client: the host's ped is "in" the
        // cutscene (moved around by the game), so it is hidden until the cutscene ends.
        const bool hide = host_in_cutscene && (hosting || (slot && slot->is_host));
        bridge_->SetPartnerHidden(id, hide);
    }
    if (host_in_cutscene == cutscene_mode_) return;
    cutscene_mode_ = host_in_cutscene;
    if (!hosting) bridge_->SetCutsceneProtection(host_in_cutscene);
}

void CoopRuntime::OnHostMissionTransition(common::MissionFlowState previous, common::MissionFlowState state,
                                          uint64_t now_ms) {
    using common::MissionFlowState;
    if (previous == MissionFlowState::FreeRoam && state != MissionFlowState::FreeRoam) {
        mission_start_money_ = bridge_->ReadLocalMoney();
        auto_pull_done_ = false;
        auto_pull_due_ms_ = 0;
    }
    // Once the mission is playable (after its opening cutscene, if any), bring far partners in.
    if (state == MissionFlowState::InMission && !auto_pull_done_) auto_pull_due_ms_ = now_ms + 1500;
    if (state == MissionFlowState::FreeRoam && previous != MissionFlowState::FreeRoam) {
        auto_pull_due_ms_ = 0;
        const auto money = bridge_->ReadLocalMoney();
        if (mission_start_money_ && money && *money > *mission_start_money_) {
            common::protocol::MissionRewardMsg reward;
            reward.amount = std::min(*money - *mission_start_money_, common::protocol::kMaxMissionReward);
            reward.mission = host_mission_.mission;
            if (session_.ConnectedPlayerCount() > 1) {
                SendToSession(common::protocol::NetChannel::ReliableOrdered, common::protocol::EncodeMissionReward(reward));
                last_reward_ = reward;
                reward_hud_until_ms_ = now_ms + 6000;
                LogInfo("Mission paid $" + std::to_string(reward.amount) + ": sharing it with the partners.");
            }
        }
        mission_start_money_.reset();
    }
}

void CoopRuntime::TickMission(uint64_t now_ms) {
    if (!transport_.IsHost() || now_ms < next_mission_check_ms_) return;
    next_mission_check_ms_ = now_ms + 250;
    const auto status = bridge_->ReadMissionStatus();
    using common::MissionFlowState;
    // Many cutscenes are in-engine scenes with a script camera (GET_CUTSCENE_TIME stays 0), and a real
    // cutscene is preceded by a fade and loading: in both the mission takes the player's controls away.
    // Treat that as a cutscene too (partners hidden, guests protected, Y votes), with a little hysteresis.
    const bool scripted = status.in_mission && !status.player_control;
    if (scripted) {
        control_on_since_ms_ = 0;
        if (!control_off_since_ms_) control_off_since_ms_ = now_ms;
    } else {
        control_off_since_ms_ = 0;
        if (!control_on_since_ms_) control_on_since_ms_ = now_ms;
    }
    if (!host_scene_ && control_off_since_ms_ && now_ms - control_off_since_ms_ >= 500) host_scene_ = true;
    if (host_scene_ && (!status.in_mission || (control_on_since_ms_ && now_ms - control_on_since_ms_ >= 1000))) {
        host_scene_ = false;
    }
    const bool playable = status.player_control && control_on_since_ms_ && now_ms - control_on_since_ms_ >= 2000;
    const auto state = status.cutscene || host_scene_ ? MissionFlowState::InCutscene
                     : status.in_mission ? MissionFlowState::InMission : MissionFlowState::FreeRoam;
    const auto previous = mission_.State();
    if (state != previous) {
        if (state == MissionFlowState::InCutscene) cutscene_.BeginCutscene();
        if (previous == MissionFlowState::InCutscene) cutscene_.EndCutscene();
        mission_.SetState(state);
        voted_this_cutscene_ = false;
        LogInfo(state == MissionFlowState::InCutscene
                    ? (status.cutscene ? "Host cutscene started." : "Host cutscene started (scripted scene: player controls off).")
                : state == MissionFlowState::InMission ? "Host mission running: '" + status.script + "'."
                : "Host back to free roam.");
        host_mission_.mission = status.script.empty() ? host_mission_.mission : status.script;
        OnHostMissionTransition(previous, state, now_ms);
        if (state == MissionFlowState::FreeRoam) bridge_->ReleaseMissionVehicles();
    }
    SetCutsceneMode(state == MissionFlowState::InCutscene && session_.ConnectedPlayerCount() > 1);
    // Partners get spare vehicles beside the mission's own (bike: 2, car: 1).
    if (state == MissionFlowState::InMission && playable && session_.ConnectedPlayerCount() > 1) {
        bridge_->ProvideMissionVehicles(session_.ConnectedPlayerCount() - 1u);
    }
    // Bring far partners only once the mission is playable: a teleport while the opening cutscene loads
    // (the mission flag rises seconds before it starts) put the partner inside the cutscene.
    if (auto_pull_due_ms_ && now_ms >= auto_pull_due_ms_ && state == MissionFlowState::InMission && playable &&
        session_.ConnectedPlayerCount() > 1) {
        if (PullPartnersToHost(now_ms)) {
            auto_pull_done_ = true;
            auto_pull_due_ms_ = 0;
            LogInfo("Mission started: bringing far partners to the host.");
        } else {
            auto_pull_due_ms_ = now_ms + 1000; // retry (cooldown or no safe point yet)
        }
    }
    const uint8_t players = std::max<uint8_t>(1, session_.ConnectedPlayerCount());
    if (state == MissionFlowState::InCutscene && cutscene_.ShouldSkip(players)) {
        LogInfo("Everyone voted: skipping the cutscene.");
        bridge_->SkipCutscene();
        cutscene_.EndCutscene();
        cutscene_.BeginCutscene(); // fresh votes if the game keeps the cutscene state for a moment
    }
    const bool changed = state != host_mission_.state || status.script != host_mission_.mission ||
                         cutscene_.VoteCount() != host_mission_.skip_votes || players != host_mission_.players;
    host_mission_.mission = status.script;
    if (players > 1 && (changed || now_ms - last_mission_broadcast_ms_ >= 2000)) {
        BroadcastMission();
        last_mission_broadcast_ms_ = now_ms;
    } else {
        host_mission_.state = state;
        host_mission_.skip_votes = cutscene_.VoteCount();
        host_mission_.players = players;
    }
}

bool CoopRuntime::OnMissionKey() {
    using common::MissionFlowState;
    const auto state = session_.State();
    if (state != features::session::ConnectionState::Hosting && state != features::session::ConnectionState::Connected) {
        return false;
    }
    const bool hosting = transport_.IsHost();
    const auto mission_state = hosting ? mission_.State() : host_mission_.state;
    if (mission_state == MissionFlowState::InCutscene) {
        if (voted_this_cutscene_) return false;
        voted_this_cutscene_ = true;
        LogInfo("Voted to skip the cutscene.");
        if (hosting) {
            cutscene_.RegisterSkipVote(session_.LocalPlayerId());
            next_mission_check_ms_ = 0; // re-evaluate (and broadcast the count) on the next tick
        } else if (transport_.IsConnectedToHost()) {
            transport_.Send(0, common::protocol::NetChannel::ReliableOrdered,
                            common::protocol::EncodeCutsceneSkipVote({session_.LocalPlayerId()}));
        }
        return true;
    }
    if (hosting && mission_state == MissionFlowState::InMission) {
        if (!PullPartnersToHost(SteadyNowMs())) return false;
        auto_pull_done_ = true;
        auto_pull_due_ms_ = 0;
        LogInfo("Pulling partners to the host for the mission.");
        return true;
    }
    return false;
}

std::optional<CoopRuntime::MissionHud> CoopRuntime::ActiveMissionHud() const {
    const auto state = session_.State();
    if (state != features::session::ConnectionState::Hosting && state != features::session::ConnectionState::Connected) {
        return std::nullopt;
    }
    const bool hosting = transport_.IsHost();
    if (hosting && session_.ConnectedPlayerCount() < 2) return std::nullopt;
    const auto& m = host_mission_;
    using common::MissionFlowState;
    const auto mission_state = hosting ? mission_.State() : m.state;
    if (mission_state == MissionFlowState::InCutscene) {
        return MissionHud{"status.mission_cutscene_vote", m.mission, hosting ? cutscene_.VoteCount() : m.skip_votes,
                          hosting ? std::max<uint8_t>(1, session_.ConnectedPlayerCount()) : m.players};
    }
    if (mission_state == MissionFlowState::InMission) {
        return MissionHud{hosting ? "status.mission_host_pull" : "status.mission_host_running", m.mission, 0, m.players};
    }
    if (SteadyNowMs() < reward_hud_until_ms_) {
        return MissionHud{hosting ? "status.mission_reward_shared" : "status.mission_reward", last_reward_.mission, 0,
                          m.players, last_reward_.amount};
    }
    return std::nullopt;
}

void CoopRuntime::TickCheats(uint64_t) {
    const auto cheat = bridge_->TakeCheatUsed();
    if (!cheat) return;
    common::protocol::CheatNoticeMsg notice;
    notice.player_id = session_.LocalPlayerId();
    notice.cheat_id = *cheat;
    notice.blocked = session_.Rules().block_cheats_globally;
    if (notice.blocked) bridge_->UndoCheat(); // the host blocks cheats for everyone, itself included
    ShowCheatNotice(notice);
    const auto bytes = common::protocol::EncodeCheatNotice(notice);
    if (transport_.IsHost()) {
        SendToSession(common::protocol::NetChannel::ReliableOrdered, bytes);
    } else if (transport_.IsConnectedToHost()) {
        transport_.Send(0, common::protocol::NetChannel::ReliableOrdered, bytes);
    }
}

void CoopRuntime::BroadcastRules() {
    common::protocol::SessionSettingsMsg settings;
    settings.rules = session_.Rules();
    SendToSession(common::protocol::NetChannel::ReliableOrdered, common::protocol::EncodeSessionSettings(settings));
    SyncOverlayState();
}

std::optional<std::pair<common::Vec3, float>> CoopRuntime::ReviveAnchor() const {
    common::protocol::PlayerSnapshotMsg self;
    const bool know_self = bridge_->ReadLocalPlayerSnapshot(self);
    constexpr float down_health = 120.0f; // partners below this are down themselves
    std::optional<std::pair<common::Vec3, float>> best;
    float best_distance = 0.0f;
    for (common::PlayerId id : player_sync_.ActiveRemotePlayerIds()) {
        const auto partner = player_sync_.GetRemotePlayer(id);
        if (!partner || !partner->spawned || partner->health < down_health) continue;
        const float distance = know_self ? std::hypot(partner->position.x - self.position.x,
                                                      partner->position.y - self.position.y) : 0.0f;
        if (best && distance >= best_distance) continue;
        // 2 m to the partner's right (GTA heading: forward = (-sin h, cos h), right = (cos h, sin h)).
        const float h = partner->heading_rad;
        const common::Vec3 point{partner->position.x + 2.0f * std::cos(h), partner->position.y + 2.0f * std::sin(h),
                                 partner->position.z};
        best = std::make_pair(point, h);
        best_distance = distance;
    }
    return best;
}

void CoopRuntime::TickWorldMirror(uint64_t now_ms) {
    // 48 bytes per vehicle plus headers. Keep batches below the ENet/relay MTU.
    constexpr size_t entities_per_datagram = 20;
    constexpr float send_radius = 120.0f;   // entities a client sees around itself
    if (transport_.IsHost()) {
        if (now_ms < next_world_batch_ms_ || session_.ConnectedPlayerCount() < 2) return;
        next_world_batch_ms_ = now_ms + 50; // ~20 Hz (was 10): less to dead-reckon between updates
        if (bridge_->IsWorldSimulationPaused()) return;
        common::protocol::PlayerSnapshotMsg self;
        if (!bridge_->ReadLocalPlayerSnapshot(self)) return;
        std::vector<common::Vec3> focus{self.position};
        std::vector<std::pair<common::PlayerId, common::Vec3>> clients;
        for (common::PlayerId id : player_sync_.ActiveRemotePlayerIds()) {
            if (const auto* rp = player_sync_.FindRemotePlayer(id)) {
                if (std::ranges::none_of(focus, [&](const auto& p) {
                    return std::hypot(p.x - rp->position.x, p.y - rp->position.y, p.z - rp->position.z) < 30.0f;
                })) focus.push_back(rp->position);
                clients.emplace_back(id, rp->position);
            }
        }
        if (clients.empty()) return;
        bridge_->DirectPoliceAtPartners(shared_wanted_ > 0); // police also go after partners (1 Hz inside)
        TraceOnce("collect host traffic/peds/police");
        const auto all = bridge_->CollectWorldEntities(focus);
        const bool report = now_ms >= next_world_diag_ms_;
        if (report) {
            next_world_diag_ms_ = now_ms + 10000;
            const auto cars = std::ranges::count_if(all, [](const auto& e) {
                return e.kind == common::protocol::WorldEntityKind::Vehicle;
            });
            LogInfo("World mirror (host): tracking " + std::to_string(all.size() - cars) + " peds and " +
                    std::to_string(cars) + " vehicles around " + std::to_string(focus.size()) + " player(s).");
        }
        for (const auto& [id, position] : clients) {
            const auto slot = session_.GetSlotByPlayerId(id);
            if (!slot || slot->peer_id >= peer_connections_.size() || peer_connections_[slot->peer_id] == 0) continue;
            auto selected = features::world_sync::WorldSyncService::SelectFor(
                all, position, send_radius, common::protocol::kMaxWorldRosterEntities);
            if (report) {
                LogInfo("World mirror (host): sending " + std::to_string(selected.size()) + " entities to player " +
                        std::to_string(id + 1) + ".");
            }
            if (selected.size() > common::protocol::kMaxWorldRosterEntities) selected.resize(common::protocol::kMaxWorldRosterEntities);
            std::vector<uint16_t> ids;
            ids.reserve(selected.size());
            for (const auto& entity : selected) ids.push_back(entity.id);
            std::ranges::sort(ids);
            ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
            auto& previous = peer_world_rosters_[slot->peer_id];
            if (!previous || *previous != ids) {
                if (!transport_.Send(slot->peer_id, common::protocol::NetChannel::ReliableOrdered,
                                     common::protocol::EncodeWorldRoster({now_ms, ids}), peer_connections_[slot->peer_id])) continue;
                previous = std::move(ids);
            }
            for (size_t offset = 0; offset < selected.size(); offset += entities_per_datagram) {
                common::protocol::WorldEntityBatchMsg batch;
                batch.timestamp_ms = now_ms;
                const auto end = std::min(selected.size(), offset + entities_per_datagram);
                batch.entities.assign(selected.begin() + static_cast<std::ptrdiff_t>(offset),
                                      selected.begin() + static_cast<std::ptrdiff_t>(end));
                transport_.Send(slot->peer_id, common::protocol::NetChannel::UnreliableSequenced,
                                common::protocol::EncodeWorldEntityBatch(batch), peer_connections_[slot->peer_id]);
            }
        }
        return;
    }

    // Mirror what the host can actually see around us, even if the host's character is farther away.
    if (!world_mirror_on_ && world_sync_.HasRoster()) {
        world_mirror_on_ = true;
        LogInfo("Using the host's authoritative population roster.");
    }
    if (world_mirror_on_) TraceOnce("world mirror on");
    bridge_->SetWorldMirror(world_mirror_on_); // per frame: density multipliers only last one frame
    if (!world_mirror_on_) return;
    // The host's world is shown where it is now, not 200 ms ago (sa-coop: position + velocity x age, turned
    // by the turn rate): 200 ms behind plus the network put a car at 60 km/h 4-5 m off its place on the host.
    world_sync_.UpdateInterpolation(now_ms, 0);
    if (world_sync_.Size() > 0) TraceOnce("mirror host entities");
    auto mirrored = world_sync_.Current();
    for (auto& entity : mirrored) {
        // Host police fighting someone: only the target's game makes them fight (with real shots).
        if (entity.target_player != session_.LocalPlayerId()) entity.flags &= ~common::protocol::WorldEntityFlag::Attacking;
        else if ((entity.flags & common::protocol::WorldEntityFlag::Attacking) != 0) TraceOnce("host police fighting us");
        bridge_->ApplyWorldEntity(entity);
    }
    if (now_ms >= next_world_diag_ms_) {
        next_world_diag_ms_ = now_ms + 10000;
        const auto cars = std::ranges::count_if(mirrored, [](const auto& e) {
            return e.kind == common::protocol::WorldEntityKind::Vehicle;
        });
        const auto [peds_in_game, cars_in_game] = bridge_->CountMirroredEntities();
        LogInfo("World mirror (client): host sent " + std::to_string(mirrored.size() - cars) + " peds / " +
                std::to_string(cars) + " vehicles; in game now " + std::to_string(peds_in_game) + " peds / " +
                std::to_string(cars_in_game) + " vehicles.");
    }
    // Our hits on the host's NPCs/vehicles: the host applies them to the real entities.
    for (const auto& [id, amount] : bridge_->TakeWorldDamageDealt()) {
        if (!transport_.IsConnectedToHost()) break;
        transport_.Send(0, common::protocol::NetChannel::ReliableOrdered,
                        common::protocol::EncodeWorldDamage({id, static_cast<uint16_t>(std::min<uint32_t>(amount, 1000))}));
    }
}

void CoopRuntime::TickWanted(uint64_t now_ms) {
    if (now_ms < next_wanted_check_ms_) return;
    next_wanted_check_ms_ = now_ms + 250;
    const auto local = bridge_->ReadWantedLevel();
    if (!local) return;
    if (transport_.IsHost()) {
        // The host's own level is the session's level; clients' crimes raise it (see the handler).
        if (session_.ConnectedPlayerCount() > 1 &&
            (*local != shared_wanted_ || now_ms - last_wanted_broadcast_ms_ >= 2000)) {
            SendToSession(common::protocol::NetChannel::ReliableOrdered,
                          common::protocol::EncodeWantedLevel({session_.LocalPlayerId(), *local}));
            if (*local != shared_wanted_) LogInfo("Session wanted level: " + std::to_string(*local) + " star(s).");
            last_wanted_broadcast_ms_ = now_ms;
        }
        shared_wanted_ = *local;
    } else if (shared_wanted_ >= 0 && *local > shared_wanted_ && now_ms - last_wanted_broadcast_ms_ >= 500) {
        // New crime on our side: tell the host so the whole session gets the stars.
        transport_.Send(0, common::protocol::NetChannel::ReliableOrdered,
                        common::protocol::EncodeWantedLevel({session_.LocalPlayerId(), *local}));
        last_wanted_broadcast_ms_ = now_ms;
    }
}

void CoopRuntime::TickRevive(uint64_t now_ms) {
    bridge_->EnableRespawnInventory();
    const bool enabled = session_.Rules().auto_revive;
    const auto anchor = enabled || reviving_ ? ReviveAnchor() : std::nullopt;
    if (enabled && !reviving_ && bridge_->IsLocalPlayerDown()) {
        reviving_ = true;
        LogInfo(anchor ? "Down: reviving next to a partner." : "Down: no partner standing, reviving in place.");
    }
    if (reviving_) {
        using Result = game::IGameBridge::TeleportResult;
        const auto result = bridge_->ReviveLocalPlayer(anchor ? std::optional(anchor->first) : std::nullopt,
                                                       anchor ? anchor->second : 0.0f);
        if (result != Result::InProgress) {
            reviving_ = false;
            LogInfo(result == Result::Done ? "Revived." : "Revive could not run.");
        }
    }
    // Redirect a full respawn near a partner when auto-revive has a standing partner available.
    if (now_ms >= next_respawn_fallback_ms_) {
        if (enabled && anchor) TraceOnce("respawn next to partner (fallback)");
        bridge_->SetRespawnFallback(enabled && anchor ? std::optional(anchor->first) : std::nullopt,
                                    anchor ? anchor->second : 0.0f);
        next_respawn_fallback_ms_ = now_ms + 1000;
    }
}

void CoopRuntime::SendDamageDealt(common::PlayerId target, uint32_t amount, uint32_t weapon) {
    common::protocol::PlayerDamageEventMsg msg;
    msg.attacker_id = session_.LocalPlayerId();
    msg.target_id = target;
    msg.amount = static_cast<uint16_t>(std::min<uint32_t>(amount, 1000));
    msg.weapon_id = weapon;
    const auto bytes = common::protocol::EncodePlayerDamageEvent(msg);
    if (transport_.IsHost()) {
        const auto slot = session_.GetSlotByPlayerId(target);
        if (slot && slot->peer_id < peer_connections_.size() && peer_connections_[slot->peer_id] != 0) {
            transport_.Send(slot->peer_id, common::protocol::NetChannel::ReliableOrdered, bytes,
                            peer_connections_[slot->peer_id]);
        }
    } else if (transport_.IsConnectedToHost()) {
        transport_.Send(0, common::protocol::NetChannel::ReliableOrdered, bytes);
    }
}

void CoopRuntime::SetRelayEndpoint(std::string host, uint16_t control_port) {
    relay_host_ = std::move(host);
    relay_port_ = control_port;
}

void CoopRuntime::UpdateRelayInvite(uint64_t now_ms) {
    if (relay_status_ == net::RelayStatus::Disabled || now_ms < next_relay_check_ms_) return;
    next_relay_check_ms_ = now_ms + 100;
    const auto info = transport_.GetRelayInfo();
    if (info.status == relay_status_) return;
    if (info.status == net::RelayStatus::Ready) {
        session_.SetInviteEndpoint(info.relay_ipv4, info.public_port);
        LogInfo("Invite code now points to the relay; copy it again if you copied it before.");
    } else if (info.status == net::RelayStatus::Unreachable && relay_status_ == net::RelayStatus::Registering) {
        session_.SetInviteEndpoint(direct_invite_ipv4_, transport_.BoundPort());
        LogWarn("Invite code falls back to the direct address (needs port forwarding) until the relay answers.");
    }
    relay_status_ = info.status;
    SyncOverlayState();
}

bool CoopRuntime::JoinByInviteCode(
    const std::string& invite_code,
    const std::string& player_name,
    const std::string& skin_model
) {
    const auto decoded = common::protocol::DecodeInviteCode(invite_code);
    if (!decoded.has_value()) {
        Disconnect();
        LogError("Join aborted: clipboard does not contain a valid invite code (" +
                 std::to_string(invite_code.size()) + " characters read).");
        session_.SetDisconnected("error.invalid_invite_code");
        SyncOverlayState();
        return false;
    }
    const std::string ip = std::to_string(decoded->ipv4[0]) + "." +
                           std::to_string(decoded->ipv4[1]) + "." +
                           std::to_string(decoded->ipv4[2]) + "." +
                           std::to_string(decoded->ipv4[3]);
    LogInfo("Invite code decoded: host " + ip + ":" + std::to_string(decoded->port) + ".");
    return JoinDirect(ip, decoded->port, decoded->session_token, player_name, skin_model);
}

bool CoopRuntime::JoinDirect(
    const std::string& host_ip,
    uint16_t port,
    uint32_t session_token,
    const std::string& player_name,
    const std::string& skin_model
) {
    return StartJoin(JoinTarget{host_ip, port, session_token, player_name, skin_model});
}

bool CoopRuntime::JoinThroughSteam(const net::steam::SteamJoin& join, const std::string& player_name) {
    if (!steam_ || !steam_->Available() || join.host == 0) return false;
    if (join.protocol != static_cast<int>(common::kProtocolVersion)) {
        Disconnect();
        LogError("Steam invite: the host runs co-op protocol " + std::to_string(join.protocol) + ", this game " +
                 std::to_string(common::kProtocolVersion) + " (error.version_mismatch).");
        session_.SetDisconnected("error.version_mismatch");
        SyncOverlayState();
        return false;
    }
    if (join.episode != static_cast<int>(bridge_->GetCurrentEpisode())) {
        Disconnect();
        LogError("Steam invite: the host plays another episode (error.episode_mismatch).");
        session_.SetDisconnected("error.episode_mismatch");
        SyncOverlayState();
        return false;
    }
    JoinTarget target{"steam", 0, join.token, player_name, {}};
    target.steam_host = join.host;
    return StartJoin(std::move(target));
}

std::optional<net::steam::SteamJoin> CoopRuntime::TakeSteamJoin() {
    return steam_ ? steam_->TakeJoin() : std::nullopt;
}

std::string CoopRuntime::InviteSteamFriends() {
    if (!steam_ || !steam_->Available() || session_.State() != features::session::ConnectionState::Hosting) {
        return "error.steam_unavailable";
    }
    switch (steam_->HostedLobby()) {
        case net::steam::LobbyState::Creating: return "status.steam_preparing";
        case net::steam::LobbyState::Ready: return steam_->OpenInviteDialog() ? std::string() : "error.steam_overlay";
        default: return "error.steam_lobby";
    }
}

bool CoopRuntime::StartJoin(JoinTarget target) {
    const std::string host_ip = target.host_ip;
    const uint16_t port = target.port;
    const uint32_t session_token = target.session_token;
    Disconnect();
    local_player_name_ = target.player_name.empty() ? "Player" : target.player_name;
    if (!target.skin_model.empty()) local_skin_model_ = target.skin_model;
    local_player_name_.resize(std::min<size_t>(local_player_name_.size(), 64));
    local_skin_model_.resize(std::min<size_t>(local_skin_model_.size(), 64));

    const common::Episode active_ep = bridge_->GetCurrentEpisode();
    episode_guard_.SetActiveEpisode(active_ep);

    features::session::HandshakeInfo info;
    info.protocol_version = common::kProtocolVersion;
    info.episode = active_ep;
    info.game_version = bridge_->GetExecutableVersion();
    session_.BeginClientConnecting(info, session_token);
    LogInfo("Joining " + (target.steam_host ? std::string("the host through Steam") : host_ip + ":" + std::to_string(port)) +
            " as '" + local_player_name_ + "' (" +
            DescribeHandshake(info.protocol_version, info.episode, info.game_version) + ").");

    if (!episode_guard_.CanJoinHostEpisode(active_ep) || info.game_version.empty()) {
        LogError("Join aborted: no compatible episode loaded or game version unknown (error.game_unavailable).");
        session_.SetDisconnected("error.game_unavailable");
        SyncOverlayState();
        return false;
    }
    const bool started = target.steam_host
        ? steam_ && steam_->Available() && transport_.ConnectThroughTunnel(steam_.get(), target.steam_host)
        : transport_.Connect(host_ip, port, session_token);
    if (!started) {
        LogError("Join aborted: UDP transport could not start (error.connection_failed).");
        session_.SetDisconnected("error.connection_failed");
        SyncOverlayState();
        return false;
    }

    target.player_name = local_player_name_;
    target.skin_model = local_skin_model_;
    pending_join_ = target;
    BindTransportCallbacks();
    join_deadline_ms_ = SteadyNowMs() + kHandshakeTimeoutMs;
    transport_.StartPollThread(5);
    SyncOverlayState();
    return true;
}

bool CoopRuntime::CanReconnect() const noexcept {
    using features::session::ConnectionState;
    const auto state = session_.State();
    return last_join_.has_value() && (state == ConnectionState::Disconnected || state == ConnectionState::Rejected);
}

bool CoopRuntime::ReconnectLastSession() {
    if (!CanReconnect()) return false;
    const auto& target = *last_join_;
    return StartJoin(target);
}

void CoopRuntime::Disconnect() {
    if (transport_.IsRunning()) LogInfo("Closing co-op session.");
    transport_.Stop();
    if (steam_) steam_->LeaveHostedLobby();
    if (environment_applied_) bridge_->ReleaseEnvironment();
    environment_applied_ = false;
    last_environment_sync_ms_ = 0;
    pending_spawn_.reset();
    spawn_handled_ = false;
    reviving_ = false;
    next_respawn_fallback_ms_ = 0;
    shared_wanted_ = -1;
    next_wanted_check_ms_ = 0;
    world_sync_.Clear();
    peer_world_rosters_ = {};
    world_mirror_on_ = false;
    next_world_batch_ms_ = 0;
    traced_steps_.clear();
    mission_.SetState(common::MissionFlowState::FreeRoam);
    cutscene_.EndCutscene();
    host_mission_ = {};
    voted_this_cutscene_ = false;
    mission_start_money_.reset();
    auto_pull_done_ = false;
    auto_pull_due_ms_ = 0;
    control_off_since_ms_ = 0;
    control_on_since_ms_ = 0;
    host_scene_ = false;
    last_reward_ = {};
    reward_hud_until_ms_ = 0;
    cutscene_mode_ = false; // the bridge's session reset shows partners and drops the protection
    last_wanted_broadcast_ms_ = 0;
    relay_status_ = net::RelayStatus::Disabled;
    lan_discovery_.Close();
    main_queue_.Clear();
    pending_join_.reset();
    join_deadline_ms_ = 0;
    peer_handshake_deadlines_ = {};
    peer_connections_ = {};
    peer_rejected_ = {};
    rejected_vehicle_seat_.reset();
    local_controls_.Clear();

    for (common::PlayerId id : player_sync_.ActiveRemotePlayerIds()) {
        bridge_->DespawnRemotePed(id);
    }
    player_sync_.ClearAll();
    vehicle_sync_.ClearAll();
    bridge_->ResetSession();
    session_.SetDisconnected();
    SyncOverlayState();
}

void CoopRuntime::NotifyLocalVehicleOccupancy(
    common::EntityNetId vehicle_net_id,
    const std::string& model_name,
    int8_t seat_index,
    common::protocol::VehicleOccupancyAction action
) {
    if (session_.State() != features::session::ConnectionState::Hosting &&
        session_.State() != features::session::ConnectionState::Connected) return;
    if (!episode_guard_.IsVehicleModelSyncable(model_name)) return;
    common::protocol::VehicleOccupancyEventMsg msg;
    msg.player_id = session_.LocalPlayerId();
    msg.vehicle_net_id = vehicle_net_id;
    msg.model_name = model_name;
    msg.seat_index = seat_index;
    msg.action = action;

    const bool hosting = transport_.IsHost();
    const auto previous_seat = hosting ? vehicle_sync_.FindPlayerSeat(msg.player_id) : std::nullopt;
    std::string reason;
    if (!vehicle_sync_.ApplyOccupancyEvent(msg, reason)) {
        if (reason == "seat_occupied" && (IsPassengerEntry(msg) || IsWorldVehicleEntry(msg))) {
            LeaveRejectedVehicleSeat(vehicle_net_id, seat_index);
        }
        return;
    }
    if (IsWorldVehicleEntry(msg)) world_sync_.Discard(common::WorldVehicleId(vehicle_net_id));

    const auto framed = common::protocol::EncodeVehicleOccupancyEvent(msg);
    if (hosting) {
        SendToSession(common::protocol::NetChannel::ReliableOrdered, framed);
        BroadcastParkedPose(previous_seat);
    } else if (transport_.IsConnectedToHost()) {
        transport_.Send(0, common::protocol::NetChannel::ReliableOrdered, framed);
    }
}

void CoopRuntime::SyncLocalVehicle(uint64_t now_ms) {
    common::protocol::VehicleSnapshotMsg snapshot;
    const auto detected_seat = bridge_->ReadLocalVehicle(session_.LocalPlayerId(), snapshot);
    if (!detected_seat) return;
    snapshot.driver_id = session_.LocalPlayerId();
    const int8_t seat = *detected_seat;
    const bool has_vehicle = seat >= 0 && episode_guard_.IsVehicleModelSyncable(snapshot.model_name);
    // Guest getting into the driver's seat of a host traffic car: claim it now, not once seated. On the host
    // that car keeps driving until the claim arrives, and the 2-4 s of the enter/jack animation left it too
    // far away to be handed over (rejected, the guest thrown out, and the car gone from the host's view).
    if (!transport_.IsHost() && seat < 0) {
        if (const auto entry = bridge_->LocalWorldVehicleEntry();
            entry && episode_guard_.IsVehicleModelSyncable(entry->second)) {
            const auto claim = std::make_pair(entry->first, int8_t{0});
            if (rejected_vehicle_seat_ == claim) return; // the host already refused this car
            if (vehicle_sync_.FindPlayerSeat(snapshot.driver_id) != claim) {
                LogInfo("Claiming traffic car (world id " + std::to_string(common::WorldVehicleId(entry->first)) +
                        ") while getting in as driver.");
                NotifyLocalVehicleOccupancy(entry->first, entry->second, 0, common::protocol::VehicleOccupancyAction::Entering);
            }
            return; // still getting in: no exit event for the claimed car
        }
    }
    if (rejected_vehicle_seat_) {
        if (has_vehicle && rejected_vehicle_seat_ == std::make_pair(snapshot.vehicle_net_id, seat)) return;
        // Out of the refused car: unless somebody has it, it goes back to the host's traffic (or it would stay here
        // for good, next to the host's own).
        if (!vehicle_sync_.FindVehicle(rejected_vehicle_seat_->first)) bridge_->ForgetVehicle(rejected_vehicle_seat_->first);
        rejected_vehicle_seat_.reset();
    }
    const auto previous = vehicle_sync_.FindPlayerSeat(snapshot.driver_id);
    if (previous && (!has_vehicle || previous->first != snapshot.vehicle_net_id || previous->second != seat)) {
        const auto vehicle = vehicle_sync_.GetVehicle(previous->first);
        if (vehicle) NotifyLocalVehicleOccupancy(previous->first, vehicle->model_name, previous->second,
                                                common::protocol::VehicleOccupancyAction::Exited);
    }
    if (!has_vehicle) return;
    if (!previous || previous->first != snapshot.vehicle_net_id || previous->second != seat) {
        NotifyLocalVehicleOccupancy(snapshot.vehicle_net_id, snapshot.model_name, seat,
                                    common::protocol::VehicleOccupancyAction::Entered);
    }
    if (seat != 0 || vehicle_sync_.FindPlayerSeat(snapshot.driver_id) != std::make_pair(snapshot.vehicle_net_id, seat)) return;
    snapshot.timestamp_ms = now_ms;
    const auto bytes = common::protocol::EncodeVehicleSnapshot(snapshot);
    if (transport_.IsHost()) {
        vehicle_sync_.RememberLocalDriverPose(snapshot);
        SendToSession(common::protocol::NetChannel::UnreliableSequenced, bytes);
    } else {
        transport_.Send(0, common::protocol::NetChannel::UnreliableSequenced, bytes);
    }
}

void CoopRuntime::PruneEmptyVehicles() {
    for (auto id : vehicle_sync_.VehicleIds()) {
        const auto vehicle = vehicle_sync_.GetVehicle(id);
        if (vehicle && std::ranges::none_of(vehicle->seats, [](const auto& seat) { return seat.has_value(); })) {
            bridge_->ForgetVehicle(id);
            vehicle_sync_.RemoveVehicle(id);
        }
    }
}

void CoopRuntime::TickTimeline() { TickTimeline(SteadyNowMs()); }

void CoopRuntime::TickTimeline(uint64_t now_ms) {
    namespace logging = common::logging;
    if (!logging::TimelineOpen() || !bridge_) return;
    if (timeline_start_ms_ == 0) {
        timeline_start_ms_ = timeline_last_ms_ = now_ms;
        timeline_next_ms_ = now_ms + 1000;
        logging::WriteTimeline(
            "IV-COOP timeline: one block per second of play (local time of this PC).\n"
            "  frames = game frames drawn that second (fastest/slowest frame time).\n"
            "  positions in metres (x, y, z); facing = compass point and GTA heading (0 = north, 90 = west).\n"
            "  seen = everything the character did in any frame of that second.\n"
            "  pressed = controls you used: BUTTON(frames held), AXIS=lowest..highest (128 = centred).\n"
            "  test = the test player (F9, '='), fed with your controls one second late.\n"
            "  pN copy = how partner N is shown on this PC; partner said = what partner N sent; gap = distance between them.\n"
            "  car N copy = a partner's vehicle on this PC against what its driver sent.\n");
        bridge_->TakeTimelineSecond(); // start the first second from here
        return;
    }
    // The longest wait between two game frames this second (the game stops calling us in the pause menu,
    // while loading, when the window is in the background, or in a freeze).
    if (now_ms > timeline_last_ms_) timeline_stall_ms_ = std::max(timeline_stall_ms_, now_ms - timeline_last_ms_);
    timeline_last_ms_ = now_ms;
    if (now_ms < timeline_next_ms_) return;
    std::string block = "\n=== " + logging::TimelineClock() + " | second " +
                        std::to_string((now_ms - timeline_start_ms_) / 1000) + " ===";
    if (timeline_stall_ms_ > 2500) {
        block += "  (no game frames for " + std::to_string(timeline_stall_ms_ / 1000) +
                 " s before this: pause menu, loading, alt-tab or a freeze)";
    }
    block += '\n';
    using features::session::ConnectionState;
    const auto state = session_.State();
    if (state == ConnectionState::Hosting || state == ConnectionState::Connected) {
        block += state == ConnectionState::Hosting ? "  session: hosting" : "  session: joined";
        for (const auto& entry : session_.BuildRoster().players) {
            block += " | p" + std::to_string(entry.player_id + 1) + " " + entry.name;
            if (entry.player_id == session_.LocalPlayerId()) {
                block += " (me)";
                continue;
            }
            block += ", ping " + std::to_string(entry.ping_ms) + " ms";
            if (entry.player_id < timeline_player_snapshots_.size()) {
                block += ", " + std::to_string(timeline_player_snapshots_[entry.player_id]) + " snapshots";
            }
        }
        block += " | vehicle snapshots " + std::to_string(timeline_vehicle_snapshots_) + '\n';
    } else if (state != ConnectionState::Disconnected) {
        block += "  session: connecting\n";
    } else {
        block += "  session: none\n";
    }
    block += bridge_->TakeTimelineSecond();
    logging::WriteTimeline(block);
    timeline_player_snapshots_ = {};
    timeline_vehicle_snapshots_ = 0;
    timeline_stall_ms_ = 0;
    timeline_next_ms_ = now_ms + 1000;
}

void CoopRuntime::TickMainThread() {
    const auto active_episode = bridge_->GetCurrentEpisode();
    if (transport_.IsRunning() && active_episode != session_.LocalInfo().episode) {
        LogWarn("Episode changed from " + std::string(common::EpisodeCode(session_.LocalInfo().episode)) + " to " +
                std::string(common::EpisodeCode(active_episode)) + " during the session; disconnecting.");
        Disconnect();
        session_.SetDisconnected("error.episode_mismatch");
    }
    episode_guard_.SetActiveEpisode(active_episode);
    main_queue_.Drain(SteadyNowMs());
    if (steam_) {
        steam_->Tick(SteadyNowMs());
        auto& steam_key = overlay_.MenuState().steam_key;
        steam_key.clear();
        if (session_.State() == features::session::ConnectionState::Hosting && steam_->Available()) {
            switch (steam_->HostedLobby()) {
                case net::steam::LobbyState::Creating: steam_key = "status.steam_preparing"; break;
                case net::steam::LobbyState::Ready: steam_key = "status.steam_ready"; break;
                case net::steam::LobbyState::Failed: steam_key = "error.steam_lobby"; break;
                default: break;
            }
        }
    }
    // The chosen skin is worn at once, in a session or not (the user's choice: "Protagonist" in F4 brings
    // the protagonist back). Saving the game while wearing another skin is the player's call.
    bridge_->SetLocalSkin(local_skin_model_);

    const uint64_t now_ms = SteadyNowMs();
    const auto state = session_.State();
    if (join_deadline_ms_ != 0 && now_ms >= join_deadline_ms_) {
        const std::string target = pending_join_
            ? pending_join_->host_ip + ":" + std::to_string(pending_join_->port) : std::string("host");
        if (state == features::session::ConnectionState::Connecting) {
            LogError("Join timed out after " + std::to_string(kHandshakeTimeoutMs / 1000) + "s: no UDP reply from " +
                     target + ". The host is unreachable: check the host's Windows Firewall (allow UDP " +
                     std::to_string(pending_join_ ? pending_join_->port : common::kDefaultPort) +
                     " inbound for GTAIV.exe), that the host is still hosting, that the invite IP is correct "
                     "(LAN IPs like 192.168.x.x only work on the same network), and router port forwarding "
                     "for internet play.");
        } else {
            LogError("Join timed out after " + std::to_string(kHandshakeTimeoutMs / 1000) +
                     "s: UDP connection to " + target +
                     " opened but the host never answered the handshake (host may be on an older build, "
                     "paused/loading, or dropped the request).");
        }
        Disconnect();
        session_.SetDisconnected("error.connection_failed");
        SyncOverlayState();
        return;
    }

    if (state == features::session::ConnectionState::Hosting ||
        state == features::session::ConnectionState::Connected) {
        // The local controls, every frame; sent at about 30 Hz with the last few frames again.
        common::protocol::PlayerControlFrame controls;
        if (session_.ConnectedPlayerCount() > 1 && bridge_->ReadLocalControls(controls)) {
            controls.time_ms = static_cast<uint32_t>(now_ms);
            local_controls_.Add(controls);
            if (local_controls_.Due(now_ms)) {
                const auto bytes = common::protocol::EncodePlayerControls(local_controls_.Build(session_.LocalPlayerId()));
                if (transport_.IsHost()) {
                    SendToSession(common::protocol::NetChannel::UnreliableSequenced, bytes);
                } else {
                    transport_.Send(0, common::protocol::NetChannel::UnreliableSequenced, bytes);
                }
            }
        }
        // Send local player snapshots at about 30 Hz.
        if (player_sync_.ShouldSendLocalSnapshot(now_ms)) {
            SyncLocalVehicle(now_ms);
            common::protocol::PlayerSnapshotMsg local_snap;
            if (bridge_->ReadLocalPlayerSnapshot(local_snap)) {
                local_snap.player_id = session_.LocalPlayerId();
                local_snap.timestamp_ms = now_ms;
                if (const auto seat = vehicle_sync_.FindPlayerSeat(local_snap.player_id)) {
                    local_snap.vehicle_net_id = seat->first;
                    local_snap.seat_index = seat->second;
                    if (seat->second == 0 && bridge_->IsLocalVehicleJumpCinematic()) {
                        local_snap.anim_flags |= common::protocol::PlayerAnimFlag::VehicleCinematic;
                    }
                }
                const auto bytes = common::protocol::EncodePlayerSnapshot(local_snap);
                if (transport_.IsHost()) {
                    SendToSession(common::protocol::NetChannel::UnreliableSequenced, bytes);
                } else {
                    transport_.Send(0, common::protocol::NetChannel::UnreliableSequenced, bytes);
                }
            }
        }

        if (pending_spawn_) {
            using Result = game::IGameBridge::TeleportResult;
            const auto result = bridge_->TeleportLocalPlayer(*pending_spawn_);
            if (result != Result::InProgress) {
                const auto& p = pending_spawn_->position;
                LogInfo(result == Result::Done ? "Spawned next to the host at (" + std::to_string(p.x) + ", " +
                                                     std::to_string(p.y) + ", " + std::to_string(p.z) + ")."
                        : result == Result::AlreadyNear ? std::string("Already near the host; no teleport needed.")
                                                        : std::string("Could not move next to the host."));
                pending_spawn_.reset();
                spawn_handled_ = true;
            }
        }

        TickRevive(now_ms);
        TickWanted(now_ms);
        TickWorldMirror(now_ms);
        TickExplosions(now_ms);
        TickCheats(now_ms);
        TickMission(now_ms);

        PruneEmptyVehicles();
        // Interpolate remote players and push transforms to the game bridge on the main thread.
        player_sync_.UpdateInterpolation(now_ms);
        for (common::PlayerId id : player_sync_.ActiveRemotePlayerIds()) {
            const auto* rp = player_sync_.FindRemotePlayer(id);
            if (!rp) continue;
            if (!rp->spawned || !bridge_->HasRemotePed(id)) {
                const std::string safe_model(episode_guard_.SelectSkin(rp->skin_model));
                TraceOnce("spawn partner ped");
                if (!safe_model.empty() && bridge_->SpawnRemotePed(rp->player_id, safe_model, rp->position, rp->heading_rad)) {
                    player_sync_.MarkSpawned(rp->player_id, true);
                    TraceOnce("partner ped spawned");
                }
            } else {
                TraceOnce("move partner ped");
                bridge_->SetRemotePedWeapon(rp->player_id, rp->weapon_id);
                bridge_->UpdateRemotePed(rp->player_id, rp->position, rp->velocity, rp->heading_rad,
                                         rp->pitch_rad, rp->anim_flags);
                if (const auto slot = session_.GetSlotByPlayerId(rp->player_id)) {
                    TraceOnce("partner blip");
                    bridge_->SetRemotePedIdentity(rp->player_id, slot->name, rp->player_id);
                }
                TraceOnce("friendly-fire damage check");
                uint32_t weapon = 0;
                const uint32_t damage = bridge_->TakeDamageDealtTo(rp->player_id, weapon);
                if (damage > 0 && session_.Rules().friendly_fire) SendDamageDealt(rp->player_id, damage, weapon);
            }
        }

        // Interpolate remote-driven vehicles on the main thread.
        vehicle_sync_.UpdateInterpolation(now_ms);
        for (common::EntityNetId veh_id : vehicle_sync_.VehicleIds()) {
            const auto* veh = vehicle_sync_.FindVehicle(veh_id);
            if (!veh || !veh->has_pose || !episode_guard_.IsVehicleModelSyncable(veh->model_name)) continue;
            if (veh->has_driver && veh->driver_id == session_.LocalPlayerId()) continue;
            TraceOnce("partner vehicle");
            bridge_->ApplyRemoteVehicle(veh->vehicle_net_id, veh->model_name, veh->position, veh->rotation,
                                        veh->velocity, veh->airborne);
            bridge_->ApplyRemoteVehicleState(veh->vehicle_net_id, veh->engine_health, veh->body_health, veh->siren_on,
                                             veh->horn_on, veh->radio_station);
            bridge_->ApplyRemoteVehicleBodywork(veh->vehicle_net_id, veh->doors_open, veh->doors_damaged,
                                                veh->windows_broken);
            bridge_->ApplyRemoteVehicleLights(veh->vehicle_net_id, veh->lights);
        }
        common::EntityNetId cinematic_vehicle = 0;
        if (const auto seat = vehicle_sync_.FindPlayerSeat(session_.LocalPlayerId()); seat && seat->second > 0) {
            const auto* vehicle = vehicle_sync_.FindVehicle(seat->first);
            if (vehicle && vehicle->has_driver) {
                const auto* driver = player_sync_.FindRemotePlayer(vehicle->driver_id);
                if (driver && driver->cinematic_vehicle == seat->first) cinematic_vehicle = seat->first;
            }
        }
        bridge_->SetSharedVehicleCinematic(cinematic_vehicle);
    }

    if (state == features::session::ConnectionState::Hosting) {
        UpdateRelayInvite(now_ms);
        // Clock and weather follow the host (every 2 s, and right after someone joins).
        if (now_ms - last_environment_sync_ms_ >= 2000) {
            common::protocol::WorldEnvironmentMsg env;
            if (session_.ConnectedPlayerCount() > 1) TraceOnce("read clock/weather");
            if (session_.ConnectedPlayerCount() > 1 && bridge_->ReadEnvironment(env)) {
                SendToSession(common::protocol::NetChannel::ReliableOrdered, common::protocol::EncodeWorldEnvironment(env));
            }
            last_environment_sync_ms_ = now_ms;
        }
        for (uint8_t peer = 1; peer < peer_connections_.size(); ++peer) {
            auto& deadline = peer_handshake_deadlines_[peer];
            if (deadline != 0 && now_ms >= deadline) {
                deadline = 0;
                if (!peer_rejected_[peer]) {
                    LogWarn("Peer slot " + std::to_string(peer) +
                            " connected but sent no valid handshake in time; dropping it.");
                }
                transport_.DisconnectPeer(peer, true, peer_connections_[peer]);
                peer_connections_[peer] = 0;
            }
        }
        // Periodic LAN beacon (every 2s).
        if (now_ms - last_lan_beacon_ms_ >= 2000) {
            net::LanServerBeacon beacon;
            beacon.game_port = transport_.BoundPort();
            beacon.protocol_version = common::kProtocolVersion;
            beacon.episode = session_.LocalInfo().episode;
            beacon.player_count = session_.ConnectedPlayerCount();
            beacon.max_players = common::kMaxPlayers;
            beacon.session_token = session_.SessionToken();
            beacon.host_name = local_player_name_;
            lan_discovery_.BroadcastBeacon(beacon);
            last_lan_beacon_ms_ = now_ms;
        }

        // Periodic ping + roster refresh (every 1s).
        if (now_ms - last_roster_sync_ms_ >= 1000) {
            for (uint8_t peer = 1; peer < peer_connections_.size(); ++peer) {
                session_.UpdatePeerPing(peer, transport_.GetPeerRttMs(peer));
            }
            BroadcastRoster();
            last_roster_sync_ms_ = now_ms;
        }
    }

    SyncOverlayState();
}

void CoopRuntime::Shutdown() {
    last_join_.reset();
    Disconnect();
}

void CoopRuntime::HandlePeerEventOnMainThread(const net::PeerEvent& ev) {
    if (!transport_.IsRunning() || ev.peer_id >= peer_connections_.size()) return;
    auto& connection = peer_connections_[ev.peer_id];
    if (ev.type == net::PeerEventType::Connected) {
        connection = ev.connection_id;
    } else {
        if (connection != ev.connection_id) return;
        connection = 0;
    }
    if (transport_.IsHost()) {
        if (ev.peer_id == 0) return;
        peer_world_rosters_[ev.peer_id].reset();
        LogInfo(std::string(ev.type == net::PeerEventType::Connected ? "Peer connected" : "Peer disconnected") +
                " in slot " + std::to_string(ev.peer_id) + " from " + ev.address + ":" + std::to_string(ev.port) +
                (ev.type == net::PeerEventType::Connected ? "; waiting for handshake." : "."));
        peer_rejected_[ev.peer_id] = false;
        peer_handshake_deadlines_[ev.peer_id] = ev.type == net::PeerEventType::Connected
            ? SteadyNowMs() + kHandshakeTimeoutMs : 0;
        if (ev.type == net::PeerEventType::Disconnected) {
            const auto departed_id = session_.HandlePeerDisconnected(ev.peer_id);
            if (departed_id.has_value()) {
                const auto previous_seat = vehicle_sync_.FindPlayerSeat(*departed_id);
                player_sync_.RemovePlayer(*departed_id);
                vehicle_sync_.RemovePlayerFromAllVehicles(*departed_id);
                bridge_->DespawnRemotePed(*departed_id);

                common::protocol::PlayerDisconnectMsg disc;
                disc.player_id = *departed_id;
                disc.reason_key = "status.disconnected";
                SendToSession(
                    common::protocol::NetChannel::ReliableOrdered,
                    common::protocol::EncodePlayerDisconnect(disc)
                );
                BroadcastParkedPose(previous_seat);
                BroadcastRoster();
            }
        }
    } else {
        if (ev.type == net::PeerEventType::Connected &&
            session_.State() == features::session::ConnectionState::Connecting) {
            LogInfo("UDP connection to host " + ev.address + ":" + std::to_string(ev.port) +
                    " established; sending handshake.");
            session_.BeginHandshaking();
            common::protocol::HandshakeRequestMsg req;
            req.protocol_version = common::kProtocolVersion;
            req.episode = session_.LocalInfo().episode;
            req.game_version = session_.LocalInfo().game_version;
            req.player_name = local_player_name_;
            req.skin_model = local_skin_model_;
            req.session_token = session_.SessionToken();
            transport_.Send(0, common::protocol::NetChannel::ReliableOrdered, common::protocol::EncodeHandshakeRequest(req));
        } else if (ev.type == net::PeerEventType::Disconnected) {
            const auto state_before = session_.State();
            if (state_before == features::session::ConnectionState::Connecting) {
                LogError("Host " + ev.address + ":" + std::to_string(ev.port) +
                         " could not be reached (ENet connection attempt failed).");
            } else if (state_before == features::session::ConnectionState::Rejected) {
                LogInfo("Host closed the connection after rejecting us.");
            } else {
                LogWarn("Lost connection to host " + ev.address + ":" + std::to_string(ev.port) +
                        " (host left, crashed, or the network timed out).");
            }
            pending_join_.reset();
            join_deadline_ms_ = 0;
            transport_.Stop();
            for (common::PlayerId id : player_sync_.ActiveRemotePlayerIds()) {
                bridge_->DespawnRemotePed(id);
            }
            player_sync_.ClearAll();
            vehicle_sync_.ClearAll();
            world_sync_.Clear();
            world_mirror_on_ = false;
            rejected_vehicle_seat_.reset();
            bridge_->ResetSession();
            if (session_.State() != features::session::ConnectionState::Rejected) {
                session_.SetDisconnected("status.disconnected");
            }
        }
    }
}

void CoopRuntime::LeaveRejectedVehicleSeat(common::EntityNetId vehicle, int8_t seat) {
    const auto rejected = std::make_pair(vehicle, seat);
    if (rejected_vehicle_seat_ == rejected) return;
    rejected_vehicle_seat_ = rejected;
    bridge_->LeaveLocalVehicleSeat(vehicle, seat);
}

void CoopRuntime::HandleVehicleOccupancy(const common::protocol::VehicleOccupancyEventMsg& event, const net::RawPacket& packet) {
    using common::protocol::NetChannel;
    using common::protocol::VehicleOccupancyAction;
    using common::protocol::VehicleOccupancyEventMsg;
    const auto local_id = session_.LocalPlayerId();
    const bool hosting = transport_.IsHost();
    std::string reason;

    if (!hosting && event.player_id == local_id) {
        if (vehicle_sync_.ApplyOccupancyEvent(event, reason)) LeaveRejectedVehicleSeat(event.vehicle_net_id, event.seat_index);
        return;
    }

    const bool world_entry = IsWorldVehicleEntry(event);
    const auto reject = [&] {
        auto rejection = event;
        rejection.action = VehicleOccupancyAction::ForceEject;
        transport_.Send(packet.peer_id, NetChannel::ReliableOrdered, common::protocol::EncodeVehicleOccupancyEvent(rejection),
                        packet.connection_id);
    };
    if (event.seat_index < 0 || event.seat_index >= common::kMaxVehicleSeats) return;
    if (hosting && world_entry) {
        const auto* vehicle = vehicle_sync_.FindVehicle(event.vehicle_net_id);
        const auto* claimant = player_sync_.FindRemotePlayer(event.player_id);
        const auto occupant = vehicle ? vehicle->seats[event.seat_index] : std::nullopt;
        if ((occupant && *occupant != event.player_id) || !claimant || !claimant->active ||
            !bridge_->BindWorldVehicle(event.vehicle_net_id, event.model_name, event.seat_index, &claimant->position)) {
            LogWarn("Traffic vehicle entry rejected: world id " + std::to_string(common::WorldVehicleId(event.vehicle_net_id)) +
                    (occupant && *occupant != event.player_id ? " already has an occupant." : " could not be matched to the host vehicle."));
            reject();
            return;
        }
    }

    if (!hosting && (IsPassengerEntry(event) || world_entry) &&
        vehicle_sync_.FindPlayerSeat(local_id) == std::make_pair(event.vehicle_net_id, event.seat_index)) {
        // The accepted entry from the host takes precedence over our tentative entry.
        const VehicleOccupancyEventMsg release{local_id, event.vehicle_net_id, event.model_name, event.seat_index,
                                                VehicleOccupancyAction::ForceEject};
        if (vehicle_sync_.ApplyOccupancyEvent(release, reason)) LeaveRejectedVehicleSeat(event.vehicle_net_id, event.seat_index);
    }

    const auto previous_seat = hosting ? vehicle_sync_.FindPlayerSeat(event.player_id) : std::nullopt;
    if (vehicle_sync_.ApplyOccupancyEvent(event, reason)) {
        if (hosting && world_entry && event.seat_index == 0) {
            LogInfo("Traffic vehicle handed to player " + std::to_string(event.player_id + 1) +
                    " (world id " + std::to_string(common::WorldVehicleId(event.vehicle_net_id)) + ").");
        }
        if (!hosting && world_entry) {
            bridge_->BindWorldVehicle(event.vehicle_net_id, event.model_name, event.seat_index, nullptr);
            world_sync_.Discard(common::WorldVehicleId(event.vehicle_net_id));
        }
        bridge_->SetPedVehicleSeat(event.player_id, event.vehicle_net_id, event.seat_index, event.action);
        if (hosting) {
            SendToSession(NetChannel::ReliableOrdered, packet.bytes, packet.peer_id);
            BroadcastParkedPose(previous_seat);
        }
    } else if (hosting && reason == "seat_occupied" && IsPassengerEntry(event)) {
        reject();
    }
}

void CoopRuntime::HandlePacketOnMainThread(const net::RawPacket& pkt, uint64_t receive_time_ms) {
    if (!transport_.IsRunning() || pkt.peer_id >= peer_connections_.size() || pkt.connection_id == 0 ||
        peer_connections_[pkt.peer_id] != pkt.connection_id) return;
    common::protocol::PacketHeader hdr{};
    const uint8_t* payload = nullptr;
    size_t payload_size = 0;
    if (!common::protocol::UnframePacket(pkt.bytes, hdr, payload, payload_size)) {
        return;
    }

    using common::protocol::PacketType;
    using common::protocol::NetChannel;
    using features::session::ConnectionState;
    const bool hosting = transport_.IsHost();
    const auto peer = session_.GetSlotByPeer(pkt.peer_id);
    const bool handshake = hdr.type == PacketType::HandshakeRequest || hdr.type == PacketType::HandshakeResponse;
    const bool sequenced = hdr.type == PacketType::PlayerSnapshot || hdr.type == PacketType::PlayerControls ||
                           hdr.type == PacketType::VehicleSnapshot ||
                           hdr.type == PacketType::PingProbe || hdr.type == PacketType::WorldPedBatch;
    if (pkt.channel != (sequenced ? NetChannel::UnreliableSequenced : NetChannel::ReliableOrdered)) return;
    if (!handshake) {
        if (hdr.protocol_version != common::kProtocolVersion) return;
        if (hosting ? (!peer || peer->is_host) : session_.State() != ConnectionState::Connected) return;
    }
    const auto canReceivePlayer = [&](common::PlayerId id) {
        return id != session_.LocalPlayerId() && (hosting ? peer && peer->player_id == id : session_.GetSlotByPlayerId(id).has_value());
    };
    switch (hdr.type) {
        case PacketType::HandshakeRequest: {
            if (!hosting || pkt.peer_id == 0 || peer_rejected_[pkt.peer_id] ||
                peer_handshake_deadlines_[pkt.peer_id] == 0) break;
            common::protocol::HandshakeRequestMsg req;
            if (!common::protocol::DecodeHandshakeRequest(payload, payload_size, req)) {
                LogWarn("Malformed handshake request from slot " + std::to_string(pkt.peer_id) +
                        " (packet protocol " + std::to_string(hdr.protocol_version) + "); ignored.");
                break;
            }
            if (hdr.protocol_version != req.protocol_version) {
                LogWarn("Handshake request from slot " + std::to_string(pkt.peer_id) +
                        " has inconsistent protocol versions; ignored.");
                break;
            }
            peer_handshake_deadlines_[pkt.peer_id] = 0;
            const auto resp = session_.HandleHandshakeRequest(pkt.peer_id, req);
            if (resp.accepted) {
                LogInfo("Accepted '" + req.player_name + "' (slot " + std::to_string(pkt.peer_id) + ") as player " +
                        std::to_string(resp.assigned_player_id + 1) + " (" +
                        DescribeHandshake(req.protocol_version, req.episode, req.game_version) + ").");
            } else {
                LogWarn("Rejected '" + req.player_name + "' (slot " + std::to_string(pkt.peer_id) + "): " +
                        resp.error_key + ". Theirs: " +
                        DescribeHandshake(req.protocol_version, req.episode, req.game_version) + "; ours: " +
                        DescribeHandshake(resp.host_protocol_version, resp.host_episode, resp.host_game_version) + ".");
            }
            transport_.Send(pkt.peer_id, NetChannel::ReliableOrdered,
                            common::protocol::EncodeHandshakeResponse(resp), pkt.connection_id);
            if (resp.accepted) {
                player_sync_.SetRemoteSkin(resp.assigned_player_id, req.skin_model);
                BroadcastRoster();
                last_environment_sync_ms_ = 0; // send clock/weather to the newcomer on the next tick
                common::protocol::SpawnPointMsg spawn;
                if (bridge_->ReadSpawnPointNearLocalPlayer(spawn)) {
                    transport_.Send(pkt.peer_id, NetChannel::ReliableOrdered, common::protocol::EncodeSpawnPoint(spawn),
                                    pkt.connection_id);
                    LogInfo("Sent spawn point next to the host to '" + req.player_name + "'.");
                }
                for (auto id : vehicle_sync_.VehicleIds()) {
                    const auto vehicle = vehicle_sync_.GetVehicle(id);
                    if (!vehicle) continue;
                    for (size_t seat = 0; seat < vehicle->seats.size(); ++seat) {
                        if (!vehicle->seats[seat]) continue;
                        const common::protocol::VehicleOccupancyEventMsg occupied{
                            *vehicle->seats[seat], id, vehicle->model_name, static_cast<int8_t>(seat),
                            common::protocol::VehicleOccupancyAction::Entered
                        };
                        transport_.Send(pkt.peer_id, NetChannel::ReliableOrdered,
                                        common::protocol::EncodeVehicleOccupancyEvent(occupied), pkt.connection_id);
                    }
                    if (const auto pose = vehicle_sync_.GetParkedPose(id)) {
                        transport_.Send(pkt.peer_id, NetChannel::ReliableOrdered,
                                        common::protocol::EncodeVehicleParkedPose(*pose), pkt.connection_id);
                    }
                }
            } else {
                transport_.DisconnectPeer(pkt.peer_id, false, pkt.connection_id);
                peer_rejected_[pkt.peer_id] = true;
                peer_handshake_deadlines_[pkt.peer_id] = receive_time_ms + kHandshakeTimeoutMs;
            }
            break;
        }
        case PacketType::HandshakeResponse: {
            if (hosting || session_.State() != ConnectionState::Handshaking) break;
            common::protocol::HandshakeResponseMsg resp;
            if (!common::protocol::DecodeHandshakeResponse(payload, payload_size, resp)) {
                LogWarn("Malformed handshake response from host (packet protocol " +
                        std::to_string(hdr.protocol_version) + ", ours " +
                        std::to_string(common::kProtocolVersion) + "); ignored. The host may run another IV-COOP build.");
                break;
            }
            if (hdr.protocol_version != resp.host_protocol_version) {
                LogWarn("Handshake response has inconsistent protocol versions; ignored.");
                break;
            }
            join_deadline_ms_ = 0;
            session_.ApplyHandshakeResponse(resp);
            if (session_.State() == ConnectionState::Connected) bridge_->SetFriendlyFire(session_.Rules().friendly_fire);
            const auto ours = DescribeHandshake(session_.LocalInfo().protocol_version, session_.LocalInfo().episode,
                                                session_.LocalInfo().game_version);
            const auto theirs = DescribeHandshake(resp.host_protocol_version, resp.host_episode, resp.host_game_version);
            if (session_.State() == ConnectionState::Connected) {
                LogInfo("Joined session as player " + std::to_string(session_.LocalPlayerId() + 1) + " (host: " +
                        theirs + ").");
            } else {
                LogError("Join rejected: " + session_.LastErrorKey() + " (host said " +
                         (resp.accepted ? std::string("accepted") : resp.error_key) + "). Host: " + theirs +
                         "; ours: " + ours + ".");
            }
            if (session_.State() == ConnectionState::Connected && pending_join_) last_join_ = std::move(pending_join_);
            pending_join_.reset();
            if (resp.accepted && session_.State() == ConnectionState::Rejected) {
                transport_.DisconnectPeer(0, false);
            }
            break;
        }
        case PacketType::SessionSettings: {
            if (hosting) break; // host-authoritative rules; never echoed back
            common::protocol::SessionSettingsMsg settings;
            if (!common::protocol::DecodeSessionSettings(payload, payload_size, settings)) break;
            const bool ff_changed = settings.rules.friendly_fire != session_.Rules().friendly_fire;
            const bool revive_changed = settings.rules.auto_revive != session_.Rules().auto_revive;
            const bool cheats_changed = settings.rules.block_cheats_globally != session_.Rules().block_cheats_globally;
            session_.Rules() = settings.rules;
            bridge_->SetFriendlyFire(settings.rules.friendly_fire);
            if (ff_changed) LogInfo(std::string("Host turned friendly fire ") + (settings.rules.friendly_fire ? "ON." : "OFF."));
            if (revive_changed) LogInfo(std::string("Host turned auto revive ") + (settings.rules.auto_revive ? "ON." : "OFF."));
            if (cheats_changed) {
                LogInfo(std::string("Host turned cheat blocking ") + (settings.rules.block_cheats_globally ? "ON." : "OFF."));
            }
            SyncOverlayState();
            break;
        }
        case PacketType::PlayerDamageEvent: {
            if (!session_.Rules().friendly_fire) break;
            common::protocol::PlayerDamageEventMsg damage;
            if (!common::protocol::DecodePlayerDamageEvent(payload, payload_size, damage)) break;
            if (hosting) {
                if (!peer || peer->player_id != damage.attacker_id) break; // only report your own hits
                if (damage.target_id == session_.LocalPlayerId()) {
                    bridge_->ApplyDamageToLocalPlayer(damage.amount);
                } else if (const auto target = session_.GetSlotByPlayerId(damage.target_id)) {
                    if (target->peer_id < peer_connections_.size() && peer_connections_[target->peer_id] != 0) {
                        transport_.Send(target->peer_id, NetChannel::ReliableOrdered,
                                        common::protocol::EncodePlayerDamageEvent(damage), peer_connections_[target->peer_id]);
                    }
                }
            } else if (damage.target_id == session_.LocalPlayerId()) {
                bridge_->ApplyDamageToLocalPlayer(damage.amount); // applied only, never re-sent
            }
            break;
        }
        case PacketType::WorldRoster: {
            if (hosting) break;
            common::protocol::WorldRosterMsg roster;
            if (!common::protocol::DecodeWorldRoster(payload, payload_size, roster)) break;
            for (uint16_t id : world_sync_.ApplyRoster(roster)) bridge_->RemoveWorldEntity(id);
            break;
        }
        case PacketType::WorldPedBatch: {
            if (hosting) break; // buffer the first host batch before replacing local traffic
            common::protocol::WorldEntityBatchMsg batch;
            if (!common::protocol::DecodeWorldEntityBatch(payload, payload_size, batch)) break;
            std::erase_if(batch.entities, [&](const auto& entity) {
                return entity.kind == common::protocol::WorldEntityKind::Vehicle &&
                       vehicle_sync_.FindVehicle(common::WorldVehicleNetId(entity.id));
            });
            world_sync_.ApplyBatch(batch, receive_time_ms);
            break;
        }
        case PacketType::WorldDamageEvent: {
            if (!hosting || !peer || peer->is_host) break; // clients report, only the host applies
            common::protocol::WorldDamageMsg damage;
            if (!common::protocol::DecodeWorldDamage(payload, payload_size, damage)) break;
            const auto& allowed = peer_world_rosters_[pkt.peer_id];
            if (!allowed || !std::ranges::binary_search(*allowed, damage.entity_id)) break;
            bridge_->ApplyWorldDamage(damage.entity_id, damage.amount);
            break;
        }
        case PacketType::WorldExplosion: {
            common::protocol::ExplosionMsg explosion;
            if (!common::protocol::DecodeExplosion(payload, payload_size, explosion)) break;
            const bool friendly_fire = session_.Rules().friendly_fire;
            if (hosting) {
                if (!peer || peer->is_host || explosion.source != peer->player_id) break; // only your own
                explosion.by_player = true;
                bridge_->ReplayExplosion(explosion.type, explosion.position, !friendly_fire);
                SendToSession(NetChannel::ReliableOrdered, common::protocol::EncodeExplosion(explosion), pkt.peer_id);
            } else {
                if (explosion.source == session_.LocalPlayerId()) break; // never our own back
                bridge_->ReplayExplosion(explosion.type, explosion.position, explosion.by_player && !friendly_fire);
            }
            TraceOnce("explosion reproduced");
            break;
        }
        case PacketType::CheatPolicySync: {
            common::protocol::CheatNoticeMsg notice;
            if (!common::protocol::DecodeCheatNotice(payload, payload_size, notice)) break;
            if (hosting) {
                if (!peer || peer->player_id != notice.player_id) break; // only your own cheats
                SendToSession(NetChannel::ReliableOrdered, common::protocol::EncodeCheatNotice(notice), pkt.peer_id);
            } else if (notice.player_id == session_.LocalPlayerId()) {
                break; // our own notice relayed back: already shown
            }
            ShowCheatNotice(notice);
            break;
        }
        case PacketType::MissionStateSync: {
            if (hosting) break; // host-authoritative story; never echoed back
            common::protocol::MissionStateMsg mission;
            if (!common::protocol::DecodeMissionState(payload, payload_size, mission)) break;
            if (mission.state != host_mission_.state) {
                voted_this_cutscene_ = false;
                LogInfo(mission.state == common::MissionFlowState::InCutscene ? "Host cutscene started."
                        : mission.state == common::MissionFlowState::InMission ? "Host mission running: '" + mission.mission + "'."
                        : "Host back to free roam.");
            }
            host_mission_ = mission;
            SetCutsceneMode(mission.state == common::MissionFlowState::InCutscene);
            break;
        }
        case PacketType::MissionRewardSync: {
            if (hosting) break; // only the host measures rewards; never echoed back
            common::protocol::MissionRewardMsg reward;
            if (!common::protocol::DecodeMissionReward(payload, payload_size, reward)) break;
            bridge_->AddLocalMoney(reward.amount);
            last_reward_ = reward;
            reward_hud_until_ms_ = SteadyNowMs() + 6000;
            LogInfo("Mission reward from the host: $" + std::to_string(reward.amount) + ".");
            break;
        }
        case PacketType::CutsceneSkipVote: {
            if (!hosting || !peer) break;
            common::protocol::CutsceneSkipVoteMsg vote;
            if (!common::protocol::DecodeCutsceneSkipVote(payload, payload_size, vote) || vote.player_id != peer->player_id) break;
            if (mission_.State() != common::MissionFlowState::InCutscene) break;
            cutscene_.RegisterSkipVote(vote.player_id);
            next_mission_check_ms_ = 0; // count it (and maybe skip) on the next tick
            break;
        }
        case PacketType::MissionForceStart: {
            if (hosting) break;
            common::protocol::SpawnPointMsg spawn;
            if (!common::protocol::DecodeMissionPull(payload, payload_size, spawn)) break;
            LogInfo("Host is pulling everyone in for the mission.");
            pending_spawn_ = spawn; // same safe teleport as joining (skipped if already within 25 m)
            break;
        }
        case PacketType::WorldWantedSync: {
            common::protocol::WantedLevelMsg wanted;
            if (!common::protocol::DecodeWantedLevel(payload, payload_size, wanted)) break;
            if (hosting) {
                // A client reports more stars than the session: raise the host (broadcast follows).
                if (!peer || peer->player_id != wanted.player_id) break;
                const auto local = bridge_->ReadWantedLevel();
                if (local && wanted.level > *local) bridge_->ApplyWantedLevel(wanted.level);
            } else {
                // Follow the host's level exactly (up or down); never echoed back.
                shared_wanted_ = wanted.level;
                const auto local = bridge_->ReadWantedLevel();
                if (local && *local != wanted.level) bridge_->ApplyWantedLevel(wanted.level);
            }
            break;
        }
        case PacketType::PlayerSpawnPoint: {
            if (hosting || spawn_handled_ || pending_spawn_) break; // host-authoritative, once per join
            common::protocol::SpawnPointMsg spawn;
            if (!common::protocol::DecodeSpawnPoint(payload, payload_size, spawn)) break;
            pending_spawn_ = spawn;
            break;
        }
        case PacketType::WorldEnvironmentSync: {
            if (hosting) break; // host-authoritative; never echoed back
            common::protocol::WorldEnvironmentMsg env;
            if (!common::protocol::DecodeWorldEnvironment(payload, payload_size, env)) break;
            if (!environment_applied_) {
                LogInfo("Clock and weather now follow the host (" + std::to_string(env.hour) + ":" +
                        (env.minute < 10 ? "0" : "") + std::to_string(env.minute) + ", weather " +
                        std::to_string(env.weather) + ").");
            }
            environment_applied_ = true;
            bridge_->ApplyEnvironment(env);
            break;
        }
        case PacketType::PlayerRoster: {
            if (transport_.IsHost()) break;
            common::protocol::PlayerRosterMsg roster;
            if (!common::protocol::DecodePlayerRoster(payload, payload_size, roster)) break;
            session_.ApplyRoster(roster);
            for (const auto& entry : roster.players) {
                if (entry.player_id != session_.LocalPlayerId() &&
                    player_sync_.SetRemoteSkin(entry.player_id, entry.skin_model)) {
                    bridge_->DespawnRemotePed(entry.player_id); // spawned again in the new skin
                    LogInfo("Player " + std::to_string(entry.player_id + 1) + " now wears " + entry.skin_model + ".");
                }
            }
            break;
        }
        case PacketType::PlayerSkinChange: {
            if (!hosting || !peer) break; // clients learn skins from the roster
            common::protocol::PlayerSkinChangeMsg change;
            if (!common::protocol::DecodePlayerSkinChange(payload, payload_size, change)) break;
            if (peer->player_id != change.player_id || !episode_guard_.IsSkinAllowed(change.skin_model)) break;
            if (!session_.SetPlayerSkin(change.player_id, change.skin_model)) break;
            if (player_sync_.SetRemoteSkin(change.player_id, change.skin_model)) bridge_->DespawnRemotePed(change.player_id);
            LogInfo("Player " + std::to_string(change.player_id + 1) + " now wears " + change.skin_model + ".");
            BroadcastRoster();
            break;
        }
        case PacketType::PlayerDisconnect: {
            if (hosting) break;
            common::protocol::PlayerDisconnectMsg disc;
            if (!common::protocol::DecodePlayerDisconnect(payload, payload_size, disc)) break;
            if (!canReceivePlayer(disc.player_id)) break;
            player_sync_.RemovePlayer(disc.player_id);
            vehicle_sync_.RemovePlayerFromAllVehicles(disc.player_id);
            bridge_->DespawnRemotePed(disc.player_id);
            break;
        }
        case PacketType::PlayerSnapshot: {
            common::protocol::PlayerSnapshotMsg snap;
            if (!common::protocol::DecodePlayerSnapshot(payload, payload_size, snap)) break;
            if (!canReceivePlayer(snap.player_id) || !IsValidMotion(snap.position, snap.velocity)) break;
            if (hosting) {
                const auto seat = vehicle_sync_.FindPlayerSeat(snap.player_id);
                snap.vehicle_net_id = seat ? seat->first : 0;
                snap.seat_index = seat ? seat->second : int8_t{-1};
            }
            player_sync_.ApplyRemoteSnapshot(snap, receive_time_ms);
            if (snap.player_id < timeline_player_snapshots_.size()) ++timeline_player_snapshots_[snap.player_id];
            if (hosting) {
                SendToSession(NetChannel::UnreliableSequenced, common::protocol::EncodePlayerSnapshot(snap), pkt.peer_id);
            }
            break;
        }
        case PacketType::PlayerControls: {
            common::protocol::PlayerControlsMsg controls;
            if (!common::protocol::DecodePlayerControls(payload, payload_size, controls)) break;
            if (!canReceivePlayer(controls.player_id) || !std::ranges::all_of(controls.frames, [](const auto& frame) {
                    return IsValidMotion(frame.position, {});
                })) break;
            bridge_->ApplyRemoteControls(controls.player_id, controls.frames, receive_time_ms);
            if (hosting) {
                SendToSession(NetChannel::UnreliableSequenced, common::protocol::EncodePlayerControls(controls), pkt.peer_id);
            }
            break;
        }
        case PacketType::VehicleSnapshot: {
            common::protocol::VehicleSnapshotMsg snap;
            if (!common::protocol::DecodeVehicleSnapshot(payload, payload_size, snap)) break;
            if (!canReceivePlayer(snap.driver_id) || !IsValidMotion(snap.position, snap.velocity)) break;
            const auto* vehicle = vehicle_sync_.FindVehicle(snap.vehicle_net_id);
            if (!vehicle || vehicle->seats[0] != snap.driver_id || !episode_guard_.IsVehicleModelSyncable(vehicle->model_name)) break;
            snap.model_name = vehicle->model_name;
            const auto [x, y, z, w] = snap.rotation;
            const float length = std::hypot(std::hypot(x, y), std::hypot(z, w));
            if (length < 0.5f || length > 1.5f) break;
            snap.rotation = {x / length, y / length, z / length, w / length};
            snap.engine_health = std::clamp(snap.engine_health, 0.0f, 1000.0f);
            snap.body_health = std::clamp(snap.body_health, 0.0f, 1000.0f);
            ++timeline_vehicle_snapshots_;
            if (vehicle_sync_.ApplyRemoteSnapshot(snap, session_.LocalPlayerId(), receive_time_ms) && hosting) {
                SendToSession(NetChannel::UnreliableSequenced, common::protocol::EncodeVehicleSnapshot(snap), pkt.peer_id);
            }
            break;
        }
        case PacketType::VehicleOccupancyEvent: {
            common::protocol::VehicleOccupancyEventMsg ev;
            if (!common::protocol::DecodeVehicleOccupancyEvent(payload, payload_size, ev)) break;
            const bool local_rejection = !hosting && ev.player_id == session_.LocalPlayerId() &&
                (ev.seat_index > 0 || (ev.seat_index == 0 && common::WorldVehicleId(ev.vehicle_net_id))) &&
                ev.action == common::protocol::VehicleOccupancyAction::ForceEject;
            if (!local_rejection && !canReceivePlayer(ev.player_id)) break;
            if (!episode_guard_.IsVehicleModelSyncable(ev.model_name)) break;
            HandleVehicleOccupancy(ev, pkt);
            break;
        }
        case PacketType::VehicleParkedPose: {
            if (hosting) break;
            common::protocol::VehicleParkedPoseMsg pose;
            if (common::protocol::DecodeVehicleParkedPose(payload, payload_size, pose) && IsValidMotion(pose.position, {})) {
                vehicle_sync_.ApplyParkedPose(pose);
            }
            break;
        }
        case PacketType::PingProbe: {
            common::protocol::PingProbeMsg probe;
            if (!common::protocol::DecodePingProbe(payload, payload_size, probe)) break;
            if (!probe.is_pong) {
                probe.is_pong = true;
                transport_.Send(pkt.peer_id, NetChannel::UnreliableSequenced,
                                common::protocol::EncodePingProbe(probe), pkt.connection_id);
            }
            break;
        }
        default:
            break;
    }
}

void CoopRuntime::SendToSession(common::protocol::NetChannel channel, const std::vector<uint8_t>& bytes, uint8_t exclude_peer) {
    for (uint8_t peer = 1; peer < peer_connections_.size(); ++peer) {
        if (peer != exclude_peer && peer_connections_[peer] != 0 && session_.GetSlotByPeer(peer)) {
            transport_.Send(peer, channel, bytes, peer_connections_[peer]);
        }
    }
}

void CoopRuntime::BroadcastParkedPose(const std::optional<std::pair<common::EntityNetId, int8_t>>& previous_seat) {
    if (!previous_seat || previous_seat->second != 0) return;
    if (const auto pose = vehicle_sync_.GetParkedPose(previous_seat->first)) {
        SendToSession(common::protocol::NetChannel::ReliableOrdered, common::protocol::EncodeVehicleParkedPose(*pose));
    }
}

bool CoopRuntime::ChooseSkin(const std::string& model) {
    episode_guard_.SetActiveEpisode(bridge_->GetCurrentEpisode());
    const auto skins = episode_guard_.Skins();
    const auto match = std::ranges::find_if(skins, [&](std::string_view s) {
        return s.size() == model.size() && std::equal(s.begin(), s.end(), model.begin(), [](char a, char b) {
            return std::toupper(static_cast<unsigned char>(a)) == std::toupper(static_cast<unsigned char>(b));
        });
    });
    if (match == skins.end()) return false;
    local_skin_model_ = std::string(*match);
    LogInfo("Skin chosen: " + local_skin_model_ + ".");
    const auto state = session_.State();
    if (state == features::session::ConnectionState::Hosting) {
        if (session_.SetPlayerSkin(session_.LocalPlayerId(), local_skin_model_)) BroadcastRoster();
    } else if (state == features::session::ConnectionState::Connected && transport_.IsConnectedToHost()) {
        transport_.Send(0, common::protocol::NetChannel::ReliableOrdered,
                        common::protocol::EncodePlayerSkinChange({session_.LocalPlayerId(), local_skin_model_}));
    }
    return true;
}

void CoopRuntime::BroadcastRoster() {
    if (!transport_.IsHost()) return;
    const auto roster = session_.BuildRoster();
    SendToSession(common::protocol::NetChannel::ReliableOrdered, common::protocol::EncodePlayerRoster(roster));
}

void CoopRuntime::SyncOverlayState() {
    auto& m = overlay_.MenuState();
    m.active_episode = episode_guard_.ActiveEpisode();
    m.invite_code = session_.InviteCode();
    m.test_player = bridge_->TestPlayerActive();
    switch (relay_status_) {
        case net::RelayStatus::Registering: m.relay_key = "status.relay_connecting"; break;
        case net::RelayStatus::Ready: m.relay_key = "status.relay_ready"; break;
        case net::RelayStatus::Unreachable: m.relay_key = "status.relay_unreachable"; break;
        default: m.relay_key.clear(); break;
    }
    m.error_key = session_.LastErrorKey();
    m.rules = session_.Rules();
    m.player_name = local_player_name_;
    m.can_reconnect = CanReconnect();

    const auto metrics = transport_.GetMetrics();
    m.rtt_ms = metrics.rtt_ms;
    m.packet_loss_pct = metrics.packet_loss_pct;

    switch (session_.State()) {
        case features::session::ConnectionState::Hosting:
            m.status_key = "status.connected_host";
            break;
        case features::session::ConnectionState::Connecting:
            m.status_key = "status.connecting";
            break;
        case features::session::ConnectionState::Handshaking:
            m.status_key = "status.handshaking";
            break;
        case features::session::ConnectionState::Connected:
            m.status_key = "status.connected_client";
            break;
        case features::session::ConnectionState::Rejected:
            m.status_key = "error.connection_failed";
            break;
        case features::session::ConnectionState::Disconnected:
        default:
            m.status_key = "status.disconnected";
            break;
    }

    m.players.clear();
    const auto roster = session_.BuildRoster();
    for (const auto& entry : roster.players) {
        ui::PlayerRowView row{entry.player_id, entry.is_host, entry.name, entry.color, entry.ping_ms};
        if (const auto remote = player_sync_.GetRemotePlayer(entry.player_id)) row.health = static_cast<int32_t>(remote->health);
        m.players.push_back(row);
    }
}

} // namespace ivcoop::client
