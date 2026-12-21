#pragma once

#include "common/types.hpp"

#include <string>
#include <string_view>
#include <span>
#include <unordered_map>
#include <unordered_set>

namespace ivcoop::game {

// Prevents cross-episode crashes by validating models, weapons, and assets
// against GET_CURRENT_EPISODE (0=IV, 1=TLAD, 2=TBoGT).
class EpisodeGuard {
public:
    void SetActiveEpisode(common::Episode ep) noexcept { active_episode_ = ep; }
    common::Episode ActiveEpisode() const noexcept { return active_episode_; }

    void RegisterAllowedAsset(common::Episode ep, const std::string& asset_name);
    bool IsAssetAllowed(const std::string& asset_name) const;
    bool CanJoinHostEpisode(common::Episode host_ep) const noexcept;
    std::string_view SelectPartnerModel(std::string_view requested) const;
    // Player skins of the active episode ("skins" in data/episodes/*.json; PLAYER = the protagonist).
    std::span<const std::string_view> Skins() const;
    bool IsSkinAllowed(std::string_view requested) const;
    // The model a partner's copy is spawned with: their skin if it is listed here, otherwise a default
    // partner model (also for PLAYER, so two protagonists are never on screen).
    std::string_view SelectSkin(std::string_view requested) const;
    bool IsVehicleModelAllowed(std::string_view requested) const;
    // Any vehicle can be synced: a model listed in the manifest ("TAXI") or a raw model hash
    // written as "#1A2B3C4D". The bridge still checks IS_MODEL_IN_CDIMAGE + IS_THIS_MODEL_A_VEHICLE
    // before streaming, so a model missing from the active episode is never requested.
    static bool IsVehicleHashIdentifier(std::string_view requested) noexcept;
    bool IsVehicleModelSyncable(std::string_view requested) const;
    // Weapon ids from the active episode's manifest ("weapons" in data/episodes/*.json).
    bool IsWeaponAllowed(uint32_t weapon_id) const;
    std::span<const std::string_view> VehicleModels() const;

private:
    common::Episode active_episode_ = common::Episode::Unknown;
    std::unordered_map<common::Episode, std::unordered_set<std::string>> allowed_;
};

} // namespace ivcoop::game
