#pragma once

#include "common/types.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace ivcoop::ui {

enum class Panel {
    None,
    MainMenuF9,
    SkinsF4,
    AnimationsU
};

struct PlayerRowView {
    common::PlayerId player_id = 0;
    bool is_host = false;
    std::string name;
    common::PlayerColor color{};
    uint32_t ping_ms = 0;
    int32_t health = -1; // -1 = unknown (local player)
};

struct MenuF9State {
    std::string status_key = "status.disconnected";
    std::string error_key;
    std::string player_name = "Player";
    std::string invite_code;
    bool experimental_player_peds = false; // local option: partners as CREATE_PLAYER player peds
    std::string relay_key; // status.relay_* while hosting through the relay
    std::string steam_key; // status.steam_* / error.steam_lobby while hosting with Steam
    bool can_reconnect = false;
    std::string direct_ip = "127.0.0.1";
    uint16_t direct_port = common::kDefaultPort;
    common::Episode active_episode = common::Episode::Unknown;
    common::SessionRules rules{};
    uint32_t rtt_ms = 0;
    float packet_loss_pct = 0.0f;
    std::vector<PlayerRowView> players;
};

class OverlayManager {
public:
    void TogglePanel(Panel p) noexcept;
    Panel ActivePanel() const noexcept { return active_; }
    MenuF9State& MenuState() noexcept { return menu_state_; }
    const MenuF9State& MenuState() const noexcept { return menu_state_; }
    void Render();

private:
    Panel active_ = Panel::None;
    MenuF9State menu_state_{};
};

} // namespace ivcoop::ui
