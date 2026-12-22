#pragma once

#include "common/i18n/i18n.hpp"
#include "ui/overlay_manager.hpp"

#include <array>
#include <optional>
#include <string>
#include <vector>
#include <string_view>

namespace ivcoop::ui {

enum class SessionAction { None, Open, Host, JoinInvite, JoinLan, Disconnect, CopyInvite, BoardTaxi, Reconnect, NextLanSession,
                           ToggleFriendlyFire, ToggleAutoRevive, ToggleBlockCheats,
                           TogglePlayerPeds };

class SessionMenu {
public:
    explicit SessionMenu(std::string_view language);
    SessionAction ReadAction();
    void Draw(const MenuF9State& session, std::string_view lan_session, bool has_multiple_lan_sessions) const;
    void SetFeedback(std::string key) { feedback_key_ = std::move(key); }
    // Build version shown in the F9 header and the load banner.
    void SetVersion(std::string version, std::string revision);
    // "IV-COOP version X loaded - press F9" line, drawn while the menu is closed.
    void DrawLoadBanner() const;
    void DrawLauncherOutdated() const; // old launcher: where to get the new one
    // The game's enter-vehicle key (F) was just pressed while the game window has focus.
    bool EnterVehiclePressed();
    // Y (mission key) was just pressed while the game window has focus.
    bool MissionKeyPressed();
    // Mission/cutscene line ({mission}, {votes}, {players}, {amount} filled in), drawn with the menu open or closed.
    void DrawMissionHud(const std::string& message_key, const std::string& mission, uint8_t votes, uint8_t players,
                        int32_t amount = 0) const;
    // "<player> <message>" line (e.g. a blocked cheat), drawn whether or not the menu is open.
    void DrawNotice(const std::string& player_name, const std::string& message_key) const;
    bool IsOpen() const noexcept { return open_; }
    // F4 skin picker: F4 opens it on the worn skin, PageUp/PageDown browse, F4 again closes it and returns
    // the index to wear (nothing when it did not change).
    std::optional<size_t> ReadSkinPicker(size_t count, size_t worn);
    // worn: the skin on the character now (skins.size() if none of them); wait: locale key of what holds the
    // chosen one back, empty when it is on.
    void DrawSkinPicker(const std::vector<std::string>& skins, size_t worn, const std::string& wait) const;
    bool SkinPickerOpen() const noexcept { return skin_open_; }

    static std::string ReadClipboard();
    static bool CopyInvite(const std::string& invite);

private:
    common::i18n::LocaleStore locale_;
    std::array<bool, 13> key_down_{};
    std::string feedback_key_;
    std::string version_label_;
    bool enter_key_down_ = false;
    bool mission_key_down_ = false;
    bool open_ = false;
    bool skin_open_ = false;
    size_t skin_index_ = 0;
    std::array<bool, 3> skin_keys_down_{};
};

} // namespace ivcoop::ui
