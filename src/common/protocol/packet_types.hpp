#pragma once

#include "common/types.hpp"

#include <cstdint>

namespace ivcoop::common::protocol {

enum class NetChannel : uint8_t {
    ReliableOrdered = 0,
    UnreliableSequenced = 1,
    ReliableUnordered = 2,
    UnreliableVoice = 3
};

// Keep strictly synchronized with data/protocol/packets.json
enum class PacketType : uint16_t {
    HandshakeRequest = 1,
    HandshakeResponse = 2,
    PlayerRoster = 3,
    PlayerDisconnect = 4,
    SessionSettings = 5,
    PingProbe = 6,

    PlayerSnapshot = 16,
    PlayerActionEvent = 17,
    PlayerDamageEvent = 18,
    PlayerReviveEvent = 19,
    PlayerSkinChange = 20,
    PlayerSpawnPoint = 21,
    PlayerControls = 22,    // PlayerControlsMsg: the buttons that drive the partner's character

    VehicleSnapshot = 32,
    VehicleOccupancyEvent = 33,
    VehicleStateEvent = 34,
    VehicleParkedPose = 35,

    WorldEnvironmentSync = 48,
    WorldWantedSync = 49,
    WorldPedBatch = 50,
    CheatPolicySync = 51,   // CheatNoticeMsg: someone used a cheat
    WorldDamageEvent = 52,  // WorldDamageMsg: a client hit a mirrored NPC/vehicle
    WorldRoster = 53,
    WorldExplosion = 54,    // ExplosionMsg: an explosion to reproduce (host relays players' ones)

    MissionStateSync = 64,
    MissionMarkerStatus = 65,
    MissionForceStart = 66,
    MissionObjectiveSync = 67,
    MissionRewardSync = 68,
    MissionSubtitleSync = 69,

    CutsceneStart = 80,
    CutsceneSkipVote = 81,
    CutsceneEnd = 82,

    AnimationEvent = 96,
    DualAnimRequest = 97,
    DualAnimResponse = 98,

    ChatMessage = 112,
    VoiceFrameOpus = 113,

    ActivityInvite = 128,
    ActivityStateSync = 129
};

struct PacketHeader {
    uint16_t protocol_version = kProtocolVersion;
    PacketType type = PacketType::PingProbe;
    uint32_t payload_size = 0;
};

inline constexpr uint32_t kMaxPacketPayloadBytes = 64 * 1024;

} // namespace ivcoop::common::protocol
