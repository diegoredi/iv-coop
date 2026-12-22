#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>

#include "client/coop_runtime.hpp"
#include "common/logging/crash_log.hpp"
#include "common/logging/fault_info.hpp"
#include "common/logging/log.hpp"
#include "common/logging/timeline.hpp"
#include "game/rage_game_bridge.hpp"
#include "game/rage_runtime.hpp"
#include "ui/session_menu.hpp"
#include "net/steam/steam_session.hpp"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <optional>

namespace {
using namespace ivcoop;

std::string ReadEnvironment(const char* name, const char* fallback = "") {
    char buffer[128]{};
    const DWORD size = GetEnvironmentVariableA(name, buffer, sizeof(buffer));
    return size > 0 && size < sizeof(buffer) ? buffer : fallback;
}

std::string FormatIpv4(const std::array<uint8_t, 4>& a) {
    return std::to_string(a[0]) + "." + std::to_string(a[1]) + "." + std::to_string(a[2]) + "." + std::to_string(a[3]);
}

std::array<uint8_t, 4> AdvertiseAddress() {
    using common::logging::LogInfo;
    using common::logging::LogWarn;
    const auto configured = ReadEnvironment("IVCOOP_IPV4");
    std::array<uint8_t, 4> address{};
    if (!configured.empty()) {
        if (InetPtonA(AF_INET, configured.c_str(), address.data()) == 1) {
            LogInfo("Advertised IPv4 from IVCOOP_IPV4: " + FormatIpv4(address));
            return address;
        }
        LogWarn("IVCOOP_IPV4='" + configured + "' is not a valid IPv4 address; auto-detecting instead.");
    }

    ULONG size = 0;
    if (GetIpAddrTable(nullptr, &size, FALSE) == ERROR_INSUFFICIENT_BUFFER) {
        std::vector<uint32_t> buffer((size + sizeof(uint32_t) - 1) / sizeof(uint32_t));
        auto* table = reinterpret_cast<MIB_IPADDRTABLE*>(buffer.data());
        if (GetIpAddrTable(table, &size, FALSE) == NO_ERROR) {
            std::optional<std::array<uint8_t, 4>> chosen;
            for (DWORD i = 0; i < table->dwNumEntries; ++i) {
                const auto& row = table->table[i];
                std::memcpy(address.data(), &row.dwAddr, address.size());
                const bool usable = address[0] != 0 && address[0] != 127 && !(address[0] == 169 && address[1] == 254) &&
                    (row.wType & (MIB_IPADDR_DISCONNECTED | MIB_IPADDR_DELETED)) == 0;
                LogInfo("Network interface #" + std::to_string(row.dwIndex) + ": " + FormatIpv4(address) +
                        (usable ? (chosen ? " (usable, not chosen)" : " (chosen)") : " (ignored)"));
                if (usable && !chosen) chosen = address;
            }
            if (chosen) {
                LogInfo("Advertised IPv4 (auto-detected): " + FormatIpv4(*chosen) +
                        ". Set IVCOOP_IPV4 if players join over the internet or through another adapter.");
                return *chosen;
            }
        }
    }
    LogWarn("No usable network interface found; advertising 127.0.0.1 (joinable only from this PC).");
    return {127, 0, 0, 1};
}

std::filesystem::path ModuleDirectory(HMODULE module) {
    std::wstring path(MAX_PATH, L'\0');
    DWORD size = GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size()));
    while (size == path.size()) {
        path.resize(path.size() * 2);
        size = GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size()));
    }
    if (size == 0) return {};
    path.resize(size);
    return std::filesystem::path(path).parent_path();
}

std::filesystem::path g_crash_dir; // set once at startup; read without locks from the handler

void OpenDiagnosticLog() {
    using common::logging::LogInfo;
    using common::logging::OpenLogFile;
    // Prefer the GTA IV folder (next to GTAIV.exe); fall back to %LOCALAPPDATA%/IV-COOP
    // when the game folder is not writable (e.g. installed under Program Files).
    bool opened = false;
    if (const auto game_dir = ModuleDirectory(nullptr); !game_dir.empty()) {
        opened = OpenLogFile(game_dir / "ivcoop.log");
    }
    if (!opened) {
        wchar_t local_app_data[MAX_PATH]{};
        const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", local_app_data, MAX_PATH);
        if (n > 0 && n < MAX_PATH) {
            opened = OpenLogFile(std::filesystem::path(local_app_data) / "IV-COOP" / "ivcoop.log");
        }
    }
    LogInfo(std::string("IV-COOP ") + IVCOOP_VERSION_STRING + " (revision " + IVCOOP_REVISION_STRING + ") loaded.");
    if (opened) {
        g_crash_dir = common::logging::CurrentLogPath().parent_path();
        LogInfo("Log file: " + common::logging::CurrentLogPath().string());
        const auto timeline = g_crash_dir / "ivcoop-timeline.log";
        LogInfo(common::logging::OpenTimelineFile(timeline) ? "Timeline (second by second): " + timeline.string()
                                                            : "Timeline file could not be opened: " + timeline.string());
    }
    LogInfo("GTAIV.exe version: " + game::rage::ExecutableVersion());
    LogInfo("IVCOOP_NAME='" + ReadEnvironment("IVCOOP_NAME") + "' IVCOOP_LANG='" + ReadEnvironment("IVCOOP_LANG") +
            "' IVCOOP_IPV4='" + ReadEnvironment("IVCOOP_IPV4") + "'");
}

// ---- Crash reporter: writes ivcoop_crash.log next to ivcoop.log, then lets the game's own
// handler (or Windows) continue. Session facts are mirrored into atomics on every game tick.
std::atomic<int> g_crash_episode{static_cast<int>(common::Episode::Unknown)};
std::atomic<int> g_crash_players{0};
std::atomic<bool> g_crash_written{false};
LPTOP_LEVEL_EXCEPTION_FILTER g_previous_crash_filter = nullptr;

thread_local int t_crash_filter_depth = 0;

LONG WINAPI CrashFilter(EXCEPTION_POINTERS* info) {
    // The game/FusionFix may install their own filter after ours and chain back to it: never loop.
    if (t_crash_filter_depth > 0) return EXCEPTION_CONTINUE_SEARCH;
    ++t_crash_filter_depth;
    if (!g_crash_written.exchange(true) && info && info->ExceptionRecord) {
        const auto* record = info->ExceptionRecord;
        char reason[1536]{};
        HMODULE module = nullptr;
        wchar_t module_path[MAX_PATH]{};
        uintptr_t offset = 0;
        if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               static_cast<LPCWSTR>(record->ExceptionAddress), &module)) {
            GetModuleFileNameW(module, module_path, MAX_PATH);
            offset = reinterpret_cast<uintptr_t>(record->ExceptionAddress) - reinterpret_cast<uintptr_t>(module);
        }
        const auto module_name = std::filesystem::path(module_path).filename().string();
        std::snprintf(reason, sizeof(reason), "exception 0x%08lX at %p (%s+0x%IX)",
                      static_cast<unsigned long>(record->ExceptionCode), record->ExceptionAddress,
                      module_name.empty() ? "?" : module_name.c_str(), offset);
        const auto image = game::rage::MainImage();
        const size_t length = std::strlen(reason);
        std::snprintf(reason + length, sizeof(reason) - length, " | ");
        common::logging::DescribeFault(info, image.base, image.code, image.code_size, reason + length + 3,
                                       sizeof(reason) - length - 3);

        common::logging::CrashContext context;
        context.game_version = game::rage::ExecutableVersion();
        context.episode = static_cast<common::Episode>(g_crash_episode.load());
        context.player_count = static_cast<uint8_t>(g_crash_players.load());
        std::vector<std::string> recent;
        const bool log_free = common::logging::TryGetRecentLogLines(recent); // false: crashed mid-log-write
        for (const auto& line : recent) common::logging::RecordPacketBreadcrumb(context, line);
        const auto report = common::logging::FormatCrashReport(context, reason);
        const auto dir = g_crash_dir.empty() ? std::filesystem::temp_directory_path() : g_crash_dir;
        FILE* file = nullptr;
        if (_wfopen_s(&file, (dir / L"ivcoop_crash.log").c_str(), L"wb") == 0 && file) {
            std::fwrite(report.data(), 1, report.size(), file);
            std::fclose(file);
        }
        if (log_free) common::logging::LogError(std::string("CRASH: ") + reason + " (report: ivcoop_crash.log)");
    }
    const auto previous = g_previous_crash_filter;
    const LONG result = previous && previous != CrashFilter ? previous(info) : EXCEPTION_CONTINUE_SEARCH;
    --t_crash_filter_depth;
    return result;
}

// Something else replaced our filter (the game installs its own after load): put ours back in
// front and chain to theirs, so crashes are always reported.
void EnsureCrashFilter() {
    const auto current = SetUnhandledExceptionFilter(CrashFilter);
    if (current != CrashFilter && current != nullptr) g_previous_crash_filter = current;
}

// Lets tools/publish_update.py verify the .asi was built for the version it publishes.
extern "C" __declspec(dllexport) const char ivcoop_build_marker[] =
    "IVCOOP_BUILD:" IVCOOP_VERSION_STRING ":rev" IVCOOP_REVISION_STRING;

#ifndef IVCOOP_DEFAULT_RELAY
#define IVCOOP_DEFAULT_RELAY ""
#endif

// Written by the launcher (2.0+) before each start: plugins/ivcoop-launcher.txt with "key=value" lines
// (relay=host:port, launcher=<revision>). Public builds carry no relay address; it comes from here.
struct LauncherSettings {
    bool present = false;
    std::string relay;
    std::string revision;
};

LauncherSettings ReadLauncherSettings() {
    LauncherSettings settings;
    const auto game_dir = ModuleDirectory(nullptr);
    if (game_dir.empty()) return settings;
    FILE* file = nullptr;
    if (_wfopen_s(&file, (game_dir / "plugins" / "ivcoop-launcher.txt").c_str(), L"rb") != 0 || !file) return settings;
    settings.present = true;
    char line[256]{};
    while (std::fgets(line, sizeof(line), file)) {
        std::string text(line);
        while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ')) text.pop_back();
        const auto equals = text.find('=');
        if (equals == std::string::npos) continue;
        const auto key = text.substr(0, equals);
        const auto value = text.substr(equals + 1);
        if (key == "relay" && value.size() < 128) settings.relay = value;
        if (key == "launcher" && value.size() < 16) settings.revision = value;
    }
    std::fclose(file);
    return settings;
}

// IVCOOP_RELAY="host[:port]" overrides everything; then the launcher's relay=...; then the relay baked
// in at build time (-DIVCOOP_DEFAULT_RELAY=..., only the legacy Proxmox channel). "off" disables it.
void ConfigureRelay(client::CoopRuntime& runtime, const LauncherSettings& launcher) {
    using common::logging::LogInfo;
    using common::logging::LogWarn;
    std::string value = ReadEnvironment("IVCOOP_RELAY");
    const char* source = " (from IVCOOP_RELAY).";
    if (value.empty() && !launcher.relay.empty()) {
        value = launcher.relay;
        source = " (from the launcher).";
    }
    if (value.empty()) {
        value = IVCOOP_DEFAULT_RELAY;
        source = " (build default).";
    }
    if (value.empty() || value == "off" || value == "0" || value == "none") {
        LogInfo("Relay: disabled" + std::string(value.empty() ? " (none configured)." : source));
        return;
    }
    std::string host = value;
    uint16_t port = common::kDefaultPort;
    if (const auto colon = value.rfind(':'); colon != std::string::npos) {
        host = value.substr(0, colon);
        const int parsed = std::atoi(value.c_str() + colon + 1);
        if (parsed <= 0 || parsed > 65535 || host.empty()) {
            LogWarn("Relay: invalid endpoint '" + value + "' (expected host:port); relay disabled.");
            return;
        }
        port = static_cast<uint16_t>(parsed);
    }
    runtime.SetRelayEndpoint(host, port);
    LogInfo("Relay: " + host + ":" + std::to_string(port) + source);
}

class ClientPlugin {
public:
    void Tick() {
        const bool ready = bridge_->Refresh();
        if (!initialized_) {
            runtime_.Initialize(bridge_);
            const auto launcher = ReadLauncherSettings();
            common::logging::LogInfo(launcher.present ? "Launcher " + launcher.revision + " settings found."
                                                      : std::string("No launcher 2.0 settings (old launcher or manual install)."));
            // Players of the old Proxmox launcher (it cannot update itself) are told to get the new one.
            launcher_outdated_ = !launcher.present && std::strlen(IVCOOP_DEFAULT_RELAY) != 0;
            ConfigureRelay(runtime_, launcher);
            initialized_ = true;
            common::logging::LogInfo("Game tick reached; co-op runtime initialized (episode " +
                                     std::string(common::EpisodeCode(bridge_->GetCurrentEpisode())) + ").");
        }
        const bool enter_pressed = ready && menu_.EnterVehiclePressed();
        const bool entering_traffic = enter_pressed && bridge_->ReserveLocalVehicleEntry();
        if (ready || !bridge_->IsRespawning()) runtime_.TickMainThread();
        runtime_.TickTimeline();
        if (ready && banner_until_ms_ == 0) {
            menu_.SetVersion(IVCOOP_VERSION_STRING, IVCOOP_REVISION_STRING);
            banner_until_ms_ = GetTickCount64() + 8000; // shown for a few seconds after the game loads
        }
        if (ready && GetTickCount64() < banner_until_ms_) menu_.DrawLoadBanner();
        if (ready && launcher_outdated_ && GetTickCount64() < banner_until_ms_ + 22000) menu_.DrawLauncherOutdated();
        if (const auto notice = runtime_.ActiveNotice(); ready && notice) menu_.DrawNotice(notice->player_name, notice->message_key);
        if (enter_pressed && !entering_traffic) runtime_.TryEnterPartnerVehicle(); // F: ride along, nearest door
        if (ready && menu_.MissionKeyPressed()) runtime_.OnMissionKey();         // Y: skip vote / pull partners
        if (const auto hud = runtime_.ActiveMissionHud(); ready && hud) {
            menu_.DrawMissionHud(hud->message_key, hud->mission, hud->votes, hud->players, hud->amount);
        }
        if (const auto now = GetTickCount64(); now >= next_crash_filter_check_ms_) {
            EnsureCrashFilter();
            next_crash_filter_check_ms_ = now + 1000;
        }
        g_crash_episode.store(static_cast<int>(bridge_->GetCurrentEpisode()));
        g_crash_players.store(runtime_.Session().ConnectedPlayerCount());
        if (!ready) {
            StopLanSearch();
            return;
        }
        StartSteam();
        if (const auto join = runtime_.TakeSteamJoin()) {
            StopLanSearch();
            menu_.SetFeedback({});
            runtime_.JoinThroughSteam(*join, name_);
        }

        {
            // F4 skin picker (works with the F9 menu open or closed).
            const auto skins = bridge_->AvailableSkins();
            // The picker opens on the chosen skin; "(worn)" marks the one actually on the character, which
            // differs while the change waits (in a car, on a mission...): the reason is shown under the list.
            const auto& chosen = runtime_.LocalSkin();
            const auto on = bridge_->WornSkin();
            size_t selected = 0, worn = skins.size();
            for (size_t i = 0; i < skins.size(); ++i) {
                if (_stricmp(skins[i].c_str(), chosen.c_str()) == 0) selected = i;
                if (_stricmp(skins[i].c_str(), on.c_str()) == 0) worn = i;
            }
            if (const auto pick = menu_.ReadSkinPicker(skins.size(), selected)) runtime_.ChooseSkin(skins[*pick]);
            menu_.DrawSkinPicker(skins, worn, bridge_->SkinWaitReason());
        }
        const auto action = menu_.ReadAction();
        if (!menu_.IsOpen()) {
            StopLanSearch();
            return;
        }
        const auto state = runtime_.Session().State();
        using features::session::ConnectionState;
        using ui::SessionAction;
        const bool can_join = state == ConnectionState::Disconnected || state == ConnectionState::Rejected;
        std::optional<net::LanServerBeacon> shown_lan_session;
        if (action == SessionAction::JoinLan && can_join) {
            if (const auto* selected = lan_sessions_.Selected()) shown_lan_session = *selected;
        }
        if (can_join) RefreshLanSearch();
        else StopLanSearch();
        if (action != SessionAction::None) menu_.SetFeedback({});
        if (action == SessionAction::Host && can_join) {
            StopLanSearch();
            runtime_.HostSession(name_, AdvertiseAddress());
        } else if (action == SessionAction::JoinInvite && can_join) {
            StopLanSearch();
            runtime_.JoinByInviteCode(ui::SessionMenu::ReadClipboard(), name_);
        } else if (action == SessionAction::JoinLan && can_join) {
            const auto* current = lan_sessions_.Selected();
            if (current && (!shown_lan_session || (current->SameEndpoint(*shown_lan_session) &&
                                                   current->session_token == shown_lan_session->session_token))) {
                const auto selected = *current;
                StopLanSearch();
                runtime_.JoinDirect(selected.host_ip, selected.game_port, selected.session_token, name_);
            } else {
                menu_.SetFeedback(shown_lan_session ? "error.lan_selection_changed" : "error.lan_unavailable");
            }
        } else if (action == SessionAction::NextLanSession && can_join) {
            lan_sessions_.SelectNext();
        } else if (action == SessionAction::NextLanSession && state == ConnectionState::Hosting) {
            // 8 while hosting: Steam's invite dialog.
            const auto feedback = runtime_.InviteSteamFriends();
            menu_.SetFeedback(feedback.empty() ? "menu.steam_invite_open" : feedback);
        } else if (action == SessionAction::Reconnect && runtime_.CanReconnect()) {
            StopLanSearch();
            runtime_.ReconnectLastSession();
        } else if (action == SessionAction::Disconnect) {
            StopLanSearch();
            runtime_.Disconnect();
        } else if (action == SessionAction::CopyInvite && state == ConnectionState::Hosting) {
            const auto& invite = runtime_.Session().InviteCode();
            menu_.SetFeedback(invite.empty() ? "status.relay_connecting"
                              : ui::SessionMenu::CopyInvite(invite) ? "menu.invite_copied" : "error.clipboard");
        } else if (action == SessionAction::ToggleFriendlyFire && state == ConnectionState::Hosting) {
            runtime_.ToggleFriendlyFire();
        } else if (action == SessionAction::ToggleAutoRevive && state == ConnectionState::Hosting) {
            runtime_.ToggleAutoRevive();
        } else if (action == SessionAction::ToggleBlockCheats && state == ConnectionState::Hosting) {
            runtime_.ToggleBlockCheats();
        } else if (action == SessionAction::ToggleTestPlayer) {
            const bool was_on = bridge_->TestPlayerActive();
            if (!runtime_.ToggleTestPlayer()) menu_.SetFeedback("menu.test_player_failed");
            else if (!was_on) menu_.SetFeedback("menu.test_player_started");
        } else if (action == SessionAction::BoardTaxi &&
                   (state == ConnectionState::Hosting || state == ConnectionState::Connected)) {
            if (!bridge_->BoardNearbyTaxi()) menu_.SetFeedback("error.no_passenger_seat");
        }
        std::string lan_label;
        const bool has_multiple_lan_sessions = lan_sessions_.Size() > 1;
        if (const auto* beacon = lan_sessions_.Selected()) {
            lan_label = beacon->host_name;
            if (lan_label.empty() || has_multiple_lan_sessions) {
                const auto address = beacon->host_ip + ":" + std::to_string(beacon->game_port);
                lan_label = lan_label.empty() ? address : address + "  " + lan_label;
            }
            lan_label += "  " + std::to_string(beacon->player_count) + "/" + std::to_string(beacon->max_players);
        }
        menu_.Draw(runtime_.Overlay().MenuState(), lan_label, has_multiple_lan_sessions);
    }

private:
    // The Steam way: the game's own Steam session, taken once the game is ready. Never destroyed: Steam holds
    // its callbacks until the process ends.
    void StartSteam() {
        if (steam_started_) return;
        steam_started_ = true;
        auto* session = new net::steam::SteamSession(net::steam::FindGameSteamApi());
        if (session->Start(GetCommandLineA())) {
            runtime_.SetSteamLink(std::shared_ptr<net::steam::SteamSession>(session, [](net::steam::SteamSession*) {}));
        }
    }

    void RefreshLanSearch() {
        constexpr uint64_t listener_retry_ms = 1000;
        const auto now = GetTickCount64();
        if (!listening_ && now >= next_listener_attempt_ms_) {
            listening_ = runtime_.StartLanDiscovery();
            next_listener_attempt_ms_ = now + listener_retry_ms;
        }
        lan_sessions_.Update(runtime_.PollLanSessions(), bridge_->GetCurrentEpisode(), now);
    }

    void StopLanSearch() {
        if (listening_) runtime_.StopLanDiscovery();
        listening_ = false;
        lan_sessions_.Clear();
        next_listener_attempt_ms_ = 0;
    }

    std::shared_ptr<game::RageGameBridge> bridge_ = std::make_shared<game::RageGameBridge>();
    client::CoopRuntime runtime_;
    ui::SessionMenu menu_{ReadEnvironment("IVCOOP_LANG", "en-US")};
    std::string name_ = ReadEnvironment("IVCOOP_NAME");
    net::LanSessionList lan_sessions_;
    uint64_t next_listener_attempt_ms_ = 0;
    bool steam_started_ = false;
    bool initialized_ = false;
    uint64_t banner_until_ms_ = 0;
    bool launcher_outdated_ = false;
    uint64_t next_crash_filter_check_ms_ = 0;
    bool listening_ = false;
};

} // namespace

extern "C" __declspec(dllexport) void InitializeASI() {
    // Ultimate ASI Loader calls this after loading the DLL. The runtime stays
    // alive through process exit, avoiding thread joins under the loader lock.
    static const auto* plugin = []() -> ClientPlugin* {
        OpenDiagnosticLog();
        g_previous_crash_filter = SetUnhandledExceptionFilter(CrashFilter);
        auto instance = std::make_unique<ClientPlugin>();
        HMODULE module = nullptr;
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                                reinterpret_cast<LPCWSTR>(&InitializeASI), &module)) {
            ivcoop::common::logging::LogError("Could not pin ivcoop.asi in memory; co-op disabled.");
            return nullptr;
        }
        if (!ivcoop::game::rage::InstallTick([](void* context) { static_cast<ClientPlugin*>(context)->Tick(); },
                                             instance.get())) {
            ivcoop::common::logging::LogError("Game hook installation failed; co-op disabled (see the error above).");
            return nullptr;
        }
        return instance.release();
    }();
    (void)plugin;
}
