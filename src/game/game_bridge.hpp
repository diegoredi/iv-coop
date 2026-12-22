#pragma once

#include "common/protocol/messages.hpp"
#include "common/types.hpp"

#include <string>
#include <optional>
#include <utility>
#include <vector>

namespace ivcoop::game {

// Clean main-thread contract between CoopRuntime and RAGE hooks/natives.
// Implementations MUST only be invoked on the GTA IV main tick thread.
class IGameBridge {
public:
    enum class TeleportResult : uint8_t { InProgress, Done, AlreadyNear, Failed };
    virtual ~IGameBridge() = default;

    virtual common::Episode GetCurrentEpisode() const noexcept = 0;
    virtual std::string GetExecutableVersion() const = 0;
    virtual bool ReadLocalPlayerSnapshot(common::protocol::PlayerSnapshotMsg& out) const = 0;
    // An empty result means the bridge does not track vehicles. Seat -1 means on foot.
    virtual std::optional<int8_t> ReadLocalVehicle(
        common::PlayerId, common::protocol::VehicleSnapshotMsg&
    ) { return std::nullopt; }
    virtual void LeaveLocalVehicleSeat(common::EntityNetId, int8_t) {}
    // Guest getting into the driver's seat of a car of the host's traffic (world mirror): its shared id and
    // model, so the host can hand that exact car over before the enter animation ends.
    virtual std::optional<std::pair<common::EntityNetId, std::string>> LocalWorldVehicleEntry() { return std::nullopt; }
    virtual bool BindWorldVehicle(common::EntityNetId, const std::string&, int8_t,
                                  const common::Vec3* /*host_claim_position*/) { return false; }

    virtual bool SpawnRemotePed(
        common::PlayerId player_id,
        const std::string& model_name,
        const common::Vec3& position,
        float heading_rad
    ) = 0;
    virtual void UpdateRemotePed(
        common::PlayerId player_id,
        const common::Vec3& position,
        const common::Vec3& velocity,
        float heading_rad,
        float pitch_rad,
        uint16_t anim_flags
    ) = 0;
    // The local player's controls this frame, to be sent to the partners (time_ms is left to the caller).
    virtual bool ReadLocalControls(common::protocol::PlayerControlFrame&) { return false; }
    // Controls received from a partner: its character becomes a real game player driven by them. `receive_ms`:
    // steady clock. Without them it stays a pedestrian moved by the snapshots.
    virtual void ApplyRemoteControls(common::PlayerId, const std::vector<common::protocol::PlayerControlFrame>&,
                                     uint64_t /*receive_ms*/) {}
    virtual void DespawnRemotePed(common::PlayerId player_id) = 0;
    virtual bool HasRemotePed(common::PlayerId) const { return true; }
    virtual void ApplyRemoteVehicle(
        common::EntityNetId vehicle_net_id,
        const std::string& model_name,
        const common::Vec3& position,
        const common::Quat& rotation,
        const common::Vec3& velocity,
        bool airborne
    ) = 0;
    virtual void SetPedVehicleSeat(
        common::PlayerId player_id,
        common::EntityNetId vehicle_net_id,
        int8_t seat_index,
        common::protocol::VehicleOccupancyAction action
    ) = 0;
    virtual void ForgetVehicle(common::EntityNetId) {}
    virtual void ResetSession() {}

    // Radar/map blip with the partner's name and slot colour (slot 0 = host).
    virtual void SetRemotePedIdentity(common::PlayerId, const std::string& /*name*/, common::PlayerId /*color_slot*/) {}
    // Weapon in the partner's hands (GTA IV weapon id, 0 = unarmed).
    virtual void SetRemotePedWeapon(common::PlayerId, uint32_t /*weapon_id*/) {}
    // Host reads its clock/weather; clients force the host's values until ReleaseEnvironment().
    virtual bool ReadEnvironment(common::protocol::WorldEnvironmentMsg&) const { return false; }
    virtual void ApplyEnvironment(const common::protocol::WorldEnvironmentMsg&) {}
    virtual void ReleaseEnvironment() {}

    // Friendly fire: when on, replica peds take hits (damage measured, then healed back) so the
    // shooter can report it; when off they stay invincible.
    virtual void SetFriendlyFire(bool) {}
    // Damage the local player dealt to a partner's replica since the last call (0 = none).
    virtual uint32_t TakeDamageDealtTo(common::PlayerId, uint32_t& /*weapon_id*/) { return 0; }
    // A partner hurt the local player on their screen.
    virtual void ApplyDamageToLocalPlayer(uint32_t /*amount*/) {}

    // Replica vehicle extras from the driver: horn, siren, damage, radio (heard by passengers).
    virtual void ApplyRemoteVehicleState(common::EntityNetId, float /*engine_health*/, float /*body_health*/,
                                         bool /*siren_on*/, bool /*horn_on*/, uint8_t /*radio_station*/) {}
    // Doors open/damaged and broken windows of a partner-driven replica (bit masks, see VehicleSnapshotMsg).
    virtual void ApplyRemoteVehicleBodywork(common::EntityNetId, uint8_t /*doors_open*/, uint8_t /*doors_damaged*/,
                                            uint8_t /*windows_broken*/) {}
    // Headlights/taxi light of a partner-driven replica (VehicleLight bits).
    virtual void ApplyRemoteVehicleLights(common::EntityNetId, uint8_t /*lights*/) {}
    virtual bool IsLocalVehicleJumpCinematic() const { return false; }
    virtual void SetSharedVehicleCinematic(common::EntityNetId /*vehicle*/) {}
    // Shared wanted level (0..6 stars) of the local player.
    virtual std::optional<uint8_t> ReadWantedLevel() const { return std::nullopt; }
    virtual void ApplyWantedLevel(uint8_t) {}

    // Host world mirror. Host: discover/track ambient traffic, peds and police around the focus
    // points (all players) and return their current states (stable ids).
    virtual bool IsWorldSimulationPaused() const { return false; }
    virtual std::vector<common::protocol::WorldEntityState> CollectWorldEntities(const std::vector<common::Vec3>&) {
        return {};
    }
    // Client: mirror mode on = own ambient population/police off, host's entities shown instead.
    virtual void SetWorldMirror(bool) {}
    virtual void ApplyWorldEntity(const common::protocol::WorldEntityState&) {}
    virtual void RemoveWorldEntity(uint16_t) {}
    // Diagnostics: mirrored entities that currently exist in the game (peds, vehicles).
    virtual std::pair<size_t, size_t> CountMirroredEntities() const { return {0, 0}; }

    // Client: damage the local player dealt to mirrored entities since the last call (id, amount).
    virtual std::vector<std::pair<uint16_t, uint32_t>> TakeWorldDamageDealt() { return {}; }
    // Host: apply a client's hit to the real entity behind a mirrored id.
    virtual void ApplyWorldDamage(uint16_t /*entity_id*/, uint32_t /*amount*/) {}
    // Cheat codes: id of a cheat the local player just used (each use reported once).
    virtual std::optional<uint8_t> TakeCheatUsed() { return std::nullopt; }
    // Undo what can be undone (health, wanted level) after a blocked cheat.
    virtual void UndoCheat() {}

    // Enter-vehicle key next to a car another player is driving: walk to the free passenger door
    // nearest to the local player and get in (instead of the game jacking the partner).
    virtual bool EnterNearestPartnerCarAsPassenger() { return false; }

    // Prototype (local, no session needed): a second real game player next to the local one that
    // repeats the local player's controls a second later, through the same input path partners will use.
    // Returns false when it cannot be created (the reason is in ivcoop.log).
    virtual bool SetTestPlayer(bool /*enabled*/) { return false; }
    virtual bool TestPlayerActive() const { return false; }
    // Second-by-second timeline (ivcoop-timeline.log): lines (each ending in '\n') on what happened in the game
    // since the last call: frames, the local player (pressed controls, position, actions), the test player,
    // every partner copy against what the partner said, every partner vehicle. Called once a second.
    virtual std::string TakeTimelineSecond() { return {}; }
    // Player skin (F4): the model the local player should wear ("PLAYER" = the protagonist). The bridge
    // changes it when it is safe (on foot, in control, alive, no mission running) and keeps weapons,
    // health and armour. Called every tick; repeats are free.
    virtual void SetLocalSkin(const std::string& /*model*/) {}
    virtual std::string WornSkin() const { return "PLAYER"; }
    // Why the chosen skin is not worn yet: a locale key ("menu.skin_wait_*"), empty when nothing is pending.
    virtual std::string SkinWaitReason() const { return {}; }
    // The active episode's skins that exist in its game files (IS_MODEL_IN_CDIMAGE), in manifest order.
    virtual std::vector<std::string> AvailableSkins() const { return {}; }

    // Phase 3: the local game's mission/cutscene state, and skipping the running cutscene.
    struct MissionStatus {
        bool in_mission = false;
        bool cutscene = false;
        std::string script; // newest live script thread when the mission started
        bool player_control = true; // false during scripted scenes and cutscene loading
    };
    virtual MissionStatus ReadMissionStatus() { return {}; }
    // Host: spare vehicles beside the mission's own vehicle for the partners (2 of a bike, 1 of a car), and
    // their release when the mission ends.
    virtual void ProvideMissionVehicles(size_t /*partners*/) {}
    virtual void ReleaseMissionVehicles() {}
    virtual bool SkipCutscene() { return false; }
    // The local player's cash (STORE_SCORE) and adding to it (ADD_SCORE): mission rewards.
    virtual std::optional<int32_t> ReadLocalMoney() const { return std::nullopt; }
    virtual void AddLocalMoney(int32_t /*amount*/) {}
    // Hide a partner's replica ped (no drawing, no collision) while a cutscene plays, so it does not
    // stand inside the host's cutscene; false shows it again. Survives respawns of the replica.
    virtual void SetPartnerHidden(common::PlayerId /*id*/, bool /*hidden*/) {}
    // Client during the host's cutscene: the local player cannot be hurt (nobody can help them).
    virtual void SetCutsceneProtection(bool /*enabled*/) {}

    // Host, ~1 Hz: with a wanted level, police on foot closer to a partner than to the host fight that
    // partner's replica (TASK_COMBAT); the target goes out in the world mirror. Without one, released.
    virtual void DirectPoliceAtPartners(bool /*wanted*/) {}
    // Called every tick: a new explosion near the local player or one of `focus` (reproduced ones and
    // repeats excluded). `only_own`: skip the search unless the local player used an explosive weapon
    // in the last seconds. `by_local_player` = the local player used one recently.
    struct DetectedExplosion {
        uint8_t type = 0;
        common::Vec3 position{};
        bool by_local_player = false;
    };
    virtual std::optional<DetectedExplosion> DetectExplosion(const std::vector<common::Vec3>& /*focus*/, bool /*only_own*/) {
        return std::nullopt;
    }
    // Reproduce an explosion from the network. `shield_local`: the local player takes no damage
    // from it (friendly fire off) for a moment.
    virtual void ReplayExplosion(uint8_t /*type*/, const common::Vec3& /*position*/, bool /*shield_local*/) {}

    // Revive (Phase 2): the local player is about to die (health nearly gone, not dead yet).
    virtual bool IsLocalPlayerDown() const { return false; }
    // Multi-tick: fade out, free from vehicle, place near `near` (or in place), heal, fade in.
    virtual TeleportResult ReviveLocalPlayer(const std::optional<common::Vec3>& /*near*/, float /*heading_rad*/) {
        return TeleportResult::Failed;
    }
    // If the player dies anyway, the game's own respawn happens at `near` with weapons kept.
    // nullopt restores the normal hospital respawn.
    virtual void EnableRespawnInventory() {}
    virtual void SetRespawnFallback(const std::optional<common::Vec3>& /*near*/, float /*heading_rad*/) {}

    // Host: a safe point next to the local player for a newcomer to appear at.
    virtual bool ReadSpawnPointNearLocalPlayer(common::protocol::SpawnPointMsg&) const { return false; }
    // Client: move the local player there (fade out, load the area, place, fade in).
    // Called every tick until it returns something other than InProgress.
    virtual TeleportResult TeleportLocalPlayer(const common::protocol::SpawnPointMsg&) { return TeleportResult::Failed; }
};

// Safe no-op bridge used while binary signatures for CE 1.2.0.59 are being verified.
class NullGameBridge final : public IGameBridge {
public:
    common::Episode GetCurrentEpisode() const noexcept override { return common::Episode::Unknown; }
    std::string GetExecutableVersion() const override { return {}; }
    bool ReadLocalPlayerSnapshot(common::protocol::PlayerSnapshotMsg& /*out*/) const override { return false; }

    bool SpawnRemotePed(common::PlayerId, const std::string&, const common::Vec3&, float) override { return false; }
    void UpdateRemotePed(common::PlayerId, const common::Vec3&, const common::Vec3&, float, float, uint16_t) override {}
    void DespawnRemotePed(common::PlayerId) override {}
    void ApplyRemoteVehicle(common::EntityNetId, const std::string&, const common::Vec3&, const common::Quat&,
                            const common::Vec3&, bool) override {}
    void SetPedVehicleSeat(common::PlayerId, common::EntityNetId, int8_t, common::protocol::VehicleOccupancyAction) override {}
};

} // namespace ivcoop::game
