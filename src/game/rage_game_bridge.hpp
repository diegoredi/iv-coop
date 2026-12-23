#pragma once

#include "game/control_playback.hpp"
#include "game/episode_guard.hpp"
#include "game/game_bridge.hpp"
#include "game/partner_rules.hpp"
#include "game/path_follower.hpp"
#include "game/player_pad.hpp"
#include "game/timeline_record.hpp"

#include <array>
#include <climits>
#include <cstdint>
#include <string>
#include <optional>
#include <unordered_map>
#include <vector>

namespace ivcoop::game {

class RageGameBridge final : public IGameBridge {
public:
    RageGameBridge();
    bool Refresh();
    bool IsRespawning() const noexcept;
    bool BoardNearbyTaxi();
    common::Episode GetCurrentEpisode() const noexcept override { return episode_guard_.ActiveEpisode(); }
    std::string GetExecutableVersion() const override { return version_; }
    bool ReadLocalPlayerSnapshot(common::protocol::PlayerSnapshotMsg& out) const override;
    std::optional<int8_t> ReadLocalVehicle(common::PlayerId id, common::protocol::VehicleSnapshotMsg& out) override;
    void LeaveLocalVehicleSeat(common::EntityNetId vehicle, int8_t seat) override;
    std::optional<std::pair<common::EntityNetId, std::string>> LocalWorldVehicleEntry() override;
    void ProvideMissionVehicles(size_t partners) override;
    void ReleaseMissionVehicles() override;
    bool BindWorldVehicle(common::EntityNetId vehicle, const std::string& model, int8_t seat,
                          const common::Vec3* host_claim_position) override;

    bool SpawnRemotePed(common::PlayerId id, const std::string& model, const common::Vec3& pos, float heading) override;
    void UpdateRemotePed(common::PlayerId id, const common::Vec3& pos, const common::Vec3& speed,
                         float heading, float pitch, uint16_t flags) override;
    bool ReadLocalControls(common::protocol::PlayerControlFrame& out) override;
    void ApplyRemoteControls(common::PlayerId id, const std::vector<common::protocol::PlayerControlFrame>& frames,
                             uint64_t receive_ms) override;
    void DespawnRemotePed(common::PlayerId id) override;
    bool HasRemotePed(common::PlayerId id) const override;
    void ApplyRemoteVehicle(common::EntityNetId id, const std::string& model, const common::Vec3& pos,
                            const common::Quat& rot, const common::Vec3& speed, bool airborne) override;
    void SetPedVehicleSeat(common::PlayerId id, common::EntityNetId vehicle, int8_t seat,
                           common::protocol::VehicleOccupancyAction action) override;
    void ForgetVehicle(common::EntityNetId id) override;
    void ResetSession() override;
    void SetRemotePedIdentity(common::PlayerId id, const std::string& name, common::PlayerId color_slot) override;
    void SetRemotePedWeapon(common::PlayerId id, uint32_t weapon_id) override;
    bool ReadEnvironment(common::protocol::WorldEnvironmentMsg& out) const override;
    void ApplyEnvironment(const common::protocol::WorldEnvironmentMsg& env) override;
    void ReleaseEnvironment() override;
    bool ReadSpawnPointNearLocalPlayer(common::protocol::SpawnPointMsg& out) const override;
    void SetFriendlyFire(bool enabled) override;
    uint32_t TakeDamageDealtTo(common::PlayerId id, uint32_t& weapon_id) override;
    void ApplyDamageToLocalPlayer(uint32_t amount) override;
    void ApplyRemoteVehicleState(common::EntityNetId id, float engine_health, float body_health,
                                 bool siren_on, bool horn_on, uint8_t radio_station) override;
    void ApplyRemoteVehicleBodywork(common::EntityNetId id, uint8_t doors_open, uint8_t doors_damaged,
                                    uint8_t windows_broken) override;
    void ApplyRemoteVehicleLights(common::EntityNetId id, uint8_t lights) override;
    bool ReserveLocalVehicleEntry(bool entering = false);
    bool IsWorldSimulationPaused() const override;
    bool IsLocalVehicleJumpCinematic() const override;
    void SetSharedVehicleCinematic(common::EntityNetId vehicle) override;
    std::optional<uint8_t> ReadWantedLevel() const override;
    void ApplyWantedLevel(uint8_t level) override;
    std::vector<common::protocol::WorldEntityState> CollectWorldEntities(const std::vector<common::Vec3>& focus) override;
    void SetWorldMirror(bool enabled) override;
    void ApplyWorldEntity(const common::protocol::WorldEntityState& state) override;
    void RemoveWorldEntity(uint16_t id) override;
    std::pair<size_t, size_t> CountMirroredEntities() const override;
    std::vector<std::pair<uint16_t, uint32_t>> TakeWorldDamageDealt() override;
    void ApplyWorldDamage(uint16_t entity_id, uint32_t amount) override;
    std::optional<uint8_t> TakeCheatUsed() override;
    void UndoCheat() override;
    bool EnterNearestPartnerCarAsPassenger() override;
    bool SetTestPlayer(bool enabled) override;
    bool TestPlayerActive() const override { return test_player_.handle != 0; }
    std::string TakeTimelineSecond() override;
    void SetLocalSkin(const std::string& model) override { wanted_skin_ = model.empty() ? "PLAYER" : model; }
    std::string WornSkin() const override { return worn_skin_; }
    std::string SkinWaitReason() const override { return skin_wait_; }
    std::vector<std::string> AvailableSkins() const override;
    MissionStatus ReadMissionStatus() override;
    bool SkipCutscene() override;
    std::optional<int32_t> ReadLocalMoney() const override;
    void AddLocalMoney(int32_t amount) override;
    void SetPartnerHidden(common::PlayerId id, bool hidden) override;
    void SetCutsceneProtection(bool enabled) override;
    void DirectPoliceAtPartners(bool wanted) override;
    std::optional<DetectedExplosion> DetectExplosion(const std::vector<common::Vec3>& focus, bool only_own) override;
    void ReplayExplosion(uint8_t type, const common::Vec3& position, bool shield_local) override;
    bool IsLocalPlayerDown() const override;
    TeleportResult ReviveLocalPlayer(const std::optional<common::Vec3>& near, float heading_rad) override;
    void EnableRespawnInventory() override { respawn_inventory_enabled_ = true; }
    void SetRespawnFallback(const std::optional<common::Vec3>& near, float heading_rad) override;
    TeleportResult TeleportLocalPlayer(const common::protocol::SpawnPointMsg& spawn) override;

private:
    struct RemotePed {
        int32_t handle = 0;
        uint32_t last_task_ms = 0;
        bool moving = false;
        common::Vec3 last_target{};
        int32_t gait = 0;
        bool jumping = false;
        bool crouching = false;
        uint32_t last_duck_ms = 0;
        uint32_t entering_since_ms = 0; // animated TASK_ENTER_CAR_* in progress
        int8_t damage_mode = -1;        // -1 unknown, 0 invincible, 1 takes hits (friendly fire)
        bool aiming = false;
        bool ragdoll = false;
        bool in_cover = false;
        uint32_t last_aim_ms = 0;
        common::Vec3 last_aim_target{};
        uint32_t blip = 0;
        int32_t blip_slot = -1;
        std::string blip_name;
        uint32_t weapon = UINT32_MAX; // unknown until the first SetRemotePedWeapon()
        uint32_t wanted_weapon = 0;   // last weapon the partner reported (kept while seated, for drive-bys)
        bool driveby = false;         // TASK_DRIVE_BY running on the seated replica
        bool reloading = false;
        uint32_t last_tracer_ms = 0;  // last visual shot (FIRE_SINGLE_BULLET without damage)
        uint32_t emptied_weapon = 0;  // weapon left without ammo by the drive-by, refilled on foot
        uint32_t last_driveby_ms = 0;
        common::Vec3 last_driveby_target{};
        int slot = 0;                 // game player slot (a real player driven by the partner's controls), 0 = pedestrian
        bool frozen = false;          // real player held in place: too far for the ground to be loaded, or hidden
        uint32_t last_frozen_move_ms = 0;
        bool police_ignore = false;
        bool start_on_path = true;    // just created or let go: first put exactly where the partner is, room included
        uint32_t wrong_room_since_ms = 0;
        CoverHold cover;
        SeatExit seat_exit;
        bool ragdoll_locked = false;  // falls only when the partner does, not when a car's copy touches it here
        common::EntityNetId seated_in = 0; // has sat in the partner's seat of this car
        uint32_t reseated = 0;        // times it left that seat although the partner did not
        SteeringCheck steering;       // this second
        PadFrame driving = NeutralPad(); // the partner's controls while at the wheel
        common::Vec3 last_position{};
        float last_wanted_deg = 0.0f;
        bool last_wanted = false;
        PathFollower follower;
        float gap = 0.0f;             // to where the partner was at the frame being played
        float max_gap = 0.0f;         // this second
        uint32_t placed = 0;          // times it had to be put on the path
    };
    // A partner's controls outlive its character (respawn, new skin).
    struct PartnerControls {
        ControlPlayback playback{kPartnerPlaybackDelayMs};
        uint64_t last_ms = 0;         // steady clock, last packet
        bool failed = false;          // its game player could not be created: stays a pedestrian this session
    };
    static constexpr uint32_t kPartnerPlaybackDelayMs = 120; // covers the network's jitter
    std::array<PartnerControls, common::kMaxPlayers> partner_controls_{};
    // Real players no longer wanted: hidden, deleted a moment later (the game may still be drawing them).
    struct LeavingPlayer {
        int slot = 0;
        int32_t handle = 0;
        uint32_t remove_ms = 0;
    };
    std::vector<LeavingPlayer> leaving_players_;
    bool WantsRealPlayer(common::PlayerId id) const;
    int FreePlayerSlot() const;
    void TickPartnerPlayers(uint32_t now);
    void DropPartnerPlayers(); // the world is gone: no waiting
    // Plays the partner's controls on its character; false when there is nothing to play yet.
    bool SteerPartner(common::PlayerId id, PartnerRole role);
    void FreezePartner(RemotePed& ped, bool freeze);
    void PlaceOnPath(int32_t handle, const PathSample& to);
    void EnterRoom(int32_t handle, uint32_t room_key); // 0 = outside
    void TakePlayersOutOf(int32_t car);
    int32_t guarded_health_ = 0; // the local player's health: hits by partners' characters are undone
    void UndoPartnerHits();

    struct Vehicle {
        int32_t handle = 0;
        bool replica = false;
        int8_t siren = -1;        // last applied siren state (-1 unknown)
        uint32_t last_horn_ms = 0;
        int16_t radio = -1;       // last radio station applied for a local passenger
        bool host_world_vehicle = false;
        bool release_host_vehicle = false;
        int16_t doors_open = -1;      // last applied bodywork masks (-1 unknown)
        int16_t lights = -1;          // last applied VehicleLight bits (-1 unknown)
        uint8_t doors_damaged = 0;
        uint8_t windows_broken = 0;
        uint32_t next_door_check_ms = 0;
    };

    struct RemoteSeat {
        common::EntityNetId vehicle = 0;
        int8_t seat = -1;
    };

    void ApplySeat(common::PlayerId id);
    void UpdateRemoteDriveBy(RemotePed& ped, float heading, float pitch, uint16_t flags);
    void ReadLocalBodywork(int32_t car, common::protocol::VehicleSnapshotMsg& out);
    bool IsLocalReloading(uint32_t weapon) const;
    void ShowRemoteShot(RemotePed& ped, const common::Vec3& from, float heading, float pitch);
    mutable uint32_t last_shot_ms_ = 0;
    mutable uint32_t reload_weapon_ = 0;
    mutable uint32_t reload_clip_ = 0;
    mutable uint32_t reload_until_ms_ = 0;
    void ReleaseVehicle(common::EntityNetId id, bool return_to_traffic);
    void CollectRetiredVehicles();
    void UpdateRespawnInventory(common::Episode episode);

    const std::string version_;
    EpisodeGuard episode_guard_;
    int32_t local_ped_ = 0;
    int32_t local_car_ = 0;
    int32_t cinematic_car_ = 0;
    int32_t local_entry_car_ = 0;
    bool local_entering_car_ = false;
    bool local_entry_as_driver_ = false; // entry started with the enter key (driver's door), not as passenger
    std::optional<uint32_t> last_vehicle_entry_ms_;
    EntryApproach entry_approach_;
    common::EntityNetId next_vehicle_id_ = 0;
    std::array<RemotePed, common::kMaxPlayers> remote_peds_{};
    std::array<RemoteSeat, common::kMaxPlayers> remote_seats_{};
    std::unordered_map<common::EntityNetId, Vehicle> vehicles_;
    std::vector<int32_t> retired_vehicles_;
    bool environment_forced_ = false;
    bool friendly_fire_ = false;
    bool mission_was_active_ = false;
    std::string mission_script_;
    std::array<bool, common::kMaxPlayers> partner_hidden_{};
    bool cutscene_protection_ = false;
    void ApplyPartnerVisibility(common::PlayerId id);
    // Player invincibility has several owners (revive, cutscene, explosion shield): one place applies it.
    bool invincible_applied_ = false;
    uint32_t explosion_shield_until_ms_ = 0;
    void RefreshInvincibility();
    // Host police directed at partners: cop ped -> partner it fights.
    enum class PoliceMode : uint8_t { Combat, Chase, DriveBy, LeaveCar };
    struct PoliceTarget {
        common::PlayerId player = 0;
        uint32_t tasked_ms = 0;
        PoliceMode mode = PoliceMode::Combat;
    };
    std::unordered_map<int32_t, PoliceTarget> police_targets_;
    uint32_t next_police_ms_ = 0;
    std::vector<uint32_t> cop_models_;
    bool IsCop(int32_t ped);
    void ReleasePoliceTarget(int32_t ped);
    // Explosions: recent ones (detected or reproduced) so none is sent twice or echoed back.
    struct RecentExplosion {
        common::Vec3 position{};
        uint32_t ms = 0;
    };
    std::vector<RecentExplosion> recent_explosions_;
    uint32_t explosive_ammo_ = 0;
    uint32_t last_explosive_use_ms_ = 0;
    uint32_t next_ammo_check_ms_ = 0;
    size_t explosion_focus_ = 0;
    uint32_t replay_window_ms_ = 0;
    int replays_in_window_ = 0;
    bool IsRecentExplosion(const common::Vec3& position) const;
    // The room the game has a character in: it draws characters inside a building only through their room.
    struct RoomInfo {
        int32_t interior = 0;    // the interior it is assigned to (0 = outside)
        uint32_t room_key = 0;   // the room it is assigned to (0 = outside)
        int32_t interior_at = 0; // the interior at its position
    };
    // Test player (prototype of partners as real game players): game player kTestPlayerSlot, fed with the
    // local controls a second late.
    struct TestPlayer {
        int32_t handle = 0;
        uint32_t until_ms = 0;
        uint32_t next_report_ms = 0;
        uint32_t next_room_check_ms = 0;
        RoomInfo room;                 // as last logged
        int32_t leaving = 0;    // the hidden ped until it is deleted
        uint32_t remove_ms = 0; // != 0: ended and hidden, waiting to be deleted
        ControlPlayback controls{1000};
        PathFollower follower;
        float gap = 0.0f;     // to where I was a second ago, now
        float max_gap = 0.0f; // this second
        uint32_t placed = 0;  // times it had to be put on the path
    };
    TestPlayer test_player_;
    void TickTestPlayer(uint32_t now);
    void EndTestPlayer(const char* why);
    void DeleteTestPlayer();
    RoomInfo ReadRoom(int32_t ped) const;
    void LogTestPlayerRoom(uint32_t now);
    void SteerTestPlayer(uint32_t now);
    bool ReadCameraYaw(float& degrees) const;
    bool ReadWalkCamera(int slot, float& degrees) const; // what the game uses for that player (0 = local)
    void LockRagdoll(RemotePed& ped, bool locked);
    void ApplyDriverInputs(int32_t car, const RemotePed& driver);

    // Second-by-second timeline: what was seen in every frame of the current second.
    struct PedSecond {
        uint32_t frames = 0;
        uint32_t states = 0;      // timeline::PedState bits seen in any frame
        float max_speed = 0.0f;   // m/s, horizontal
        float max_gap = 0.0f;     // partner copies: farthest from where the partner said it was
        common::Vec3 said{};      // partner copies: the last position and flags the partner sent
        uint16_t said_flags = 0;
        bool heard = false;
    };
    struct TimelineSecond {
        uint32_t frames = 0;
        uint64_t last_frame_ms = 0;
        uint32_t fastest_ms = UINT32_MAX;
        uint32_t slowest_ms = 0;
        timeline::PadSecond local_pad;
        timeline::PadSecond test_pad;
        PedSecond local;
        PedSecond test;
        std::array<PedSecond, common::kMaxPlayers> partners{};
        uint32_t test_inputs_seen = 0;
    };
    TimelineSecond timeline_;
    void NoteTimelineFrame();
    void RecordTimelineFrame();
    uint32_t ReadPedStates(int32_t ped, float& speed) const;
    std::string DescribePed(const char* label, int32_t ped, const PedSecond& second) const;
    int32_t player_index_ = -1;
    int revive_stage_ = 0;
    uint32_t revive_started_ms_ = 0;
    bool respawn_fallback_active_ = false;
    bool respawn_inventory_enabled_ = false;
    uint32_t game_time_ms_ = 0;
    // Driver-side bodywork cache (ReadLocalBodywork).
    int32_t bodywork_car_ = 0;
    uint32_t bodywork_read_ms_ = 0;
    uint8_t bodywork_open_ = 0;
    uint8_t bodywork_damaged_ = 0;
    uint8_t bodywork_broken_ = 0;
    float frame_seconds_ = 1.0f / 60.0f;
    struct RespawnWeapon { uint32_t slot; uint32_t weapon; uint32_t ammo; };
    std::vector<RespawnWeapon> respawn_weapons_;
    // Player skin (F4): wanted by the runtime, worn now, and when to try again.
    std::string wanted_skin_ = "PLAYER";
    std::string worn_skin_ = "PLAYER";
    uint32_t next_skin_try_ms_ = 0;
    RoomKeeper skin_room_; // the room the player was in when the skin changed
    std::string skin_wait_; // locale key of what holds the chosen skin back (logged when it changes)
    void SetSkinWait(const char* reason);
    void RestartGameClock(uint32_t now); // the game timer went back (episode or save loaded)
    mutable common::Episode skins_episode_ = common::Episode::Unknown;
    mutable std::vector<std::string> available_skins_;
    void TickLocalSkin();
    void KeepLocalRoom();
    void ApplySkinVoice(const std::string& skin);
    bool voice_changed_ = false; // the protagonist's voice was replaced: put it back with his skin
    bool female_pain_ = false;   // the pain voice is a woman's: back to a man's with a man's skin
    // Riding in a partner's copy: not knocked off the bike nor thrown through the windscreen by bumps the
    // copy takes here and the partner's real vehicle never took.
    void ProtectLocalPassenger();
    bool passenger_protected_ = false;
    common::Episode inventory_episode_ = common::Episode::Unknown;
    std::optional<uint32_t> respawn_death_ms_;
    std::optional<uint32_t> respawn_ready_ms_;
    uint32_t inventory_capture_ms_ = 0;

    // Host world mirror -------------------------------------------------------------------
    // Host: ambient entities discovered around the players (handle -> world id).
    std::unordered_map<int32_t, uint16_t> world_cars_;
    std::unordered_map<int32_t, uint16_t> world_peds_;
    uint16_t next_world_id_ = 0;
    uint32_t world_probe_phase_ = 0;
    uint32_t next_world_discovery_ms_ = 0;
    std::vector<int32_t> mission_extras_;          // spare vehicles spawned for the partners this mission
    std::vector<int32_t> mission_extra_sources_;   // mission vehicles already given their spares
    uint32_t next_mission_vehicle_check_ms_ = 0;
    bool IsMissionExtra(int32_t car) const;
    bool SpawnMissionExtra(int32_t source, uint32_t model, int index);
    std::vector<int32_t> pool_scratch_;
    bool IsPlayerOwnedCar(int32_t car) const;
    bool IsPlayerPed(int32_t ped) const;
    void TrackWorldCar(int32_t car);
    void TrackWorldPed(int32_t ped);
    void ProbeWorldEntities(const std::vector<common::Vec3>& focus, bool cars, bool peds);
    void DiscoverWorldEntities(const std::vector<common::Vec3>& focus);
    std::string VehicleModelName(int32_t car) const;
    // Client: puppets of the host's entities.
    struct MirrorEntity {
        int32_t handle = 0;
        common::protocol::WorldEntityKind kind = common::protocol::WorldEntityKind::Ped;
        uint32_t model = 0;
        bool dead = false;
        bool moving = false;
        uint32_t last_task_ms = 0;
        common::Vec3 last_target{};
        int8_t siren = -1;
        uint32_t car_health = 1000; // puppet car baseline (damage measured against it)
        bool pending_removal = false;
        std::optional<uint32_t> removal_started_ms;
        uint32_t weapon = 0;        // peds: weapon given to match the host
        bool attacking = false;     // peds: fighting the local player (host police)
        uint32_t attack_task_ms = 0;
    };
    std::unordered_map<uint16_t, MirrorEntity> mirror_;
    bool mirror_on_ = false;
    bool local_population_cleared_ = false;
    bool IsLocalEnteringCar(int32_t car) const;
    void DeleteMirrorEntity(MirrorEntity& entity);
    // Cheat policy: last values known to be cheat-free, restored after a blocked cheat.
    std::array<uint32_t, 16> cheat_reported_ms_{};
    uint32_t safe_health_ = 200;
    uint8_t safe_wanted_ = 0;
    uint32_t next_safe_record_ms_ = 0;
    std::vector<RespawnWeapon> safe_weapons_;  // weapon slots + ammo before any cheat
    uint32_t safe_current_weapon_ = 0;
    uint32_t safe_weather_ = UINT32_MAX;
    int32_t safe_closest_car_ = 0;            // so a car spawned by a cheat can be recognised
    bool safe_state_recorded_ = false;        // nothing to restore before the first record
    void RecordCheatFreeState();
    void ApplyDamageMode(RemotePed& ped);
    int teleport_stage_ = 0;
    uint32_t teleport_started_ms_ = 0;
};

} // namespace ivcoop::game
