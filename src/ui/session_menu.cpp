#include "ui/session_menu.hpp"

#include "game/rage_runtime.hpp"
#include "game/signatures/native_ids.hpp"

#include <windows.h>

#include <algorithm>
#include <cstring>

namespace ivcoop::ui {
namespace {
namespace native = game::native;

void LoadLocale(common::i18n::LocaleStore& store, std::string_view language) {
#include "session_locales.inc"
}

void DrawLine(float& y, const std::string& text, common::PlayerColor color = {}) {
    using game::rage::Invoke;
    std::string literal = text;
    std::replace_if(literal.begin(), literal.end(), [](unsigned char c) { return c < 32 || c == '~'; }, ' ');
    const int wide_size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, literal.c_str(), -1, nullptr, 0);
    if (wide_size > 0) {
        std::wstring wide(static_cast<size_t>(wide_size), L'\0');
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, literal.c_str(), -1, wide.data(), wide_size);
        const int narrow_size = WideCharToMultiByte(1252, 0, wide.c_str(), -1, nullptr, 0, nullptr, nullptr);
        if (narrow_size > 0) {
            literal.resize(static_cast<size_t>(narrow_size));
            WideCharToMultiByte(1252, 0, wide.c_str(), -1, literal.data(), narrow_size, nullptr, nullptr);
        }
    }
    Invoke<void>(native::SET_TEXT_FONT, uint32_t{0}); // SET_TEXT_FONT
    Invoke<void>(native::SET_TEXT_SCALE, 0.29f, 0.42f); // SET_TEXT_SCALE
    Invoke<void>(native::SET_TEXT_COLOUR, color.r, color.g, color.b, color.a); // SET_TEXT_COLOUR
    Invoke<void>(native::SET_TEXT_DROPSHADOW, true, uint32_t{0}, uint32_t{0}, uint32_t{0}, uint32_t{255});
    Invoke<void>(native::DISPLAY_TEXT_WITH_LITERAL_STRING, 0.08f, y, "STRING", literal.c_str()); // DISPLAY_TEXT_WITH_LITERAL_STRING
    y += 0.034f;
}

} // namespace

SessionMenu::SessionMenu(std::string_view language) {
    LoadLocale(locale_, "en-US");
    if (language != "en-US") LoadLocale(locale_, language);
}

void SessionMenu::SetVersion(std::string version, std::string revision) {
    version_label_ = locale_.Get("app.version") + " " + version;
    if (!revision.empty() && revision != "0") version_label_ += " (" + locale_.Get("app.revision") + " " + revision + ")";
}

void SessionMenu::DrawLoadBanner() const {
    if (open_) return;
    float y = 0.9f;
    DrawLine(y, locale_.Get("app.title") + "  " + version_label_ + "  -  " + locale_.Get("app.loaded_hint"));
}

void SessionMenu::DrawLauncherOutdated() const {
    if (open_) return;
    float y = 0.82f;
    DrawLine(y, locale_.Get("app.launcher_outdated"), {255, 200, 80, 255});
}

void SessionMenu::DrawNotice(const std::string& player_name, const std::string& message_key) const {
    float y = 0.86f;
    DrawLine(y, player_name + " " + locale_.Get(message_key), {255, 200, 80, 255});
}

bool SessionMenu::EnterVehiclePressed() {
    DWORD foreground_process = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &foreground_process);
    const bool down = (GetAsyncKeyState('F') & 0x8000) != 0;
    const bool pressed = down && !enter_key_down_ && foreground_process == GetCurrentProcessId();
    enter_key_down_ = down;
    return pressed;
}

bool SessionMenu::MissionKeyPressed() {
    DWORD foreground_process = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &foreground_process);
    const bool down = (GetAsyncKeyState('Y') & 0x8000) != 0;
    const bool pressed = down && !mission_key_down_ && foreground_process == GetCurrentProcessId();
    mission_key_down_ = down;
    return pressed;
}

void SessionMenu::DrawMissionHud(const std::string& message_key, const std::string& mission, uint8_t votes,
                                 uint8_t players, int32_t amount) const {
    std::string text = locale_.Get(message_key);
    const auto fill = [&text](std::string_view token, const std::string& value) {
        for (size_t at = text.find(token); at != std::string::npos; at = text.find(token, at + value.size())) {
            text.replace(at, token.size(), value);
        }
    };
    fill("{mission}", mission.empty() ? std::string("?") : mission);
    fill("{votes}", std::to_string(votes));
    fill("{players}", std::to_string(players));
    fill("{amount}", std::to_string(amount));
    float y = 0.82f;
    DrawLine(y, text, {120, 200, 255, 255});
}

SessionAction SessionMenu::ReadAction() {
    DWORD foreground_process = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &foreground_process);
    const bool focused = foreground_process == GetCurrentProcessId();
    constexpr std::array<int, 13> keys{VK_F9, '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', VK_OEM_MINUS, VK_OEM_PLUS};
    constexpr std::array actions{SessionAction::Open, SessionAction::Host, SessionAction::JoinInvite,
                                 SessionAction::JoinLan, SessionAction::Disconnect, SessionAction::CopyInvite,
                                 SessionAction::BoardTaxi, SessionAction::Reconnect, SessionAction::NextLanSession,
                                 SessionAction::ToggleFriendlyFire, SessionAction::ToggleAutoRevive,
                                 SessionAction::ToggleBlockCheats, SessionAction::TogglePlayerPeds};
    SessionAction action = SessionAction::None;
    for (size_t i = 0; i < keys.size(); ++i) {
        const bool down = (GetAsyncKeyState(keys[i]) & 0x8000) != 0;
        if (down && !key_down_[i] && focused && action == SessionAction::None) action = actions[i];
        key_down_[i] = down;
    }
    if (action == SessionAction::Open) {
        open_ = !open_;
        feedback_key_.clear();
    }
    return open_ ? action : SessionAction::None;
}

void SessionMenu::Draw(const MenuF9State& session, std::string_view lan_session, bool has_multiple_lan_sessions) const {
    if (!open_) return;
    float y = 0.22f;
    DrawLine(y, locale_.Get("app.title") + "  " + version_label_ + "  |  F9");
    DrawLine(y, locale_.Get(session.status_key));
    if (!session.invite_code.empty()) {
        DrawLine(y, locale_.Get("menu.invite_code") + "  " + session.invite_code);
        DrawLine(y, "5  " + locale_.Get("menu.copy_code"));
    }
    if (!session.relay_key.empty()) DrawLine(y, locale_.Get(session.relay_key));
    if (session.status_key == "status.disconnected" || session.status_key == "error.connection_failed") {
        DrawLine(y, "1  " + locale_.Get("menu.host_game"));
        DrawLine(y, "2  " + locale_.Get("menu.join_clipboard"));
        const auto lan_label = lan_session.empty() ? locale_.Get("menu.lan_waiting") : std::string(lan_session);
        DrawLine(y, "3  " + locale_.Get("menu.join_lan") + "  |  " + lan_label);
        if (session.can_reconnect) DrawLine(y, "7  " + locale_.Get("menu.reconnect_last"));
        if (has_multiple_lan_sessions) DrawLine(y, "8  " + locale_.Get("menu.next_lan_session"));
    } else {
        DrawLine(y, "4  " + locale_.Get("menu.disconnect"));
        if (session.status_key == "status.connected_host" && !session.steam_key.empty()) {
            DrawLine(y, session.steam_key == "status.steam_ready" ? "8  " + locale_.Get("menu.steam_invite")
                                                                  : locale_.Get(session.steam_key));
        }
        if (session.status_key == "status.connected_host" || session.status_key == "status.connected_client") {
            DrawLine(y, "6  " + locale_.Get("menu.board_taxi"));
            const auto ff = locale_.Get("menu.friendly_fire") + ": " +
                            locale_.Get(session.rules.friendly_fire ? "menu.state_on" : "menu.state_off");
            DrawLine(y, session.status_key == "status.connected_host" ? "9  " + ff : ff);
            const auto revive = locale_.Get("menu.revive_enabled") + ": " +
                                locale_.Get(session.rules.auto_revive ? "menu.state_on" : "menu.state_off");
            DrawLine(y, session.status_key == "status.connected_host" ? "0  " + revive : revive);
            const auto cheats = locale_.Get("menu.block_cheats") + ": " +
                                locale_.Get(session.rules.block_cheats_globally ? "menu.state_on" : "menu.state_off");
            DrawLine(y, session.status_key == "status.connected_host" ? "-  " + cheats : cheats);
            DrawLine(y, "=  " + locale_.Get("menu.player_peds") + ": " +
                            locale_.Get(session.experimental_player_peds ? "menu.state_on" : "menu.state_off"));
        }
    }
    for (const auto& player : session.players) {
        std::string row = player.name + "  " + std::to_string(player.ping_ms) + " ms";
        if (player.health >= 0) row += "  " + locale_.Get("menu.health") + " " + std::to_string(player.health);
        DrawLine(y, row, player.color);
    }
    const auto& feedback = feedback_key_.empty() ? session.error_key : feedback_key_;
    if (!feedback.empty()) DrawLine(y, locale_.Get(feedback));
}

std::optional<size_t> SessionMenu::ReadSkinPicker(size_t count, size_t worn) {
    DWORD foreground_process = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &foreground_process);
    const bool focused = foreground_process == GetCurrentProcessId();
    constexpr std::array<int, 3> keys{VK_F4, VK_PRIOR, VK_NEXT};
    std::array<bool, 3> pressed{};
    for (size_t i = 0; i < keys.size(); ++i) {
        const bool down = (GetAsyncKeyState(keys[i]) & 0x8000) != 0;
        pressed[i] = down && !skin_keys_down_[i] && focused;
        skin_keys_down_[i] = down;
    }
    if (count == 0) {
        skin_open_ = false;
        return std::nullopt;
    }
    if (pressed[0]) {
        if (!skin_open_) {
            skin_open_ = true;
            skin_index_ = worn < count ? worn : 0;
            return std::nullopt;
        }
        skin_open_ = false;
        if (skin_index_ < count && skin_index_ != worn) return skin_index_;
        return std::nullopt;
    }
    if (!skin_open_) return std::nullopt;
    if (pressed[1]) skin_index_ = (skin_index_ + count - 1) % count;
    if (pressed[2]) skin_index_ = (skin_index_ + 1) % count;
    return std::nullopt;
}

void SessionMenu::DrawSkinPicker(const std::vector<std::string>& skins, size_t worn, const std::string& wait) const {
    if (!skin_open_ || skins.empty()) return;
    const auto label = [this](const std::string& model) {
        const auto key = "menu.skin." + model;
        auto text = locale_.Get(key);
        return text == key ? model : text; // no name for it: the model name itself
    };
    float y = 0.22f;
    DrawLine(y, locale_.Get("menu.skin_title") + "  |  F4", {120, 200, 255, 255});
    const size_t count = skins.size();
    // The chosen one with up to two neighbours each side, each skin once.
    const int before = static_cast<int>(std::min<size_t>(2, (count - 1) / 2));
    const int after = static_cast<int>(std::min<size_t>(2, count - 1 - static_cast<size_t>(before)));
    for (int offset = -before; offset <= after; ++offset) {
        const size_t i = (skin_index_ + count + static_cast<size_t>(offset + static_cast<int>(count))) % count;
        std::string row = (offset == 0 ? "> " : "   ") + label(skins[i]);
        if (i == worn) row += "  (" + locale_.Get("menu.skin_worn") + ")";
        DrawLine(y, row, offset == 0 ? common::PlayerColor{255, 255, 255, 255} : common::PlayerColor{170, 170, 170, 255});
    }
    if (!wait.empty()) DrawLine(y, locale_.Get("menu.skin_pending") + ": " + locale_.Get(wait), {255, 140, 90, 255});
    DrawLine(y, locale_.Get("menu.skin_hint"));
    DrawLine(y, locale_.Get("menu.skin_save_warning"), {255, 200, 80, 255});
}

std::string SessionMenu::ReadClipboard() {
    if (!OpenClipboard(GetForegroundWindow())) return {};
    const HANDLE data = GetClipboardData(CF_TEXT);
    std::string text;
    if (const auto* bytes = static_cast<const char*>(data ? GlobalLock(data) : nullptr)) {
        const size_t size = std::min<size_t>(GlobalSize(data), 80);
        const auto* end = std::find(bytes, bytes + size, '\0');
        if (end != bytes + size) text.assign(bytes, end);
        GlobalUnlock(data);
    }
    CloseClipboard();
    return text;
}

bool SessionMenu::CopyInvite(const std::string& invite) {
    if (invite.empty()) return false;
    const auto data = GlobalAlloc(GMEM_MOVEABLE, invite.size() + 1);
    if (!data) return false;
    auto* bytes = GlobalLock(data);
    if (!bytes) {
        GlobalFree(data);
        return false;
    }
    std::memcpy(bytes, invite.c_str(), invite.size() + 1);
    GlobalUnlock(data);
    bool copied = false;
    if (OpenClipboard(GetForegroundWindow())) {
        copied = EmptyClipboard() && SetClipboardData(CF_TEXT, data) != nullptr;
        CloseClipboard();
    }
    if (!copied) GlobalFree(data);
    return copied;
}

} // namespace ivcoop::ui
