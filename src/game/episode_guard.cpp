#include "game/episode_guard.hpp"

#include <algorithm>
#include <vector>

namespace ivcoop::game {
namespace {
using ModelList = std::unordered_map<common::Episode, std::vector<std::string_view>>;

struct EpisodeModels {
    ModelList default_partner_models;
    ModelList skins; // the F4 menu's player skins ("skins" in data/episodes/*.json), PLAYER first
    ModelList sync_vehicle_models;
    ModelList weapons; // eWeapon names from data/episodes/<episode>.json

    EpisodeModels() {
#include "episode_models.inc"
    }
};

const EpisodeModels& Models() {
    static const EpisodeModels models;
    return models;
}

std::span<const std::string_view> FindModels(const ModelList& list, common::Episode episode) {
    const auto it = list.find(episode);
    if (it == list.end()) return {};
    return it->second;
}

// GTA IV eWeapon ids (index = id), as used by GET_CURRENT_CHAR_WEAPON / GIVE_WEAPON_TO_CHAR.
constexpr std::string_view kWeaponNames[] = {
    "WEAPON_UNARMED", "WEAPON_BASEBALLBAT", "WEAPON_POOLCUE", "WEAPON_KNIFE", "WEAPON_GRENADE",
    "WEAPON_MOLOTOV", "WEAPON_ROCKET", "WEAPON_PISTOL", "WEAPON_UNUSED0", "WEAPON_DEAGLE",
    "WEAPON_SHOTGUN", "WEAPON_BARETTA", "WEAPON_MICRO_UZI", "WEAPON_MP5", "WEAPON_AK47",
    "WEAPON_M4", "WEAPON_SNIPERRIFLE", "WEAPON_M40A1", "WEAPON_RLAUNCHER", "WEAPON_FTHROWER",
    "WEAPON_MINIGUN", "WEAPON_EPISODIC_1", "WEAPON_EPISODIC_2", "WEAPON_EPISODIC_3", "WEAPON_EPISODIC_4",
    "WEAPON_EPISODIC_5", "WEAPON_EPISODIC_6", "WEAPON_EPISODIC_7", "WEAPON_EPISODIC_8", "WEAPON_EPISODIC_9",
    "WEAPON_EPISODIC_10", "WEAPON_EPISODIC_11", "WEAPON_EPISODIC_12", "WEAPON_EPISODIC_13", "WEAPON_EPISODIC_14",
    "WEAPON_EPISODIC_15", "WEAPON_EPISODIC_16", "WEAPON_EPISODIC_17", "WEAPON_EPISODIC_18", "WEAPON_EPISODIC_19",
    "WEAPON_EPISODIC_20", "WEAPON_EPISODIC_21", "WEAPON_EPISODIC_22", "WEAPON_EPISODIC_23", "WEAPON_EPISODIC_24",
};
constexpr uint32_t kParachuteWeapon = 41; // WEAPON_EPISODIC_21 (TBoGT parachute)

bool MatchesModel(std::string_view canonical, std::string_view requested) {
    return std::ranges::equal(canonical, requested, [](char model_char, char input_char) {
        if (input_char >= 'a' && input_char <= 'z') input_char -= 'a' - 'A';
        return model_char == input_char;
    });
}
}

void EpisodeGuard::RegisterAllowedAsset(common::Episode ep, const std::string& asset_name) {
    allowed_[ep].insert(asset_name);
}

bool EpisodeGuard::IsAssetAllowed(const std::string& asset_name) const {
    if (active_episode_ == common::Episode::Unknown) return false;
    const auto it = allowed_.find(active_episode_);
    if (it == allowed_.end()) return false;
    return it->second.contains(asset_name);
}

bool EpisodeGuard::CanJoinHostEpisode(common::Episode host_ep) const noexcept {
    return common::EpisodeCode(active_episode_) != "unknown" && active_episode_ == host_ep;
}

std::string_view EpisodeGuard::SelectPartnerModel(std::string_view requested) const {
    const auto models = FindModels(Models().default_partner_models, active_episode_);
    if (models.empty()) return {};
    const auto match = std::ranges::find_if(models, [&](auto model) { return MatchesModel(model, requested); });
    return match == models.end() ? models.front() : *match;
}

std::span<const std::string_view> EpisodeGuard::Skins() const {
    return FindModels(Models().skins, active_episode_);
}

std::string_view EpisodeGuard::SelectSkin(std::string_view requested) const {
    const auto skins = Skins();
    // PLAYER (the protagonist) stays on the default partner models for a partner's copy: two of the same
    // protagonist would be confusing. Any other listed skin is shown as chosen.
    if (!MatchesModel("PLAYER", requested)) {
        const auto match = std::ranges::find_if(skins, [&](auto model) { return MatchesModel(model, requested); });
        if (match != skins.end()) return *match;
    }
    return SelectPartnerModel(requested);
}

bool EpisodeGuard::IsSkinAllowed(std::string_view requested) const {
    return std::ranges::any_of(Skins(), [&](auto model) { return MatchesModel(model, requested); });
}

std::span<const std::string_view> EpisodeGuard::VehicleModels() const {
    return FindModels(Models().sync_vehicle_models, active_episode_);
}

bool EpisodeGuard::IsVehicleHashIdentifier(std::string_view requested) noexcept {
    if (requested.size() != 9 || requested[0] != '#') return false;
    return std::ranges::all_of(requested.substr(1), [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'F');
    });
}

bool EpisodeGuard::IsVehicleModelSyncable(std::string_view requested) const {
    if (active_episode_ == common::Episode::Unknown) return false;
    return IsVehicleHashIdentifier(requested) || IsVehicleModelAllowed(requested);
}

bool EpisodeGuard::IsWeaponAllowed(uint32_t weapon_id) const {
    if (weapon_id == 0) return true; // unarmed
    if (weapon_id >= std::size(kWeaponNames)) return false;
    const auto allowed = FindModels(Models().weapons, active_episode_);
    return std::ranges::any_of(allowed, [&](std::string_view name) {
        return name == kWeaponNames[weapon_id] || (weapon_id == kParachuteWeapon && name == "WEAPON_PARACHUTE");
    });
}

bool EpisodeGuard::IsVehicleModelAllowed(std::string_view requested) const {
    return std::ranges::any_of(VehicleModels(), [&](auto model) { return MatchesModel(model, requested); });
}

} // namespace ivcoop::game
