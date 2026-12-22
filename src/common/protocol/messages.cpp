#include "common/protocol/messages.hpp"

#include "common/protocol/serializer.hpp"

#include <algorithm>
#include <cmath>

namespace ivcoop::common::protocol {
namespace {

void WriteRules(ByteWriter& w, const SessionRules& r) {
    w.WriteBool(r.friendly_fire);
    w.WriteBool(r.block_cheats_globally);
    w.WriteBool(r.global_pause);
    w.WriteBool(r.auto_revive);
    w.WriteBool(r.mission_fail_only_when_all_dead);
    w.WriteBool(r.proximity_voice);
}

bool ReadRules(ByteReader& r, SessionRules& out) noexcept {
    return r.ReadBool(out.friendly_fire) &&
           r.ReadBool(out.block_cheats_globally) &&
           r.ReadBool(out.global_pause) &&
           r.ReadBool(out.auto_revive) &&
           r.ReadBool(out.mission_fail_only_when_all_dead) &&
           r.ReadBool(out.proximity_voice);
}

} // namespace

std::vector<uint8_t> FramePacket(PacketType type, const std::vector<uint8_t>& payload, uint16_t protocol_version) {
    ByteWriter w;
    w.WriteHeader(type, static_cast<uint32_t>(payload.size()), protocol_version);
    std::vector<uint8_t> out = w.Take();
    out.insert(out.end(), payload.begin(), payload.end());
    return out;
}

bool UnframePacket(const std::vector<uint8_t>& raw, PacketHeader& out_header, const uint8_t*& out_payload, size_t& out_size) noexcept {
    if (raw.size() < kPacketHeaderBytes) return false;
    ByteReader r(raw.data(), raw.size());
    if (!r.ReadHeader(out_header)) return false;
    if (r.Remaining() != out_header.payload_size) return false;
    out_payload = raw.data() + r.Offset();
    out_size = out_header.payload_size;
    return true;
}

std::vector<uint8_t> EncodeHandshakeRequest(const HandshakeRequestMsg& msg) {
    ByteWriter w;
    w.WriteU16(msg.protocol_version);
    w.WriteU8(static_cast<uint8_t>(msg.episode));
    w.WriteString(msg.game_version);
    w.WriteString(msg.player_name);
    w.WriteString(msg.skin_model);
    w.WriteU32(msg.session_token);
    return FramePacket(PacketType::HandshakeRequest, w.Data(), msg.protocol_version);
}

bool DecodeHandshakeRequest(const uint8_t* data, size_t size, HandshakeRequestMsg& out) {
    ByteReader r(data, size);
    uint8_t raw_ep = 255;
    if (!r.ReadU16(out.protocol_version) ||
        !r.ReadU8(raw_ep) ||
        !r.ReadString(out.game_version, 32) ||
        !r.ReadString(out.player_name, 64) ||
        !r.ReadString(out.skin_model, 64) ||
        !r.ReadU32(out.session_token)) {
        return false;
    }
    out.episode = static_cast<Episode>(raw_ep);
    return r.Remaining() == 0;
}

std::vector<uint8_t> EncodeHandshakeResponse(const HandshakeResponseMsg& msg) {
    ByteWriter w;
    w.WriteBool(msg.accepted);
    w.WriteU8(msg.assigned_player_id);
    w.WriteU8(static_cast<uint8_t>(msg.host_episode));
    w.WriteU16(msg.host_protocol_version);
    w.WriteString(msg.host_game_version);
    w.WriteString(msg.error_key);
    WriteRules(w, msg.rules);
    return FramePacket(PacketType::HandshakeResponse, w.Data(), msg.host_protocol_version);
}

bool DecodeHandshakeResponse(const uint8_t* data, size_t size, HandshakeResponseMsg& out) {
    ByteReader r(data, size);
    uint8_t raw_ep = 255;
    if (!r.ReadBool(out.accepted) ||
        !r.ReadU8(out.assigned_player_id) ||
        !r.ReadU8(raw_ep) ||
        !r.ReadU16(out.host_protocol_version) ||
        !r.ReadString(out.host_game_version, 32) ||
        !r.ReadString(out.error_key, 128) ||
        !ReadRules(r, out.rules)) {
        return false;
    }
    out.host_episode = static_cast<Episode>(raw_ep);
    return r.Remaining() == 0;
}

std::vector<uint8_t> EncodePlayerRoster(const PlayerRosterMsg& msg) {
    ByteWriter w;
    const uint8_t count = static_cast<uint8_t>(msg.players.size() > kMaxPlayers ? kMaxPlayers : msg.players.size());
    w.WriteU8(count);
    for (uint8_t i = 0; i < count; ++i) {
        const auto& p = msg.players[i];
        w.WriteU8(p.player_id);
        w.WriteBool(p.is_host);
        w.WriteBool(p.connected);
        w.WriteString(p.name);
        w.WriteString(p.skin_model);
        w.WriteColor(p.color);
        w.WriteU32(p.ping_ms);
    }
    return FramePacket(PacketType::PlayerRoster, w.Data());
}

bool DecodePlayerRoster(const uint8_t* data, size_t size, PlayerRosterMsg& out) {
    ByteReader r(data, size);
    uint8_t count = 0;
    if (!r.ReadU8(count) || count > kMaxPlayers) return false;
    out.players.clear();
    out.players.reserve(count);
    for (uint8_t i = 0; i < count; ++i) {
        PlayerRosterEntry p;
        if (!r.ReadU8(p.player_id) ||
            !r.ReadBool(p.is_host) ||
            !r.ReadBool(p.connected) ||
            !r.ReadString(p.name, 64) ||
            !r.ReadString(p.skin_model, 64) ||
            !r.ReadColor(p.color) ||
            !r.ReadU32(p.ping_ms)) {
            return false;
        }
        out.players.push_back(std::move(p));
    }
    return r.Remaining() == 0;
}

std::vector<uint8_t> EncodePlayerDisconnect(const PlayerDisconnectMsg& msg) {
    ByteWriter w;
    w.WriteU8(msg.player_id);
    w.WriteString(msg.reason_key);
    return FramePacket(PacketType::PlayerDisconnect, w.Data());
}

bool DecodePlayerDisconnect(const uint8_t* data, size_t size, PlayerDisconnectMsg& out) {
    ByteReader r(data, size);
    if (!r.ReadU8(out.player_id) || !r.ReadString(out.reason_key, 128)) return false;
    return r.Remaining() == 0;
}

std::vector<uint8_t> EncodeSessionSettings(const SessionSettingsMsg& msg) {
    ByteWriter w;
    WriteRules(w, msg.rules);
    return FramePacket(PacketType::SessionSettings, w.Data());
}

bool DecodeSessionSettings(const uint8_t* data, size_t size, SessionSettingsMsg& out) {
    ByteReader r(data, size);
    if (!ReadRules(r, out.rules)) return false;
    return r.Remaining() == 0;
}

std::vector<uint8_t> EncodePingProbe(const PingProbeMsg& msg) {
    ByteWriter w;
    w.WriteU64(msg.timestamp_ms);
    w.WriteBool(msg.is_pong);
    return FramePacket(PacketType::PingProbe, w.Data());
}

bool DecodePingProbe(const uint8_t* data, size_t size, PingProbeMsg& out) {
    ByteReader r(data, size);
    if (!r.ReadU64(out.timestamp_ms) || !r.ReadBool(out.is_pong)) return false;
    return r.Remaining() == 0;
}

std::vector<uint8_t> EncodePlayerDamageEvent(const PlayerDamageEventMsg& msg) {
    ByteWriter w;
    w.WriteU8(msg.attacker_id);
    w.WriteU8(msg.target_id);
    w.WriteU16(msg.amount);
    w.WriteU32(msg.weapon_id);
    return FramePacket(PacketType::PlayerDamageEvent, w.Data());
}

bool DecodePlayerDamageEvent(const uint8_t* data, size_t size, PlayerDamageEventMsg& out) {
    ByteReader r(data, size);
    if (!r.ReadU8(out.attacker_id) || !r.ReadU8(out.target_id) || !r.ReadU16(out.amount) || !r.ReadU32(out.weapon_id)) {
        return false;
    }
    return r.Remaining() == 0 && out.attacker_id < kMaxPlayers && out.target_id < kMaxPlayers &&
           out.attacker_id != out.target_id && out.amount > 0 && out.amount <= 1000;
}

std::vector<uint8_t> EncodeWorldEntityBatch(const WorldEntityBatchMsg& msg) {
    ByteWriter w;
    w.WriteU64(msg.timestamp_ms);
    const size_t count = std::min(msg.entities.size(), kMaxWorldEntitiesPerBatch);
    w.WriteU8(static_cast<uint8_t>(count));
    for (size_t i = 0; i < count; ++i) {
        const auto& e = msg.entities[i];
        w.WriteU16(e.id);
        w.WriteU8(static_cast<uint8_t>(e.kind));
        w.WriteU8(e.flags);
        w.WriteU32(e.model);
        w.WriteVec3(e.position);
        w.WriteVec3(e.velocity);
        if (e.kind == WorldEntityKind::Vehicle) {
            w.WriteQuat(e.rotation);
        } else {
            w.WriteF32(e.heading_rad);
            w.WriteU16(e.vehicle_id);
            w.WriteI8(e.seat);
            w.WriteU8(e.ped_type);
            w.WriteU32(e.weapon);
            w.WriteU8(e.target_player);
        }
    }
    return FramePacket(PacketType::WorldPedBatch, w.Data());
}

bool DecodeWorldEntityBatch(const uint8_t* data, size_t size, WorldEntityBatchMsg& out) {
    ByteReader r(data, size);
    uint8_t count = 0;
    if (!r.ReadU64(out.timestamp_ms) || !r.ReadU8(count) || count > kMaxWorldEntitiesPerBatch) return false;
    out.entities.clear();
    out.entities.reserve(count);
    constexpr float max_world_coordinate = 20000.0f;
    const auto sane = [&](const Vec3& v) {
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) && std::fabs(v.x) <= max_world_coordinate &&
               std::fabs(v.y) <= max_world_coordinate && std::fabs(v.z) <= max_world_coordinate;
    };
    for (uint8_t i = 0; i < count; ++i) {
        WorldEntityState e;
        uint8_t kind = 0;
        if (!r.ReadU16(e.id) || !r.ReadU8(kind) || !r.ReadU8(e.flags) || !r.ReadU32(e.model) ||
            !r.ReadVec3(e.position) || !r.ReadVec3(e.velocity)) return false;
        if (e.id == 0 || e.model == 0 || (kind != 1 && kind != 2) || !sane(e.position) || !sane(e.velocity)) return false;
        e.kind = static_cast<WorldEntityKind>(kind);
        if (e.kind == WorldEntityKind::Vehicle) {
            if (!r.ReadQuat(e.rotation)) return false;
        } else if (!r.ReadF32(e.heading_rad) || !r.ReadU16(e.vehicle_id) || !r.ReadI8(e.seat) || !r.ReadU8(e.ped_type) ||
                   !r.ReadU32(e.weapon) || !r.ReadU8(e.target_player) || !std::isfinite(e.heading_rad) ||
                   (e.target_player != kNoTargetPlayer && e.target_player >= kMaxPlayers)) {
            return false;
        }
        out.entities.push_back(e);
    }
    return r.Remaining() == 0;
}

std::vector<uint8_t> EncodeWorldRoster(const WorldRosterMsg& msg) {
    ByteWriter w;
    const auto count = std::min(msg.ids.size(), kMaxWorldRosterEntities);
    w.WriteU64(msg.timestamp_ms);
    w.WriteU8(static_cast<uint8_t>(count));
    for (size_t i = 0; i < count; ++i) w.WriteU16(msg.ids[i]);
    return FramePacket(PacketType::WorldRoster, w.Data());
}

bool DecodeWorldRoster(const uint8_t* data, size_t size, WorldRosterMsg& out) {
    ByteReader r(data, size);
    uint8_t count = 0;
    if (!r.ReadU64(out.timestamp_ms) || !r.ReadU8(count) || count > kMaxWorldRosterEntities) return false;
    out.ids.clear();
    out.ids.reserve(count);
    uint16_t previous = 0;
    for (size_t i = 0; i < count; ++i) {
        uint16_t id = 0;
        if (!r.ReadU16(id) || id <= previous) return false;
        out.ids.push_back(id);
        previous = id;
    }
    return r.Remaining() == 0;
}

std::vector<uint8_t> EncodeWorldDamage(const WorldDamageMsg& msg) {
    ByteWriter w;
    w.WriteU16(msg.entity_id);
    w.WriteU16(msg.amount);
    return FramePacket(PacketType::WorldDamageEvent, w.Data());
}

bool DecodeWorldDamage(const uint8_t* data, size_t size, WorldDamageMsg& out) {
    ByteReader r(data, size);
    if (!r.ReadU16(out.entity_id) || !r.ReadU16(out.amount)) return false;
    return r.Remaining() == 0 && out.entity_id != 0 && out.amount > 0 && out.amount <= 1000;
}

bool IsSyncedExplosionType(uint8_t type) noexcept {
    // GTA IV: 0 grenade, 1 molotov, 2 rocket, 3 hi-octane, 4 car, 5 plane, 6 petrol pump, 7 bike,
    // 12 boat, 13 ship destroy, 14 truck. 8..11 are directional effects (steam, flame, hydrant,
    // gas canister) that last as long as their source and are not synced.
    return type <= 7 || (type >= 12 && type <= 14);
}

std::vector<uint8_t> EncodeExplosion(const ExplosionMsg& msg) {
    ByteWriter w;
    w.WriteU8(msg.source);
    w.WriteU8(msg.type);
    w.WriteVec3(msg.position);
    w.WriteBool(msg.by_player);
    return FramePacket(PacketType::WorldExplosion, w.Data());
}

bool DecodeExplosion(const uint8_t* data, size_t size, ExplosionMsg& out) {
    ByteReader r(data, size);
    if (!r.ReadU8(out.source) || !r.ReadU8(out.type) || !r.ReadVec3(out.position) || !r.ReadBool(out.by_player)) return false;
    const auto& p = out.position;
    return r.Remaining() == 0 && out.source < kMaxPlayers && IsSyncedExplosionType(out.type) && std::isfinite(p.x) &&
           std::isfinite(p.y) && std::isfinite(p.z) && std::fabs(p.x) <= 20000.0f && std::fabs(p.y) <= 20000.0f &&
           std::fabs(p.z) <= 20000.0f;
}

std::vector<uint8_t> EncodeCheatNotice(const CheatNoticeMsg& msg) {
    ByteWriter w;
    w.WriteU8(msg.player_id);
    w.WriteU8(msg.cheat_id);
    w.WriteBool(msg.blocked);
    return FramePacket(PacketType::CheatPolicySync, w.Data());
}

bool DecodeCheatNotice(const uint8_t* data, size_t size, CheatNoticeMsg& out) {
    ByteReader r(data, size);
    if (!r.ReadU8(out.player_id) || !r.ReadU8(out.cheat_id) || !r.ReadBool(out.blocked)) return false;
    return r.Remaining() == 0 && out.player_id < kMaxPlayers;
}

std::vector<uint8_t> EncodeMissionState(const MissionStateMsg& msg) {
    ByteWriter w;
    w.WriteU8(static_cast<uint8_t>(msg.state));
    w.WriteString(msg.mission.substr(0, 31));
    w.WriteU8(msg.skip_votes);
    w.WriteU8(msg.players);
    return FramePacket(PacketType::MissionStateSync, w.Data());
}

bool DecodeMissionState(const uint8_t* data, size_t size, MissionStateMsg& out) {
    ByteReader r(data, size);
    uint8_t state = 0;
    if (!r.ReadU8(state) || !r.ReadString(out.mission, 31) || !r.ReadU8(out.skip_votes) || !r.ReadU8(out.players)) {
        return false;
    }
    if (state > static_cast<uint8_t>(MissionFlowState::Failed) || out.players == 0 || out.players > kMaxPlayers ||
        out.skip_votes > out.players) {
        return false;
    }
    out.state = static_cast<MissionFlowState>(state);
    return r.Remaining() == 0;
}

std::vector<uint8_t> EncodeMissionReward(const MissionRewardMsg& msg) {
    ByteWriter w;
    w.WriteU32(static_cast<uint32_t>(msg.amount));
    w.WriteString(msg.mission.substr(0, 31));
    return FramePacket(PacketType::MissionRewardSync, w.Data());
}

bool DecodeMissionReward(const uint8_t* data, size_t size, MissionRewardMsg& out) {
    ByteReader r(data, size);
    uint32_t amount = 0;
    if (!r.ReadU32(amount) || !r.ReadString(out.mission, 31)) return false;
    if (amount == 0 || amount > static_cast<uint32_t>(kMaxMissionReward)) return false;
    out.amount = static_cast<int32_t>(amount);
    return r.Remaining() == 0;
}

std::vector<uint8_t> EncodeCutsceneSkipVote(const CutsceneSkipVoteMsg& msg) {
    ByteWriter w;
    w.WriteU8(msg.player_id);
    return FramePacket(PacketType::CutsceneSkipVote, w.Data());
}

bool DecodeCutsceneSkipVote(const uint8_t* data, size_t size, CutsceneSkipVoteMsg& out) {
    ByteReader r(data, size);
    return r.ReadU8(out.player_id) && r.Remaining() == 0 && out.player_id < kMaxPlayers;
}

std::vector<uint8_t> EncodePlayerSkinChange(const PlayerSkinChangeMsg& msg) {
    ByteWriter w;
    w.WriteU8(msg.player_id);
    w.WriteString(msg.skin_model);
    return FramePacket(PacketType::PlayerSkinChange, w.Data());
}

bool DecodePlayerSkinChange(const uint8_t* data, size_t size, PlayerSkinChangeMsg& out) {
    ByteReader r(data, size);
    return r.ReadU8(out.player_id) && r.ReadString(out.skin_model, 64) && r.Remaining() == 0 &&
           out.player_id < kMaxPlayers && !out.skin_model.empty();
}

std::vector<uint8_t> EncodeMissionPull(const SpawnPointMsg& msg) {
    auto framed = EncodeSpawnPoint(msg);
    PacketHeader hdr{};
    const uint8_t* payload = nullptr;
    size_t size = 0;
    UnframePacket(framed, hdr, payload, size);
    return FramePacket(PacketType::MissionForceStart, std::vector<uint8_t>(payload, payload + size));
}

bool DecodeMissionPull(const uint8_t* data, size_t size, SpawnPointMsg& out) {
    return DecodeSpawnPoint(data, size, out); // same payload as PlayerSpawnPoint
}

std::vector<uint8_t> EncodeWantedLevel(const WantedLevelMsg& msg) {
    ByteWriter w;
    w.WriteU8(msg.player_id);
    w.WriteU8(msg.level);
    return FramePacket(PacketType::WorldWantedSync, w.Data());
}

bool DecodeWantedLevel(const uint8_t* data, size_t size, WantedLevelMsg& out) {
    ByteReader r(data, size);
    if (!r.ReadU8(out.player_id) || !r.ReadU8(out.level)) return false;
    return r.Remaining() == 0 && out.player_id < kMaxPlayers && out.level <= 6;
}

std::vector<uint8_t> EncodeSpawnPoint(const SpawnPointMsg& msg) {
    ByteWriter w;
    w.WriteVec3(msg.position);
    w.WriteF32(msg.heading_rad);
    w.WriteU32(static_cast<uint32_t>(msg.interior));
    w.WriteU32(msg.room_key);
    return FramePacket(PacketType::PlayerSpawnPoint, w.Data());
}

bool DecodeSpawnPoint(const uint8_t* data, size_t size, SpawnPointMsg& out) {
    ByteReader r(data, size);
    uint32_t interior = 0;
    if (!r.ReadVec3(out.position) || !r.ReadF32(out.heading_rad) || !r.ReadU32(interior) || !r.ReadU32(out.room_key)) {
        return false;
    }
    out.interior = static_cast<int32_t>(interior);
    constexpr float max_world_coordinate = 20000.0f;
    const auto finite = [](float v) { return std::isfinite(v) && std::fabs(v) <= max_world_coordinate; };
    return r.Remaining() == 0 && finite(out.position.x) && finite(out.position.y) && finite(out.position.z) &&
           std::isfinite(out.heading_rad);
}

std::vector<uint8_t> EncodeWorldEnvironment(const WorldEnvironmentMsg& msg) {
    ByteWriter w;
    w.WriteU8(msg.hour);
    w.WriteU8(msg.minute);
    w.WriteU32(msg.weather);
    return FramePacket(PacketType::WorldEnvironmentSync, w.Data());
}

bool DecodeWorldEnvironment(const uint8_t* data, size_t size, WorldEnvironmentMsg& out) {
    ByteReader r(data, size);
    if (!r.ReadU8(out.hour) || !r.ReadU8(out.minute) || !r.ReadU32(out.weather)) return false;
    return r.Remaining() == 0 && out.hour < 24 && out.minute < 60;
}

std::vector<uint8_t> EncodePlayerSnapshot(const PlayerSnapshotMsg& msg) {
    ByteWriter w;
    w.WriteU8(msg.player_id);
    w.WriteU64(msg.timestamp_ms);
    w.WriteVec3(msg.position);
    w.WriteVec3(msg.velocity);
    w.WriteF32(msg.heading_rad);
    w.WriteF32(msg.pitch_rad);
    w.WriteF32(msg.health);
    w.WriteF32(msg.armor);
    w.WriteU32(msg.weapon_id);
    w.WriteU16(msg.anim_flags);
    w.WriteU32(msg.vehicle_net_id);
    w.WriteI8(msg.seat_index);
    return FramePacket(PacketType::PlayerSnapshot, w.Data());
}

bool DecodePlayerSnapshot(const uint8_t* data, size_t size, PlayerSnapshotMsg& out) {
    ByteReader r(data, size);
    if (!r.ReadU8(out.player_id) ||
        !r.ReadU64(out.timestamp_ms) ||
        !r.ReadVec3(out.position) ||
        !r.ReadVec3(out.velocity) ||
        !r.ReadF32(out.heading_rad) ||
        !r.ReadF32(out.pitch_rad) ||
        !r.ReadF32(out.health) ||
        !r.ReadF32(out.armor) ||
        !r.ReadU32(out.weapon_id) ||
        !r.ReadU16(out.anim_flags) ||
        !r.ReadU32(out.vehicle_net_id) ||
        !r.ReadI8(out.seat_index)) {
        return false;
    }
    return r.Remaining() == 0;
}

std::vector<uint8_t> EncodePlayerControls(const PlayerControlsMsg& msg) {
    const auto angle = [](float degrees) { // hundredths of a degree, 0..35999
        const float turn = degrees - 360.0f * std::floor(degrees / 360.0f);
        return static_cast<uint16_t>(std::lround(turn * 100.0f) % 36000);
    };
    const size_t count = std::min(msg.frames.size(), kMaxControlFrames);
    ByteWriter w;
    w.WriteU8(msg.player_id);
    w.WriteU8(static_cast<uint8_t>(count));
    for (size_t i = msg.frames.size() - count; i < msg.frames.size(); ++i) {
        const auto& f = msg.frames[i];
        w.WriteU32(f.time_ms);
        w.WriteU32(f.buttons);
        for (const uint8_t axis : f.axes) w.WriteU8(axis);
        w.WriteVec3(f.position);
        w.WriteU16(static_cast<uint16_t>(std::lround(std::clamp(f.speed, 0.0f, 600.0f) * 100.0f))); // cm/s
        w.WriteU16(angle(f.heading_deg));
        w.WriteU16(angle(f.camera_deg));
        w.WriteBool(f.has_camera);
        w.WriteU16(f.states);
        w.WriteU32(f.room_key);
    }
    return FramePacket(PacketType::PlayerControls, w.Data());
}

bool DecodePlayerControls(const uint8_t* data, size_t size, PlayerControlsMsg& out) {
    ByteReader r(data, size);
    uint8_t count = 0;
    if (!r.ReadU8(out.player_id) || !r.ReadU8(count) || out.player_id >= kMaxPlayers || count == 0 ||
        count > kMaxControlFrames) return false;
    out.frames.assign(count, {});
    for (auto& f : out.frames) {
        uint16_t speed = 0, heading = 0, camera = 0;
        if (!r.ReadU32(f.time_ms) || !r.ReadU32(f.buttons)) return false;
        for (auto& axis : f.axes) {
            if (!r.ReadU8(axis)) return false;
        }
        if (!r.ReadVec3(f.position) || !r.ReadU16(speed) || !r.ReadU16(heading) || !r.ReadU16(camera) ||
            !r.ReadBool(f.has_camera) || !r.ReadU16(f.states) || !r.ReadU32(f.room_key)) return false;
        if (!std::isfinite(f.position.x) || !std::isfinite(f.position.y) || !std::isfinite(f.position.z) ||
            heading >= 36000 || camera >= 36000) return false;
        f.speed = static_cast<float>(speed) / 100.0f;
        f.heading_deg = static_cast<float>(heading) / 100.0f;
        f.camera_deg = static_cast<float>(camera) / 100.0f;
    }
    return r.Remaining() == 0;
}

std::vector<uint8_t> EncodeVehicleSnapshot(const VehicleSnapshotMsg& msg) {
    ByteWriter w;
    w.WriteU32(msg.vehicle_net_id);
    w.WriteU8(msg.driver_id);
    w.WriteU64(msg.timestamp_ms);
    w.WriteString(msg.model_name);
    w.WriteVec3(msg.position);
    w.WriteQuat(msg.rotation);
    w.WriteVec3(msg.velocity);
    w.WriteVec3(msg.angular_velocity);
    w.WriteF32(msg.engine_health);
    w.WriteF32(msg.body_health);
    w.WriteF32(msg.steering_angle);
    w.WriteF32(msg.throttle);
    w.WriteF32(msg.brake);
    w.WriteBool(msg.siren_on);
    w.WriteU8(msg.lights & VehicleLight::Mask);
    w.WriteBool(msg.horn_on);
    w.WriteU8(msg.radio_station);
    w.WriteBool(msg.airborne);
    w.WriteU8(msg.doors_open & kVehicleDoorMask);
    w.WriteU8(msg.doors_damaged & kVehicleDoorMask);
    w.WriteU8(msg.windows_broken & kVehicleWindowMask);
    return FramePacket(PacketType::VehicleSnapshot, w.Data());
}

bool DecodeVehicleSnapshot(const uint8_t* data, size_t size, VehicleSnapshotMsg& out) {
    ByteReader r(data, size);
    if (!r.ReadU32(out.vehicle_net_id) ||
        !r.ReadU8(out.driver_id) ||
        !r.ReadU64(out.timestamp_ms) ||
        !r.ReadString(out.model_name, 64) ||
        !r.ReadVec3(out.position) ||
        !r.ReadQuat(out.rotation) ||
        !r.ReadVec3(out.velocity) ||
        !r.ReadVec3(out.angular_velocity) ||
        !r.ReadF32(out.engine_health) ||
        !r.ReadF32(out.body_health) ||
        !r.ReadF32(out.steering_angle) ||
        !r.ReadF32(out.throttle) ||
        !r.ReadF32(out.brake) ||
        !r.ReadBool(out.siren_on) ||
        !r.ReadU8(out.lights) ||
        !r.ReadBool(out.horn_on) ||
        !r.ReadU8(out.radio_station) || !r.ReadBool(out.airborne) ||
        !r.ReadU8(out.doors_open) || !r.ReadU8(out.doors_damaged) || !r.ReadU8(out.windows_broken)) {
        return false;
    }
    if (out.lights & ~VehicleLight::Mask) return false;
    if ((out.doors_open | out.doors_damaged) & ~kVehicleDoorMask) return false;
    if (out.windows_broken & ~kVehicleWindowMask) return false;
    return r.Remaining() == 0;
}

std::vector<uint8_t> EncodeVehicleOccupancyEvent(const VehicleOccupancyEventMsg& msg) {
    ByteWriter w;
    w.WriteU8(msg.player_id);
    w.WriteU32(msg.vehicle_net_id);
    w.WriteString(msg.model_name);
    w.WriteI8(msg.seat_index);
    w.WriteU8(static_cast<uint8_t>(msg.action));
    return FramePacket(PacketType::VehicleOccupancyEvent, w.Data());
}

bool DecodeVehicleOccupancyEvent(const uint8_t* data, size_t size, VehicleOccupancyEventMsg& out) {
    ByteReader r(data, size);
    uint8_t raw_action = 255;
    if (!r.ReadU8(out.player_id) ||
        !r.ReadU32(out.vehicle_net_id) ||
        !r.ReadString(out.model_name, 64) ||
        !r.ReadI8(out.seat_index) ||
        !r.ReadU8(raw_action) ||
        raw_action > static_cast<uint8_t>(VehicleOccupancyAction::ForceEject)) {
        return false;
    }
    out.action = static_cast<VehicleOccupancyAction>(raw_action);
    return r.Remaining() == 0;
}

std::vector<uint8_t> EncodeVehicleParkedPose(const VehicleParkedPoseMsg& msg) {
    ByteWriter w;
    w.WriteU32(msg.vehicle_net_id);
    w.WriteVec3(msg.position);
    w.WriteQuat(msg.rotation);
    return FramePacket(PacketType::VehicleParkedPose, w.Data());
}

bool DecodeVehicleParkedPose(const uint8_t* data, size_t size, VehicleParkedPoseMsg& out) {
    ByteReader r(data, size);
    if (!r.ReadU32(out.vehicle_net_id) || out.vehicle_net_id == 0 || !r.ReadVec3(out.position) ||
        !r.ReadQuat(out.rotation) || r.Remaining() != 0) return false;
    auto& q = out.rotation;
    const float length_squared = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
    if (length_squared < 0.25f || length_squared > 2.25f) return false;
    const float scale = 1.0f / std::sqrt(length_squared);
    q = {q.x * scale, q.y * scale, q.z * scale, q.w * scale};
    return true;
}

} // namespace ivcoop::common::protocol
