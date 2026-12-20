#pragma once

#include <cstdint>
#include <string_view>

namespace ivcoop::common {

enum class Episode : uint8_t {
    IV = 0,
    TLAD = 1,
    TBoGT = 2,
    Unknown = 255
};

constexpr std::string_view EpisodeCode(Episode ep) noexcept {
    switch (ep) {
        case Episode::IV: return "iv";
        case Episode::TLAD: return "tlad";
        case Episode::TBoGT: return "tbogt";
        default: return "unknown";
    }
}

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

struct Quat {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 1.0f;
};

using PlayerId = uint8_t;
using EntityNetId = uint32_t;

// Host-assigned traffic ids keep their identity when a player takes the wheel.
constexpr EntityNetId WorldVehicleNetId(uint16_t id) noexcept { return id == 0 ? 0 : 0x80000000u | id; }
constexpr uint16_t WorldVehicleId(EntityNetId id) noexcept {
    return (id & 0xffff0000u) == 0x80000000u ? static_cast<uint16_t>(id) : 0;
}

inline constexpr uint8_t kMaxPlayers = 4;
inline constexpr uint8_t kMaxVehicleSeats = 8;
inline constexpr uint16_t kDefaultPort = 7788;
inline constexpr uint16_t kDefaultLanDiscoveryPort = 7789;
inline constexpr uint16_t kProtocolVersion = 5;
inline constexpr uint32_t kPlayerSnapshotIntervalMs = 33; // ~30 Hz (players and the vehicles they drive)
inline constexpr uint64_t kDefaultInterpolationDelayMs = 100;
inline constexpr float kVoiceProximityMeters = 60.0f;

struct PlayerColor {
    uint8_t r = 255;
    uint8_t g = 255;
    uint8_t b = 255;
    uint8_t a = 255;
};

enum class MissionFlowState : uint8_t {
    FreeRoam = 0,
    WaitingInMarker = 1,
    InCutscene = 2,
    InMission = 3,
    Completed = 4,
    Failed = 5
};

struct SessionRules {
    bool friendly_fire = false;
    bool block_cheats_globally = true;
    bool global_pause = false;
    bool auto_revive = true;
    bool mission_fail_only_when_all_dead = true;
    bool proximity_voice = true;
};

} // namespace ivcoop::common
