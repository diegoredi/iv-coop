#pragma once

#include "common/protocol/packet_types.hpp"
#include "common/types.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace ivcoop::common::protocol {

inline constexpr size_t kPacketHeaderBytes = 8;

namespace PlayerAnimFlag {
inline constexpr uint16_t None = 0;
inline constexpr uint16_t Moving = 1 << 0;
inline constexpr uint16_t Sprinting = 1 << 1;
inline constexpr uint16_t Crouching = 1 << 2;
inline constexpr uint16_t Jumping = 1 << 3;
inline constexpr uint16_t Climbing = 1 << 4;
inline constexpr uint16_t InCover = 1 << 5;
inline constexpr uint16_t Aiming = 1 << 6;
inline constexpr uint16_t Shooting = 1 << 7;
inline constexpr uint16_t Swimming = 1 << 8;
inline constexpr uint16_t Ragdoll = 1 << 9;
inline constexpr uint16_t InVehicle = 1 << 10;
inline constexpr uint16_t Dead = 1 << 11;
inline constexpr uint16_t VehicleCinematic = 1 << 12;
inline constexpr uint16_t DriveBy = 1 << 13; // aiming/shooting out of a vehicle window
inline constexpr uint16_t Reloading = 1 << 14; // weapon reload (empty clip, or the clip was just refilled)
} // namespace PlayerAnimFlag

enum class VehicleOccupancyAction : uint8_t {
    Entering = 0,
    Entered = 1,
    Exiting = 2,
    Exited = 3,
    ForceEject = 4
};

struct HandshakeRequestMsg {
    uint16_t protocol_version = kProtocolVersion;
    Episode episode = Episode::Unknown;
    std::string game_version = "1.2.0.59";
    std::string player_name;
    std::string skin_model = "player";
    uint32_t session_token = 0;
};

struct HandshakeResponseMsg {
    bool accepted = false;
    PlayerId assigned_player_id = 0;
    Episode host_episode = Episode::Unknown;
    uint16_t host_protocol_version = kProtocolVersion;
    std::string host_game_version = "1.2.0.59";
    std::string error_key;
    SessionRules rules{};
};

struct PlayerRosterEntry {
    PlayerId player_id = 0;
    bool is_host = false;
    bool connected = false;
    std::string name;
    std::string skin_model = "player";
    PlayerColor color{};
    uint32_t ping_ms = 0;
};

struct PlayerRosterMsg {
    std::vector<PlayerRosterEntry> players;
};

// Player -> host -> victim: damage the attacker's game measured on the victim's replica ped.
// Applied by the victim only; never re-sent (no network loops).
struct PlayerDamageEventMsg {
    PlayerId attacker_id = 0;
    PlayerId target_id = 0;
    uint16_t amount = 0;     // health points
    uint32_t weapon_id = 0;  // GTA IV weapon id
};

// Host world mirror (Phase 2): the host's ambient traffic, pedestrians and police near a client.
// Sent as full batches at ~10 Hz; an entity missing from batches for a while is removed.
enum class WorldEntityKind : uint8_t { Ped = 1, Vehicle = 2 };
namespace WorldEntityFlag {
inline constexpr uint8_t Dead = 1 << 0;
inline constexpr uint8_t Siren = 1 << 1;
inline constexpr uint8_t Airborne = 1 << 2;
inline constexpr uint8_t Attacking = 1 << 3; // peds: fighting `target_player` (host police)
} // namespace WorldEntityFlag
inline constexpr uint8_t kNoTargetPlayer = 0xFF;

struct WorldEntityState {
    uint16_t id = 0;                         // host-assigned, non-zero
    WorldEntityKind kind = WorldEntityKind::Ped;
    uint8_t flags = 0;
    uint32_t model = 0;                      // model hash
    Vec3 position{};
    Vec3 velocity{};
    float heading_rad = 0.0f;                // peds
    Quat rotation{};                         // vehicles
    uint16_t vehicle_id = 0;                 // peds: world vehicle they sit in (0 = on foot)
    int8_t seat = -1;                        // peds: 0 driver, 1+ passenger
    uint8_t ped_type = 4;                    // peds: GET_PED_TYPE (CREATE_CHAR type)
    uint32_t weapon = 0;                     // peds: weapon in hand (0 = none)
    uint8_t target_player = kNoTargetPlayer; // peds with Attacking: the player they fight
};

inline constexpr size_t kMaxWorldEntitiesPerBatch = 40;
inline constexpr size_t kMaxWorldRosterEntities = 64;

struct WorldEntityBatchMsg {
    uint64_t timestamp_ms = 0; // host clock
    std::vector<WorldEntityState> entities;
};

struct WorldRosterMsg {
    uint64_t timestamp_ms = 0;
    std::vector<uint16_t> ids;
};

// Client -> host: the client hurt one of the host's mirrored entities (applied by the host only).
struct WorldDamageMsg {
    uint16_t entity_id = 0;
    uint16_t amount = 0; // health points, 1..1000
};

// An explosion to reproduce with ADD_EXPLOSION. Player -> host: one the player caused (grenade,
// molotov, rocket...); the host plays it and relays it to the others. Host -> clients: any explosion
// in the host's world near the players. Reproduced explosions are never detected and sent again.
struct ExplosionMsg {
    PlayerId source = 0;    // who sent it first
    uint8_t type = 0;       // GTA IV explosion type (see IsSyncedExplosionType)
    Vec3 position{};
    bool by_player = false; // caused by a player (friendly fire rules apply) rather than the world
};
bool IsSyncedExplosionType(uint8_t type) noexcept;

// Player -> host -> everyone: a cheat code was used (and whether the session blocked it).
struct CheatNoticeMsg {
    PlayerId player_id = 0;
    uint8_t cheat_id = 0;
    bool blocked = false;
};

// Host -> clients: the host's mission/cutscene state (Phase 3). The host's story drives the session.
struct MissionStateMsg {
    MissionFlowState state = MissionFlowState::FreeRoam;
    std::string mission;     // script name of the running mission (may be empty)
    uint8_t skip_votes = 0;  // cutscene skip votes so far
    uint8_t players = 1;     // players needed to skip
};

// Host -> clients: the money the host's mission paid (host cash gained between the mission
// starting and ending). Each client adds it to its own player; never sent back.
inline constexpr int32_t kMaxMissionReward = 1'000'000;
struct MissionRewardMsg {
    int32_t amount = 0;      // dollars, 1..kMaxMissionReward
    std::string mission;     // script name of the mission that paid it (may be empty)
};

// Client -> host: "skip this cutscene" vote.
struct CutsceneSkipVoteMsg {
    PlayerId player_id = 0;
};

// Client -> host: the skin this player now wears (F4 menu). The host checks it against its episode's
// skins and re-sends the roster, which carries every player's skin; never re-sent by a client.
struct PlayerSkinChangeMsg {
    PlayerId player_id = 0;
    std::string skin_model;
};

// Shared wanted level (host-authoritative). Client -> host: "I now have more stars than the
// session" (player_id = sender). Host -> clients: the session level everyone follows (player_id 0).
struct WantedLevelMsg {
    PlayerId player_id = 0;
    uint8_t level = 0; // 0..6 stars
};

// Host -> a player who just joined: where to appear next to the host. The host computes it
// because its world (collision, navmesh, interior) is loaded around that point.
struct SpawnPointMsg {
    Vec3 position{};
    float heading_rad = 0.0f;
    int32_t interior = 0;   // GET_INTERIOR_FROM_CHAR (0 = outside)
    uint32_t room_key = 0;  // GET_KEY_FOR_CHAR_IN_ROOM (0 = outside)
};

// Host -> clients: clock and weather follow the host (Phase 2 shared world).
struct WorldEnvironmentMsg {
    uint8_t hour = 12;    // 0..23
    uint8_t minute = 0;   // 0..59
    uint32_t weather = 0; // GTA IV weather type id (GET_CURRENT_WEATHER)
};

struct PlayerDisconnectMsg {
    PlayerId player_id = 0;
    std::string reason_key;
};

struct SessionSettingsMsg {
    SessionRules rules{};
};

struct PingProbeMsg {
    uint64_t timestamp_ms = 0;
    bool is_pong = false;
};

struct PlayerSnapshotMsg {
    PlayerId player_id = 0;
    uint64_t timestamp_ms = 0;
    Vec3 position{};
    Vec3 velocity{};
    float heading_rad = 0.0f;
    float pitch_rad = 0.0f;
    float health = 200.0f;
    float armor = 0.0f;
    uint32_t weapon_id = 0;
    uint16_t anim_flags = PlayerAnimFlag::None;
    EntityNetId vehicle_net_id = 0; // 0 = on foot
    int8_t seat_index = -1;         // -1 = none, 0 = driver, 1+ = passenger
};

// One moment of a player's controls and where they were pressed. Same protocol version: a build without this
// packet ignores it and keeps showing the partner from its snapshots.
inline constexpr size_t kControlAxes = 10;
struct PlayerControlFrame {
    uint32_t time_ms = 0;                     // sender clock, low 32 bits
    uint32_t buttons = 0;                     // which control each bit is: game/control_codec.hpp
    std::array<uint8_t, kControlAxes> axes{}; // sticks and pedals
    Vec3 position{};
    float speed = 0.0f;                       // horizontal, m/s
    float heading_deg = 0.0f;
    float camera_deg = 0.0f;                  // the walking stick is relative to the camera
    bool has_camera = false;
    uint16_t states = 0;                      // what the character was doing (timeline::PedState)
    uint32_t room_key = 0;                    // 0 = outside
};
// Player -> host -> the others, ~30 Hz: the newest frames, oldest first. Each frame travels in several
// packets, so a lost packet does not lose a key press.
inline constexpr size_t kMaxControlFrames = 8;
struct PlayerControlsMsg {
    PlayerId player_id = 0;
    std::vector<PlayerControlFrame> frames;
};

struct VehicleSnapshotMsg {
    EntityNetId vehicle_net_id = 0;
    PlayerId driver_id = 0;
    uint64_t timestamp_ms = 0;
    std::string model_name;
    Vec3 position{};
    Quat rotation{};
    Vec3 velocity{};
    Vec3 angular_velocity{};
    float engine_health = 1000.0f;
    float body_health = 1000.0f;
    float steering_angle = 0.0f;
    float throttle = 0.0f;
    float brake = 0.0f;
    bool siren_on = false;
    uint8_t lights = 0;         // VehicleLight bits (one byte on the wire; a protocol-5 bool still reads as headlights)
    bool horn_on = false;
    uint8_t radio_station = 0;
    bool airborne = false;
    // Bodywork (protocol 5). Doors: 0 front-left, 1 front-right, 2 rear-left, 3 rear-right, 4 hood, 5 trunk.
    uint8_t doors_open = 0;     // bit per door: open past ~30%
    uint8_t doors_damaged = 0;  // bit per door: IS_CAR_DOOR_DAMAGED
    uint8_t windows_broken = 0; // bit per window index 0..5 (IS_VEH_WINDOW_INTACT == false)
};

namespace VehicleLight {
inline constexpr uint8_t Headlights = 1 << 0;
inline constexpr uint8_t TaxiLight = 1 << 1;
inline constexpr uint8_t Mask = Headlights | TaxiLight;
} // namespace VehicleLight

inline constexpr uint8_t kVehicleDoorCount = 6;
inline constexpr uint8_t kVehicleWindowCount = 6;
inline constexpr uint8_t kVehicleDoorMask = (1u << kVehicleDoorCount) - 1;
inline constexpr uint8_t kVehicleWindowMask = (1u << kVehicleWindowCount) - 1;

struct VehicleOccupancyEventMsg {
    PlayerId player_id = 0;
    EntityNetId vehicle_net_id = 0;
    std::string model_name;
    int8_t seat_index = -1;
    VehicleOccupancyAction action = VehicleOccupancyAction::Entering;
};

struct VehicleParkedPoseMsg {
    EntityNetId vehicle_net_id = 0;
    Vec3 position{};
    Quat rotation{};
};

std::vector<uint8_t> FramePacket(PacketType type, const std::vector<uint8_t>& payload, uint16_t protocol_version = kProtocolVersion);
bool UnframePacket(const std::vector<uint8_t>& raw, PacketHeader& out_header, const uint8_t*& out_payload, size_t& out_size) noexcept;

std::vector<uint8_t> EncodeHandshakeRequest(const HandshakeRequestMsg& msg);
bool DecodeHandshakeRequest(const uint8_t* data, size_t size, HandshakeRequestMsg& out);

std::vector<uint8_t> EncodeHandshakeResponse(const HandshakeResponseMsg& msg);
bool DecodeHandshakeResponse(const uint8_t* data, size_t size, HandshakeResponseMsg& out);

std::vector<uint8_t> EncodePlayerRoster(const PlayerRosterMsg& msg);
bool DecodePlayerRoster(const uint8_t* data, size_t size, PlayerRosterMsg& out);

std::vector<uint8_t> EncodePlayerDamageEvent(const PlayerDamageEventMsg& msg);
bool DecodePlayerDamageEvent(const uint8_t* data, size_t size, PlayerDamageEventMsg& out);

std::vector<uint8_t> EncodeWorldEntityBatch(const WorldEntityBatchMsg& msg);
bool DecodeWorldEntityBatch(const uint8_t* data, size_t size, WorldEntityBatchMsg& out);
std::vector<uint8_t> EncodeWorldRoster(const WorldRosterMsg& msg);
bool DecodeWorldRoster(const uint8_t* data, size_t size, WorldRosterMsg& out);

std::vector<uint8_t> EncodeWorldDamage(const WorldDamageMsg& msg);
bool DecodeWorldDamage(const uint8_t* data, size_t size, WorldDamageMsg& out);
std::vector<uint8_t> EncodeExplosion(const ExplosionMsg& msg);
bool DecodeExplosion(const uint8_t* data, size_t size, ExplosionMsg& out);
std::vector<uint8_t> EncodeCheatNotice(const CheatNoticeMsg& msg);
bool DecodeCheatNotice(const uint8_t* data, size_t size, CheatNoticeMsg& out);

std::vector<uint8_t> EncodeMissionState(const MissionStateMsg& msg);
bool DecodeMissionState(const uint8_t* data, size_t size, MissionStateMsg& out);
std::vector<uint8_t> EncodeCutsceneSkipVote(const CutsceneSkipVoteMsg& msg);
std::vector<uint8_t> EncodePlayerSkinChange(const PlayerSkinChangeMsg& msg);
bool DecodePlayerSkinChange(const uint8_t* data, size_t size, PlayerSkinChangeMsg& out);
bool DecodeCutsceneSkipVote(const uint8_t* data, size_t size, CutsceneSkipVoteMsg& out);
std::vector<uint8_t> EncodeMissionReward(const MissionRewardMsg& msg);
bool DecodeMissionReward(const uint8_t* data, size_t size, MissionRewardMsg& out);
// Host -> clients: "come to me" (Y during a mission): a spawn point next to the host.
std::vector<uint8_t> EncodeMissionPull(const SpawnPointMsg& msg);
bool DecodeMissionPull(const uint8_t* data, size_t size, SpawnPointMsg& out);

std::vector<uint8_t> EncodeWantedLevel(const WantedLevelMsg& msg);
bool DecodeWantedLevel(const uint8_t* data, size_t size, WantedLevelMsg& out);

std::vector<uint8_t> EncodeSpawnPoint(const SpawnPointMsg& msg);
bool DecodeSpawnPoint(const uint8_t* data, size_t size, SpawnPointMsg& out);

std::vector<uint8_t> EncodeWorldEnvironment(const WorldEnvironmentMsg& msg);
bool DecodeWorldEnvironment(const uint8_t* data, size_t size, WorldEnvironmentMsg& out);

std::vector<uint8_t> EncodePlayerDisconnect(const PlayerDisconnectMsg& msg);
bool DecodePlayerDisconnect(const uint8_t* data, size_t size, PlayerDisconnectMsg& out);

std::vector<uint8_t> EncodeSessionSettings(const SessionSettingsMsg& msg);
bool DecodeSessionSettings(const uint8_t* data, size_t size, SessionSettingsMsg& out);

std::vector<uint8_t> EncodePingProbe(const PingProbeMsg& msg);
bool DecodePingProbe(const uint8_t* data, size_t size, PingProbeMsg& out);

std::vector<uint8_t> EncodePlayerSnapshot(const PlayerSnapshotMsg& msg);
bool DecodePlayerSnapshot(const uint8_t* data, size_t size, PlayerSnapshotMsg& out);

std::vector<uint8_t> EncodePlayerControls(const PlayerControlsMsg& msg);
bool DecodePlayerControls(const uint8_t* data, size_t size, PlayerControlsMsg& out);

std::vector<uint8_t> EncodeVehicleSnapshot(const VehicleSnapshotMsg& msg);
bool DecodeVehicleSnapshot(const uint8_t* data, size_t size, VehicleSnapshotMsg& out);

std::vector<uint8_t> EncodeVehicleOccupancyEvent(const VehicleOccupancyEventMsg& msg);
bool DecodeVehicleOccupancyEvent(const uint8_t* data, size_t size, VehicleOccupancyEventMsg& out);

std::vector<uint8_t> EncodeVehicleParkedPose(const VehicleParkedPoseMsg& msg);
bool DecodeVehicleParkedPose(const uint8_t* data, size_t size, VehicleParkedPoseMsg& out);

} // namespace ivcoop::common::protocol
