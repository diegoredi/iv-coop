#include "game/skin_voices.hpp"
#include "features/player_sync/control_history.hpp"
#include "game/control_codec.hpp"
#include "game/control_playback.hpp"
#include "game/partner_rules.hpp"
#include "game/path_follower.hpp"
#include "game/player_pad.hpp"
#include "game/timeline_record.hpp"
#include "common/logging/timeline.hpp"
#include "game/signatures/ce_1_2_0_59.hpp"
#include "net/steam/steam_session.hpp"
#include "client/coop_runtime.hpp"
#include "common/logging/fault_info.hpp"
#include "common/logging/log.hpp"
#include "common/protocol/invite_code.hpp"
#include "common/protocol/messages.hpp"
#include "common/protocol/serializer.hpp"
#include "features/player_sync/player_sync_service.hpp"
#include "features/session/session_service.hpp"
#include "features/vehicle_sync/vehicle_sync_service.hpp"
#include "game/episode_guard.hpp"
#include "game/replica_motion.hpp"
#include "game/game_bridge.hpp"
#include "game/main_thread_queue.hpp"
#include "net/lan_discovery.hpp"
#include "net/snapshot_buffer.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <deque>
#include <stdexcept>
#include <cstring>
#include <sstream>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#undef near // windows.h's legacy near/far macros clash with parameter names here
#undef far
#endif

namespace {

int g_failures = 0;

void CheckImpl(bool cond, const char* expr, int line) {
    if (!cond) {
        std::cerr << "[FAIL] line " << line << ": " << expr << "\n";
        ++g_failures;
    }
}

#define CHECK(expr) CheckImpl(static_cast<bool>(expr), #expr, __LINE__)

bool Near(float a, float b, float eps = 1e-4f) {
    return std::fabs(a - b) <= eps;
}

class FakeGameBridge final : public ivcoop::game::IGameBridge {
public:
    explicit FakeGameBridge(ivcoop::common::Episode ep, std::string version = "1.2.0.59")
        : episode_(ep), version_(std::move(version)) {}

    ivcoop::common::Episode GetCurrentEpisode() const noexcept override { return episode_; }
    std::string GetExecutableVersion() const override { return version_; }

    bool ReadLocalPlayerSnapshot(ivcoop::common::protocol::PlayerSnapshotMsg& out) const override {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!has_local_snap_) return false;
        out = local_snap_;
        return true;
    }

    void SetLocalSnapshot(const ivcoop::common::protocol::PlayerSnapshotMsg& snap) {
        std::lock_guard<std::mutex> lock(mutex_);
        local_snap_ = snap;
        has_local_snap_ = true;
    }

    bool SpawnRemotePed(ivcoop::common::PlayerId id, const std::string& model, const ivcoop::common::Vec3&, float) override {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            spawned_models[id] = model;
        }
        spawned_count_.fetch_add(1);
        last_spawned_id_.store(id);
        return true;
    }

    void UpdateRemotePed(ivcoop::common::PlayerId id, const ivcoop::common::Vec3& pos, const ivcoop::common::Vec3&,
                         float, float pitch, uint16_t flags) override {
        std::lock_guard<std::mutex> lock(mutex_);
        last_remote_pos_ = pos;
        namespace Anim = ivcoop::common::protocol::PlayerAnimFlag;
        aim[id] = {(flags & (Anim::Aiming | Anim::Shooting)) != 0, pitch};
        last_flags[id] = flags;
        update_count_.fetch_add(1);
    }

    bool ReadLocalControls(ivcoop::common::protocol::PlayerControlFrame& out) override {
        if (local_controls) out = *local_controls;
        return local_controls.has_value();
    }
    void ApplyRemoteControls(ivcoop::common::PlayerId id, const std::vector<ivcoop::common::protocol::PlayerControlFrame>& frames,
                             uint64_t) override {
        remote_controls[id] = frames;
        ++controls_packets[id];
    }
    std::optional<ivcoop::common::protocol::PlayerControlFrame> local_controls;
    std::map<ivcoop::common::PlayerId, std::vector<ivcoop::common::protocol::PlayerControlFrame>> remote_controls;
    std::map<ivcoop::common::PlayerId, int> controls_packets;
    void DespawnRemotePed(ivcoop::common::PlayerId id) override {
        despawn_count_.fetch_add(1);
        std::lock_guard<std::mutex> lock(mutex_);
        ++despawns[id];
    }
    void SetLocalSkin(const std::string& model) override { wanted_skin = model; }
    std::map<ivcoop::common::PlayerId, std::string> spawned_models;
    std::map<ivcoop::common::PlayerId, int> despawns;
    std::string wanted_skin = "PLAYER";

    std::optional<int8_t> ReadLocalVehicle(ivcoop::common::PlayerId, ivcoop::common::protocol::VehicleSnapshotMsg& out) override {
        out = local_vehicle;
        return local_seat;
    }

    void LeaveLocalVehicleSeat(ivcoop::common::EntityNetId vehicle, int8_t seat) override {
        if (vehicle == local_vehicle.vehicle_net_id && local_seat == seat) ++local_leave_count;
    }

    bool BindWorldVehicle(ivcoop::common::EntityNetId vehicle, const std::string&, int8_t,
                          const ivcoop::common::Vec3* host_claim_position) override {
        const auto id = ivcoop::common::WorldVehicleId(vehicle);
        if (host_claim_position && std::ranges::none_of(world_entities, [id](const auto& entity) {
            return entity.id == id && entity.kind == ivcoop::common::protocol::WorldEntityKind::Vehicle;
        })) return false;
        if (!host_claim_position) mirrored.erase(id);
        bound_world_vehicle = vehicle;
        return true;
    }

    ivcoop::common::EntityNetId bound_world_vehicle = 0;
    std::optional<std::pair<ivcoop::common::EntityNetId, std::string>> world_entry;
    ivcoop::common::EntityNetId forgotten = 0;
    void ForgetVehicle(ivcoop::common::EntityNetId id) override { forgotten = id; }
    std::optional<std::pair<ivcoop::common::EntityNetId, std::string>> LocalWorldVehicleEntry() override { return world_entry; }

    void ApplyRemoteVehicle(ivcoop::common::EntityNetId id, const std::string& model, const ivcoop::common::Vec3& pos,
                            const ivcoop::common::Quat&, const ivcoop::common::Vec3& velocity, bool airborne) override {
        last_vehicle_transform = id;
        last_vehicle_model = model;
        last_vehicle_position = pos;
        last_vehicle_velocity = velocity;
        last_vehicle_airborne = airborne;
    }
    bool last_vehicle_airborne = false;

    void SetPedVehicleSeat(ivcoop::common::PlayerId, ivcoop::common::EntityNetId veh_id, int8_t seat,
                           ivcoop::common::protocol::VehicleOccupancyAction action) override {
        last_veh_id_.store(veh_id);
        last_seat_.store(seat);
        last_seat_action = action;
    }
    ivcoop::common::protocol::VehicleOccupancyAction last_seat_action = ivcoop::common::protocol::VehicleOccupancyAction::Exited;

    void SetRemotePedIdentity(ivcoop::common::PlayerId id, const std::string& name, ivcoop::common::PlayerId slot) override {
        std::lock_guard<std::mutex> lock(mutex_);
        identities[id] = {name, slot};
    }
    void SetRemotePedWeapon(ivcoop::common::PlayerId id, uint32_t weapon) override {
        std::lock_guard<std::mutex> lock(mutex_);
        weapons[id] = weapon;
    }
    bool ReadEnvironment(ivcoop::common::protocol::WorldEnvironmentMsg& out) const override {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!local_environment) return false;
        out = *local_environment;
        return true;
    }
    void ApplyEnvironment(const ivcoop::common::protocol::WorldEnvironmentMsg& env) override {
        std::lock_guard<std::mutex> lock(mutex_);
        applied_environment = env;
        ++apply_environment_count;
    }
    void ReleaseEnvironment() override { ++release_environment_count; }
    bool ReadSpawnPointNearLocalPlayer(ivcoop::common::protocol::SpawnPointMsg& out) const override {
        if (!spawn_point) return false;
        out = *spawn_point;
        return true;
    }
    TeleportResult TeleportLocalPlayer(const ivcoop::common::protocol::SpawnPointMsg& spawn) override {
        teleported_to = spawn;
        ++teleport_calls;
        return teleport_calls < 3 ? TeleportResult::InProgress : TeleportResult::Done; // multi-tick like the game
    }
    void SetFriendlyFire(bool enabled) override { friendly_fire = enabled; }
    uint32_t TakeDamageDealtTo(ivcoop::common::PlayerId id, uint32_t& weapon) override {
        const auto it = pending_damage.find(id);
        if (it == pending_damage.end()) return 0;
        const uint32_t amount = it->second;
        pending_damage.erase(it);
        weapon = 15;
        return amount;
    }
    void ApplyDamageToLocalPlayer(uint32_t amount) override { applied_damage.push_back(amount); }
    struct VehicleExtras { float engine = 0, body = 0; bool siren = false, horn = false; uint8_t radio = 0; };
    void ApplyRemoteVehicleState(ivcoop::common::EntityNetId id, float engine, float body, bool siren, bool horn,
                                 uint8_t radio) override {
        vehicle_extras[id] = {engine, body, siren, horn, radio};
    }
    struct Bodywork { uint8_t open = 0, damaged = 0, windows = 0; };
    void ApplyRemoteVehicleBodywork(ivcoop::common::EntityNetId id, uint8_t open, uint8_t damaged, uint8_t windows) override {
        bodywork[id] = {open, damaged, windows};
    }
    std::map<ivcoop::common::EntityNetId, Bodywork> bodywork;
    void ApplyRemoteVehicleLights(ivcoop::common::EntityNetId id, uint8_t lights) override { vehicle_lights[id] = lights; }
    std::map<ivcoop::common::EntityNetId, uint8_t> vehicle_lights;
    std::map<ivcoop::common::PlayerId, uint16_t> last_flags;
    bool IsLocalVehicleJumpCinematic() const override { return local_jump_cinematic; }
    void SetSharedVehicleCinematic(ivcoop::common::EntityNetId vehicle) override { cinematic_vehicle = vehicle; }
    bool local_jump_cinematic = false;
    ivcoop::common::EntityNetId cinematic_vehicle = 0;
    std::vector<ivcoop::common::protocol::WorldEntityState> CollectWorldEntities(
        const std::vector<ivcoop::common::Vec3>& focus) override {
        last_focus = focus;
        return world_entities;
    }
    bool IsWorldSimulationPaused() const override { return world_paused; }
    bool world_paused = false;
    void SetWorldMirror(bool enabled) override { mirror = enabled; }
    void ApplyWorldEntity(const ivcoop::common::protocol::WorldEntityState& s) override { mirrored[s.id] = s; }
    void RemoveWorldEntity(uint16_t id) override {
        mirrored.erase(id);
        removed.push_back(id);
    }
    std::vector<std::pair<uint16_t, uint32_t>> TakeWorldDamageDealt() override {
        auto hits = std::move(pending_world_hits);
        pending_world_hits.clear();
        return hits;
    }
    void ApplyWorldDamage(uint16_t id, uint32_t amount) override { applied_world_damage.emplace_back(id, amount); }
    std::optional<uint8_t> TakeCheatUsed() override {
        auto cheat = pending_cheat;
        pending_cheat.reset();
        return cheat;
    }
    void UndoCheat() override { ++cheat_undos; }
    MissionStatus ReadMissionStatus() override { return mission_status; }
    bool SkipCutscene() override {
        ++cutscene_skips;
        mission_status.cutscene = false;
        return true;
    }
    MissionStatus mission_status;
    int cutscene_skips = 0;
    void ProvideMissionVehicles(size_t partners) override { ++spare_requests; spare_partners = partners; }
    void ReleaseMissionVehicles() override { ++spare_releases; }
    int spare_requests = 0;
    size_t spare_partners = 0;
    int spare_releases = 0;
    std::optional<int32_t> ReadLocalMoney() const override { return money; }
    void AddLocalMoney(int32_t amount) override { money += amount; ++money_adds; }
    void SetPartnerHidden(ivcoop::common::PlayerId id, bool hidden) override { hidden_partners[id] = hidden; }
    void SetCutsceneProtection(bool enabled) override { cutscene_protected = enabled; }
    void DirectPoliceAtPartners(bool has_wanted) override { police_wanted = has_wanted; }
    std::optional<DetectedExplosion> DetectExplosion(const std::vector<ivcoop::common::Vec3>&, bool only_own) override {
        if (!next_explosion || (only_own && !next_explosion->by_local_player)) return std::nullopt;
        auto found = next_explosion;
        next_explosion.reset();
        return found;
    }
    void ReplayExplosion(uint8_t type, const ivcoop::common::Vec3& position, bool shield_local) override {
        replayed.push_back({type, position, shield_local});
    }
    std::optional<bool> police_wanted;
    std::optional<DetectedExplosion> next_explosion;
    struct Replayed {
        uint8_t type;
        ivcoop::common::Vec3 position;
        bool shield;
    };
    std::vector<Replayed> replayed;
    int32_t money = 0;
    int money_adds = 0;
    std::array<bool, ivcoop::common::kMaxPlayers> hidden_partners{};
    bool cutscene_protected = false;
    bool SetTestPlayer(bool enabled) override {
        if (enabled && !test_player_possible) return false;
        test_player = enabled;
        return true;
    }
    bool TestPlayerActive() const override { return test_player; }
    std::string TakeTimelineSecond() override {
        ++timeline_takes;
        return "  fake second " + std::to_string(timeline_takes) + "\n";
    }
    int timeline_takes = 0;
    bool test_player = false;
    bool test_player_possible = true;
    bool EnterNearestPartnerCarAsPassenger() override {
        ++passenger_entry_calls;
        return true;
    }
    int passenger_entry_calls = 0;
    std::vector<std::pair<uint16_t, uint32_t>> pending_world_hits;
    std::vector<std::pair<uint16_t, uint32_t>> applied_world_damage;
    std::optional<uint8_t> pending_cheat;
    int cheat_undos = 0;
    std::vector<ivcoop::common::protocol::WorldEntityState> world_entities;
    std::vector<ivcoop::common::Vec3> last_focus;
    bool mirror = false;
    std::map<uint16_t, ivcoop::common::protocol::WorldEntityState> mirrored;
    std::vector<uint16_t> removed;
    std::optional<uint8_t> ReadWantedLevel() const override { return wanted; }
    void ApplyWantedLevel(uint8_t level) override {
        wanted = level;
        ++wanted_applies;
    }
    std::map<ivcoop::common::EntityNetId, VehicleExtras> vehicle_extras;
    std::map<ivcoop::common::PlayerId, std::pair<bool, float>> aim;
    uint8_t wanted = 0;
    int wanted_applies = 0;
    bool IsLocalPlayerDown() const override { return down; }
    TeleportResult ReviveLocalPlayer(const std::optional<ivcoop::common::Vec3>& near, float) override {
        revive_near = near;
        if (++revive_calls % 3 != 0) return TeleportResult::InProgress; // multi-tick like the game
        down = false;
        return TeleportResult::Done;
    }
    void SetRespawnFallback(const std::optional<ivcoop::common::Vec3>& near, float) override {
        respawn_fallback = near;
        ++fallback_updates;
    }
    bool down = false;
    int revive_calls = 0;
    std::optional<ivcoop::common::Vec3> revive_near;
    std::optional<ivcoop::common::Vec3> respawn_fallback;
    int fallback_updates = 0;
    bool friendly_fire = false;
    std::map<ivcoop::common::PlayerId, uint32_t> pending_damage;
    std::vector<uint32_t> applied_damage;
    std::optional<ivcoop::common::protocol::SpawnPointMsg> spawn_point;
    std::optional<ivcoop::common::protocol::SpawnPointMsg> teleported_to;
    int teleport_calls = 0;

    std::map<ivcoop::common::PlayerId, std::pair<std::string, ivcoop::common::PlayerId>> identities;
    std::map<ivcoop::common::PlayerId, uint32_t> weapons;
    std::optional<ivcoop::common::protocol::WorldEnvironmentMsg> local_environment;
    std::optional<ivcoop::common::protocol::WorldEnvironmentMsg> applied_environment;
    int apply_environment_count = 0;
    int release_environment_count = 0;

    std::atomic<int> spawned_count_{0};
    std::atomic<int> update_count_{0};
    std::atomic<int> despawn_count_{0};
    std::atomic<int> last_spawned_id_{-1};
    std::atomic<uint32_t> last_veh_id_{0};
    std::atomic<int> last_seat_{-1};
    ivcoop::common::protocol::VehicleSnapshotMsg local_vehicle;
    std::optional<int8_t> local_seat;
    int local_leave_count = 0;
    ivcoop::common::EntityNetId last_vehicle_transform = 0;
    std::string last_vehicle_model;
    ivcoop::common::Vec3 last_vehicle_position;
    ivcoop::common::Vec3 last_vehicle_velocity;

private:
    ivcoop::common::Episode episode_;
    std::string version_;
    mutable std::mutex mutex_;
    bool has_local_snap_ = false;
    ivcoop::common::protocol::PlayerSnapshotMsg local_snap_{};
    ivcoop::common::Vec3 last_remote_pos_{};
};

void TestSerializerAndMessages() {
    using namespace ivcoop::common;
    using namespace ivcoop::common::protocol;

    // Primitive serializer round-trip
    ByteWriter writer;
    writer.WriteHeader(PacketType::ChatMessage, 10);
    writer.WriteU32(42);
    writer.WriteU64(987654321012ULL);
    writer.WriteF32(3.5f);
    writer.WriteBool(true);
    writer.WriteString("Liberty City");

    ByteReader reader(writer.Data().data(), writer.Data().size());
    PacketHeader hdr{};
    CHECK(reader.ReadHeader(hdr));
    CHECK(hdr.type == PacketType::ChatMessage);
    uint32_t u32 = 0;
    uint64_t u64 = 0;
    float f32 = 0.0f;
    bool b = false;
    std::string text;
    CHECK(reader.ReadU32(u32) && u32 == 42);
    CHECK(reader.ReadU64(u64) && u64 == 987654321012ULL);
    CHECK(reader.ReadF32(f32) && Near(f32, 3.5f));
    CHECK(reader.ReadBool(b) && b);
    CHECK(reader.ReadString(text) && text == "Liberty City");

    // Helper to unframe & verify header
    auto unframe = [](const std::vector<uint8_t>& raw, PacketType expected, const uint8_t*& p, size_t& sz) {
        PacketHeader h{};
        if (!UnframePacket(raw, h, p, sz)) return false;
        return h.type == expected && h.protocol_version == kProtocolVersion;
    };

    const uint8_t* p = nullptr;
    size_t sz = 0;

    // HandshakeRequest
    HandshakeRequestMsg hreq{kProtocolVersion, Episode::TLAD, "1.2.0.59", "Johnny", "player_tlad", 777};
    auto hreq_raw = EncodeHandshakeRequest(hreq);
    HandshakeRequestMsg hreq_out{};
    CHECK(unframe(hreq_raw, PacketType::HandshakeRequest, p, sz));
    CHECK(DecodeHandshakeRequest(p, sz, hreq_out));
    CHECK(hreq_out.episode == Episode::TLAD && hreq_out.player_name == "Johnny" && hreq_out.session_token == 777);

    // HandshakeResponse
    HandshakeResponseMsg hresp{true, 2, Episode::IV, kProtocolVersion, "1.2.0.59", "", {true, false, false, true, true, true}};
    auto hresp_raw = EncodeHandshakeResponse(hresp);
    HandshakeResponseMsg hresp_out{};
    CHECK(unframe(hresp_raw, PacketType::HandshakeResponse, p, sz));
    CHECK(DecodeHandshakeResponse(p, sz, hresp_out));
    CHECK(hresp_out.accepted && hresp_out.assigned_player_id == 2 && hresp_out.rules.friendly_fire);

    // PlayerRoster
    PlayerRosterMsg roster;
    roster.players.push_back({0, true, true, "Niko", "player", {66, 165, 245, 255}, 0});
    roster.players.push_back({1, false, true, "Roman", "ig_roman", {102, 187, 106, 255}, 34});
    auto roster_raw = EncodePlayerRoster(roster);
    PlayerRosterMsg roster_out;
    CHECK(unframe(roster_raw, PacketType::PlayerRoster, p, sz));
    CHECK(DecodePlayerRoster(p, sz, roster_out));
    CHECK(roster_out.players.size() == 2 && roster_out.players[1].ping_ms == 34);

    // PlayerSnapshot
    PlayerSnapshotMsg ps{1, 1500, {10.0f, 20.0f, 30.0f}, {1.0f, 2.0f, 0.0f}, 1.5f, -0.2f, 180.0f, 50.0f, 7, PlayerAnimFlag::InCover | PlayerAnimFlag::Aiming, 42, 1};
    auto ps_raw = EncodePlayerSnapshot(ps);
    PlayerSnapshotMsg ps_out{};
    CHECK(unframe(ps_raw, PacketType::PlayerSnapshot, p, sz));
    CHECK(DecodePlayerSnapshot(p, sz, ps_out));
    CHECK(ps_out.player_id == 1 && Near(ps_out.position.y, 20.0f) && ps_out.vehicle_net_id == 42 && ps_out.seat_index == 1);

    // VehicleSnapshot
    VehicleSnapshotMsg vs{99, 1, 2000, "infernus", {1.0f, 2.0f, 3.0f}, {0.0f, 0.0f, 0.0f, 1.0f}, {15.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.1f}, 950.0f, 900.0f, 0.2f, 0.8f, 0.0f, true, true, false, 4};
    vs.airborne = true;
    auto vs_raw = EncodeVehicleSnapshot(vs);
    VehicleSnapshotMsg vs_out{};
    CHECK(unframe(vs_raw, PacketType::VehicleSnapshot, p, sz));
    CHECK(DecodeVehicleSnapshot(p, sz, vs_out));
    CHECK(vs_out.vehicle_net_id == 99 && vs_out.model_name == "infernus" && vs_out.siren_on && vs_out.radio_station == 4 && vs_out.airborne);
    CHECK(vs_out.doors_open == 0 && vs_out.doors_damaged == 0 && vs_out.windows_broken == 0);
    // Bodywork (protocol 5): door/window masks round-trip; bits past the 6 doors/windows are rejected.
    vs.doors_open = 0b100001;     // front-left door and trunk
    vs.doors_damaged = 0b000010;  // front-right door
    vs.windows_broken = 0b010000; // window 4
    vs_raw = EncodeVehicleSnapshot(vs);
    CHECK(unframe(vs_raw, PacketType::VehicleSnapshot, p, sz));
    CHECK(DecodeVehicleSnapshot(p, sz, vs_out));
    CHECK(vs_out.doors_open == 0b100001 && vs_out.doors_damaged == 0b000010 && vs_out.windows_broken == 0b010000);
    {
        std::vector<uint8_t> bad_doors(p, p + sz);
        bad_doors[sz - 3] = 0x40; // a 7th door
        CHECK(!DecodeVehicleSnapshot(bad_doors.data(), bad_doors.size(), vs_out));
        std::vector<uint8_t> bad_windows(p, p + sz);
        bad_windows[sz - 1] = 0x80;
        CHECK(!DecodeVehicleSnapshot(bad_windows.data(), bad_windows.size(), vs_out));
        std::vector<uint8_t> bad_lights(p, p + sz);
        bad_lights[sz - 7] = 0x04; // lights byte sits before horn, radio, airborne and the 3 bodywork bytes
        CHECK(!DecodeVehicleSnapshot(bad_lights.data(), bad_lights.size(), vs_out));
        bad_lights[sz - 7] = VehicleLight::Headlights | VehicleLight::TaxiLight;
        CHECK(DecodeVehicleSnapshot(bad_lights.data(), bad_lights.size(), vs_out) && vs_out.lights == VehicleLight::Mask);
        std::vector<uint8_t> short_payload(p, p + sz - 1); // a protocol 4 snapshot has no bodywork
        CHECK(!DecodeVehicleSnapshot(short_payload.data(), short_payload.size(), vs_out));
    }

    // VehicleOccupancyEvent
    VehicleOccupancyEventMsg vo{2, 99, "taxi", 1, VehicleOccupancyAction::Entered};
    auto vo_raw = EncodeVehicleOccupancyEvent(vo);
    VehicleOccupancyEventMsg vo_out{};
    CHECK(unframe(vo_raw, PacketType::VehicleOccupancyEvent, p, sz));
    CHECK(DecodeVehicleOccupancyEvent(p, sz, vo_out));
    const VehicleParkedPoseMsg parked{99, {34.0f, 4.0f, 3.0f}, {0.0f, 0.0f, 0.0f, 1.0f}};
    const auto parked_raw = EncodeVehicleParkedPose(parked);
    VehicleParkedPoseMsg parked_out;
    CHECK(unframe(parked_raw, PacketType::VehicleParkedPose, p, sz));
    CHECK(DecodeVehicleParkedPose(p, sz, parked_out));
    CHECK(parked_out.vehicle_net_id == parked.vehicle_net_id && Near(parked_out.position.x, parked.position.x));
    CHECK(Near(parked_out.rotation.w, parked.rotation.w));
    CHECK(sz > 0 && !DecodeVehicleParkedPose(p, sz - 1, parked_out));
    const auto invalid_pose = EncodeVehicleParkedPose({99, {}, {0.0f, 0.0f, 0.0f, 0.0f}});
    CHECK(unframe(invalid_pose, PacketType::VehicleParkedPose, p, sz));
    CHECK(!DecodeVehicleParkedPose(p, sz, parked_out));
    CHECK(vo_out.player_id == 2 && vo_out.seat_index == 1 && vo_out.action == VehicleOccupancyAction::Entered);

    // InviteCode round-trip + corruption rejection
    InviteEndpoint ep{{192, 168, 1, 55}, 7788, 123456789u};
    std::string code = EncodeInviteCode(ep);
    auto decoded = DecodeInviteCode(code);
    CHECK(decoded.has_value());
    CHECK(decoded->ipv4 == ep.ipv4 && decoded->port == ep.port && decoded->session_token == ep.session_token);
    code[0] = (code[0] == '0') ? '1' : '0';
    CHECK(!DecodeInviteCode(code).has_value());
}

void TestLanSessionSelection() {
    using namespace ivcoop::common;
    using ivcoop::net::LanServerBeacon;
    using ivcoop::net::LanSessionList;
    LanSessionList sessions;
    LanServerBeacon first{"192.168.1.10", 7788, kProtocolVersion, Episode::IV, 1, 4, 11, "Host"};
    auto second = first;
    second.game_port = 7800;
    second.session_token = 22;
    auto incompatible = first;
    incompatible.host_ip = "192.168.1.20";
    incompatible.episode = Episode::TLAD;

    sessions.Update({first, second, incompatible}, Episode::IV, 100);
    CHECK(sessions.Size() == 2 && sessions.Selected() && sessions.Selected()->SameEndpoint(first));
    sessions.SelectNext();
    CHECK(sessions.Selected() && sessions.Selected()->SameEndpoint(second));

    second.player_count = 2;
    sessions.Update({second, first}, Episode::IV, 1100);
    CHECK(sessions.Size() == 2 && sessions.Selected() && sessions.Selected()->SameEndpoint(second) &&
          sessions.Selected()->player_count == 2);
    auto full = second;
    full.player_count = full.max_players;
    sessions.Update({full}, Episode::IV, 1200);
    CHECK(sessions.Size() == 1 && sessions.Selected() && sessions.Selected()->SameEndpoint(first));
    sessions.Update({incompatible}, Episode::TLAD, 1300);
    CHECK(sessions.Size() == 1 && sessions.Selected() && sessions.Selected()->SameEndpoint(incompatible));

    sessions.Update({first, second}, Episode::IV, 2000);
    sessions.Update({second}, Episode::IV, 6500);
    sessions.Update({}, Episode::IV, 7000);
    CHECK(sessions.Size() == 1 && sessions.Selected() && sessions.Selected()->SameEndpoint(second));
    sessions.SelectNext();
    CHECK(sessions.Selected() && sessions.Selected()->SameEndpoint(second));
    sessions.Clear();
    sessions.SelectNext();
    CHECK(sessions.Size() == 0 && !sessions.Selected());
}

void TestMainThreadQueue() {
    using ivcoop::game::MainThreadQueue;
    MainThreadQueue queue;
    std::vector<int> executed;
    const auto record = [&](int value) { return [&, value] { executed.push_back(value); }; };

    queue.EnqueueTransient(record(1), 10);
    queue.Enqueue(record(2));
    queue.EnqueueTransient(record(3), 20);
    queue.Drain(10);
    CHECK(executed == (std::vector<int>{2, 3}));

    executed.clear();
    queue.Enqueue(record(-1));
    const auto limit = static_cast<int>(MainThreadQueue::kMaxTransientTasks);
    for (int i = 0; i < limit; ++i) queue.EnqueueTransient(record(i), 50);
    queue.Enqueue(record(-2));
    queue.EnqueueTransient(record(limit), 50);
    queue.Drain(30);
    std::vector<int> expected{-1};
    for (int i = 1; i < limit; ++i) expected.push_back(i);
    expected.push_back(-2);
    expected.push_back(limit);
    CHECK(executed == expected);

    queue.Enqueue(record(1));
    queue.EnqueueTransient(record(2), 50);
    queue.Clear();
    queue.Drain(30);
    CHECK(executed == expected);
}

void TestSnapshotBuffers() {
    ivcoop::net::SnapshotBuffer buf;
    buf.Push({100, {0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, 0.0f});
    buf.Push({200, {10.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, 0.5f});
    buf.Push({150, {99.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, 0.0f}); // out-of-order dropped
    auto mid = buf.Sample(150);
    CHECK(mid.has_value());
    CHECK(Near(mid->position.x, 5.0f));
    CHECK(Near(mid->heading_rad, 0.25f));

    // Capped extrapolation (max 150ms)
    auto extrap = buf.Sample(5000);
    CHECK(extrap.has_value());
    CHECK(Near(extrap->position.x, 10.15f));

    buf.Push({250, {700.0f, 0.0f, 0.0f}, {}, 1.0f});
    buf.Push({225, {11.0f, 0.0f, 0.0f}, {}, 0.5f});
    const auto teleported = buf.Sample(220);
    CHECK(buf.Size() == 1 && teleported && Near(teleported->position.x, 700.0f));
    buf.Push({300, {701.0f, 0.0f, 0.0f}, {}, 1.0f});
    const auto resumed = buf.Sample(275);
    CHECK(resumed && Near(resumed->position.x, 700.5f));
    buf.Push({800, {703.0f, 0.0f, 0.0f}, {}, 1.0f});
    const auto after_gap = buf.Sample(750);
    CHECK(buf.Size() == 1 && after_gap && Near(after_gap->position.x, 703.0f));

    ivcoop::net::VehicleSnapshotBuffer vbuf;
    vbuf.Push({100, {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f}, {}});
    vbuf.Push({200, {0.0f, 20.0f, 0.0f}, {0.0f, 0.0f, 0.70710678f, 0.70710678f}, {0.0f, 0.0f, 0.0f}, {}});
    auto vmid = vbuf.Sample(150);
    CHECK(vmid.has_value());
    CHECK(Near(vmid->position.y, 10.0f));
    CHECK(Near(vmid->rotation.z, 0.382683f, 1e-3f));

    vbuf.Push({300, {0.0f, 50.0f, 0.0f}, {}, {0.0f, 100.0f, 0.0f}, {}});
    const auto fast_vehicle = vbuf.Sample(250);
    CHECK(vbuf.Size() == 3 && fast_vehicle && Near(fast_vehicle->position.y, 35.0f));
    vbuf.Push({350, {0.0f, 500.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 1.2f}, {}, {}});
    const auto relocated_vehicle = vbuf.Sample(325);
    CHECK(vbuf.Size() == 1 && relocated_vehicle && Near(relocated_vehicle->position.y, 500.0f) &&
          Near(relocated_vehicle->rotation.w, 1.0f));

    // Past the newest sample the turn goes on too (shown at the present, as sa-coop does): 10 deg per 100 ms
    // between the last two samples -> another 5 deg 50 ms later.
    ivcoop::net::VehicleSnapshotBuffer turning;
    const auto yaw_q = [](float deg) {
        const float h = deg * 3.14159265f / 360.0f;
        return ivcoop::common::Quat{0.0f, 0.0f, std::sin(h), std::cos(h)};
    };
    turning.Push({100, {0.0f, 0.0f, 0.0f}, yaw_q(0.0f), {0.0f, 1.0f, 0.0f}, {}});
    turning.Push({200, {0.0f, 0.1f, 0.0f}, yaw_q(10.0f), {0.0f, 1.0f, 0.0f}, {}});
    const auto ahead = turning.Sample(250);
    CHECK(ahead && Near(ahead->rotation.z, yaw_q(15.0f).z, 1e-3f) && Near(ahead->position.y, 0.15f));
    // A sent angular velocity wins over the estimate.
    ivcoop::net::VehicleSnapshotBuffer spun;
    spun.Push({100, {}, yaw_q(0.0f), {}, {0.0f, 0.0f, 1.0f}});
    const auto spun_ahead = spun.Sample(200); // 1 rad/s for 0.1 s
    CHECK(spun_ahead && Near(spun_ahead->rotation.z, std::sin(0.05f), 1e-3f));
}

void TestSessionPlayerAndVehicleServices() {
    using namespace ivcoop::common;
    using namespace ivcoop::common::protocol;
    using namespace ivcoop::features;

    // Session slot management + validation
    session::SessionService host_session;
    host_session.StartHost({kProtocolVersion, Episode::IV, "1.2.0.59"}, "HostNiko", "player", {127, 0, 0, 1}, 7788, 999);
    CHECK(host_session.ConnectedPlayerCount() == 1);

    auto bad_ep = host_session.HandleHandshakeRequest(1, {kProtocolVersion, Episode::TBoGT, "1.2.0.59", "Luis", "player", 999});
    CHECK(!bad_ep.accepted && bad_ep.error_key == "error.episode_mismatch");

    auto bad_tok = host_session.HandleHandshakeRequest(1, {kProtocolVersion, Episode::IV, "1.2.0.59", "P2", "player", 111});
    CHECK(!bad_tok.accepted && bad_tok.error_key == "error.invalid_token");

    auto ok1 = host_session.HandleHandshakeRequest(1, {kProtocolVersion, Episode::IV, "1.2.0.59", "P2", "player", 999});
    auto ok2 = host_session.HandleHandshakeRequest(2, {kProtocolVersion, Episode::IV, "1.2.0.59", "P3", "player", 999});
    auto ok3 = host_session.HandleHandshakeRequest(3, {kProtocolVersion, Episode::IV, "1.2.0.59", "P4", "player", 999});
    auto full = host_session.HandleHandshakeRequest(4, {kProtocolVersion, Episode::IV, "1.2.0.59", "P5", "player", 999});
    CHECK(ok1.accepted && ok2.accepted && ok3.accepted);
    CHECK(!full.accepted && full.error_key == "error.session_full");
    CHECK(host_session.ConnectedPlayerCount() == 4);

    // Disconnect frees slot for reconnect
    auto freed = host_session.HandlePeerDisconnected(2);
    CHECK(freed.has_value() && *freed == 2);
    CHECK(host_session.ConnectedPlayerCount() == 3);
    auto rejoin = host_session.HandleHandshakeRequest(5, {kProtocolVersion, Episode::IV, "1.2.0.59", "P3_back", "player", 999});
    CHECK(rejoin.accepted && rejoin.assigned_player_id == 2);

    // Player sync + echo prevention
    player_sync::PlayerSyncService psync;
    CHECK(!psync.ShouldApplyDamage(true, true, true));
    CHECK(!psync.ShouldApplyDamage(false, true, false));
    CHECK(psync.ShouldApplyDamage(true, true, false));
    psync.ApplyRemoteSnapshot({1, 100000, {0, 0, 0}, {0, 0, 0}, 0, 0, 200, 0, 0, 0, 0, -1}, 100);
    psync.ApplyRemoteSnapshot({1, 100100, {20, 0, 0}, {0, 0, 0}, 0, 0, 200, 0, 0, 0, 0, -1}, 200);
    psync.UpdateInterpolation(250, 100);
    auto rp = psync.GetRemotePlayer(1);
    CHECK(rp.has_value() && Near(rp->position.x, 10.0f));
    psync.ApplyRemoteSnapshot({1, 100200, {180.0f, 0, 0}, {}, 1.0f, 0, 200, 0, 0, 0, 0, -1}, 260);
    psync.UpdateInterpolation(260, 100);
    rp = psync.GetRemotePlayer(1);
    CHECK(rp && Near(rp->position.x, 180.0f) && Near(rp->heading_rad, 1.0f));

    // Vehicle sync: driver + passenger + seat conflict + echo rejection + disconnect cleanup
    vehicle_sync::VehicleSyncService vsync;
    std::string reason;
    CHECK(vsync.ApplyOccupancyEvent({0, 50, "roman_taxi", 0, VehicleOccupancyAction::Entered}, reason));
    CHECK(vsync.ApplyOccupancyEvent({1, 50, "roman_taxi", 1, VehicleOccupancyAction::Entered}, reason));
    CHECK(!vsync.ApplyOccupancyEvent({2, 50, "roman_taxi", 0, VehicleOccupancyAction::Entered}, reason));
    CHECK(reason == "seat_occupied");

    VehicleSnapshotMsg echo_snap;
    echo_snap.vehicle_net_id = 50;
    echo_snap.driver_id = 2;
    echo_snap.timestamp_ms = 500;
    CHECK(!vsync.ApplyRemoteSnapshot(echo_snap, 0, 500)); // Local player 0 is driver -> ignore echo

    vsync.RemovePlayerFromAllVehicles(1);
    CHECK(!vsync.FindPlayerSeat(1).has_value());
    vsync.RemovePlayerFromAllVehicles(0);
    auto v = vsync.GetVehicle(50);
    CHECK(v.has_value() && !v->has_driver);
}

void TestVehicleStopsWhenDriverLeaves() {
    using namespace ivcoop::common;
    using namespace ivcoop::common::protocol;
    using ivcoop::features::vehicle_sync::VehicleSyncService;

    for (const bool disconnected : {false, true}) {
        VehicleSyncService service;
        constexpr EntityNetId taxi = 50;
        const VehicleOccupancyEventMsg driver{1, taxi, "TAXI", 0, VehicleOccupancyAction::Entered};
        const VehicleOccupancyEventMsg passenger{2, taxi, "TAXI", 1, VehicleOccupancyAction::Entered};
        std::string reason;
        CHECK(service.ApplyOccupancyEvent(driver, reason));
        CHECK(service.ApplyOccupancyEvent(passenger, reason));

        VehicleSnapshotMsg moving;
        moving.vehicle_net_id = taxi;
        moving.driver_id = driver.player_id;
        moving.position.x = 10.0f;
        moving.velocity.x = 10.0f;
        moving.angular_velocity.z = 1.0f;
        CHECK(service.ApplyRemoteSnapshot(moving, 0, 1000));
        CHECK(service.ApplyOccupancyEvent(driver, reason));
        service.UpdateInterpolation(1050, 0);
        const auto rendered = service.GetVehicle(taxi);
        CHECK(rendered && Near(rendered->position.x, 10.5f));

        if (disconnected) {
            service.RemovePlayerFromAllVehicles(driver.player_id);
        } else {
            auto exited = driver;
            exited.action = VehicleOccupancyAction::Exited;
            CHECK(service.ApplyOccupancyEvent(exited, reason));
        }
        CHECK(!service.ApplyRemoteSnapshot(moving, 0, 1100)); // Delayed packet from the former driver.
        service.UpdateInterpolation(1300, 0);
        const auto stopped = service.GetVehicle(taxi);
        CHECK(stopped && stopped->has_pose && !stopped->has_driver && stopped->buffer.Size() == 0);
        CHECK(stopped && Near(stopped->position.x, 10.5f) && Near(stopped->velocity.x, 0.0f) &&
              Near(stopped->angular_velocity.z, 0.0f));
        CHECK(service.FindPlayerSeat(passenger.player_id) == std::make_pair(taxi, int8_t{1}));

        CHECK(service.ApplyOccupancyEvent(driver, reason));
        moving.position.x = 12.0f;
        CHECK(service.ApplyRemoteSnapshot(moving, 0, 1350));
        const auto restarted = service.GetVehicle(taxi);
        CHECK(restarted && restarted->buffer.Size() == 1 && Near(restarted->position.x, 12.0f));
    }

    VehicleSyncService service;
    const VehicleParkedPoseMsg pose{74, {80.0f, 0.0f, 0.0f}, {}};
    std::string reason;
    CHECK(!service.ApplyParkedPose(pose));
    CHECK(service.ApplyOccupancyEvent({1, 74, "TAXI", 1, VehicleOccupancyAction::Entered}, reason));
    CHECK(service.ApplyParkedPose(pose));
    CHECK(service.ApplyOccupancyEvent({0, 74, "TAXI", 0, VehicleOccupancyAction::Entered}, reason));
    CHECK(!service.ApplyParkedPose(pose));
    VehicleSnapshotMsg host_pose;
    host_pose.vehicle_net_id = 74;
    host_pose.position.x = 82.0f;
    service.RememberLocalDriverPose(host_pose);
    CHECK(service.ApplyOccupancyEvent({0, 74, "TAXI", 0, VehicleOccupancyAction::Exited}, reason));
    const auto stopped = service.GetVehicle(74);
    CHECK(stopped && stopped->has_pose && Near(stopped->position.x, 82.0f));
}

void TestEnetLoopbackCoopRuntime() {
    using namespace ivcoop::client;
    using namespace ivcoop::common;
    using namespace ivcoop::common::protocol;
    using ivcoop::features::session::ConnectionState;

    auto host_bridge = std::make_shared<FakeGameBridge>(Episode::IV);
    auto client1_bridge = std::make_shared<FakeGameBridge>(Episode::IV);
    auto client2_bridge = std::make_shared<FakeGameBridge>(Episode::TBoGT);

    CoopRuntime host;
    CoopRuntime client1;
    CoopRuntime client2;

    host.Initialize(host_bridge);
    client1.Initialize(client1_bridge);
    client2.Initialize(client2_bridge);

    // Use port 0 so OS assigns a free UDP port automatically!
    CHECK(host.HostSession("NikoHost", {127, 0, 0, 1}, 0, 424242u));
    const uint16_t port = host.BoundPort();
    CHECK(port != 0);

    const std::string invite = host.Session().InviteCode();
    CHECK(!invite.empty());

    // Client 1 (matching IV episode) joins via Invite Code.
    CHECK(client1.JoinByInviteCode(invite, "RomanP2", "ig_roman"));

    // Client 2 (mismatched TBoGT episode) tries to join -> must be rejected cleanly.
    CHECK(client2.JoinByInviteCode(invite, "LuisWrongEp", "player"));

    // Pump main threads for up to 2.5 seconds until handshake settles.
    bool c1_connected = false;
    bool c2_rejected = false;
    for (int i = 0; i < 250; ++i) {
        host.TickMainThread();
        client1.TickMainThread();
        client2.TickMainThread();
        if (client1.Session().State() == ivcoop::features::session::ConnectionState::Connected) {
            c1_connected = true;
        }
        if (client2.Session().State() == ivcoop::features::session::ConnectionState::Rejected) {
            c2_rejected = true;
        }
        if (c1_connected && c2_rejected) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    CHECK(c1_connected);
    CHECK(c2_rejected);
    CHECK(client2.Session().LastErrorKey() == "error.episode_mismatch");
    CHECK(!client2.ReconnectLastSession());
    CHECK(!client1.ReconnectLastSession());
    CHECK(host.Session().ConnectedPlayerCount() == 2);
    CHECK(client1.Session().LocalPlayerId() == 1);

    // Client 1 sends position snapshots + enters taxi as passenger (seat 1).
    PlayerSnapshotMsg snap;
    snap.position = {100.0f, 200.0f, 15.0f};
    snap.velocity = {2.0f, 0.0f, 0.0f};
    snap.heading_rad = 1.25f;
    client1_bridge->SetLocalSnapshot(snap);
    client1.NotifyLocalVehicleOccupancy(77, "taxi", 1, VehicleOccupancyAction::Entered);

    bool host_got_remote = false;
    for (int i = 0; i < 150; ++i) {
        host.TickMainThread();
        client1.TickMainThread();
        if (host_bridge->spawned_count_.load() >= 1 && host_bridge->last_veh_id_.load() == 77) {
            host_got_remote = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    CHECK(host_got_remote);
    CHECK(host_bridge->last_seat_.load() == 1);
    CHECK(host.Vehicles().FindPlayerSeat(1).has_value());

    // Let a motion packet expire on the host's queue while the transport keeps polling.
    snap.position.x = 900.0f;
    client1_bridge->SetLocalSnapshot(snap);
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    client1.TickMainThread();
    std::this_thread::sleep_for(std::chrono::milliseconds(650));
    host.TickMainThread();
    const auto before_fresh_packet = host.Players().GetRemotePlayer(1);
    CHECK(before_fresh_packet && before_fresh_packet->position.x < 200.0f);
    for (int i = 0; i < 100; ++i) {
        client1.TickMainThread();
        host.TickMainThread();
        const auto remote = host.Players().GetRemotePlayer(1);
        if (remote && remote->position.x >= 900.0f) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    const auto after_fresh_packet = host.Players().GetRemotePlayer(1);
    CHECK(after_fresh_packet && after_fresh_packet->position.x >= 900.0f);

    // Client 1 disconnects cleanly -> host releases slot and despawns ped.
    client1.Disconnect();
    for (int i = 0; i < 150; ++i) {
        host.TickMainThread();
        if (host.Session().ConnectedPlayerCount() == 1 && host_bridge->despawn_count_.load() >= 1) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    CHECK(host.Session().ConnectedPlayerCount() == 1);
    CHECK(host_bridge->despawn_count_.load() >= 1);
    CHECK(!host.Vehicles().FindPlayerSeat(1).has_value());

    const auto wait_for_client = [&](ConnectionState state) {
        for (int i = 0; i < 250; ++i) {
            host.TickMainThread();
            client1.TickMainThread();
            if (client1.Session().State() == state) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return false;
    };
    CHECK(client1.Overlay().MenuState().can_reconnect);
    CHECK(client1.JoinDirect("127.0.0.1", port, 1, "Rejected attempt"));
    CHECK(wait_for_client(ConnectionState::Rejected));
    CHECK(client1.Session().LastErrorKey() == "error.invalid_token");
    CHECK(client1.Overlay().MenuState().can_reconnect);
    CHECK(client1.ReconnectLastSession());
    CHECK(wait_for_client(ConnectionState::Connected));
    CHECK(!client1.Overlay().MenuState().can_reconnect);
    const auto reconnected = host.Session().GetSlotByPlayerId(client1.Session().LocalPlayerId());
    CHECK(reconnected && reconnected->name == "RomanP2" && reconnected->skin_model == "ig_roman");

    client2.Shutdown();
    host.Shutdown();
    CHECK(wait_for_client(ConnectionState::Disconnected));
    CHECK(client1.Overlay().MenuState().can_reconnect);
    client1.Shutdown();
    CHECK(!client1.Overlay().MenuState().can_reconnect);
}

void TestParkedPoseBroadcast(bool driver_disconnects) {
    using namespace ivcoop::common;
    using ivcoop::client::CoopRuntime;
    using ivcoop::features::session::ConnectionState;

    CoopRuntime host;
    CoopRuntime driver;
    CoopRuntime passenger;
    auto host_bridge = std::make_shared<FakeGameBridge>(Episode::IV);
    auto driver_bridge = driver_disconnects ? std::make_shared<FakeGameBridge>(Episode::IV) : host_bridge;
    auto passenger_bridge = std::make_shared<FakeGameBridge>(Episode::IV);
    host.Initialize(host_bridge);
    passenger.Initialize(passenger_bridge);
    CHECK(host.HostSession("Host", {127, 0, 0, 1}, 0));
    const auto invite = host.Session().InviteCode();
    const auto pump = [&](const auto& ready, bool tick_passenger = true) {
        for (int i = 0; i < 400; ++i) {
            host.TickMainThread();
            if (driver_disconnects) driver.TickMainThread();
            if (tick_passenger) passenger.TickMainThread();
            if (ready()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return false;
    };

    if (driver_disconnects) {
        driver.Initialize(driver_bridge);
        CHECK(driver.JoinByInviteCode(invite, "Driver"));
        CHECK(pump([&] { return driver.Session().State() == ConnectionState::Connected; }));
    }
    CHECK(passenger.JoinByInviteCode(invite, "Passenger"));
    CHECK(pump([&] { return passenger.Session().State() == ConnectionState::Connected; }));

    constexpr EntityNetId taxi = 51;
    driver_bridge->SetLocalSnapshot({});
    driver_bridge->local_vehicle.vehicle_net_id = taxi;
    driver_bridge->local_vehicle.model_name = "TAXI";
    driver_bridge->local_vehicle.position.x = 15.0f;
    driver_bridge->local_seat = int8_t{0};
    driver_bridge->local_jump_cinematic = true;
    CHECK(pump([&] {
        const auto moving = passenger.Vehicles().GetVehicle(taxi);
        return moving && moving->buffer.Size() >= 2 && Near(passenger_bridge->last_vehicle_position.x, 15.0f);
    }));
    CHECK(passenger_bridge->cinematic_vehicle == 0);
    passenger_bridge->local_vehicle = driver_bridge->local_vehicle;
    passenger_bridge->local_seat = int8_t{1};
    const auto passenger_id = passenger.Session().LocalPlayerId();
    const auto passenger_seat = std::make_pair(taxi, int8_t{1});
    CHECK(pump([&] { return host.Vehicles().FindPlayerSeat(passenger_id) == passenger_seat; }));
    CHECK(pump([&] { return passenger_bridge->cinematic_vehicle == taxi; }));
    CHECK(driver_bridge->cinematic_vehicle == 0);
    driver_bridge->local_jump_cinematic = false;
    CHECK(pump([&] { return passenger_bridge->cinematic_vehicle == 0; }));
    driver_bridge->local_jump_cinematic = true;
    CHECK(pump([&] { return passenger_bridge->cinematic_vehicle == taxi; }));
    passenger_bridge->local_seat = int8_t{-1};
    CHECK(pump([&] { return passenger_bridge->cinematic_vehicle == 0; }));
    passenger_bridge->local_seat = int8_t{1};
    CHECK(pump([&] { return passenger_bridge->cinematic_vehicle == taxi; }));

    // Hold the passenger's game ticks while the host sees the taxi arrive and the driver leave.
    constexpr float stopped_x = 35.0f;
    driver_bridge->local_vehicle.position.x = stopped_x;
    CHECK(pump([&] {
        const auto moving = host.Vehicles().GetVehicle(taxi);
        return moving && Near(moving->position.x, stopped_x);
    }, false));
    if (driver_disconnects) driver.Disconnect();
    else driver_bridge->local_seat = int8_t{-1};
    CHECK(pump([&] { return host.Vehicles().GetParkedPose(taxi).has_value(); }, false));
    CHECK(Near(passenger_bridge->last_vehicle_position.x, 15.0f));
    CHECK(pump([&] {
        const auto parked = passenger.Vehicles().GetParkedPose(taxi);
        return parked && Near(parked->position.x, stopped_x) && Near(passenger_bridge->last_vehicle_position.x, stopped_x);
    }));
    CHECK(passenger.Vehicles().FindPlayerSeat(passenger_id) == passenger_seat);
    CHECK(Near(passenger_bridge->last_vehicle_velocity.x, 0.0f));
    CHECK(passenger_bridge->cinematic_vehicle == 0);

    passenger.Shutdown();
    driver.Shutdown();
    host.Shutdown();
}

void TestFourPlayerVehicleSession(ivcoop::common::Episode episode) {
    using namespace ivcoop::common;
    using namespace ivcoop::common::protocol;
    using ivcoop::client::CoopRuntime;
    using ivcoop::features::session::ConnectionState;

    ivcoop::game::EpisodeGuard guard;
    CHECK(guard.SelectPartnerModel("ig_roman").empty());
    guard.SetActiveEpisode(Episode::IV);
    CHECK(guard.SelectPartnerModel("ig_roman") == "IG_ROMAN");
    guard.SetActiveEpisode(Episode::TLAD);
    CHECK(guard.SelectPartnerModel("ig_roman") == "M_Y_GBIK_LO_01");
    CHECK(guard.IsVehicleModelAllowed("taxi"));
    CHECK(!guard.IsVehicleModelAllowed("buzzard"));

    std::array<CoopRuntime, kMaxPlayers> players;
    CoopRuntime extra;
    auto extra_bridge = std::make_shared<FakeGameBridge>(episode);
    extra.Initialize(extra_bridge);
    std::array<std::shared_ptr<FakeGameBridge>, kMaxPlayers> bridges;
    for (size_t i = 0; i < players.size(); ++i) {
        bridges[i] = std::make_shared<FakeGameBridge>(episode);
        players[i].Initialize(bridges[i]);
        PlayerSnapshotMsg snapshot;
        snapshot.position.x = 50.0f * static_cast<float>(i);
        bridges[i]->SetLocalSnapshot(snapshot);
    }

    const auto pump = [&](const auto& ready) {
        for (int i = 0; i < 400; ++i) {
            for (auto& player : players) player.TickMainThread();
            extra.TickMainThread();
            if (ready()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return false;
    };

    CHECK(players[0].HostSession("Host", {127, 0, 0, 1}, 0));
    const auto invite = players[0].Session().InviteCode();
    players[1].Initialize(std::make_shared<FakeGameBridge>(episode, "1.2.0.58"));
    CHECK(players[1].JoinByInviteCode(invite, "Wrong build"));
    CHECK(pump([&] { return players[1].Session().State() == ConnectionState::Rejected; }));
    CHECK(players[1].Session().LastErrorKey() == "error.version_mismatch");
    players[1].Disconnect();
    players[1].Initialize(bridges[1]);
    CHECK(players[1].JoinByInviteCode(invite, "Driver"));
    CHECK(pump([&] { return players[1].Session().State() == ConnectionState::Connected; }));

    constexpr EntityNetId taxi = 42;
    bridges[1]->local_vehicle.vehicle_net_id = taxi;
    bridges[1]->local_vehicle.model_name = "TAXI";
    bridges[1]->local_vehicle.position = {36.0f, 24.0f, 4.0f};
    bridges[1]->local_seat = int8_t{0};
    CHECK(pump([&] { return bridges[0]->last_vehicle_transform == taxi; }));

    CHECK(players[2].JoinByInviteCode(invite, "Passenger"));
    CHECK(players[3].JoinByInviteCode(invite, "Observer"));
    CHECK(pump([&] {
        return players[2].Session().ConnectedPlayerCount() == kMaxPlayers &&
               players[3].Session().ConnectedPlayerCount() == kMaxPlayers &&
               bridges[2]->last_vehicle_transform == taxi && bridges[3]->last_vehicle_transform == taxi &&
               bridges[3]->spawned_count_ == kMaxPlayers - 1 && bridges[3]->update_count_ > 0;
    }));
    CHECK(Near(bridges[3]->last_vehicle_position.x, 36.0f));
    const auto passenger = players[2].Session().LocalPlayerId();
    bridges[2]->local_vehicle = bridges[1]->local_vehicle;
    bridges[2]->local_seat = int8_t{1};
    CHECK(pump([&] { return players[3].Vehicles().FindPlayerSeat(passenger) == std::make_pair(taxi, int8_t{1}); }));
    bridges[2]->local_seat = int8_t{-1};
    CHECK(pump([&] { return !players[3].Vehicles().FindPlayerSeat(passenger); }));

    // Both clients see seat 1 as free and take it before hearing from the host.
    for (size_t i : {2, 3}) {
        bridges[i]->local_vehicle = bridges[1]->local_vehicle;
        bridges[i]->local_seat = int8_t{1};
        players[i].NotifyLocalVehicleOccupancy(taxi, "TAXI", 1, VehicleOccupancyAction::Entered);
    }
    const auto contested = std::make_pair(taxi, int8_t{1});
    CHECK(pump([&] {
        const auto vehicle = players[0].Vehicles().GetVehicle(taxi);
        if (!vehicle || !vehicle->seats[1] || bridges[2]->local_leave_count + bridges[3]->local_leave_count != 1) return false;
        return players[2].Vehicles().FindPlayerSeat(*vehicle->seats[1]) == contested &&
               players[3].Vehicles().FindPlayerSeat(*vehicle->seats[1]) == contested;
    }));
    const size_t loser = bridges[2]->local_leave_count ? 2 : 3;
    const size_t winner = loser == 2 ? 3 : 2;
    const auto loser_id = players[loser].Session().LocalPlayerId();
    CHECK(!players[loser].Vehicles().FindPlayerSeat(loser_id));
    CHECK(players[0].Vehicles().FindPlayerSeat(players[winner].Session().LocalPlayerId()) == contested);

    // Simulate a leave task that has not yet finished, then a boarding attempt in another seat.
    const auto pending_until = std::chrono::steady_clock::now() + std::chrono::milliseconds(125);
    CHECK(pump([&] { return std::chrono::steady_clock::now() >= pending_until; }));
    CHECK(bridges[loser]->local_leave_count == 1);
    CHECK(!players[0].Vehicles().FindPlayerSeat(loser_id));
    bridges[loser]->local_seat = int8_t{2};
    CHECK(pump([&] { return players[winner].Vehicles().FindPlayerSeat(loser_id) == std::make_pair(taxi, int8_t{2}); }));

    bridges[1]->local_vehicle.velocity.x = 10.0f;
    CHECK(pump([&] { return bridges[loser]->last_vehicle_velocity.x > 0.0f; }));
    bridges[1]->local_seat = int8_t{-1};
    CHECK(pump([&] {
        const auto vehicle = players[loser].Vehicles().GetVehicle(taxi);
        return vehicle && !vehicle->has_driver && vehicle->seats[2] == loser_id &&
               Near(bridges[loser]->last_vehicle_velocity.x, 0.0f);
    }));

    CHECK(extra.JoinByInviteCode(invite, "Fifth player"));
    CHECK(pump([&] { return extra.Session().State() == ConnectionState::Rejected; }));
    CHECK(extra.Session().LastErrorKey() == "error.session_full");
    players[3].Disconnect();
    CHECK(pump([&] { return players[0].Session().ConnectedPlayerCount() == kMaxPlayers - 1; }));
    const auto stopped = players[0].Vehicles().GetVehicle(taxi);
    CHECK(stopped && stopped->has_pose && !stopped->has_driver);
    CHECK(extra.JoinByInviteCode(invite, "Replacement"));
    CHECK(pump([&] {
        return extra.Session().State() == ConnectionState::Connected && extra_bridge->last_vehicle_transform == taxi;
    }));
    CHECK(stopped && Near(extra_bridge->last_vehicle_position.x, stopped->position.x));
    CHECK(Near(extra_bridge->last_vehicle_velocity.x, 0.0f));
    CHECK(extra.Vehicles().FindPlayerSeat(passenger).has_value());
    bridges[2]->local_seat = int8_t{-1};
    CHECK(pump([&] { return !extra.Vehicles().GetVehicle(taxi); }));

    extra.Shutdown();
    for (auto& player : players) player.Shutdown();
}

} // namespace

std::string ReadWholeFile(const std::filesystem::path& path) {
    std::ifstream in(path);
    std::ostringstream oss;
    oss << in.rdbuf();
    return oss.str();
}

void TestDiagnosticLog() {
    namespace fs = std::filesystem;
    namespace logging = ivcoop::common::logging;
    const fs::path dir = fs::temp_directory_path() / "ivcoop_log_test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    const fs::path log_path = dir / "ivcoop.log";

    CHECK(logging::OpenLogFile(log_path));
    CHECK(logging::CurrentLogPath() == log_path);
    logging::LogInfo("first session line");
    logging::LogError("boom");
    std::string first = ReadWholeFile(log_path);
    CHECK(first.find("[INFO ] first session line") != std::string::npos);
    CHECK(first.find("[ERROR] boom") != std::string::npos);
    std::vector<std::string> recent;
    CHECK(logging::TryGetRecentLogLines(recent));
    CHECK(!recent.empty() && recent.back().find("[ERROR] boom") != std::string::npos);
    for (int i = 0; i < 200; ++i) logging::LogInfo("filler " + std::to_string(i));
    CHECK(logging::TryGetRecentLogLines(recent));
    CHECK(recent.size() <= 60 && recent.back().find("filler 199") != std::string::npos); // bounded ring

    // Re-opening keeps the last session as ivcoop.previous.log.
    CHECK(logging::OpenLogFile(log_path));
    logging::LogWarn("second session line");
    CHECK(ReadWholeFile(dir / "ivcoop.previous.log").find("first session line") != std::string::npos);
    CHECK(ReadWholeFile(log_path).find("first session line") == std::string::npos);

    // Connection failures must record their concrete reason, not just the UI error key.
    ivcoop::client::CoopRuntime runtime;
    runtime.Initialize(std::make_shared<FakeGameBridge>(ivcoop::common::Episode::IV));
    CHECK(!runtime.JoinByInviteCode("not-an-invite", "Tester"));
    const std::string joined = ReadWholeFile(log_path);
    CHECK(joined.find("[WARN ] second session line") != std::string::npos);
    CHECK(joined.find("valid invite code") != std::string::npos);

    logging::CloseLogFile();
    CHECK(logging::CurrentLogPath().empty());
    logging::LogInfo("not written after close");
    CHECK(ReadWholeFile(log_path).find("not written after close") == std::string::npos);
    fs::remove_all(dir, ec);
}

// Runs only when IVCOOP_TEST_RELAY="host:port" points at a running src/server/ivcoop_relay.py
// (tests/test_relay.py starts one and invokes this binary with --relay-only).
void TestRelayLoopback(const std::string& relay) {
    using namespace ivcoop::client;
    using namespace ivcoop::common;
    using ivcoop::features::session::ConnectionState;
    const auto colon = relay.rfind(':');
    CHECK(colon != std::string::npos);
    if (colon == std::string::npos) return;
    const std::string relay_host = relay.substr(0, colon);
    const auto relay_port = static_cast<uint16_t>(std::stoi(relay.substr(colon + 1)));

    CoopRuntime host;
    CoopRuntime client;
    CoopRuntime client2;
    auto host_bridge = std::make_shared<FakeGameBridge>(Episode::IV);
    auto guest_bridge = std::make_shared<FakeGameBridge>(Episode::IV);
    auto observer_bridge = std::make_shared<FakeGameBridge>(Episode::IV);
    host_bridge->SetLocalSnapshot({});
    guest_bridge->SetLocalSnapshot({});
    observer_bridge->SetLocalSnapshot({});
    host.Initialize(host_bridge);
    client.Initialize(guest_bridge);
    client2.Initialize(observer_bridge);
    host.SetRelayEndpoint(relay_host, relay_port);

    // Direct address deliberately unusable: the client can only arrive through the relay.
    CHECK(host.HostSession("RelayHost", {203, 0, 113, 7}, 0));
    CHECK(host.Session().InviteCode().empty());
    for (int i = 0; i < 300 && host.RelayStatus() != ivcoop::net::RelayStatus::Ready; ++i) {
        host.TickMainThread();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(host.RelayStatus() == ivcoop::net::RelayStatus::Ready);
    const std::string invite = host.Session().InviteCode();
    const auto decoded = protocol::DecodeInviteCode(invite);
    CHECK(decoded.has_value());
    if (!decoded) return;
    const auto& ip = decoded->ipv4;
    CHECK(std::to_string(ip[0]) + "." + std::to_string(ip[1]) + "." + std::to_string(ip[2]) + "." +
          std::to_string(ip[3]) == relay_host);
    CHECK(decoded->port == relay_port); // single-port relay: invite points at the relay itself

    // Two players behind the same relay port must still be distinct ENet peers.
    CHECK(client.JoinByInviteCode(invite, "RelayGuest"));
    CHECK(client2.JoinByInviteCode(invite, "RelayGuest2"));
    bool connected = false;
    for (int i = 0; i < 600 && !connected; ++i) {
        host.TickMainThread();
        client.TickMainThread();
        client2.TickMainThread();
        connected = client.Session().State() == ConnectionState::Connected &&
                    client2.Session().State() == ConnectionState::Connected &&
                    client.Session().ConnectedPlayerCount() == 3 && client2.Session().ConnectedPlayerCount() == 3;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(connected);
    CHECK(host.Session().ConnectedPlayerCount() == 3);
    CHECK(client.Session().LocalPlayerId() != client2.Session().LocalPlayerId());
    protocol::WorldEntityState pedestrian;
    pedestrian.id = 9;
    pedestrian.model = 0x12345678;
    pedestrian.position.x = 10.0f;
    protocol::WorldEntityState car;
    car.id = 10;
    car.kind = protocol::WorldEntityKind::Vehicle;
    car.model = 0x87654321;
    car.position.x = 12.0f;
    host_bridge->world_entities = {pedestrian, car};
    const auto sync = [&](const auto& condition) {
        for (int i = 0; i < 300; ++i) {
            host.TickMainThread();
            client.TickMainThread();
            client2.TickMainThread();
            if (condition()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return false;
    };
    CHECK(sync([&] { return guest_bridge->mirrored.size() == 2 && observer_bridge->mirrored.size() == 2; }));
    host_bridge->world_entities = {pedestrian};
    CHECK(sync([&] {
        return !guest_bridge->mirrored.count(car.id) && !observer_bridge->mirrored.count(car.id) &&
               guest_bridge->mirrored.count(pedestrian.id) && observer_bridge->mirrored.count(pedestrian.id);
    }));
    client2.Shutdown();
    client.Shutdown();
    host.Shutdown();
}

std::string ReadEnv(const char* name) {
#ifdef _WIN32
    char* value = nullptr;
    size_t size = 0;
    std::string out;
    if (_dupenv_s(&value, &size, name) == 0 && value) out = value;
    std::free(value);
    return out;
#else
    const char* value = std::getenv(name);
    return value ? value : "";
#endif
}

void TestRemoteClock() {
    ivcoop::net::RemoteClock clock;
    // Sender sends every 33 ms (its own clock starts at 500000); arrivals jitter by 0..60 ms.
    const int jitter[] = {40, 5, 60, 12, 0, 55, 30, 8, 47, 20, 3, 58};
    uint64_t previous = 0;
    for (int i = 0; i < 12; ++i) {
        const uint64_t sent = 500000 + 33ull * i;
        const uint64_t arrived = 9000 + 33ull * i + jitter[i];
        const uint64_t local = clock.ToLocal(sent, arrived);
        CHECK(local <= arrived);            // never in the future
        if (i >= 5) CHECK(local - previous >= 33 && local - previous <= 34); // sender's spacing (+0.5% creep)
        previous = local;
    }
    // Duplicate/late packet does not move the clock; restart of the sender clock re-syncs.
    CHECK(clock.ToLocal(500000 + 33 * 3, 9500) < previous);
    const uint64_t resync = clock.ToLocal(100, 10000);
    CHECK(resync == 10000);
    // No sender timestamp: arrival time, strictly increasing.
    ivcoop::net::RemoteClock legacy;
    CHECK(legacy.ToLocal(0, 50) == 50);
    CHECK(legacy.ToLocal(0, 50) == 51);
}

void TestSharedWorldBasics() {
    using namespace ivcoop::client;
    using namespace ivcoop::common;
    using namespace ivcoop::common::protocol;
    using ivcoop::features::session::ConnectionState;

    // Codec: round trip + range validation.
    WorldEnvironmentMsg env{21, 45, 4};
    const auto bytes = EncodeWorldEnvironment(env);
    PacketHeader hdr{};
    const uint8_t* payload = nullptr;
    size_t size = 0;
    CHECK(UnframePacket(bytes, hdr, payload, size));
    CHECK(hdr.type == PacketType::WorldEnvironmentSync);
    WorldEnvironmentMsg decoded;
    CHECK(DecodeWorldEnvironment(payload, size, decoded));
    CHECK(decoded.hour == 21 && decoded.minute == 45 && decoded.weather == 4);
    const auto bad = EncodeWorldEnvironment({25, 0, 0});
    CHECK(UnframePacket(bad, hdr, payload, size));
    CHECK(!DecodeWorldEnvironment(payload, size, decoded));

    // EpisodeGuard: weapons come from data/episodes/*.json.
    ivcoop::game::EpisodeGuard guard;
    guard.SetActiveEpisode(Episode::IV);
    CHECK(guard.IsWeaponAllowed(0));    // unarmed
    CHECK(guard.IsWeaponAllowed(15));   // M4
    CHECK(!guard.IsWeaponAllowed(21));  // TLAD/TBoGT grenade launcher
    CHECK(!guard.IsWeaponAllowed(999));
    guard.SetActiveEpisode(Episode::TLAD);
    CHECK(guard.IsWeaponAllowed(27));   // Automatic 9mm
    CHECK(!guard.IsWeaponAllowed(29));  // .44 is TBoGT-only
    guard.SetActiveEpisode(Episode::TBoGT);
    CHECK(guard.IsWeaponAllowed(29));
    CHECK(guard.IsWeaponAllowed(41));   // parachute (WEAPON_PARACHUTE alias)

    // Vehicles: any model syncs (by hash), not only the manifest taxis.
    CHECK(ivcoop::game::EpisodeGuard::IsVehicleHashIdentifier("#1A2B3C4D"));
    CHECK(!ivcoop::game::EpisodeGuard::IsVehicleHashIdentifier("#1a2b3c4d"));
    CHECK(!ivcoop::game::EpisodeGuard::IsVehicleHashIdentifier("#1A2B3C4"));
    CHECK(!ivcoop::game::EpisodeGuard::IsVehicleHashIdentifier("SULTAN"));
    CHECK(guard.IsVehicleModelSyncable("#DEADBEEF"));
    CHECK(guard.IsVehicleModelSyncable("TAXI"));
    CHECK(!guard.IsVehicleModelSyncable("SULTAN")); // names only for manifest models
    guard.SetActiveEpisode(Episode::Unknown);
    CHECK(!guard.IsVehicleModelSyncable("#DEADBEEF"));

    // Loopback: clock/weather flow host -> client only; weapon + blip identity reach both sides.
    auto host_bridge = std::make_shared<FakeGameBridge>(Episode::IV);
    auto client_bridge = std::make_shared<FakeGameBridge>(Episode::IV);
    host_bridge->local_environment = env;
    client_bridge->local_environment = WorldEnvironmentMsg{6, 0, 1}; // must never be sent
    PlayerSnapshotMsg host_snap;
    host_snap.weapon_id = 15;
    host_bridge->SetLocalSnapshot(host_snap);
    host_bridge->spawn_point = SpawnPointMsg{{-120.5f, 940.25f, 14.75f}, 1.5f, 7, 0xABCDu};
    client_bridge->spawn_point = SpawnPointMsg{{1.0f, 2.0f, 3.0f}, 0.0f, 0, 0}; // a client never sends one
    PlayerSnapshotMsg client_snap;
    client_snap.weapon_id = 7;
    client_bridge->SetLocalSnapshot(client_snap);

    CoopRuntime host;
    CoopRuntime client;
    host.Initialize(host_bridge);
    client.Initialize(client_bridge);
    CHECK(host.HostSession("NikoHost", {127, 0, 0, 1}, 0, 5150u));
    CHECK(client.JoinByInviteCode(host.Session().InviteCode(), "Roman"));
    bool synced = false;
    for (int i = 0; i < 400 && !synced; ++i) {
        host.TickMainThread();
        client.TickMainThread();
        synced = client_bridge->applied_environment.has_value() &&
                 client_bridge->weapons.count(0) && client_bridge->weapons[0] == 15 &&
                 host_bridge->weapons.count(1) && host_bridge->weapons[1] == 7 &&
                 client_bridge->identities.count(0) && host_bridge->identities.count(1) &&
                 client_bridge->teleport_calls >= 3;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(synced);
    CHECK(client.Session().State() == ConnectionState::Connected);
    if (client_bridge->applied_environment) {
        CHECK(client_bridge->applied_environment->hour == 21);
        CHECK(client_bridge->applied_environment->weather == 4);
    }
    CHECK(host_bridge->apply_environment_count == 0); // no echo back to the host
    // Newcomer spawns next to the host exactly once (multi-tick teleport, then stops).
    CHECK(client_bridge->teleported_to.has_value());
    if (client_bridge->teleported_to) {
        CHECK(Near(client_bridge->teleported_to->position.x, -120.5f));
        CHECK(Near(client_bridge->teleported_to->position.z, 14.75f));
        CHECK(client_bridge->teleported_to->interior == 7 && client_bridge->teleported_to->room_key == 0xABCDu);
    }
    for (int i = 0; i < 20; ++i) {
        host.TickMainThread();
        client.TickMainThread();
    }
    CHECK(client_bridge->teleport_calls == 3);
    CHECK(host_bridge->teleport_calls == 0);
    CHECK(client_bridge->identities[0].first == "NikoHost" && client_bridge->identities[0].second == 0);
    CHECK(host_bridge->identities[1].first == "Roman" && host_bridge->identities[1].second == 1);

    // A non-taxi vehicle driven by the client reaches the host (previously only TAXI/TAXI2 synced).
    const EntityNetId sports_car = (EntityNetId{1} << 24) | 1;
    client_bridge->local_vehicle.vehicle_net_id = sports_car;
    client_bridge->local_vehicle.model_name = "#DEADBEEF";
    client_bridge->local_vehicle.position = {50.0f, 60.0f, 7.0f};
    client_bridge->local_seat = int8_t{0};
    for (int i = 0; i < 300 && host_bridge->last_vehicle_transform != sports_car; ++i) {
        host.TickMainThread();
        client.TickMainThread();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(host_bridge->last_vehicle_transform == sports_car);
    CHECK(host_bridge->last_vehicle_model == "#DEADBEEF");

    client.Disconnect();
    CHECK(client_bridge->release_environment_count == 1);
    host.Shutdown();
}

void TestFriendlyFire() {
    using namespace ivcoop::client;
    using namespace ivcoop::common;
    using namespace ivcoop::common::protocol;
    using ivcoop::features::session::ConnectionState;

    // Codec + validation.
    const auto bytes = EncodePlayerDamageEvent({1, 0, 35, 15});
    PacketHeader hdr{};
    const uint8_t* payload = nullptr;
    size_t size = 0;
    CHECK(UnframePacket(bytes, hdr, payload, size));
    PlayerDamageEventMsg decoded;
    CHECK(DecodePlayerDamageEvent(payload, size, decoded));
    CHECK(decoded.attacker_id == 1 && decoded.target_id == 0 && decoded.amount == 35 && decoded.weapon_id == 15);
    for (const auto& bad : {PlayerDamageEventMsg{1, 1, 10, 0}, PlayerDamageEventMsg{1, 0, 0, 0},
                            PlayerDamageEventMsg{1, 0, 5000, 0}, PlayerDamageEventMsg{9, 0, 10, 0}}) {
        const auto framed = EncodePlayerDamageEvent(bad);
        CHECK(UnframePacket(framed, hdr, payload, size));
        CHECK(!DecodePlayerDamageEvent(payload, size, decoded));
    }

    auto host_bridge = std::make_shared<FakeGameBridge>(Episode::IV);
    auto client_bridge = std::make_shared<FakeGameBridge>(Episode::IV);
    host_bridge->SetLocalSnapshot({});
    client_bridge->SetLocalSnapshot({});
    CoopRuntime host;
    CoopRuntime client;
    host.Initialize(host_bridge);
    client.Initialize(client_bridge);
    CHECK(host.HostSession("Host", {127, 0, 0, 1}, 0, 9090u));
    CHECK(client.JoinByInviteCode(host.Session().InviteCode(), "Guest"));
    const auto pump = [&](int ticks, const auto& done) {
        for (int i = 0; i < ticks && !done(); ++i) {
            host.TickMainThread();
            client.TickMainThread();
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    };
    pump(300, [&] { return client.Session().State() == ConnectionState::Connected &&
                           client.Players().GetRemotePlayer(0).has_value() && host.Players().GetRemotePlayer(1).has_value(); });
    CHECK(client.Session().State() == ConnectionState::Connected);

    // Off by default: hits are not reported.
    CHECK(!host_bridge->friendly_fire && !client_bridge->friendly_fire);
    client_bridge->pending_damage[0] = 40;
    pump(30, [] { return false; });
    CHECK(host_bridge->applied_damage.empty());

    // Host turns it on: rule reaches the client; hits now land on the other side only.
    CHECK(!client.ToggleFriendlyFire()); // clients cannot change host rules
    CHECK(host.ToggleFriendlyFire());
    pump(200, [&] { return client_bridge->friendly_fire; });
    CHECK(host_bridge->friendly_fire && client_bridge->friendly_fire);
    CHECK(client.Session().Rules().friendly_fire);
    client_bridge->pending_damage[0] = 30;   // client shoots the host
    host_bridge->pending_damage[1] = 25;     // host shoots the client
    pump(300, [&] { return !host_bridge->applied_damage.empty() && !client_bridge->applied_damage.empty(); });
    CHECK(host_bridge->applied_damage == std::vector<uint32_t>{30});
    CHECK(client_bridge->applied_damage == std::vector<uint32_t>{25});
    pump(30, [] { return false; });
    CHECK(host_bridge->applied_damage.size() == 1 && client_bridge->applied_damage.size() == 1); // no echo

    client.Shutdown();
    host.Shutdown();
}

void TestRevive() {
    using namespace ivcoop::client;
    using namespace ivcoop::common;
    using namespace ivcoop::common::protocol;
    using ivcoop::features::session::ConnectionState;

    auto host_bridge = std::make_shared<FakeGameBridge>(Episode::IV);
    auto client_bridge = std::make_shared<FakeGameBridge>(Episode::IV);
    PlayerSnapshotMsg host_snap;
    host_snap.position = {100.0f, 200.0f, 10.0f};
    host_snap.heading_rad = 0.0f; // facing north: "right" is +X
    host_bridge->SetLocalSnapshot(host_snap);
    PlayerSnapshotMsg client_snap;
    client_snap.position = {400.0f, 200.0f, 10.0f};
    client_bridge->SetLocalSnapshot(client_snap);
    CoopRuntime host;
    CoopRuntime client;
    host.Initialize(host_bridge);
    client.Initialize(client_bridge);
    CHECK(host.HostSession("Host", {127, 0, 0, 1}, 0, 7070u));
    CHECK(client.JoinByInviteCode(host.Session().InviteCode(), "Guest"));
    const auto pump = [&](int ticks, const auto& done) {
        for (int i = 0; i < ticks && !done(); ++i) {
            host.TickMainThread();
            client.TickMainThread();
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    };
    pump(300, [&] {
        const auto partner = client.Players().GetRemotePlayer(0);
        return client.Session().State() == ConnectionState::Connected && partner && partner->spawned &&
               Near(partner->position.x, 100.0f);
    });
    CHECK(client.Session().Rules().auto_revive); // on by default

    // Respawn safety net points next to the partner even before anyone goes down.
    pump(150, [&] { return client_bridge->respawn_fallback.has_value(); });
    CHECK(client_bridge->respawn_fallback.has_value());

    // Going down: revived ~2 m to the right of the host, after a multi-tick sequence.
    client_bridge->down = true;
    pump(100, [&] { return !client_bridge->down; });
    CHECK(!client_bridge->down);
    CHECK(client_bridge->revive_calls == 3);
    CHECK(client_bridge->revive_near.has_value());
    if (client_bridge->revive_near) {
        CHECK(Near(client_bridge->revive_near->x, 102.0f, 0.05f));
        CHECK(Near(client_bridge->revive_near->y, 200.0f, 0.05f));
    }
    CHECK(host_bridge->revive_calls == 0);

    // Host turns it off: no revive, and the normal hospital respawn is restored.
    CHECK(!client.ToggleAutoRevive());
    CHECK(host.ToggleAutoRevive());
    pump(200, [&] { return !client.Session().Rules().auto_revive; });
    CHECK(!client.Session().Rules().auto_revive);
    const int updates = client_bridge->fallback_updates;
    pump(150, [&] { return client_bridge->fallback_updates > updates; });
    CHECK(!client_bridge->respawn_fallback.has_value());
    client_bridge->down = true;
    pump(30, [] { return false; });
    CHECK(client_bridge->revive_calls == 3);

    client.Shutdown();
    host.Shutdown();
}

void TestCombatAndPoliceSync() {
    using namespace ivcoop::client;
    using namespace ivcoop::common;
    using namespace ivcoop::common::protocol;
    using ivcoop::features::session::ConnectionState;

    const auto bytes = EncodeWantedLevel({2, 5});
    PacketHeader hdr{};
    const uint8_t* payload = nullptr;
    size_t size = 0;
    CHECK(UnframePacket(bytes, hdr, payload, size) && hdr.type == PacketType::WorldWantedSync);
    WantedLevelMsg decoded;
    CHECK(DecodeWantedLevel(payload, size, decoded) && decoded.player_id == 2 && decoded.level == 5);
    const auto bad = EncodeWantedLevel({1, 7});
    CHECK(UnframePacket(bad, hdr, payload, size) && !DecodeWantedLevel(payload, size, decoded));

    auto host_bridge = std::make_shared<FakeGameBridge>(Episode::IV);
    auto client_bridge = std::make_shared<FakeGameBridge>(Episode::IV);
    PlayerSnapshotMsg host_snap;
    host_snap.anim_flags = PlayerAnimFlag::Aiming;
    host_snap.pitch_rad = 0.25f;
    host_snap.weapon_id = 15;
    host_bridge->SetLocalSnapshot(host_snap);
    client_bridge->SetLocalSnapshot({});
    CoopRuntime host;
    CoopRuntime client;
    host.Initialize(host_bridge);
    client.Initialize(client_bridge);
    CHECK(host.HostSession("Host", {127, 0, 0, 1}, 0, 6060u));
    CHECK(client.JoinByInviteCode(host.Session().InviteCode(), "Guest"));
    const auto pump = [&](int ticks, const auto& done) {
        for (int i = 0; i < ticks && !done(); ++i) {
            host.TickMainThread();
            client.TickMainThread();
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    };

    // Aim: the host aims; the client's replica of the host aims with the same pitch.
    pump(300, [&] { return client_bridge->aim.count(0) && client_bridge->aim[0].first; });
    CHECK(client.Session().State() == ConnectionState::Connected);
    CHECK(client_bridge->aim.count(0) && client_bridge->aim[0].first && Near(client_bridge->aim[0].second, 0.25f));
    PlayerSnapshotMsg guest_aim;
    guest_aim.anim_flags = PlayerAnimFlag::Aiming | PlayerAnimFlag::Moving;
    guest_aim.pitch_rad = -0.22f;
    guest_aim.weapon_id = 15;
    client_bridge->SetLocalSnapshot(guest_aim);
    const auto guest_id = client.Session().LocalPlayerId();
    pump(300, [&] { return host_bridge->aim.count(guest_id) && host_bridge->aim[guest_id].first; });
    CHECK(host_bridge->aim.count(guest_id) && host_bridge->aim[guest_id].first && Near(host_bridge->aim[guest_id].second, -0.22f));

    // Vehicle extras: siren, horn, damage and radio of the client's car reach the host's replica.
    const EntityNetId car = (EntityNetId{1} << 24) | 1;
    client_bridge->local_vehicle.vehicle_net_id = car;
    client_bridge->local_vehicle.model_name = "#DEADBEEF";
    client_bridge->local_vehicle.siren_on = true;
    client_bridge->local_vehicle.horn_on = true;
    client_bridge->local_vehicle.radio_station = 7;
    client_bridge->local_vehicle.body_health = 650.0f;
    client_bridge->local_vehicle.engine_health = 400.0f;
    client_bridge->local_vehicle.lights = VehicleLight::Headlights | VehicleLight::TaxiLight;
    client_bridge->local_vehicle.doors_open = 0b000001;     // driver door open
    client_bridge->local_vehicle.doors_damaged = 0b010000;  // hood broken
    client_bridge->local_vehicle.windows_broken = 0b000011; // front side windows smashed
    client_bridge->local_seat = int8_t{0};
    pump(300, [&] { return host_bridge->vehicle_extras.count(car) && host_bridge->vehicle_extras[car].radio == 7; });
    CHECK(host_bridge->vehicle_extras.count(car));
    if (host_bridge->vehicle_extras.count(car)) {
        const auto& extras = host_bridge->vehicle_extras[car];
        CHECK(extras.siren && extras.horn && extras.radio == 7 && Near(extras.body, 650.0f) && Near(extras.engine, 400.0f));
    }
    // Headlights and taxi light reach the host's replica.
    CHECK(host_bridge->vehicle_lights.count(car) && host_bridge->vehicle_lights[car] == VehicleLight::Mask);
    // Doors and windows of the client's car reach the host's replica.
    CHECK(host_bridge->bodywork.count(car));
    if (host_bridge->bodywork.count(car)) {
        const auto& body = host_bridge->bodywork[car];
        CHECK(body.open == 0b000001 && body.damaged == 0b010000 && body.windows == 0b000011);
    }
    client_bridge->local_vehicle.doors_open = 0; // driver shuts the door: the replica follows
    pump(300, [&] { return host_bridge->bodywork.count(car) && host_bridge->bodywork[car].open == 0; });
    CHECK(host_bridge->bodywork.count(car) && host_bridge->bodywork[car].open == 0);
    // Drive-by: the flag and the aim pitch reach the host's replica of the seated guest.
    PlayerSnapshotMsg guest_driveby;
    guest_driveby.anim_flags = PlayerAnimFlag::InVehicle | PlayerAnimFlag::DriveBy;
    guest_driveby.pitch_rad = 0.1f;
    guest_driveby.weapon_id = 12; // micro SMG
    guest_driveby.vehicle_net_id = car;
    guest_driveby.seat_index = 0;
    client_bridge->SetLocalSnapshot(guest_driveby);
    pump(300, [&] { return host_bridge->last_flags.count(guest_id) && (host_bridge->last_flags[guest_id] & PlayerAnimFlag::DriveBy); });
    CHECK(host_bridge->last_flags.count(guest_id) && (host_bridge->last_flags[guest_id] & PlayerAnimFlag::DriveBy) != 0);
    CHECK(host_bridge->aim.count(guest_id) && Near(host_bridge->aim[guest_id].second, 0.1f));
    // Reload: the flag reaches the host's replica of the guest on foot.
    PlayerSnapshotMsg guest_reload;
    guest_reload.anim_flags = PlayerAnimFlag::Reloading;
    guest_reload.weapon_id = 15;
    client_bridge->SetLocalSnapshot(guest_reload);
    pump(300, [&] { return host_bridge->last_flags.count(guest_id) && (host_bridge->last_flags[guest_id] & PlayerAnimFlag::Reloading); });
    CHECK(host_bridge->last_flags.count(guest_id) && (host_bridge->last_flags[guest_id] & PlayerAnimFlag::Reloading) != 0);
    client_bridge->SetLocalSnapshot({});
    client_bridge->local_seat = int8_t{-1};

    // Wanted: a crime on the client raises the whole session (via the host)...
    pump(100, [] { return false; }); // let the client learn the session level (0)
    client_bridge->wanted = 3;
    pump(300, [&] { return host_bridge->wanted == 3; });
    CHECK(host_bridge->wanted == 3);
    // ...escaping alone does not clear it while the host is still wanted...
    client_bridge->wanted = 1;
    pump(400, [&] { return client_bridge->wanted == 3; });
    CHECK(client_bridge->wanted == 3);
    CHECK(host_bridge->wanted == 3); // a lower client level never lowers the host
    // ...and the session clears when the host shakes the cops.
    host_bridge->wanted = 0;
    pump(300, [&] { return client_bridge->wanted == 0; });
    CHECK(client_bridge->wanted == 0);
    const int host_applies = host_bridge->wanted_applies;
    const int client_applies = client_bridge->wanted_applies;
    pump(250, [] { return false; }); // settled: no ping-pong
    CHECK(host_bridge->wanted_applies == host_applies && client_bridge->wanted_applies == client_applies);
    CHECK(host_bridge->wanted == 0 && client_bridge->wanted == 0);

    client.Shutdown();
    host.Shutdown();
}

void TestReplicaMotion() {
    using ivcoop::game::CorrectReplicaMotion;
    using ivcoop::game::CorrectReplicaSpeed;
    using ivcoop::game::NeedsNewPedTarget;
    using ivcoop::game::MatchGroundVehicleHeading;
    using ivcoop::game::VehicleForward;
    const auto step = CorrectReplicaMotion({}, {}, {3.0f, 0.0f, 0.0f}, {0, 0, 0.7071f, 0.7071f}, 1.0f / 60);
    CHECK(step.move && step.rotate && step.position.x > 0.0f && step.position.x < 0.5f);
    CHECK(step.rotation.z > 0.0f && step.rotation.z < 0.2f);
    const auto next = CorrectReplicaMotion(step.position, step.rotation, {3.0f, 0.0f, 0.0f}, {}, 1.0f / 60);
    CHECK(next.position.x > step.position.x && next.position.x < 3.0f);
    const auto teleport = CorrectReplicaMotion({}, {}, {100.0f, 0, 0}, {}, 1.0f / 60);
    CHECK(teleport.move && teleport.snap && Near(teleport.position.x, 100.0f));
    CHECK(!CorrectReplicaMotion({}, {}, {0.05f, 0, 0}, {0, 0, 0, -1}, 1.0f / 60).rotate);
    CHECK(Near(CorrectReplicaSpeed(8.0f, 8.0f, 1.5f, 1.0f / 60, false), 8.3f));
    CHECK(Near(CorrectReplicaSpeed(-5.0f, -5.0f, -1.5f, 1.0f / 60, false), -5.3f));
    CHECK(Near(CorrectReplicaSpeed(8.0f, 0.0f, 1.5f, 1.0f / 60, false), 7.7f));
    CHECK(Near(CorrectReplicaSpeed(8.0f, 0.0f, 0.0f, 1.0f / 60, true), 0.0f));
    const ivcoop::common::Quat on_slope{0.173648f, 0, 0, 0.984808f};
    const auto corner = MatchGroundVehicleHeading(on_slope, {0, 0, 0.707107f, 0.707107f});
    CHECK(VehicleForward(corner).x < -0.9f && Near(VehicleForward(corner).z, VehicleForward(on_slope).z));

    CHECK(!NeedsNewPedTarget({}, {5, 0, 0}, {8, 0, 0}, {5, 0, 0}));
    CHECK(NeedsNewPedTarget({4.2f, 0, 0}, {5, 0, 0}, {9, 0, 0}, {5, 0, 0}));
    CHECK(NeedsNewPedTarget({}, {5, 0, 0}, {5, 3, 0}, {4, 3, 0}));
    CHECK(NeedsNewPedTarget({}, {5, 0, 0}, {-5, 0, 0}, {-5, 0, 0}));

    ivcoop::features::player_sync::PlayerSyncService sender;
    CHECK(sender.ShouldSendLocalSnapshot(100));
    CHECK(!sender.ShouldSendLocalSnapshot(120));
    CHECK(sender.ShouldSendLocalSnapshot(140));
    CHECK(!sender.ShouldSendLocalSnapshot(160));
    CHECK(sender.ShouldSendLocalSnapshot(180));
    CHECK(sender.ShouldSendLocalSnapshot(200));
    CHECK(sender.ShouldSendLocalSnapshot(1000));
    CHECK(!sender.ShouldSendLocalSnapshot(1001));
}

void TestHostWorldMirror() {
    using namespace ivcoop::client;
    using namespace ivcoop::common;
    using namespace ivcoop::common::protocol;
    using ivcoop::features::world_sync::WorldSyncService;
    using ivcoop::features::session::ConnectionState;

    // Codec.
    WorldEntityState car;
    car.id = 7;
    car.kind = WorldEntityKind::Vehicle;
    car.flags = WorldEntityFlag::Siren;
    car.model = 0x1234ABCD;
    car.position = {10.0f, 20.0f, 5.0f};
    car.rotation = {0.0f, 0.0f, 0.7071f, 0.7071f};
    WorldEntityState cop;
    cop.id = 8;
    cop.model = 0x0BADC0DE;
    cop.position = {10.0f, 20.0f, 5.0f};
    cop.vehicle_id = 7;
    cop.seat = 0;
    cop.ped_type = 6;
    WorldEntityBatchMsg batch{123456, {car, cop}};
    const auto bytes = EncodeWorldEntityBatch(batch);
    PacketHeader hdr{};
    const uint8_t* payload = nullptr;
    size_t size = 0;
    CHECK(UnframePacket(bytes, hdr, payload, size) && hdr.type == PacketType::WorldPedBatch);
    WorldEntityBatchMsg decoded;
    CHECK(DecodeWorldEntityBatch(payload, size, decoded));
    CHECK(decoded.timestamp_ms == 123456 && decoded.entities.size() == 2);
    if (decoded.entities.size() == 2) {
        CHECK(decoded.entities[0].kind == WorldEntityKind::Vehicle && decoded.entities[0].flags == WorldEntityFlag::Siren);
        CHECK(Near(decoded.entities[0].rotation.w, 0.7071f));
        CHECK(decoded.entities[1].vehicle_id == 7 && decoded.entities[1].seat == 0 && decoded.entities[1].ped_type == 6);
    }
    WorldEntityBatchMsg invalid{1, {cop}};
    invalid.entities[0].id = 0;
    const auto bad = EncodeWorldEntityBatch(invalid);
    CHECK(UnframePacket(bad, hdr, payload, size) && !DecodeWorldEntityBatch(payload, size, decoded));

    const auto roster_bytes = EncodeWorldRoster({1000, {7, 9}});
    WorldRosterMsg roster;
    CHECK(UnframePacket(roster_bytes, hdr, payload, size) && hdr.type == PacketType::WorldRoster);
    CHECK(DecodeWorldRoster(payload, size, roster) && roster.timestamp_ms == 1000 && roster.ids.size() == 2);
    const auto duplicate_roster = EncodeWorldRoster({1000, {9, 9}});
    CHECK(UnframePacket(duplicate_roster, hdr, payload, size) && !DecodeWorldRoster(payload, size, roster));

    // Service: packet loss does not change membership, and pose updates cannot resurrect a removed ID.
    WorldSyncService service;
    WorldEntityState walker = cop;
    walker.id = 9;
    walker.vehicle_id = 0;
    walker.position = {0.0f, 0.0f, 0.0f};
    service.ApplyBatch({1000, {walker}}, 5000);
    CHECK(service.Current().empty());
    CHECK(service.ApplyRoster({1000, {9}}).empty());
    service.ApplyBatch({1000, {walker}}, 5000);
    walker.position = {10.0f, 0.0f, 0.0f};
    service.ApplyBatch({1100, {walker}}, 5100);
    service.UpdateInterpolation(5250, 200); // render time 5050: halfway
    const auto current = service.Current();
    CHECK(current.size() == 1 && Near(current[0].position.x, 5.0f, 0.01f));
    service.ApplyBatch({10000, {}}, 14000);
    CHECK(service.Size() == 1);
    CHECK(service.ApplyRoster({11000, {}}) == std::vector<uint16_t>{9});
    service.ApplyBatch({10999, {walker}}, 15000);
    service.ApplyBatch({11100, {walker}}, 15100);
    CHECK(service.Current().empty());
    WorldEntityState far_car = car;
    far_car.id = 20;
    far_car.position = {500.0f, 500.0f, 0.0f};
    WorldEntityState driver = cop;
    driver.id = 21;
    driver.vehicle_id = 20;
    driver.position = {5.0f, 0.0f, 0.0f}; // reported near, sitting in a car still listed far away
    const auto selected = WorldSyncService::SelectFor({car, far_car, driver}, {0.0f, 0.0f, 0.0f}, 100.0f, 10);
    CHECK(selected.size() == 3); // car(7) near, driver(21) near, and car 20 pulled in for the driver
    CHECK(WorldSyncService::SelectFor({car, far_car}, {0.0f, 0.0f, 0.0f}, 100.0f, 10).size() == 1);

    // Loopback: the guests use only the population sent in the host's roster.
    auto host_bridge = std::make_shared<FakeGameBridge>(Episode::IV);
    auto client_bridge = std::make_shared<FakeGameBridge>(Episode::IV);
    PlayerSnapshotMsg host_snap;
    host_snap.position = {0.0f, 0.0f, 0.0f};
    host_bridge->SetLocalSnapshot(host_snap);
    PlayerSnapshotMsg client_snap;
    client_snap.position = {20.0f, 0.0f, 0.0f};
    client_bridge->SetLocalSnapshot(client_snap);
    WorldEntityState traffic = car;
    traffic.position = {30.0f, 5.0f, 0.0f};
    WorldEntityState pedestrian = walker;
    pedestrian.id = 9;
    pedestrian.position = {25.0f, -5.0f, 0.0f};
    CoopRuntime host;
    CoopRuntime client;
    host.Initialize(host_bridge);
    client.Initialize(client_bridge);
    CHECK(host.HostSession("Host", {127, 0, 0, 1}, 0, 5050u));
    CHECK(client.JoinByInviteCode(host.Session().InviteCode(), "Guest"));
    const auto pump = [&](int ticks, const auto& done) {
        for (int i = 0; i < ticks && !done(); ++i) {
            host.TickMainThread();
            client.TickMainThread();
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    };
    pump(400, [&] { return client.Session().State() == ConnectionState::Connected; });
    CHECK(client.Session().State() == ConnectionState::Connected);
    pump(200, [&] { return client.IsMirroringHostWorld(); });
    CHECK(client.IsMirroringHostWorld() && client_bridge->mirror && client_bridge->mirrored.empty());
    host_bridge->world_entities = {traffic, pedestrian};
    for (uint16_t id = 40; id < 64; ++id) {
        auto additional = pedestrian;
        additional.id = id;
        additional.position.y = static_cast<float>(id - 40);
        host_bridge->world_entities.push_back(additional);
    }
    pump(400, [&] { return client_bridge->mirrored.size() == 26; });
    CHECK(client.IsMirroringHostWorld() && client_bridge->mirror);
    CHECK(client_bridge->mirrored.size() == 26 && client_bridge->mirrored.count(7) && client_bridge->mirrored.count(9));
    CHECK(host_bridge->last_focus.size() == 1); // close players share the same discovery area
    CHECK(host_bridge->mirrored.empty());       // the host never mirrors anything
    const auto active_world = host_bridge->world_entities;
    host_bridge->world_paused = true;
    host_bridge->world_entities.clear();
    pump(175, [] { return false; });
    CHECK(client.IsMirroringHostWorld() && client_bridge->mirrored.count(7) && client_bridge->mirrored.count(9));
    host_bridge->world_entities = active_world;
    host_bridge->world_paused = false;

    // A nearby observer already has the traffic copy before the guest takes the wheel.
    auto observer_bridge = std::make_shared<FakeGameBridge>(Episode::IV);
    observer_bridge->SetLocalSnapshot(client_snap);
    CoopRuntime observer;
    observer.Initialize(observer_bridge);
    CHECK(observer.JoinByInviteCode(host.Session().InviteCode(), "Observer"));
    pump(400, [&] {
        observer.TickMainThread();
        return observer_bridge->mirrored.count(traffic.id) != 0;
    });
    CHECK(observer_bridge->mirrored.count(traffic.id));
    const auto canonical_id = WorldVehicleNetId(traffic.id);
    CHECK(WorldVehicleId(canonical_id) == traffic.id);
    CHECK(WorldVehicleId(0x01000007u) == 0);
    CHECK(WorldVehicleId(0x80010007u) == 0);
    client_bridge->local_vehicle.vehicle_net_id = WorldVehicleNetId(1000);
    client_bridge->local_vehicle.model_name = "#1234ABCD";
    client_bridge->local_vehicle.position = traffic.position;
    client_bridge->local_vehicle.airborne = true;
    client_bridge->local_seat = int8_t{0};
    pump(400, [&] { observer.TickMainThread(); return client_bridge->local_leave_count != 0; });
    CHECK(client_bridge->local_leave_count == 1 && host_bridge->bound_world_vehicle == 0);
    pump(50, [&] { observer.TickMainThread(); return false; });
    client_bridge->forgotten = 0;
    client_bridge->local_seat = int8_t{-1};
    pump(400, [&] { observer.TickMainThread(); return client_bridge->forgotten != 0; });
    CHECK(client_bridge->forgotten == WorldVehicleNetId(1000)); // the refused car does not stay behind as a second one
    // Getting in as driver: the claim reaches the host during the enter animation (before the host's copy
    // drives away), and the guest sends no exit while it is still getting in.
    client_bridge->world_entry = std::make_pair(canonical_id, std::string("#1234ABCD"));
    pump(400, [&] { observer.TickMainThread(); return host_bridge->bound_world_vehicle == canonical_id; });
    CHECK(host_bridge->bound_world_vehicle == canonical_id);
    pump(20, [&] { observer.TickMainThread(); return false; });
    CHECK(host_bridge->last_seat_action == ivcoop::common::protocol::VehicleOccupancyAction::Entering);
    CHECK(client_bridge->local_leave_count == 1);
    client_bridge->world_entry.reset();
    client_bridge->local_vehicle.vehicle_net_id = canonical_id;
    client_bridge->local_seat = int8_t{0};
    pump(400, [&] {
        observer.TickMainThread();
        return host_bridge->last_vehicle_transform == canonical_id && observer_bridge->last_vehicle_transform == canonical_id;
    });
    CHECK(host_bridge->bound_world_vehicle == canonical_id && host_bridge->last_vehicle_transform == canonical_id);
    CHECK(observer_bridge->bound_world_vehicle == canonical_id && observer_bridge->last_vehicle_transform == canonical_id);
    CHECK(observer_bridge->last_vehicle_airborne);
    CHECK(!observer_bridge->mirrored.count(traffic.id));
    client_bridge->local_vehicle.model_name = "#5678ABCD";
    pump(15, [&] { observer.TickMainThread(); return false; });
    CHECK(host_bridge->last_vehicle_model == "#1234ABCD" && observer_bridge->last_vehicle_model == "#1234ABCD");
    // An incomplete seat read is not an exit, and stale ambient traffic remains suppressed.
    client_bridge->local_seat.reset();
    pump(20, [&] { observer.TickMainThread(); return false; });
    CHECK(!observer_bridge->mirrored.count(traffic.id));
    client_bridge->local_seat = int8_t{-1};
    pump(400, [&] { observer.TickMainThread(); return observer_bridge->mirrored.count(traffic.id) != 0; });
    CHECK(observer_bridge->mirrored.count(traffic.id));
    observer.Shutdown();

    // The host removes the car from the roster.
    host_bridge->world_entities = {pedestrian};
    pump(400, [&] { return !client_bridge->mirrored.count(7); });
    CHECK(!client_bridge->mirrored.count(7) && client_bridge->mirrored.count(9));

    // The client drives away: an empty host roster keeps local population disabled.
    client_snap.position = {400.0f, 0.0f, 0.0f};
    client_bridge->SetLocalSnapshot(client_snap);
    pump(200, [&] { return client_bridge->mirrored.empty(); });
    CHECK(client.IsMirroringHostWorld() && client_bridge->mirror);
    CHECK(client_bridge->mirrored.empty());

    // If the host can stream traffic around this guest, mirror it even outside the old host distance.
    pedestrian.position = client_snap.position;
    host_bridge->world_entities = {pedestrian};
    pump(400, [&] { return client_bridge->mirrored.count(pedestrian.id); });
    CHECK(client.IsMirroringHostWorld() && client_bridge->mirrored.count(pedestrian.id));

    client.Shutdown();
    host.Shutdown();
}

void TestWorldDamageAndCheats() {
    using namespace ivcoop::client;
    using namespace ivcoop::common;
    using namespace ivcoop::common::protocol;
    using ivcoop::features::session::ConnectionState;

    PacketHeader hdr{};
    const uint8_t* payload = nullptr;
    size_t size = 0;
    const auto damage_bytes = EncodeWorldDamage({9, 50});
    WorldDamageMsg damage;
    CHECK(UnframePacket(damage_bytes, hdr, payload, size) && DecodeWorldDamage(payload, size, damage));
    CHECK(damage.entity_id == 9 && damage.amount == 50);
    const auto zero = EncodeWorldDamage({0, 50});
    CHECK(UnframePacket(zero, hdr, payload, size) && !DecodeWorldDamage(payload, size, damage));
    const auto cheat_bytes = EncodeCheatNotice({1, 4, true});
    CheatNoticeMsg cheat;
    CHECK(UnframePacket(cheat_bytes, hdr, payload, size) && DecodeCheatNotice(payload, size, cheat));
    CHECK(cheat.player_id == 1 && cheat.cheat_id == 4 && cheat.blocked);

    auto host_bridge = std::make_shared<FakeGameBridge>(Episode::IV);
    auto client_bridge = std::make_shared<FakeGameBridge>(Episode::IV);
    host_bridge->SetLocalSnapshot({});
    PlayerSnapshotMsg client_snap;
    client_snap.position = {15.0f, 0.0f, 0.0f};
    client_bridge->SetLocalSnapshot(client_snap);
    WorldEntityState pedestrian;
    pedestrian.id = 9;
    pedestrian.model = 0x12345678;
    pedestrian.position = {20.0f, 0.0f, 0.0f};
    host_bridge->world_entities = {pedestrian};
    CoopRuntime host;
    CoopRuntime client;
    host.Initialize(host_bridge);
    client.Initialize(client_bridge);
    CHECK(host.HostSession("Host", {127, 0, 0, 1}, 0, 4040u));
    CHECK(client.JoinByInviteCode(host.Session().InviteCode(), "Guest"));
    const auto pump = [&](int ticks, const auto& done) {
        for (int i = 0; i < ticks && !done(); ++i) {
            host.TickMainThread();
            client.TickMainThread();
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    };
    pump(400, [&] { return client_bridge->mirrored.count(9) > 0; });
    CHECK(client.Session().State() == ConnectionState::Connected && client.IsMirroringHostWorld());

    // The client shoots the mirrored pedestrian: the host applies it to the real one.
    client_bridge->pending_world_hits = {{uint16_t{9}, 50u}};
    pump(200, [&] { return !host_bridge->applied_world_damage.empty(); });
    CHECK(host_bridge->applied_world_damage == (std::vector<std::pair<uint16_t, uint32_t>>{{uint16_t{9}, 50u}}));
    CHECK(client_bridge->applied_world_damage.empty()); // clients never apply world damage

    // Cheats: blocked by default (undone locally), everyone is told who did it.
    CHECK(client.Session().Rules().block_cheats_globally);
    client_bridge->pending_cheat = uint8_t{3};
    pump(200, [&] { return host.ActiveNotice().has_value(); });
    CHECK(client_bridge->cheat_undos == 1);
    CHECK(host.ActiveNotice() && host.ActiveNotice()->player_name == "Guest" &&
          host.ActiveNotice()->message_key == "status.cheat_blocked");
    CHECK(client.ActiveNotice() && client.ActiveNotice()->message_key == "status.cheat_blocked");
    // The host is blocked too, and the client sees it.
    host_bridge->pending_cheat = uint8_t{1};
    pump(200, [&] { return client.ActiveNotice() && client.ActiveNotice()->player_name == "Host"; });
    CHECK(host_bridge->cheat_undos == 1);
    CHECK(client.ActiveNotice() && client.ActiveNotice()->player_name == "Host");
    // Host allows cheats: reported, not undone.
    CHECK(!client.ToggleBlockCheats());
    CHECK(host.ToggleBlockCheats());
    pump(200, [&] { return !client.Session().Rules().block_cheats_globally; });
    client_bridge->pending_cheat = uint8_t{5};
    pump(200, [&] { return host.ActiveNotice() && host.ActiveNotice()->message_key == "status.cheat_used"; });
    CHECK(client_bridge->cheat_undos == 1);
    CHECK(host.ActiveNotice() && host.ActiveNotice()->message_key == "status.cheat_used");

    // Test player prototype: local toggle, shown in F9, reports failure.
    CHECK(client.ToggleTestPlayer());
    CHECK(client_bridge->test_player && !host_bridge->test_player); // local only
    CHECK(client.Overlay().MenuState().test_player);
    CHECK(client.ToggleTestPlayer() && !client_bridge->test_player);
    CHECK(!client.Overlay().MenuState().test_player);
    client_bridge->test_player_possible = false;
    CHECK(!client.ToggleTestPlayer() && !client_bridge->test_player);
    client_bridge->test_player_possible = true;
    // F next to a partner's car: only inside a session.
    CHECK(client.TryEnterPartnerVehicle());
    CHECK(client_bridge->passenger_entry_calls == 1);
    client.Shutdown();
    host.Shutdown();
    CHECK(client.ToggleTestPlayer()); // no session needed
    CHECK(client.ToggleTestPlayer() && !client_bridge->test_player);
    CHECK(!client.TryEnterPartnerVehicle());
    CHECK(client_bridge->passenger_entry_calls == 1);
}

char g_test_fault[1024]{};

int NoteTestFault(const EXCEPTION_POINTERS* info) {
    const auto* image = reinterpret_cast<const uint8_t*>(GetModuleHandleW(nullptr));
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(
        image + reinterpret_cast<const IMAGE_DOS_HEADER*>(image)->e_lfanew);
    const auto* text = IMAGE_FIRST_SECTION(nt);
    ivcoop::common::logging::DescribeFault(info, image, image + text->VirtualAddress, text->Misc.VirtualSize,
                                           g_test_fault, sizeof(g_test_fault));
    return EXCEPTION_EXECUTE_HANDLER;
}

__declspec(noinline) int ReadThrough(const volatile int* address) { return *address + 1; }

bool FaultCaught() {
    __try {
        return ReadThrough(reinterpret_cast<const int*>(0x24)) == 12345;
    } __except (NoteTestFault(GetExceptionInformation())) {
        return true;
    }
}

void TestFaultInfo() {
    CHECK(FaultCaught());
    const std::string text = g_test_fault;
    CHECK(text.starts_with("at +00"));
    CHECK(text.find("outside") == std::string::npos);
    CHECK(text.find("reading 00000024") != std::string::npos);
    const auto callers = text.find("callers: ");
    CHECK(callers != std::string::npos);
    CHECK(text.size() > callers + 9 + 9 * 3); // several callers up to main
}

void TestTimeline() {
    namespace timeline = ivcoop::game::timeline;
    namespace logging = ivcoop::common::logging;
    // Pad over a second: buttons with frames held, axes only when off centre.
    timeline::PadSecond pad;
    ivcoop::game::PadFrame frame{};
    for (size_t i = 0; i < frame.size(); ++i) frame[i] = timeline::IsAnalogControl(i) ? 128 : 0;
    pad.Add(frame);
    CHECK(timeline::DescribePad(pad) == "nothing");
    frame[1] = 255;  // SPRINT
    frame[14] = 0;   // MOVE_UP fully
    frame[89] = 127; // mouse at rest reads 127: not reported
    pad.Add(frame);
    frame[2] = 255;  // JUMP for one frame
    pad.Add(frame);
    CHECK(timeline::DescribePad(pad) == "SPRINT(2f) JUMP(1f) MOVE_UP=0..128");
    pad.Clear();
    CHECK(timeline::DescribePad(pad) == "-");
    CHECK(timeline::kControlNames[59] == "MELEE_ATTACK1" && timeline::kControlNames[28] == "COVER");

    CHECK(timeline::DescribeStates(0) == "standing");
    CHECK(timeline::DescribeStates(timeline::Moving | timeline::Running | timeline::Climbing) == "running, CLIMBING");
    CHECK(timeline::DescribeStates(timeline::Melee) == "MELEE FIGHT");
    namespace F = ivcoop::common::protocol::PlayerAnimFlag;
    CHECK(timeline::DescribeSentFlags(F::Moving | F::Jumping) == "moving, in the air");
    CHECK(std::string(timeline::Compass(0.0f)) == "N" && std::string(timeline::Compass(90.0f)) == "W");
    CHECK(std::string(timeline::Compass(-90.0f)) == "E" && std::string(timeline::Compass(350.0f)) == "N");
    CHECK(std::string(timeline::Compass(180.0f)) == "S" && std::string(timeline::Compass(225.0f)) == "SE");

    // The runtime writes one block per second (with the bridge's lines) and notes a stall.
    const auto dir = std::filesystem::temp_directory_path() / "ivcoop-timeline-test";
    std::filesystem::create_directories(dir);
    const auto path = dir / "ivcoop-timeline.log";
    CHECK(logging::OpenTimelineFile(path));
    auto bridge = std::make_shared<FakeGameBridge>(ivcoop::common::Episode::IV);
    {
        ivcoop::client::CoopRuntime runtime;
        runtime.Initialize(bridge);
        runtime.TickTimeline(10000); // legend; the first second starts
        runtime.TickTimeline(10500);
        runtime.TickTimeline(11000); // second 1
        runtime.TickTimeline(11500);
        runtime.TickTimeline(15500); // 4 s without frames before this one
        runtime.Shutdown();
    }
    logging::CloseTimelineFile();
    const std::string text = ReadWholeFile(path);
    CHECK(text.find("IV-COOP timeline") == 0);
    CHECK(text.find("| second 1 ===") != std::string::npos);
    CHECK(text.find("  session: none") != std::string::npos);
    CHECK(text.find("fake second 2") != std::string::npos && text.find("fake second 3") != std::string::npos);
    CHECK(text.find("fake second 4") == std::string::npos);
    CHECK(text.find("| second 5 ===  (no game frames for 4 s") != std::string::npos);
    CHECK(!logging::TimelineOpen());
}

void TestPadStream() {
    using ivcoop::game::PadFrame;
    namespace sig = ivcoop::game::signatures;
    // Read/write through the CPad layout.
    std::vector<uint8_t> pad(sig::kPadExpectedSize, 0);
    PadFrame now{}, before{}, read{};
    now[2] = 255;   // jump held
    before[2] = 0;  // not held last frame: a fresh press
    ivcoop::game::WritePadFrame(pad.data(), now, before);
    CHECK(pad[sig::kPadControlsOffset + 2 * sig::kPadControlStride + sig::kPadCurrentValue] == 255);
    CHECK(pad[sig::kPadControlsOffset + 2 * sig::kPadControlStride + sig::kPadPreviousValue] == 0);
    ivcoop::game::ReadPadFrame(pad.data(), read);
    CHECK(read == now);
    CHECK(sig::kPadControlsOffset + sig::kPadControlCount * sig::kPadControlStride < sig::kPadExpectedSize);

    // Packed for the network and back: only what moves, fights or drives.
    using namespace ivcoop::game;
    using namespace ivcoop::game::control_codec;
    using ivcoop::common::protocol::PlayerControlFrame;
    const PadFrame rest = NeutralPad();
    CHECK(rest[Index("MOVE_UP")] == 128 && rest[Index("SPRINT")] == 0 && rest[Index("VEH_ACCELERATE")] == 0);
    PadFrame busy = rest;
    busy[Index("SPRINT")] = busy[Index("JUMP")] = busy[Index("ENTER")] = busy[Index("ATTACK")] = 255;
    busy[Index("MOVE_UP")] = 255;
    busy[Index("VEH_ACCELERATE")] = 200;
    busy[Index("VEH_HANDBRAKE")] = 255;
    busy[Index("VEH_HORN")] = busy[Index("PHONE_TAKE_OUT")] = busy[Index("VEH_NEXT_RADIO")] = 255;
    PlayerControlFrame packed;
    PackControls(busy, packed);
    const PadFrame back = UnpackControls(packed.buttons, packed.axes);
    CHECK(back[Index("JUMP")] == 255 && back[Index("MOVE_UP")] == 255 && back[Index("VEH_ACCELERATE")] == 200);
    CHECK(back[Index("VEH_HORN")] == 0 && back[Index("PHONE_TAKE_OUT")] == 0 && back[Index("VEH_NEXT_RADIO")] == 0);
    CHECK(PartnerPad(back, PartnerRole::Idle) == rest);
    const auto foot = PartnerPad(back, PartnerRole::OnFoot);
    CHECK(foot[Index("SPRINT")] == 255 && foot[Index("JUMP")] == 255 && foot[Index("ATTACK")] == 255 && foot[Index("MOVE_UP")] == 255);
    CHECK(foot[Index("ENTER")] == 0 && foot[Index("VEH_ACCELERATE")] == 0 && foot[Index("VEH_HANDBRAKE")] == 0); // seats are events
    CHECK(PartnerPad(back, PartnerRole::OnFootWithGun)[Index("ATTACK")] == 0); // shots have their own sync
    const auto driver = PartnerPad(back, PartnerRole::Driver);
    CHECK(driver[Index("VEH_ACCELERATE")] == 200 && driver[Index("VEH_HANDBRAKE")] == 255);
    CHECK(driver[Index("JUMP")] == 0 && driver[Index("MOVE_UP")] == 128 && driver[Index("ATTACK")] == 0);
    // The steering axis that takes over from the wheel keys unless it rests at 128, also when an older version sends it.
    CHECK(driver[Index("MOVE_KEY_STUNTJUMP")] == 128 && foot[Index("MOVE_KEY_STUNTJUMP")] == 128);
    PackControls(rest, packed);
    CHECK(packed.buttons == 0);
    CHECK(PartnerPad(UnpackControls(0xFFFFFFFFu, packed.axes), PartnerRole::Driver)[Index("MOVE_KEY_STUNTJUMP")] == 128);
}

void TestControlsInSession();

void TestPartnerRules() {
    using namespace ivcoop::game;
    {
        PadFrame pad = NeutralPad();
        auto in = InputsFromPad(pad, 15.0f);
        CHECK(in.gas == 0.0f && in.brake == 0.0f && in.steer == 0.0f && !in.handbrake); // coasting: wheels free
        pad[control_codec::Index("VEH_ACCELERATE")] = 255;
        pad[control_codec::Index("VEH_MOVE_LEFT")] = 255;
        in = InputsFromPad(pad, 15.0f);
        CHECK(Near(in.gas, 1.0f) && in.brake == 0.0f && Near(in.steer, 1.0f));
        in = InputsFromPad(pad, -5.0f); // rolling back: the same pedal brakes
        CHECK(in.gas == 0.0f && Near(in.brake, 1.0f));
        pad = NeutralPad();
        pad[control_codec::Index("VEH_BRAKE")] = 255;
        pad[control_codec::Index("VEH_HANDBRAKE")] = 255;
        in = InputsFromPad(pad, 15.0f);
        CHECK(in.gas == 0.0f && Near(in.brake, 1.0f) && in.handbrake);
        in = InputsFromPad(pad, 0.0f); // stopped: reverse
        CHECK(Near(in.gas, -1.0f) && in.brake == 0.0f);
    }
    {
        RoomKeeper room;
        room.Remember(0, 0, 0, 0, 0, 1000); // changed skin in the street
        CHECK(!room.Watching() && room.Step(0, 5, 0, 0, 0, 1000) == 0);
        room.Remember(0xB63B9A73u, 78083, 608, 1409, 17, 1000);
        CHECK(room.Step(0, 78083, 608, 1409, 17, 1000) == 0xB63B9A73u);
        CHECK(room.Step(0xB63B9A73u, 78083, 608, 1409, 17, 1016) == 0);
        CHECK(room.Step(0, 78083, 608, 1409, 17, 1100) == 0xB63B9A73u); // the game undid it
        CHECK(room.Step(0xE58A7910u, 78083, 608, 1408, 17, 1200) == 0); // walked into the next room
        CHECK(room.Step(0, 78083, 608, 1405, 17, 1300) == 0 && !room.Watching()); // gone out
        room.Remember(0xB63B9A73u, 78083, 608, 1409, 17, 1000);
        CHECK(room.Step(0, 0, 608, 1409, 17, 1100) == 0 && !room.Watching()); // no building here any more
        room.Remember(0xB63B9A73u, 78083, 608, 1409, 17, 1000);
        CHECK(room.Step(0, 78083, 608, 1409, 17, 1001 + RoomKeeper::kWatchMs) == 0 && !room.Watching());
    }
    CoverHold cover;
    CHECK(!cover.StayDown(false, true, 1000)); // not in cover
    CHECK(cover.StayDown(true, false, 1100));
    CHECK(!cover.StayDown(true, true, 1200)); // fires: leans out
    CHECK(!cover.StayDown(true, false, 1800)); // between two bursts
    CHECK(!cover.StayDown(true, true, 1850));
    CHECK(!cover.StayDown(true, false, 1850 + CoverHold::kReturnMs - 1));
    CHECK(cover.StayDown(true, false, 1850 + CoverHold::kReturnMs));
    CHECK(cover.StayDown(true, false, 9000));
    CHECK(!cover.StayDown(true, true, 0xFFFFFFF0u) && !cover.StayDown(true, false, 0x10u)); // the clock wraps
    CHECK(Near(HeadingGap(350.0f, 10.0f), 20.0f, 0.01f) && Near(HeadingGap(-170.0f, 170.0f), 20.0f, 0.01f));
    {
        // Rev. 63 test: 1.6 s from the key press to the door, round the front of the car.
        EntryApproach walk;
        walk.Start(1000);
        CHECK(walk.StillComing(5.0f, 5.0f, 1016) && walk.StillComing(3.0f, 5.0f, 1500));
        CHECK(walk.StillComing(3.2f, 3.0f, 2300) && walk.StillComing(3.2f, 0.0f, 2900)); // beside it, along the bonnet
        CHECK(!walk.StillComing(3.2f, 0.0f, 3200));                                      // stands there
        walk.Start(5000);
        CHECK(walk.StillComing(6.0f, 5.0f, 5016) && !walk.StillComing(9.0f, 5.0f, 5900)); // changed their mind
        walk.Start(10000);
        CHECK(!walk.StillComing(1.0f, 5.0f, 10000 + EntryApproach::kMaxMs));

        SeatExit out;
        CHECK(!out.PutOutside(false, 100) && !out.PutOutside(false, 1800) && out.PutOutside(false, 1900));
        out.Reset();
        CHECK(!out.PutOutside(false, 9000) && out.PutOutside(true, 9016)); // thrown out: no animation
    }
    SteeringCheck check;
    CHECK(check.AverageOff() == 0.0f);
    check.Moved(0.0f, 0.0f, 1.0f);   // north as wanted
    check.Moved(90.0f, 0.0f, 1.0f);  // north instead of west
    check.Cameras(10.0f, 350.0f);
    CHECK(Near(check.AverageOff(), 45.0f, 0.01f) && Near(check.camera_gap, 20.0f, 0.01f));
}

void TestControlsOnTheWire() {
    using namespace ivcoop::common;
    using namespace ivcoop::common::protocol;
    using ivcoop::features::player_sync::ControlHistory;
    PacketHeader hdr{};
    const uint8_t* payload = nullptr;
    size_t size = 0;
    PlayerControlsMsg sent{2, {}}, got;
    for (uint32_t i = 0; i < 12; ++i) {
        PlayerControlFrame f;
        f.time_ms = 0xFFFFFFF0u + i * 16; // the 32-bit clock wraps
        f.buttons = 1u << i;
        f.axes = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
        f.position = {100.5f, -20.25f, 7.0f + static_cast<float>(i)};
        f.speed = 7.41f;
        f.heading_deg = -90.0f; // = 270
        f.camera_deg = 359.999f; // rounds to 0
        f.has_camera = true;
        f.states = 0xC008;
        f.room_key = 0xDEADBEEF;
        sent.frames.push_back(f);
    }
    auto bytes = EncodePlayerControls(sent);
    CHECK(bytes.size() < 500);
    CHECK(UnframePacket(bytes, hdr, payload, size) && hdr.type == PacketType::PlayerControls);
    CHECK(DecodePlayerControls(payload, size, got) && got.player_id == 2 && got.frames.size() == kMaxControlFrames);
    CHECK(got.frames.back().buttons == 1u << 11 && got.frames.front().buttons == 1u << 4); // the newest ones
    const auto& last = got.frames.back();
    CHECK(last.time_ms == sent.frames.back().time_ms && last.axes == sent.frames.back().axes && last.position.z == 18.0f);
    CHECK(Near(last.speed, 7.41f, 0.006f) && Near(last.heading_deg, 270.0f, 0.01f) && last.camera_deg == 0.0f);
    CHECK(last.has_camera && last.states == 0xC008 && last.room_key == 0xDEADBEEF);
    CHECK(!DecodePlayerControls(payload, size - 1, got));
    const auto empty = EncodePlayerControls({1, {}});
    CHECK(UnframePacket(empty, hdr, payload, size) && !DecodePlayerControls(payload, size, got));
    sent.player_id = kMaxPlayers;
    bytes = EncodePlayerControls(sent);
    CHECK(UnframePacket(bytes, hdr, payload, size) && !DecodePlayerControls(payload, size, got));
    sent = {1, {PlayerControlFrame{}}};
    sent.frames[0].position.x = std::numeric_limits<float>::infinity();
    bytes = EncodePlayerControls(sent);
    CHECK(UnframePacket(bytes, hdr, payload, size) && !DecodePlayerControls(payload, size, got));

    // The sender's history: steady steps at any frame rate, and a one-frame tap always travels.
    for (const uint32_t frame_ms : {4u, 7u, 16u, 33u}) {
        ControlHistory history;
        std::set<uint32_t> tapped;
        int packets = 0;
        for (uint32_t t = 1000; t < 3000; t += frame_ms) {
            PlayerControlFrame f;
            f.time_ms = t;
            f.buttons = (t - 1000) / frame_ms % 40 == 21 ? 2u : 0u; // one game frame in 40
            history.Add(f);
            if (!history.Due(t)) continue;
            ++packets;
            const auto msg = history.Build(1);
            for (size_t i = 1; i < msg.frames.size(); ++i) CHECK(msg.frames[i].time_ms - msg.frames[i - 1].time_ms >= 16);
            for (const auto& frame : msg.frames) {
                if (frame.buttons) tapped.insert(frame.time_ms);
            }
        }
        const auto taps = static_cast<size_t>((2000 / frame_ms + 18) / 40);
        CHECK(tapped.size() + 1 >= taps && tapped.size() <= taps + 1 && !tapped.empty());
        CHECK(packets >= 55 && packets <= 62); // ~30 a second
    }
}

// Playback: the sender's cadence whatever the frame rates, late and lost packets, taps, a pause.
void TestControlPlayback() {
    using namespace ivcoop::game;
    using ivcoop::common::protocol::PlayerControlFrame;
    using ivcoop::features::player_sync::ControlHistory;
    constexpr uint32_t kTap = 1u << 3; // ATTACK
    for (const uint32_t play_ms : {4u, 16u, 33u}) {
        ControlHistory history;
        ControlPlayback playback(120);
        struct InFlight { uint32_t at; std::vector<PlayerControlFrame> frames; };
        std::vector<InFlight> network;
        uint32_t random = 7;
        const auto roll = [&] { return (random = random * 1103515245u + 12345u) >> 16; };
        const uint32_t clocks_apart = 0xFFFF0000u; // the sender's clock wraps halfway
        int taps_sent = 0, taps_seen = 0;
        bool was_down = false;
        float worst = 0.0f;
        for (uint32_t t = 1; t < 20000; ++t) {
            if (t % 7 == 0) {
                PlayerControlFrame f;
                f.time_ms = t + clocks_apart;
                f.buttons = t / 7 % 50 == 25 ? kTap : 0u;
                if (f.buttons && t < 19000) ++taps_sent;
                f.position = {static_cast<float>(t) * 0.005f, 0, 0}; // 5 m/s
                f.speed = 5.0f;
                history.Add(f);
                if (history.Due(t) && roll() % 10 != 0) network.push_back({t + 30 + roll() % 60, history.Build(1).frames}); // 10% lost
            }
            std::erase_if(network, [&](const auto& packet) {
                if (packet.at > t) return false;
                playback.Push(packet.frames, t);
                return true;
            });
            if (t % play_ms != 0) continue;
            const auto frame = playback.Step(t, {}, 0);
            if (!frame) continue;
            const bool down = frame->pad[control_codec::Index("ATTACK")] == 255;
            if (down && !was_down && frame->path.position.x < 19020.0f * 0.005f) ++taps_seen;
            was_down = down;
            if (t > 4000) {
                CHECK(!playback.Stale());
                const float behind_ms = static_cast<float>(t) - frame->path.position.x / 0.005f;
                worst = std::max(worst, std::fabs(behind_ms - 155.0f)); // ~30 ms of travel + 120
            }
        }
        CHECK(taps_seen >= taps_sent && taps_seen <= taps_sent + 1);
        CHECK(worst < 60.0f);
        // Nothing arrives any more: it stops instead of running on.
        std::optional<ControlFrame> after;
        for (uint32_t t = 20000; t < 21000; t += play_ms) after = playback.Step(t, {}, 0);
        CHECK(playback.Stale() && after && after->pad == NeutralPad() && after->path.speed == 0.0f);
        // The partner loaded another game: its clock starts again.
        PlayerControlFrame fresh;
        fresh.time_ms = 50;
        fresh.position = {9, 9, 9};
        playback.Push({fresh}, 21000);
        const auto again = playback.Step(21200, {}, 0);
        CHECK(again && again->path.position.x == 9.0f && !playback.Stale());
    }
}

// The game's sprint energy (rev. 64 research): a new press adds 4 (at most 10), holding drains it to 1, letting go to 0.
// Above 5 the character sprints; just holding the button runs.
struct CopyLegs {
    float energy = 0.0f;
    bool down = false;
    float Speed(bool pressed, float dt) {
        if (pressed && !down) energy = std::min(10.0f, energy + 4.0f);
        else if (pressed) energy = std::max(1.0f, energy - 35.0f * dt);
        else energy = std::max(0.0f, energy - 10.0f * dt);
        down = pressed;
        return energy > 5.0f ? 7.4f : pressed ? 4.6f : 1.9f;
    }
};

// Rev. 58 test: the copy, 2.7 m behind, spent the jump before reaching the wall and hung there. Both run at a wall
// as fast as they can; a jump within reach climbs it, any other is a hop.
void TestLateClimb() {
    using namespace ivcoop::game;
    namespace timeline = ivcoop::game::timeline;
    using ivcoop::common::Vec3;
    using ivcoop::common::protocol::PlayerControlFrame;
    struct Body {
        Vec3 at{};
        float speed = 0.0f;
        float busy = 0.0f;
        uint32_t states = 0;
        int climbs = 0, hops = 0;
        bool copy = false;
        CopyLegs legs;
        void Step(const PadFrame& pad, bool jumped, float dt) {
            constexpr float wall = 25.0f;
            const float pace = copy ? legs.Speed(pad[1] > 127, dt) : pad[1] > 127 ? 7.4f : 1.9f;
            if (busy > 0.0f) {
                busy -= dt;
                if (states == timeline::InAir && at.y < wall - 0.4f) at.y += speed * dt;
                if (busy > 0.0f) return;
                if (states == timeline::Climbing) at.y = wall + 0.5f;
                states = 0;
            }
            const float up = (static_cast<float>(pad[14]) - pad[15]) / 127.0f;
            const float wanted = std::fabs(up) < 0.1f ? 0.0f : pace * (up > 0 ? 1.0f : -1.0f);
            speed += std::clamp(wanted - speed, -20.0f * dt, 20.0f * dt);
            const bool before = at.y < wall;
            at.y += speed * dt;
            if (before && at.y > wall - 0.4f) { at.y = wall - 0.4f; speed = 0.0f; }
            if (!jumped) return;
            const bool reach = before && wall - at.y < 1.0f;
            states = reach ? timeline::Climbing : timeline::InAir;
            busy = reach ? 1.4f : 0.7f;
            ++(reach ? climbs : hops);
        }
    };
    for (const int fps : {30, 60, 144}) {
        Body leader, copy;
        copy.at = {0.0f, -2.7f, 0.0f};
        copy.copy = true;
        ControlPlayback playback(120);
        PathFollower follower;
        const float dt = 1.0f / static_cast<float>(fps);
        bool leader_down = false, copy_down = false;
        int placed = 0;
        uint32_t longest_wait = 0;
        for (int i = 0; i < fps * 14; ++i) {
            const auto now = static_cast<uint32_t>(1000 + i * 1000 / fps);
            const float t = static_cast<float>(i) * dt;
            PadFrame pad = NeutralPad();
            const bool running = t < 8.0f;
            pad[14] = running ? 255 : 128;
            pad[1] = running ? 255 : 0;
            const bool jump = leader.climbs == 0 && leader.at.y > 24.2f && leader.busy <= 0.0f;
            pad[2] = jump ? 255 : 0;
            PlayerControlFrame frame;
            PackControls(pad, frame);
            frame.time_ms = now;
            frame.position = leader.at;
            frame.speed = std::fabs(leader.speed);
            frame.states = static_cast<uint16_t>(leader.states);
            frame.has_camera = true;
            leader.Step(pad, jump && !leader_down, dt);
            leader_down = jump;
            playback.Push({frame}, now);
            const auto due = playback.Step(now, copy.at, copy.states);
            if (!due) continue;
            longest_wait = std::max(longest_wait, playback.ExtraDelayMs());
            PathFollower::Self self;
            self.position = copy.at;
            self.speed = std::fabs(copy.speed);
            self.states = copy.states;
            self.has_camera = true;
            self.leader_now = {1e6f, 1e6f, 0.0f};
            const auto step = follower.Step(*due, self, now);
            if (step.place != PathFollower::Place::No) ++placed;
            const bool down = step.pad[2] > 127;
            copy.Step(step.pad, down && !copy_down, dt);
            copy_down = down;
        }
        CHECK(leader.climbs == 1);
        CHECK(copy.climbs == 1 && copy.hops == 0); // one jump, at the wall
        CHECK(placed == 0);
        CHECK(longest_wait > 100 && longest_wait < ControlPlayback::kMaxHoldMs);
        CHECK(playback.ExtraDelayMs() == 0); // caught up
        CHECK(std::fabs(copy.at.y - leader.at.y) < 0.8f);
    }
    // It never waits for ever: after the limit the jump is played wherever the copy is.
    ControlPlayback playback(0);
    PlayerControlFrame frame;
    PackControls(NeutralPad(), frame);
    frame.time_ms = 1000;
    playback.Push({frame}, 1000);
    CHECK(playback.Step(1000, {}, 0).has_value());
    frame.time_ms = 1016;
    frame.buttons = control_codec::kJump;
    frame.position = {0.0f, 3.0f, 0.0f};
    frame.has_camera = true;
    playback.Push({frame}, 1016);
    const auto waiting = playback.Step(1016, {}, 0);
    CHECK(waiting && playback.Holding() && waiting->pad[2] == 0 && waiting->path.position.y == 3.0f);
    frame.time_ms = 1016 + ControlPlayback::kMaxHoldMs; // still pressed; more frames keep coming
    playback.Push({frame}, frame.time_ms);
    CHECK(playback.Step(1016 + ControlPlayback::kMaxHoldMs, {}, 0)->pad[2] == 255 && !playback.Holding());
}

// A leader walks a path; a follower that starts off it is moved only by its pad, as the game would move it.
void TestPathFollower() {
    using namespace ivcoop::game;
    namespace timeline = ivcoop::game::timeline;
    using ivcoop::common::Vec3;
    constexpr float kRad = 3.14159265f / 180.0f;
    const auto keys = [](float right, float up, bool sprint) {
        PadFrame pad{};
        const auto half = [](float v) { return static_cast<uint8_t>(128 + static_cast<int>(std::max(0.0f, v) * 127.0f)); };
        pad[12] = half(-right); pad[13] = half(right); pad[14] = half(up); pad[15] = half(-up);
        pad[1] = sprint ? 255 : 0;
        return pad;
    };
    // How the game walks a character: stick relative to the camera; sprint runs.
    struct Body {
        Vec3 at{};
        float speed = 0.0f;
        bool copy = false;
        CopyLegs legs;
        void Walk(const PadFrame& pad, float camera, float dt) {
            const float pace = copy ? legs.Speed(pad[1] > 127, dt) : pad[1] > 127 ? 7.4f : 1.9f;
            const float right = static_cast<float>(pad[13]) - pad[12], up = static_cast<float>(pad[14]) - pad[15];
            speed = std::hypot(right, up) < 13.0f ? 0.0f : pace;
            const float angle = camera * kRad + std::atan2(-right, up);
            at.x += -std::sin(angle) * speed * dt;
            at.y += std::cos(angle) * speed * dt;
        }
    };
    for (const int fps : {30, 60, 144}) {
        Body leader, follower;
        follower.copy = true;
        follower.at = {2.0f, 0.0f, 0.0f}; // two metres to the side, as the test player is created
        ControlPlayback playback(1000);
        PathFollower steer;
        const float dt = 1.0f / static_cast<float>(fps);
        std::vector<Vec3> trail;
        float behind = 0.0f, off_path = 0.0f;
        int placed = 0;
        for (int i = 0; i < fps * 14; ++i) {
            const auto now = static_cast<uint32_t>(1 + i * 1000 / fps);
            const float t = static_cast<float>(i) * dt;
            const float camera = 40.0f * std::sin(t); // turns all the time: the raw keys would go elsewhere
            const auto pad = t > 11.0f ? keys(0, 0, false) : t > 7.0f ? keys(1, 0, false) : keys(0, 1, true);
            leader.Walk(pad, camera, dt);
            trail.push_back(leader.at);
            ivcoop::common::protocol::PlayerControlFrame frame;
            PackControls(pad, frame);
            frame.time_ms = now;
            frame.position = leader.at;
            frame.speed = leader.speed;
            frame.camera_deg = camera;
            frame.has_camera = true;
            playback.Push({frame}, now);
            const auto due = playback.Step(now, follower.at, 0);
            if (!due) continue;
            PathFollower::Self self;
            self.position = follower.at;
            self.speed = follower.speed;
            self.camera_deg = camera;
            self.has_camera = true;
            self.leader_now = leader.at;
            const auto step = steer.Step(*due, self, now);
            if (step.place != PathFollower::Place::No) ++placed;
            if (t > 5.0f && t < 11.0f) {
                behind = std::max(behind, step.gap);
                float nearest = 1e9f;
                for (const auto& p : trail) nearest = std::min(nearest, std::hypot(p.x - follower.at.x, p.y - follower.at.y));
                off_path = std::max(off_path, nearest);
            }
            follower.Walk(step.pad, camera, dt);
        }
        CHECK(off_path < 0.4f); // sideways: goes through the same doors
        CHECK(behind < 1.1f);   // along the path (he runs no faster than the leader)
        CHECK(placed == 0);
        const float end = std::hypot(follower.at.x - leader.at.x, follower.at.y - leader.at.y);
        CHECK(end < 1.6f);
        CHECK(follower.speed == 0.0f); // settles instead of pacing around
    }

    // Three metres behind at a corner with a wall on its inside (it stops whoever touches it): goes round it.
    for (const bool sprint : {false, true}) {
        for (const int fps : {30, 60, 144}) {
            Body leader, follower;
            follower.copy = true;
            follower.at = {0.0f, -3.0f, 0.0f};
            PathFollower steer;
            const float dt = 1.0f / static_cast<float>(fps);
            int placed = 0, caught = 0;
            for (int i = 0; i < fps * 12; ++i) {
                const bool turned = leader.at.y > 10.0f, arrived = leader.at.x < -8.0f;
                ControlFrame step;
                step.pad = arrived ? keys(0, 0, false) : turned ? keys(-1, 0, sprint) : keys(0, 1, sprint);
                leader.Walk(step.pad, 0.0f, dt);
                step.path.position = leader.at;
                step.path.speed = leader.speed;
                step.path.has_camera = true;
                PathFollower::Self self;
                self.position = follower.at;
                self.speed = follower.speed;
                self.has_camera = true;
                self.leader_now = {1e6f, 1e6f, 0.0f};
                const auto out = steer.Step(step, self, static_cast<uint32_t>(1 + i * 1000 / fps));
                if (out.place != PathFollower::Place::No) ++placed;
                const Vec3 before = follower.at;
                follower.Walk(out.pad, 0.0f, dt);
                if (follower.at.x < -0.4f && follower.at.y < 9.4f) {
                    follower.at = before;
                    ++caught;
                }
            }
            CHECK(placed == 0 && caught == 0);
            CHECK(std::hypot(follower.at.x - leader.at.x, follower.at.y - leader.at.y) < 0.9f);
        }
    }

    ControlFrame frame;
    frame.pad = keys(0, 1, true);
    frame.pad[2] = 255; // jump
    frame.path.position = {0, 3, 0};
    frame.path.speed = 7.4f;
    frame.path.has_camera = true;
    PathFollower::Self self;
    self.has_camera = true;
    self.leader_now = {0, 9, 0};
    const auto runs = [&](uint32_t ms) { // how often it is placed within `ms`
        PathFollower steer;
        int placed = 0;
        for (uint32_t now = 1; now < ms; now += 16) placed += steer.Step(frame, self, now).place != PathFollower::Place::No;
        return placed;
    };
    CHECK(PathFollower().Step(frame, self, 1).pad[2] == 255); // other buttons are untouched
    CHECK(runs(900) == 0);
    CHECK(runs(1100) == 1); // stuck behind a wall for a second
    {
        PathFollower steer; // shaking against the wall is no progress, walking is
        int shaking = 0, walking = 0;
        for (uint32_t now = 1; now < 1100; now += 16) {
            self.speed = now % 3 == 0 ? 1.3f : 0.2f;
            self.position.x = now % 3 == 0 ? 0.05f : 0.0f;
            shaking += steer.Step(frame, self, now).place != PathFollower::Place::No;
        }
        PathFollower other;
        for (uint32_t now = 1; now < 3000; now += 16) {
            self.position.x = std::sin(static_cast<float>(now) * 0.002f);
            walking += other.Step(frame, self, now).place != PathFollower::Place::No;
        }
        self.position.x = 0.0f;
        CHECK(shaking == 1 && walking == 0);
    }
    self.speed = 5.0f;
    frame.path.position = {0, 30, 0};
    CHECK(runs(600) == 0);
    CHECK(runs(800) == 1); // far away
    self.leader_now = frame.path.position;
    CHECK(runs(3000) == 0); // never on top of the leader
    self.leader_now = {0, 60, 0};
    for (const uint32_t state : {timeline::Climbing, timeline::GettingIn, timeline::InCar}) {
        self.states = state;
        CHECK(runs(1400) == 0); // never interrupts an action
    }
    for (const uint32_t state : {timeline::Ragdoll, timeline::GettingUp}) { // left lying: the leader is up and gone
        self.states = state;
        CHECK(runs(350) == 0 && runs(500) == 1);
        frame.path.states = timeline::Ragdoll; // both down: let them fall
        CHECK(runs(1400) == 0);
        frame.path.states = 0;
    }
    self.states = timeline::Melee;
    frame.path.position = {0, 1, 0};
    CHECK(runs(3000) == 0); // toe to toe: the fight goes on
    CHECK(PathFollower().Step(frame, self, 1).pad[14] == 255);
    frame.path.position = {0, 4, 0};
    CHECK(runs(600) == 0 && runs(800) == 1); // fighting somewhere else
    frame.path.position = {0, 30, 0};
    frame.path.states = timeline::InAir; // the leader fell 30 m away: wait for it to land
    CHECK(runs(3000) == 0);
    frame.path.states = 0;
    self.states = timeline::Melee;
    CHECK(runs(800) == 1);
    // Left hanging on a ledge the leader is done with: pulls itself up (jump pressed and released), then is placed.
    self.states = timeline::Climbing;
    frame.path.position = {0, 2, 1};
    self.leader_now = {0, 60, 0};
    frame.pad[2] = 0;
    {
        PathFollower steer;
        int presses = 0, placed_at = 0;
        bool down = false;
        for (uint32_t now = 1; now < 2700; now += 16) {
            const auto step = steer.Step(frame, self, now);
            if (step.pad[2] == 255 && !down) ++presses;
            down = step.pad[2] == 255;
            if (now < 480) CHECK(!down);
            if (step.place != PathFollower::Place::No && placed_at == 0) placed_at = static_cast<int>(now);
        }
        CHECK(presses >= 4 && placed_at > 2400 && placed_at < 2700);
    }
    frame.path.position = {0, 30, 0};
    frame.pad[2] = 255;
    self.states = timeline::GettingIn;
    CHECK(PathFollower().Step(frame, self, 1).pad[14] == 128); // walking would cancel it
    self.states = 0;
    frame.path.states = timeline::InCar;
    CHECK(PathFollower().Step(frame, self, 1).pad[14] == 128); // the leader is driving
    frame.pad[3] = 255; // and gets out: this one must not run to another car
    CHECK(PathFollower().Step(frame, self, 1).pad[3] == 0);
    self.states = timeline::InCar;
    CHECK(PathFollower().Step(frame, self, 1).pad[3] == 255); // both ride: gets out too
    self.states = 0;
    frame.pad[3] = 0;
    CHECK(runs(3000) == 0);
    // While climbing, the push keeps its direction in the world whatever the camera does.
    frame.path.states = timeline::Climbing;
    self.camera_deg = 90.0f; // looking west; the leader pushed north
    const auto climb = PathFollower().Step(frame, self, 1).pad;
    CHECK(climb[13] == 255 && climb[12] == 128 && climb[14] <= 129 && climb[15] <= 129);
    // No camera: the raw controls.
    self.has_camera = false;
    CHECK(PathFollower().Step(frame, self, 1).pad == frame.pad);
}

#ifdef _WIN32
// Opt-in check against the real game: IVCOOP_GTAIV_EXE=<GTAIV.exe 1.2.0.59> maps the executable as data and
// rebases it (no code runs) and resolves the player addresses as the mod does in game; they must be the ones in
// src/game/signatures/RESEARCH_player_peds_ce_1_2_0_59.md.
void TestPlayerSignaturesAgainstExe() {
    const std::string exe = ReadEnv("IVCOOP_GTAIV_EXE");
    if (exe.empty()) return;
    const char* path = exe.c_str();
    std::ifstream file(path, std::ios::binary);
    const std::vector<uint8_t> raw((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    CHECK(raw.size() > 0x1000);
    if (raw.size() <= 0x1000) return;
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(raw.data());
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(raw.data() + dos->e_lfanew);
    const uintptr_t image_base = nt->OptionalHeader.ImageBase;
    const size_t image_size = nt->OptionalHeader.SizeOfImage;
    // Mapped wherever Windows has room and rebased with the executable's own relocations, as the loader would.
    auto* image = static_cast<uint8_t*>(VirtualAlloc(nullptr, image_size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    CHECK(image != nullptr);
    if (!image) return;
    std::memcpy(image, raw.data(), nt->OptionalHeader.SizeOfHeaders);
    const auto* section = IMAGE_FIRST_SECTION(nt);
    const uint8_t* code = nullptr;
    size_t code_size = 0;
    for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section) {
        const size_t bytes = std::min<size_t>(section->SizeOfRawData, raw.size() - section->PointerToRawData);
        std::memcpy(image + section->VirtualAddress, raw.data() + section->PointerToRawData, bytes);
        if (std::memcmp(section->Name, ".text", 5) == 0) {
            code = image + section->VirtualAddress;
            code_size = section->Misc.VirtualSize;
        }
    }
    const uint32_t delta = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(image) - image_base);
    const auto& relocs = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
    for (uint32_t at = relocs.VirtualAddress; at < relocs.VirtualAddress + relocs.Size;) {
        const auto* block = reinterpret_cast<const IMAGE_BASE_RELOCATION*>(image + at);
        if (block->SizeOfBlock < sizeof(IMAGE_BASE_RELOCATION)) break;
        const auto* entries = reinterpret_cast<const uint16_t*>(block + 1);
        const size_t count = (block->SizeOfBlock - sizeof(IMAGE_BASE_RELOCATION)) / sizeof(uint16_t);
        for (size_t i = 0; i < count; ++i) {
            if ((entries[i] >> 12) != IMAGE_REL_BASED_HIGHLOW) continue;
            auto* const field = reinterpret_cast<uint32_t*>(image + block->VirtualAddress + (entries[i] & 0xFFF));
            *field += delta;
        }
        at += block->SizeOfBlock;
    }
    const auto rebased = [&](uintptr_t address) { return address - image_base + reinterpret_cast<uintptr_t>(image); };
    // Native registration in the exe: push <handler>; push <hash>; call RegisterNative.
    const auto handler = [&](uint32_t hash) -> uintptr_t {
        for (size_t i = 5; i + 5 <= code_size; ++i) {
            if (code[i] == 0x68 && code[i - 5] == 0x68 && std::memcmp(code + i + 1, &hash, 4) == 0) {
                uint32_t address = 0;
                std::memcpy(&address, code + i - 4, 4);
                return address;
            }
        }
        return 0;
    };
    const auto resolved = ivcoop::game::signatures::ResolvePlayerAddresses(
        handler(0x335E3951), handler(0x4F7F4FAE), image, image_size, code, code_size);
    CHECK(resolved.has_value());
    if (resolved) {
        CHECK(resolved->get_model_index == rebased(0x9DC680));
        CHECK(std::strcmp(resolved->player_model, "player") == 0);
        CHECK(resolved->find_player_ped == rebased(0x93F050));
        CHECK(resolved->create_player == rebased(0x93E960));
        CHECK(resolved->remove_player == rebased(0x93EB70));
        CHECK(resolved->setup_intelligence == rebased(0x9F19C0));
        CHECK(resolved->place_player == rebased(0x93E380));
        CHECK(resolved->create_group == rebased(0xA2D490));
        const auto controls = ivcoop::game::signatures::ResolveVehicleControls(code, code_size);
        CHECK(controls.has_value());
        if (controls) {
            CHECK(controls->gas == 0x1078 && controls->brake == 0x107C && controls->steer == 0x1080 && controls->steer_angle == 0x1088);
            CHECK(controls->handling == 0xDC8 && controls->handling_lock == 0x84 && controls->flags == 0xF14 && controls->status == 0x28);
        }
        CHECK(resolved->camera_heading == rebased(0x9B6370) && reinterpret_cast<uintptr_t>(resolved->camera) == rebased(0x128E310));
        CHECK(resolved->get_ped_pad == rebased(0xA2B350) && resolved->get_ped_pad_flags == 0x218);
        CHECK(resolved->assign_task == rebased(0xB81480));
        CHECK(resolved->task_source_offset == 0xA80);
        CHECK(resolved->default_task_slot == 0x1C);
        CHECK(resolved->intelligence_offset == 0x224);
        CHECK(resolved->task_manager_offset == 0x44);
        CHECK(reinterpret_cast<uintptr_t>(resolved->players) == rebased(0x11A8808));
        CHECK(reinterpret_cast<uintptr_t>(resolved->local_index) == rebased(0x1036F14));
        CHECK(resolved->info_ped_offset == 0x598);
        CHECK(reinterpret_cast<uintptr_t>(resolved->pad) == rebased(0x117E700));
        CHECK(resolved->pad_size == 0x3A84);
    }
    // A stand-in player ped: only its vtable pointer is read.
    const uint32_t fake_ped[4] = {static_cast<uint32_t>(rebased(0xE9BBCC)), 0, 0, 0};
    const auto input = ivcoop::game::signatures::ResolvePlayerInput(fake_ped, image, image_size, code, code_size);
    CHECK(input.has_value());
    if (input) {
        CHECK(input->process_input == rebased(0xA2BCD0));
        CHECK(input->clone_flags_offset == 0x218);
    }
    VirtualFree(image, 0, MEM_RELEASE);
    std::cout << "player signatures checked against " << path << "\n";
}
#endif

void TestReplicaStuck() {
    using ivcoop::game::ReplicaGap;
    using ivcoop::game::ReplicaStuck;
    // Close behind (normal following): never stuck.
    ReplicaGap gap;
    for (uint32_t t = 0; t <= 2000; t += 16) CHECK(!ReplicaStuck(gap, 1.5f, t));
    // A gap that closes (the blend catching up after a stall): not stuck.
    gap = {};
    float distance = 8.0f;
    bool stuck = false;
    for (uint32_t t = 0; t <= 600 && distance >= 3.0f; t += 16, distance -= 0.15f) stuck = stuck || ReplicaStuck(gap, distance, t);
    CHECK(!stuck);
    // Held against a wall while the driver rides on: stuck after ~350 ms, not before.
    gap = {};
    distance = 3.5f;
    uint32_t t = 1000;
    for (; t < 1300; t += 16, distance += 0.05f) CHECK(!ReplicaStuck(gap, distance, t));
    for (; t < 1400; t += 16, distance += 0.05f) stuck = ReplicaStuck(gap, distance, t);
    CHECK(stuck);
    // Back within the gap: state cleared.
    CHECK(!ReplicaStuck(gap, 1.0f, t));
    CHECK(gap.since_ms == 0);
}

void TestVehicleBlend() {
    using ivcoop::common::Quat;
    using ivcoop::common::Vec3;
    using ivcoop::game::BlendVehicleMotion;
    using ivcoop::game::QuatAngleDegrees;
    const Quat facing_north{0.0f, 0.0f, 0.0f, 1.0f};
    // On the ground: target speed plus the position error over 0.3 s; height left to physics.
    auto b = BlendVehicleMotion({0, 0, 0}, {10, 0, -0.5f}, facing_north, {0.6f, 0, 3.0f}, {10, 0, 0}, facing_north, false);
    CHECK(!b.teleport && !b.rotate);
    CHECK(Near(b.velocity.x, 12.0f, 0.01f) && Near(b.velocity.y, 0.0f) && Near(b.velocity.z, -0.5f));
    // In the air the vertical error is corrected too.
    b = BlendVehicleMotion({0, 0, 0}, {0, 0, 0}, facing_north, {0, 0, 0.3f}, {0, 0, 2.0f}, facing_north, true);
    CHECK(Near(b.velocity.z, 3.0f, 0.01f));
    // Correction is capped at 10 m/s.
    b = BlendVehicleMotion({0, 0, 0}, {0, 0, 0}, facing_north, {0, 5.0f, 0}, {0, 0, 0}, facing_north, false);
    CHECK(Near(b.velocity.y, 10.0f, 0.01f));
    // Large gap: teleport.
    b = BlendVehicleMotion({0, 0, 0}, {0, 0, 0}, facing_north, {20.0f, 0, 0}, {5, 0, 0}, facing_north, false);
    CHECK(b.teleport && Near(b.velocity.x, 5.0f));
    // Orientation: 10 degrees off is corrected, 2 degrees is not.
    const auto yaw = [](float degrees) {
        const float half = degrees * 3.14159265f / 360.0f;
        return Quat{0.0f, 0.0f, std::sin(half), std::cos(half)};
    };
    CHECK(Near(QuatAngleDegrees(facing_north, yaw(10.0f)), 10.0f, 0.05f));
    CHECK(BlendVehicleMotion({0, 0, 0}, {}, facing_north, {0, 0, 0}, {}, yaw(10.0f), false).rotate);
    CHECK(!BlendVehicleMotion({0, 0, 0}, {}, facing_north, {0, 0, 0}, {}, yaw(2.0f), false).rotate);

    // Rotation through angular velocity.
    using ivcoop::game::BlendVehicleRotation;
    using ivcoop::game::VehicleYaw;
    constexpr float rad10 = 10.0f * 3.14159265f / 180.0f;
    CHECK(Near(VehicleYaw(yaw(10.0f)), rad10, 0.001f));
    auto spin = BlendVehicleRotation(facing_north, yaw(10.0f), 0.5f, false); // ground: yaw only, + feed-forward
    CHECK(!spin.snap && Near(spin.angular.x, 0.0f) && Near(spin.angular.y, 0.0f));
    CHECK(Near(spin.angular.z, 0.5f + rad10 / 0.2f, 0.01f));
    CHECK(BlendVehicleRotation(facing_north, yaw(30.0f), 0.0f, false).snap);
    const auto pitch10 = Quat{std::sin(rad10 / 2), 0.0f, 0.0f, std::cos(rad10 / 2)};
    spin = BlendVehicleRotation(facing_north, pitch10, 0.0f, false); // ground: pitch left to the suspension
    CHECK(Near(spin.angular.x, 0.0f) && Near(spin.angular.z, 0.0f, 0.01f));
    spin = BlendVehicleRotation(facing_north, pitch10, 0.0f, true); // airborne: full error
    CHECK(Near(spin.angular.x, rad10 / 0.2f, 0.01f) && Near(spin.angular.y, 0.0f) && Near(spin.angular.z, 0.0f));

    // Boats and helicopters.
    using ivcoop::game::AnchorReplicaBoat;
    using ivcoop::game::FollowsDriverHeight;
    using ivcoop::game::PlaceOnGround;
    using ivcoop::game::VehicleClass;
    CHECK(FollowsDriverHeight(VehicleClass::Heli, true));    // flying: height and tilt from the pilot
    CHECK(!FollowsDriverHeight(VehicleClass::Heli, false));  // landed: on its skids like a car
    CHECK(!FollowsDriverHeight(VehicleClass::Boat, true));   // a boat always floats here
    CHECK(FollowsDriverHeight(VehicleClass::Ground, true) && !FollowsDriverHeight(VehicleClass::Ground, false));
    CHECK(PlaceOnGround(VehicleClass::Ground, false) && !PlaceOnGround(VehicleClass::Ground, true));
    CHECK(!PlaceOnGround(VehicleClass::Boat, false) && !PlaceOnGround(VehicleClass::Heli, false));
    // Bikes: lean and pitch follow the rider on the ground too (or they slide upright through a turn),
    // they get no AI driver, and a mission bike gets two spares (a car one).
    using ivcoop::game::FollowsDriverTilt;
    using ivcoop::game::DrivesReplicaWithAi;
    using ivcoop::game::MissionExtrasFor;
    CHECK(FollowsDriverTilt(VehicleClass::Bike, false) && FollowsDriverTilt(VehicleClass::Ground, false));
    CHECK(!FollowsDriverTilt(VehicleClass::Boat, false) && !FollowsDriverTilt(VehicleClass::Heli, false));
    CHECK(FollowsDriverTilt(VehicleClass::Ground, true));
    CHECK(PlaceOnGround(VehicleClass::Bike, false) && !FollowsDriverHeight(VehicleClass::Bike, false));
    CHECK(DrivesReplicaWithAi(VehicleClass::Ground) && !DrivesReplicaWithAi(VehicleClass::Bike));
    CHECK(MissionExtrasFor(VehicleClass::Bike) == 2 && MissionExtrasFor(VehicleClass::Ground) == 1);
    const auto lean = [](float deg) { // roll about the forward (+Y) axis
        const float h = deg * 3.14159265f / 360.0f;
        return ivcoop::common::Quat{0.0f, std::sin(h), 0.0f, std::cos(h)};
    };
    const auto upright = lean(0.0f);
    spin = BlendVehicleRotation(upright, lean(15.0f), 0.0f, FollowsDriverTilt(VehicleClass::Bike, false));
    CHECK(!spin.snap && std::fabs(spin.angular.y) > 0.5f); // the replica leans into the turn
    spin = BlendVehicleRotation(upright, lean(15.0f), 0.0f, FollowsDriverTilt(VehicleClass::Ground, false));
    CHECK(std::fabs(spin.angular.y) > 0.5f); // so does a car on a cambered road
    spin = BlendVehicleRotation(facing_north, pitch10, 0.0f, FollowsDriverTilt(VehicleClass::Ground, false));
    CHECK(Near(spin.angular.x, rad10 / 0.2f, 0.01f)); // and it climbs a slope nose up
    CHECK(Near(ivcoop::game::VehiclePitchDegrees(pitch10), 10.0f, 0.05f));
    CHECK(Near(ivcoop::game::VehiclePitchDegrees(yaw(70.0f)), 0.0f, 0.05f));
    // A steady turn: on target, the bike's copy still turns at the rider's rate (no lag outside the curve).
    spin = BlendVehicleRotation(lean(10.0f), lean(10.0f), 0.8f, FollowsDriverTilt(VehicleClass::Bike, false));
    CHECK(Near(spin.angular.z, 0.8f, 0.01f));
    spin = BlendVehicleRotation(upright, lean(15.0f), 0.8f, true);
    CHECK(spin.angular.z > 0.7f && std::fabs(spin.angular.y) > 0.5f);
    CHECK(AnchorReplicaBoat(0.2f, false) && !AnchorReplicaBoat(0.7f, false)); // anchors once stopped
    CHECK(AnchorReplicaBoat(0.7f, true) && !AnchorReplicaBoat(1.5f, true));   // releases only when it moves
    // A landed boat-style blend: height error is ignored, so buoyancy keeps it on the water.
    b = BlendVehicleMotion({0, 0, 0}, {0, 0, -0.4f}, facing_north, {0, 0, 1.0f}, {}, facing_north,
                           FollowsDriverHeight(VehicleClass::Boat, true));
    CHECK(Near(b.velocity.z, -0.4f));
    // A flying helicopter climbs towards the pilot's height.
    b = BlendVehicleMotion({0, 0, 0}, {}, facing_north, {0, 0, 1.5f}, {0, 0, 2.0f}, facing_north,
                           FollowsDriverHeight(VehicleClass::Heli, true));
    CHECK(Near(b.velocity.z, 2.0f + 1.5f / 0.3f, 0.01f));
}

void TestPoliceAndExplosions() {
    using namespace ivcoop::client;
    using namespace ivcoop::common;
    using namespace ivcoop::common::protocol;
    using ivcoop::features::session::ConnectionState;
    using Detected = ivcoop::game::IGameBridge::DetectedExplosion;

    // Codec: police target and weapon ride along with the ped.
    WorldEntityState cop;
    cop.id = 30;
    cop.model = 0x0BADC0DE;
    cop.ped_type = 6;
    cop.weapon = 7;
    cop.flags = WorldEntityFlag::Attacking;
    cop.target_player = 1;
    PacketHeader hdr{};
    const uint8_t* payload = nullptr;
    size_t size = 0;
    WorldEntityBatchMsg decoded;
    const auto bytes = EncodeWorldEntityBatch({1, {cop}});
    CHECK(UnframePacket(bytes, hdr, payload, size) && DecodeWorldEntityBatch(payload, size, decoded) &&
          decoded.entities.size() == 1);
    if (decoded.entities.size() == 1) {
        CHECK(decoded.entities[0].weapon == 7 && decoded.entities[0].target_player == 1 &&
              decoded.entities[0].flags == WorldEntityFlag::Attacking);
    }
    auto bad_cop = cop;
    bad_cop.target_player = 9;
    const auto bad_bytes = EncodeWorldEntityBatch({1, {bad_cop}});
    CHECK(UnframePacket(bad_bytes, hdr, payload, size) && !DecodeWorldEntityBatch(payload, size, decoded));

    // Codec: explosions (directional effects are not synced).
    ExplosionMsg explosion;
    const auto ex_bytes = EncodeExplosion({1, 2, {10.0f, -20.0f, 5.0f}, true});
    CHECK(UnframePacket(ex_bytes, hdr, payload, size) && hdr.type == PacketType::WorldExplosion &&
          DecodeExplosion(payload, size, explosion) && explosion.source == 1 && explosion.type == 2 && explosion.by_player &&
          Near(explosion.position.y, -20.0f));
    const auto steam = EncodeExplosion({1, 8, {0.0f, 0.0f, 0.0f}, false});
    CHECK(UnframePacket(steam, hdr, payload, size) && !DecodeExplosion(payload, size, explosion));
    CHECK(IsSyncedExplosionType(0) && IsSyncedExplosionType(14) && !IsSyncedExplosionType(10) && !IsSyncedExplosionType(15));

    auto host_bridge = std::make_shared<FakeGameBridge>(Episode::IV);
    auto client_bridge = std::make_shared<FakeGameBridge>(Episode::IV);
    PlayerSnapshotMsg host_snap;
    host_bridge->SetLocalSnapshot(host_snap);
    PlayerSnapshotMsg client_snap;
    client_snap.position = {20.0f, 0.0f, 0.0f};
    client_bridge->SetLocalSnapshot(client_snap);
    CoopRuntime host;
    CoopRuntime client;
    host.Initialize(host_bridge);
    client.Initialize(client_bridge);
    CHECK(host.HostSession("Host", {127, 0, 0, 1}, 0, 6060u));
    CHECK(client.JoinByInviteCode(host.Session().InviteCode(), "Guest"));
    const auto pump = [&](int ticks, const auto& done) {
        for (int i = 0; i < ticks && !done(); ++i) {
            host.TickMainThread();
            client.TickMainThread();
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    };
    pump(400, [&] { return client.Session().State() == ConnectionState::Connected && client.IsMirroringHostWorld(); });
    CHECK(client.IsMirroringHostWorld());
    const PlayerId guest_id = client.Session().LocalPlayerId();

    // Wanted: the host directs its police; the guest only fights cops whose target is the guest.
    pump(50, [&] { return host_bridge->police_wanted.has_value(); });
    CHECK(host_bridge->police_wanted == false);
    host_bridge->wanted = 2;
    pump(200, [&] { return host_bridge->police_wanted == true; });
    CHECK(host_bridge->police_wanted == true);
    cop.position = {22.0f, 0.0f, 0.0f};
    cop.target_player = guest_id;
    auto other = cop;
    other.id = 31;
    other.target_player = static_cast<PlayerId>(guest_id == 3 ? 2 : 3); // someone else
    host_bridge->world_entities = {cop, other};
    pump(400, [&] { return client_bridge->mirrored.count(30) && client_bridge->mirrored.count(31); });
    CHECK(client_bridge->mirrored.count(30) && (client_bridge->mirrored[30].flags & WorldEntityFlag::Attacking) != 0);
    CHECK(client_bridge->mirrored.count(31) && (client_bridge->mirrored[31].flags & WorldEntityFlag::Attacking) == 0);
    CHECK(client_bridge->mirrored[30].weapon == 7);

    // The guest's grenade: the host reproduces it (friendly fire off -> host shielded), never sent back.
    client_bridge->next_explosion = Detected{0, {25.0f, 3.0f, 0.0f}, true};
    pump(200, [&] { return !host_bridge->replayed.empty(); });
    CHECK(host_bridge->replayed.size() == 1);
    if (!host_bridge->replayed.empty()) {
        CHECK(host_bridge->replayed[0].type == 0 && host_bridge->replayed[0].shield && Near(host_bridge->replayed[0].position.x, 25.0f));
    }
    pump(30, [] { return false; });
    CHECK(client_bridge->replayed.empty());

    // A car blowing up in the host's world: the guest reproduces it and is not shielded.
    host_bridge->next_explosion = Detected{4, {40.0f, 0.0f, 0.0f}, false};
    pump(200, [&] { return !client_bridge->replayed.empty(); });
    CHECK(client_bridge->replayed.size() == 1);
    if (!client_bridge->replayed.empty()) CHECK(client_bridge->replayed[0].type == 4 && !client_bridge->replayed[0].shield);
    // The host's own rocket: guests are shielded while friendly fire is off.
    host_bridge->next_explosion = Detected{2, {41.0f, 0.0f, 0.0f}, true};
    pump(200, [&] { return client_bridge->replayed.size() > 1; });
    CHECK(client_bridge->replayed.size() == 2 && client_bridge->replayed.back().shield);

    // An explosion near the guest that the guest did not cause: the host owns it, the guest sends nothing.
    client_bridge->next_explosion = Detected{4, {60.0f, 0.0f, 0.0f}, false};
    pump(60, [] { return false; });
    CHECK(host_bridge->replayed.size() == 1);

    host_bridge->wanted = 0;
    pump(200, [&] { return host_bridge->police_wanted == false; });
    CHECK(host_bridge->police_wanted == false);
    client.Shutdown();
    host.Shutdown();
}

// A Steam network in one process: each link is a player's game, its key a Steam id.
struct FakeSteamNet {
    std::mutex mutex;
    std::map<uint64_t, std::deque<std::pair<uint64_t, std::vector<uint8_t>>>> inbox;
};

class FakeSteamLink final : public ivcoop::net::steam::SteamLink {
public:
    FakeSteamLink(FakeSteamNet& net, uint64_t id) : net_(net), id_(id) {}
    bool Available() const override { return true; }
    void Tick(uint64_t) override {}
    void HostLobby(uint32_t token, int protocol, int episode) override {
        lobby = {id_, token, protocol, episode};
        state = ivcoop::net::steam::LobbyState::Ready;
    }
    void LeaveHostedLobby() override { state = ivcoop::net::steam::LobbyState::None; }
    void LeaveJoinedLobby() override { ++left_joined; }
    ivcoop::net::steam::LobbyState HostedLobby() const override { return state; }
    bool OpenInviteDialog() override { ++dialogs; return state == ivcoop::net::steam::LobbyState::Ready; }
    std::optional<ivcoop::net::steam::SteamJoin> TakeJoin() override { auto j = join; join.reset(); return j; }
    bool SendTo(uint64_t key, const uint8_t* data, size_t size) override {
        std::lock_guard<std::mutex> lock(net_.mutex);
        net_.inbox[key].emplace_back(id_, std::vector<uint8_t>(data, data + size));
        ++sent;
        return true;
    }
    bool ReceiveFrom(uint64_t& key, std::vector<uint8_t>& out) override {
        std::lock_guard<std::mutex> lock(net_.mutex);
        auto& q = net_.inbox[id_];
        if (q.empty()) return false;
        key = q.front().first;
        out = std::move(q.front().second);
        q.pop_front();
        return true;
    }
    bool Admits(uint64_t key) override {
        std::lock_guard<std::mutex> lock(members_mutex);
        return members.count(key) != 0;
    }
    void AddMember(uint64_t key) {
        std::lock_guard<std::mutex> lock(members_mutex);
        members.insert(key);
    }

    ivcoop::net::steam::SteamJoin lobby{};
    ivcoop::net::steam::LobbyState state = ivcoop::net::steam::LobbyState::None;
    std::optional<ivcoop::net::steam::SteamJoin> join;
    int dialogs = 0;
    int left_joined = 0;
    std::atomic<int> sent{0};

private:
    FakeSteamNet& net_;
    uint64_t id_;
    std::mutex members_mutex;
    std::set<uint64_t> members;
};

void TestSteamJoin() {
    using namespace ivcoop::common;
    using ivcoop::client::CoopRuntime;
    using ivcoop::features::session::ConnectionState;

    FakeSteamNet net;
    constexpr uint64_t kHostId = 76561190000000001ull, kGuestId = 76561190000000002ull, kStranger = 76561190000000003ull;
    auto host_link = std::make_shared<FakeSteamLink>(net, kHostId);
    auto guest_link = std::make_shared<FakeSteamLink>(net, kGuestId);
    auto stranger_link = std::make_shared<FakeSteamLink>(net, kStranger);
    auto host_bridge = std::make_shared<FakeGameBridge>(Episode::TLAD);
    auto guest_bridge = std::make_shared<FakeGameBridge>(Episode::TLAD);
    auto stranger_bridge = std::make_shared<FakeGameBridge>(Episode::TLAD);
    host_bridge->SetLocalSnapshot({});
    guest_bridge->SetLocalSnapshot({});
    stranger_bridge->SetLocalSnapshot({});
    CoopRuntime host, guest, stranger;
    host.Initialize(host_bridge);
    guest.Initialize(guest_bridge);
    stranger.Initialize(stranger_bridge);
    CHECK(host.InviteSteamFriends() == "error.steam_unavailable"); // no Steam
    host.SetSteamLink(host_link);
    guest.SetSteamLink(guest_link);
    stranger.SetSteamLink(stranger_link);
    CHECK(host.InviteSteamFriends() == "error.steam_unavailable"); // not hosting

    CHECK(host.HostSession("Host", {127, 0, 0, 1}, 0, 4242u));
    CHECK(host_link->state == ivcoop::net::steam::LobbyState::Ready && host_link->lobby.token == 4242u &&
          host_link->lobby.protocol == static_cast<int>(kProtocolVersion) &&
          host_link->lobby.episode == static_cast<int>(Episode::TLAD));
    host.TickMainThread();
    CHECK(host.Overlay().MenuState().steam_key == "status.steam_ready");
    CHECK(host.InviteSteamFriends().empty() && host_link->dialogs == 1);

    // The guest accepts the invite (Steam put it in the lobby): it joins through Steam only.
    host_link->AddMember(kGuestId);
    guest_link->join = host_link->lobby;
    const auto join = guest.TakeSteamJoin();
    CHECK(join && join->host == kHostId && !guest.TakeSteamJoin());
    CHECK(guest.JoinThroughSteam(*join, "Guest"));
    // A stranger who has the host's id but is not in the lobby gets nowhere.
    CHECK(stranger.JoinThroughSteam(host_link->lobby, "Stranger"));
    for (int i = 0; i < 400 && guest.Session().State() != ConnectionState::Connected; ++i) {
        host.TickMainThread();
        guest.TickMainThread();
        stranger.TickMainThread();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(guest.Session().State() == ConnectionState::Connected);
    CHECK(stranger.Session().State() != ConnectionState::Connected);
    CHECK(host.Session().ConnectedPlayerCount() == 2);
    CHECK(guest_link->sent.load() > 0 && host_link->sent.load() > 0);
    // Game traffic flows both ways through Steam: the host sees the guest's copy.
    for (int i = 0; i < 200 && host_bridge->spawned_count_.load() == 0; ++i) {
        host.TickMainThread();
        guest.TickMainThread();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(host_bridge->spawned_count_.load() > 0);
    // Another episode or protocol is refused before any connection.
    auto other = host_link->lobby;
    other.episode = static_cast<int>(Episode::IV);
    CHECK(!stranger.JoinThroughSteam(other, "Stranger") && stranger.Session().LastErrorKey() == "error.episode_mismatch");
    other = host_link->lobby;
    other.protocol = 1;
    CHECK(!stranger.JoinThroughSteam(other, "Stranger") && stranger.Session().LastErrorKey() == "error.version_mismatch");
    // Leaving the hosted session closes its lobby.
    host.Disconnect();
    CHECK(host_link->state == ivcoop::net::steam::LobbyState::None);
    guest.Shutdown();
    stranger.Shutdown();
    host.Shutdown();
}

// The game's steam_api.dll, faked: one host, its lobby, a friend, a stranger.
namespace fake_steam {
using ivcoop::net::steam::CallbackBase;
int32_t user = 1;
bool fault = false;
uint64_t self = 100;
int lobby_type = -1;
uint64_t lobby = 0x0186000000000077ull;
std::map<std::string, std::string> data;
std::vector<uint64_t> members;
std::vector<uint64_t> accepted;
int dialogs = 0;
std::map<int, CallbackBase*> callbacks;
std::deque<std::pair<uint64_t, std::vector<uint8_t>>> inbox;
std::vector<std::pair<uint64_t, std::vector<uint8_t>>> outbox;
int left = 0;
uint64_t owner = 0;
void Reset() {
    user = 1; fault = false; self = 100; lobby_type = -1; data.clear(); members = {100}; accepted.clear(); dialogs = 0;
    callbacks.clear(); inbox.clear(); outbox.clear(); left = 0; owner = 0;
}
int tag = 0;
ivcoop::net::steam::SteamApi Api() {
    ivcoop::net::steam::SteamApi a;
    a.is_steam_running = [] { return true; };
    a.get_user = [] { return user; };
    a.find_interface = [](int32_t, const char*) -> void* { return &tag; };
    a.register_callback = [](CallbackBase* cb, int id) { callbacks[id] = cb; };
    a.unregister_callback = [](CallbackBase* cb) { std::erase_if(callbacks, [&](const auto& p) { return p.second == cb; }); };
    a.user_steam_id = [](void*) { return self; };
    a.user_logged_on = [](void*) { return true; };
    a.utils_app_id = [](void*) -> uint32_t { return 12210; };
    a.utils_overlay_enabled = [](void*) { return true; };
    a.utils_call_completed = [](void*, uint64_t call, bool* failed) { *failed = false; return call == 1 || call == 2; };
    a.utils_call_result = [](void*, uint64_t call, void* out, int size, int expected, bool* failed) {
        *failed = false;
        if (call == 1 && expected == 513 && size == 16) { // LobbyCreated_t
            const int32_t ok = 1;
            std::memcpy(out, &ok, 4);
            std::memcpy(static_cast<uint8_t*>(out) + 8, &lobby, 8);
            return true;
        }
        if (call == 2 && expected == 504 && size == 24) { // LobbyEnter_t
            std::memset(out, 0, 24);
            std::memcpy(out, &lobby, 8);
            const uint32_t success = 1;
            std::memcpy(static_cast<uint8_t*>(out) + 16, &success, 4);
            return true;
        }
        return false;
    };
    a.mm_create_lobby = [](void*, int type, int max) -> uint64_t {
        if (fault) throw std::runtime_error("fault");
        lobby_type = type;
        return max == 4 ? 1u : 0u;
    };
    a.mm_join_lobby = [](void*, uint64_t l) -> uint64_t { return l == lobby ? 2u : 0u; };
    a.mm_leave_lobby = [](void*, uint64_t) { ++left; };
    a.mm_get_lobby_data = [](void*, uint64_t, const char* key) -> const char* {
        const auto it = data.find(key);
        return it == data.end() ? "" : it->second.c_str();
    };
    a.mm_set_lobby_data = [](void*, uint64_t, const char* key, const char* value) { data[key] = value; return true; };
    a.mm_lobby_owner = [](void*, uint64_t) { return owner; };
    a.mm_member_count = [](void*, uint64_t) { return static_cast<int>(members.size()); };
    a.mm_member_at = [](void*, uint64_t, int i) { return members[static_cast<size_t>(i)]; };
    a.friends_invite_dialog = [](void*, uint64_t l) { if (l == lobby) ++dialogs; };
    a.net_send = [](void*, uint64_t to, const void* d, uint32_t n, int type, int channel) {
        if (type != 0 || channel != 0) return false;
        outbox.emplace_back(to, std::vector<uint8_t>(static_cast<const uint8_t*>(d), static_cast<const uint8_t*>(d) + n));
        return true;
    };
    a.net_available = [](void*, uint32_t* n, int) {
        *n = inbox.empty() ? 0 : static_cast<uint32_t>(inbox.front().second.size());
        return !inbox.empty();
    };
    a.net_read = [](void*, void* out, uint32_t cap, uint32_t* n, uint64_t* from, int) {
        if (inbox.empty()) return false;
        auto& [who, bytes] = inbox.front();
        *n = std::min<uint32_t>(cap, static_cast<uint32_t>(bytes.size()));
        std::memcpy(out, bytes.data(), *n);
        *from = who;
        inbox.pop_front();
        return true;
    };
    a.net_accept = [](void*, uint64_t remote) { accepted.push_back(remote); return true; };
    a.net_close = [](void*, uint64_t) { return true; };
    return a;
}
template <class T>
void Fire(int id, const T& value) {
    T copy = value;
    if (callbacks.count(id)) callbacks[id]->Run(&copy);
}
} // namespace fake_steam

void TestSteamSession() {
    using namespace ivcoop::net::steam;
    CHECK(ParseConnectLobby("GTAIV.exe +connect_lobby 109775241000000077 -windowed") == 109775241000000077ull);
    CHECK(ParseConnectLobby("\"GTAIV.exe\" +connect_lobby  42") == 42 && ParseConnectLobby("GTAIV.exe") == 0);
    CHECK(ParseConnectLobby("+connect_lobbyx 42") == 0 && ParseConnectLobby("+connect_lobby abc") == 0);

    // No Steam session in the game: no Steam way.
    fake_steam::Reset();
    fake_steam::user = 0;
    {
        SteamSession off(fake_steam::Api());
        CHECK(!off.Start() && !off.Available());
    }
    CHECK(!SteamSession(SteamApi{}).Start());

    // Hosting: a private lobby of 4 holding the session, its members let in, a stranger not.
    fake_steam::Reset();
    {
        SteamSession host(fake_steam::Api());
        CHECK(host.Start() && host.Available() && fake_steam::callbacks.size() == 2);
        CHECK(!host.OpenInviteDialog());
        host.HostLobby(4242, 5, 1);
        CHECK(host.HostedLobby() == LobbyState::Creating && fake_steam::lobby_type == 0);
        host.Tick(0);
        CHECK(host.HostedLobby() == LobbyState::Ready && fake_steam::data["ivcoop_token"] == "4242" &&
              fake_steam::data["ivcoop"] == "5" && fake_steam::data["ivcoop_episode"] == "1");
        CHECK(host.OpenInviteDialog() && fake_steam::dialogs == 1);
        fake_steam::members = {100, 200};
        fake_steam::Fire(1202, uint64_t{200});
        fake_steam::Fire(1202, uint64_t{300});
        host.Tick(1000);
        CHECK(host.Admits(200) && !host.Admits(300) && !host.Admits(100));
        CHECK(fake_steam::accepted == std::vector<uint64_t>{200});
        host.Tick(1000 + SteamSession::kSessionRequestWindowMs + 1); // the stranger's request runs out
        fake_steam::members = {100, 200, 300};
        host.Tick(1000 + SteamSession::kSessionRequestWindowMs + 2000);
        CHECK(fake_steam::accepted.size() == 1);
        // Datagrams go out unreliable on channel 0 and come in with their sender.
        const uint8_t hello[3] = {1, 2, 3};
        CHECK(host.SendTo(200, hello, 3) && fake_steam::outbox.size() == 1 && fake_steam::outbox[0].first == 200);
        fake_steam::inbox.emplace_back(200, std::vector<uint8_t>{9, 8});
        uint64_t from = 0;
        std::vector<uint8_t> got;
        CHECK(host.ReceiveFrom(from, got) && from == 200 && got == (std::vector<uint8_t>{9, 8}));
        CHECK(!host.ReceiveFrom(from, got));
        host.LeaveHostedLobby();
        CHECK(host.HostedLobby() == LobbyState::None && !host.Admits(200) && fake_steam::left == 1);
    }
    CHECK(fake_steam::callbacks.empty()); // unregistered with the session

    // An accepted invite: into the lobby, its session read, taken once.
    fake_steam::Reset();
    fake_steam::self = 200;
    fake_steam::owner = 100;
    fake_steam::data = {{"ivcoop", "5"}, {"ivcoop_episode", "2"}, {"ivcoop_token", "777"}};
    {
        SteamSession guest(fake_steam::Api());
        CHECK(guest.Start("GTAIV.exe +connect_lobby " + std::to_string(fake_steam::lobby)));
        guest.Tick(0);
        const auto join = guest.TakeJoin();
        CHECK(join && join->host == 100 && join->token == 777 && join->protocol == 5 && join->episode == 2);
        CHECK(!guest.TakeJoin());
        fake_steam::Fire(1202, uint64_t{100}); // the host answers: let in
        guest.Tick(10);
        CHECK(fake_steam::accepted == std::vector<uint64_t>{100});
        // A lobby that is not an IV-COOP session is left.
        fake_steam::data.clear();
        fake_steam::Fire(333, std::pair<uint64_t, uint64_t>{fake_steam::lobby, 100});
        guest.Tick(20);
        CHECK(!guest.TakeJoin() && fake_steam::left >= 2);
    }

    // A Steam call that faults turns the Steam way off without taking the game down.
    fake_steam::Reset();
    {
        SteamSession faulty(fake_steam::Api());
        CHECK(faulty.Start());
        fake_steam::fault = true;
        faulty.HostLobby(1, 5, 0);
        CHECK(!faulty.Available() && faulty.HostedLobby() == LobbyState::Failed);
    }
}

void TestSkinVoices() {
    using ivcoop::common::Episode;
    using ivcoop::game::VoiceForSkin;
    // The protagonist's own voice per episode.
    CHECK(VoiceForSkin("player", Episode::IV).voice == "NIKO_NORMAL_1");
    CHECK(VoiceForSkin("PLAYER", Episode::TLAD).voice == "JOHNNY_NORMAL_1");
    CHECK(VoiceForSkin("PLAYER", Episode::TBoGT).voice == "LUIS_NORMAL_1");
    // Characters speak as themselves, with the episode's own recording first.
    CHECK(VoiceForSkin("ig_roman", Episode::IV).voice == "ROMAN_NORMAL_1");
    CHECK(VoiceForSkin("IG_ROMAN", Episode::TLAD).voice == "ROMAN");
    CHECK(VoiceForSkin("IG_BILLY", Episode::TLAD).voice == "BILLY");
    CHECK(VoiceForSkin("IG_ARMANDO", Episode::TBoGT).voice == "ARMANDO_1");
    CHECK(VoiceForSkin("IG_LUIS", Episode::TBoGT).voice == "LUIS_NORMAL_1");
    CHECK(VoiceForSkin("M_Y_COP", Episode::TLAD).voice == "M_Y_COP_WHITE");
    // Gangs and Isaac Roth: in every episode, never with the generic voice.
    for (const auto ep : {Episode::IV, Episode::TLAD, Episode::TBoGT}) {
        ivcoop::game::EpisodeGuard guard;
        guard.SetActiveEpisode(ep);
        for (const auto skin : {"IG_ISAAC", "M_Y_HASID_01", "M_O_HASID_01", "M_Y_GIRI_LO_01", "M_Y_GALB_LO_04", "M_M_GRU2_HI_02"}) {
            CHECK(guard.IsSkinAllowed(skin) && VoiceForSkin(skin, ep).voice != ivcoop::game::kGenericMaleVoice);
        }
    }
    // A voice another episode recorded is not used: a generic voice of the same sex instead.
    CHECK(VoiceForSkin("IG_LUIS", Episode::IV).voice == ivcoop::game::kGenericMaleVoice);
    CHECK(VoiceForSkin("IG_JOHNNYBIKER", Episode::TBoGT).voice == ivcoop::game::kGenericMaleVoice);
    const auto daisy = VoiceForSkin("IG_DAISY", Episode::IV);
    CHECK(daisy.female && daisy.voice == ivcoop::game::kGenericFemaleVoice);
    // Women get a woman's voice (and pain cries); every skin of every episode has a voice.
    CHECK(VoiceForSkin("IG_MICHELLE", Episode::IV).female && VoiceForSkin("F_Y_MULTIPLAYER", Episode::IV).female);
    CHECK(!VoiceForSkin("M_Y_MULTIPLAYER", Episode::IV).female);
    for (const auto ep : {Episode::IV, Episode::TLAD, Episode::TBoGT}) {
        ivcoop::game::EpisodeGuard guard;
        guard.SetActiveEpisode(ep);
        for (const auto skin : guard.Skins()) {
            const auto v = VoiceForSkin(skin, ep);
            CHECK(!v.voice.empty());
            CHECK(v.female == (v.voice.rfind("F_", 0) == 0 || v.voice == "MICHELLE" || v.voice == "MALLORIE" ||
                               v.voice == "KATE_MCREARY" || v.voice == "ASHLEY" || v.voice == "MARTA" ||
                               v.voice == "DAISY" || v.voice == "MARGOT" || v.voice == "DESSIE"));
        }
    }
}

// Each player's controls reach every other one, the guests' through the host, and never come back.
void TestControlsInSession() {
    using namespace ivcoop::common;
    using ivcoop::client::CoopRuntime;
    using ivcoop::features::session::ConnectionState;
    std::array<std::shared_ptr<FakeGameBridge>, 3> bridges;
    std::array<CoopRuntime, 3> players;
    for (size_t i = 0; i < players.size(); ++i) {
        bridges[i] = std::make_shared<FakeGameBridge>(Episode::IV);
        bridges[i]->SetLocalSnapshot({});
        protocol::PlayerControlFrame controls;
        controls.buttons = 1u << i;
        controls.position = {static_cast<float>(i), 0, 0};
        bridges[i]->local_controls = controls;
        players[i].Initialize(bridges[i]);
    }
    CHECK(players[0].HostSession("Host", {127, 0, 0, 1}, 0, 3059u));
    CHECK(players[1].JoinByInviteCode(players[0].Session().InviteCode(), "One"));
    CHECK(players[2].JoinByInviteCode(players[0].Session().InviteCode(), "Two"));
    const auto all_heard = [&] {
        for (size_t me = 0; me < players.size(); ++me) {
            if (players[me].Session().State() != (me == 0 ? ConnectionState::Hosting : ConnectionState::Connected)) return false;
            for (size_t other = 0; other < players.size(); ++other) {
                if (other != me && bridges[me]->controls_packets[players[other].Session().LocalPlayerId()] < 5) return false;
            }
        }
        return true;
    };
    for (int i = 0; i < 500 && !all_heard(); ++i) {
        for (auto& player : players) player.TickMainThread();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(all_heard());
    for (size_t me = 0; me < players.size(); ++me) {
        CHECK(bridges[me]->controls_packets[players[me].Session().LocalPlayerId()] == 0);
        for (size_t other = 0; other < players.size(); ++other) {
            if (other == me) continue;
            const auto& frames = bridges[me]->remote_controls[players[other].Session().LocalPlayerId()];
            CHECK(!frames.empty() && frames.back().buttons == 1u << other && frames.back().position.x == static_cast<float>(other));
        }
    }
    for (auto& player : players) player.Disconnect();
}

void TestSkins() {
    using namespace ivcoop::common;
    using namespace ivcoop::common::protocol;
    using ivcoop::client::CoopRuntime;
    using ivcoop::features::session::ConnectionState;

    // Manifest skins per episode: protagonist first, episode characters only where they exist.
    ivcoop::game::EpisodeGuard guard;
    CHECK(guard.Skins().empty());
    guard.SetActiveEpisode(Episode::IV);
    CHECK(!guard.Skins().empty() && guard.Skins().front() == "PLAYER");
    CHECK(guard.IsSkinAllowed("ig_roman") && !guard.IsSkinAllowed("IG_BILLY") && !guard.IsSkinAllowed("NOPE"));
    CHECK(guard.SelectSkin("ig_roman") == "IG_ROMAN");
    CHECK(guard.SelectSkin("player") == guard.SelectPartnerModel("player")); // no second protagonist on screen
    guard.SetActiveEpisode(Episode::TLAD);
    CHECK(guard.IsSkinAllowed("IG_BILLY") && guard.SelectSkin("ig_billy") == "IG_BILLY");
    CHECK(guard.SelectSkin("IG_ARMANDO") == guard.SelectPartnerModel("IG_ARMANDO")); // TBoGT only: default
    guard.SetActiveEpisode(Episode::TBoGT);
    CHECK(guard.IsSkinAllowed("IG_ARMANDO") && !guard.IsSkinAllowed("IG_BILLY"));

    // Wire format.
    PacketHeader hdr{};
    const uint8_t* payload = nullptr;
    size_t size = 0;
    PlayerSkinChangeMsg change;
    const auto bytes = EncodePlayerSkinChange({1, "IG_ROMAN"});
    CHECK(UnframePacket(bytes, hdr, payload, size) && hdr.type == PacketType::PlayerSkinChange &&
          DecodePlayerSkinChange(payload, size, change) && change.player_id == 1 && change.skin_model == "IG_ROMAN");
    const auto empty = EncodePlayerSkinChange({1, ""});
    CHECK(UnframePacket(empty, hdr, payload, size) && !DecodePlayerSkinChange(payload, size, change));
    const auto bad_id = EncodePlayerSkinChange({kMaxPlayers, "IG_ROMAN"});
    CHECK(UnframePacket(bad_id, hdr, payload, size) && !DecodePlayerSkinChange(payload, size, change));

    // In a session: each side's choice reaches the other, whose copy is spawned again in it.
    auto host_bridge = std::make_shared<FakeGameBridge>(Episode::IV);
    auto client_bridge = std::make_shared<FakeGameBridge>(Episode::IV);
    host_bridge->SetLocalSnapshot({});
    client_bridge->SetLocalSnapshot({});
    CoopRuntime host;
    CoopRuntime client;
    host.Initialize(host_bridge);
    client.Initialize(client_bridge);
    CHECK(!client.ChooseSkin("IG_BILLY")); // not an IV skin
    CHECK(client.ChooseSkin("ig_brucie") && client.LocalSkin() == "IG_BRUCIE"); // chosen before joining
    client.TickMainThread();
    CHECK(client_bridge->wanted_skin == "IG_BRUCIE"); // worn at once, before any session
    CHECK(host.HostSession("Host", {127, 0, 0, 1}, 0, 3040u));
    CHECK(client.JoinByInviteCode(host.Session().InviteCode(), "Guest"));
    const auto pump = [&](int ticks, const auto& done) {
        for (int i = 0; i < ticks && !done(); ++i) {
            host.TickMainThread();
            client.TickMainThread();
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    };
    const PlayerId guest = 1;
    pump(300, [&] { return client.Session().State() == ConnectionState::Connected && host_bridge->spawned_models.count(guest); });
    CHECK(client_bridge->wanted_skin == "IG_BRUCIE");
    CHECK(host_bridge->spawned_models[guest] == "IG_BRUCIE"); // the join carried it
    // The guest changes skin mid-session: the host's copy is re-made in it.
    CHECK(client.ChooseSkin("IG_LILJACOB"));
    pump(300, [&] { return host_bridge->spawned_models[guest] == "IG_LILJACOB"; });
    CHECK(host_bridge->spawned_models[guest] == "IG_LILJACOB" && host_bridge->despawns[guest] >= 1);
    CHECK(host.Session().GetSlotByPlayerId(guest) && host.Session().GetSlotByPlayerId(guest)->skin_model == "IG_LILJACOB");
    // The host changes too: the guest learns it from the roster.
    const PlayerId host_id = host.Session().LocalPlayerId();
    CHECK(host.ChooseSkin("IG_ROMAN") && host_bridge->wanted_skin != "IG_ROMAN");
    pump(300, [&] { return client_bridge->spawned_models[host_id] == "IG_ROMAN"; });
    CHECK(client_bridge->spawned_models[host_id] == "IG_ROMAN" && host_bridge->wanted_skin == "IG_ROMAN");
    // Leaving the session keeps the skin; choosing the protagonist brings it back.
    client.Disconnect();
    client.TickMainThread();
    CHECK(client_bridge->wanted_skin == "IG_LILJACOB");
    CHECK(client.ChooseSkin("player"));
    client.TickMainThread();
    CHECK(client_bridge->wanted_skin == "PLAYER");
    client.Shutdown();
    host.Shutdown();
}

void TestMissionSync() {
    using namespace ivcoop::client;
    using namespace ivcoop::common;
    using namespace ivcoop::common::protocol;
    using ivcoop::features::session::ConnectionState;

    PacketHeader hdr{};
    const uint8_t* payload = nullptr;
    size_t size = 0;
    const auto state_bytes = EncodeMissionState({MissionFlowState::InCutscene, "roman1", 1, 2});
    MissionStateMsg state;
    CHECK(UnframePacket(state_bytes, hdr, payload, size) && DecodeMissionState(payload, size, state));
    CHECK(state.state == MissionFlowState::InCutscene && state.mission == "roman1" && state.skip_votes == 1 && state.players == 2);
    const auto bad = EncodeMissionState({MissionFlowState::InMission, "x", 3, 2}); // more votes than players
    CHECK(UnframePacket(bad, hdr, payload, size) && !DecodeMissionState(payload, size, state));
    const auto reward_bytes = EncodeMissionReward({2500, "roman1"});
    MissionRewardMsg reward;
    CHECK(UnframePacket(reward_bytes, hdr, payload, size) && hdr.type == PacketType::MissionRewardSync &&
          DecodeMissionReward(payload, size, reward) && reward.amount == 2500 && reward.mission == "roman1");
    const auto bad_reward = EncodeMissionReward({kMaxMissionReward + 1, ""});
    CHECK(UnframePacket(bad_reward, hdr, payload, size) && !DecodeMissionReward(payload, size, reward));
    const auto pull = EncodeMissionPull({{1.0f, 2.0f, 3.0f}, 0.5f, 0, 0});
    SpawnPointMsg pulled;
    CHECK(UnframePacket(pull, hdr, payload, size) && hdr.type == PacketType::MissionForceStart &&
          DecodeMissionPull(payload, size, pulled) && Near(pulled.position.z, 3.0f));

    auto host_bridge = std::make_shared<FakeGameBridge>(Episode::IV);
    auto client_bridge = std::make_shared<FakeGameBridge>(Episode::IV);
    host_bridge->SetLocalSnapshot({});
    client_bridge->SetLocalSnapshot({});
    host_bridge->spawn_point = SpawnPointMsg{{50.0f, 60.0f, 7.0f}, 0.0f, 0, 0};
    CoopRuntime host;
    CoopRuntime client;
    host.Initialize(host_bridge);
    client.Initialize(client_bridge);
    CHECK(host.HostSession("Host", {127, 0, 0, 1}, 0, 3030u));
    CHECK(client.JoinByInviteCode(host.Session().InviteCode(), "Guest"));
    const auto pump = [&](int ticks, const auto& done) {
        for (int i = 0; i < ticks && !done(); ++i) {
            host.TickMainThread();
            client.TickMainThread();
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    };
    pump(300, [&] { return client.Session().State() == ConnectionState::Connected && client_bridge->teleport_calls >= 3; });
    CHECK(!client.ActiveMissionHud());

    // Host starts a mission: the guest sees it and is brought over automatically (~1.5 s later).
    host_bridge->money = 1000;
    client_bridge->money = 300;
    const int teleports_at_start = client_bridge->teleport_calls;
    host_bridge->mission_status = {true, false, "roman1"};
    pump(400, [&] { return client_bridge->teleport_calls > teleports_at_start; });
    CHECK(client_bridge->teleport_calls > teleports_at_start);
    const auto cooldown_end = std::chrono::steady_clock::now() + std::chrono::milliseconds(5100);
    pump(100000, [&] { return std::chrono::steady_clock::now() >= cooldown_end; }); // past the pull cooldown
    // Y on the host pulls the guest over again.
    pump(200, [&] { return client.HostMission().state == MissionFlowState::InMission; });
    CHECK(client.HostMission().mission == "roman1");
    CHECK(client.ActiveMissionHud() && client.ActiveMissionHud()->message_key == "status.mission_host_running");
    CHECK(host.ActiveMissionHud() && host.ActiveMissionHud()->message_key == "status.mission_host_pull");
    const int teleports_before = client_bridge->teleport_calls;
    CHECK(host.OnMissionKey());
    CHECK(!host.OnMissionKey()); // rate limited
    pump(200, [&] { return client_bridge->teleport_calls > teleports_before; });
    CHECK(client_bridge->teleport_calls > teleports_before);
    if (client_bridge->teleported_to) CHECK(Near(client_bridge->teleported_to->position.x, 50.0f));
    CHECK(!client.OnMissionKey()); // guests cannot pull

    // Cutscene: both vote, the host skips exactly once.
    host_bridge->mission_status.cutscene = true;
    pump(200, [&] { return client.HostMission().state == MissionFlowState::InCutscene; });
    pump(10, [] { return false; });
    // Partners hidden from the host's cutscene; the guest hides the host's ped and is protected.
    CHECK(host_bridge->hidden_partners[client.Session().LocalPlayerId()]);
    CHECK(!host_bridge->hidden_partners[host.Session().LocalPlayerId()]);
    CHECK(client_bridge->hidden_partners[host.Session().LocalPlayerId()] && client_bridge->cutscene_protected);
    CHECK(client.ActiveMissionHud() && client.ActiveMissionHud()->message_key == "status.mission_cutscene_vote" &&
          client.ActiveMissionHud()->votes == 0 && client.ActiveMissionHud()->players == 2);
    CHECK(client.OnMissionKey());
    CHECK(!client.OnMissionKey()); // one vote per cutscene
    pump(200, [&] { return client.HostMission().skip_votes == 1; });
    CHECK(client.HostMission().skip_votes == 1);
    CHECK(host_bridge->cutscene_skips == 0);
    CHECK(host.OnMissionKey());
    pump(200, [&] { return host_bridge->cutscene_skips > 0; });
    CHECK(host_bridge->cutscene_skips == 1);
    pump(100, [&] { return client.HostMission().state == MissionFlowState::InMission; });
    CHECK(client.HostMission().state == MissionFlowState::InMission);
    pump(10, [] { return false; });
    CHECK(!host_bridge->hidden_partners[client.Session().LocalPlayerId()]);
    CHECK(!client_bridge->hidden_partners[host.Session().LocalPlayerId()] && !client_bridge->cutscene_protected);
    // While the mission is playable the host asks for spare vehicles for its one partner.
    CHECK(host_bridge->spare_requests > 0 && host_bridge->spare_partners == 1);

    // A scripted scene (in-engine cutscene, or a cutscene loading): the mission takes the controls away.
    // It counts as a cutscene for everyone, and no spare vehicles are placed meanwhile.
    host_bridge->mission_status.player_control = false;
    pump(300, [&] { return client.HostMission().state == MissionFlowState::InCutscene; });
    CHECK(client.HostMission().state == MissionFlowState::InCutscene);
    pump(10, [] { return false; });
    CHECK(host_bridge->hidden_partners[client.Session().LocalPlayerId()]);
    CHECK(client_bridge->hidden_partners[host.Session().LocalPlayerId()] && client_bridge->cutscene_protected);
    const int spare_requests_in_scene = host_bridge->spare_requests;
    pump(30, [] { return false; });
    CHECK(host_bridge->spare_requests == spare_requests_in_scene);
    host_bridge->mission_status.player_control = true;
    pump(400, [&] { return client.HostMission().state == MissionFlowState::InMission; });
    CHECK(client.HostMission().state == MissionFlowState::InMission);
    pump(10, [] { return false; });
    CHECK(!client_bridge->cutscene_protected);

    // Mission passed: the host earned $2500 during it; the guest gets the same, once.
    host_bridge->money = 3500;
    host_bridge->mission_status = {};
    pump(200, [&] { return client.HostMission().state == MissionFlowState::FreeRoam && client_bridge->money_adds > 0; });
    CHECK(client_bridge->money == 2800 && client_bridge->money_adds == 1);
    CHECK(host_bridge->spare_releases >= 1); // spares released with the mission
    CHECK(host_bridge->money_adds == 0);
    CHECK(client.ActiveMissionHud() && client.ActiveMissionHud()->message_key == "status.mission_reward" &&
          client.ActiveMissionHud()->amount == 2500);
    CHECK(host.ActiveMissionHud() && host.ActiveMissionHud()->message_key == "status.mission_reward_shared");

    // A failed mission (no cash gained) pays nothing.
    host_bridge->mission_status = {true, false, "roman2"};
    pump(200, [&] { return client.HostMission().state == MissionFlowState::InMission; });
    host_bridge->mission_status = {};
    pump(200, [&] { return client.HostMission().state == MissionFlowState::FreeRoam; });
    pump(20, [] { return false; });
    CHECK(client_bridge->money_adds == 1);
    client.Shutdown();
    host.Shutdown();
}

int main(int argc, char** argv) {
    const std::string relay_env = ReadEnv("IVCOOP_TEST_RELAY");
    if (argc > 1 && std::string(argv[1]) == "--relay-only") {
        if (relay_env.empty()) {
            std::cerr << "--relay-only requires IVCOOP_TEST_RELAY=host:port\n";
            return 2;
        }
        TestRelayLoopback(relay_env);
        if (g_failures > 0) {
            std::cerr << g_failures << " relay assertion(s) FAILED.\n";
            return 1;
        }
        std::cout << "IV-COOP relay loopback passed.\n";
        return 0;
    }
    TestDiagnosticLog();
    TestRemoteClock();
    TestVehicleBlend();
    TestReplicaStuck();
    TestFaultInfo();
    TestPadStream();
    TestPartnerRules();
    TestControlsOnTheWire();
    TestControlPlayback();
    TestLateClimb();
    TestControlsInSession();
    TestPathFollower();
    TestTimeline();
#ifdef _WIN32
    TestPlayerSignaturesAgainstExe();
#endif
    TestSharedWorldBasics();
    TestFriendlyFire();
    TestRevive();
    TestCombatAndPoliceSync();
    TestReplicaMotion();
    TestHostWorldMirror();
    TestWorldDamageAndCheats();
    TestMissionSync();
    TestSkins();
    TestSkinVoices();
    TestSteamSession();
    TestSteamJoin();
    TestPoliceAndExplosions();
    TestSerializerAndMessages();
    TestLanSessionSelection();
    TestMainThreadQueue();
    TestSnapshotBuffers();
    TestSessionPlayerAndVehicleServices();
    TestVehicleStopsWhenDriverLeaves();
    TestEnetLoopbackCoopRuntime();
    TestParkedPoseBroadcast(false);
    TestParkedPoseBroadcast(true);
    TestFourPlayerVehicleSession(ivcoop::common::Episode::TLAD);
    TestFourPlayerVehicleSession(ivcoop::common::Episode::TBoGT);

    if (g_failures > 0) {
        std::cerr << g_failures << " C++ test assertion(s) FAILED.\n";
        return 1;
    }
    std::cout << "All IV-COOP Phase 1 C++ unit & ENet loopback integration tests passed.\n";
    return 0;
}
