#include "net/steam/steam_probe.hpp"

#include <type_traits>

#ifdef _WIN32
#include <windows.h>
#endif

namespace ivcoop::net::steam {

namespace {
// LobbyCreated_t as Steam lays it out on Windows (callbacks are packed to 8).
struct LobbyCreated {
    int32_t result;
    uint32_t pad;
    uint64_t lobby;
};
static_assert(sizeof(LobbyCreated) == 16);
constexpr int kLobbyPrivate = 0; // k_ELobbyTypePrivate: only invited players see it

const char* LobbyText(LobbyTest t) {
    switch (t) {
        case LobbyTest::NotTried: return "not tried";
        case LobbyTest::Waiting: return "waiting";
        case LobbyTest::Created: return "created and left";
        case LobbyTest::Failed: return "failed";
        case LobbyTest::TimedOut: return "no answer in 15 s";
    }
    return "?";
}
const char* YesNo(bool b) { return b ? "yes" : "no"; }
} // namespace

SteamApi FindGameSteamApi() {
    SteamApi api;
#ifdef _WIN32
    const HMODULE dll = GetModuleHandleW(L"steam_api.dll");
    if (!dll) return api;
    const auto get = [dll](auto& fn, const char* name) {
        fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(reinterpret_cast<void*>(GetProcAddress(dll, name)));
    };
    get(api.is_steam_running, "SteamAPI_IsSteamRunning");
    get(api.get_user, "SteamAPI_GetHSteamUser");
    get(api.find_interface, "SteamInternal_FindOrCreateUserInterface");
    get(api.utils_app_id, "SteamAPI_ISteamUtils_GetAppID");
    get(api.utils_overlay_enabled, "SteamAPI_ISteamUtils_IsOverlayEnabled");
    get(api.utils_call_completed, "SteamAPI_ISteamUtils_IsAPICallCompleted");
    get(api.utils_call_result, "SteamAPI_ISteamUtils_GetAPICallResult");
    get(api.user_logged_on, "SteamAPI_ISteamUser_BLoggedOn");
    get(api.mm_create_lobby, "SteamAPI_ISteamMatchmaking_CreateLobby");
    get(api.mm_leave_lobby, "SteamAPI_ISteamMatchmaking_LeaveLobby");
    get(api.net_packet_available, "SteamAPI_ISteamNetworking_IsP2PPacketAvailable");
#endif
    return api;
}

void SteamProbe::Tick(uint64_t now_ms) {
    if (report_.done || now_ms < next_step_ms_) return;
    next_step_ms_ = now_ms + 500;
    if (report_.lobby == LobbyTest::Waiting) {
        PollLobby(now_ms);
        return;
    }
    Inspect();
    if (report_.done) return;
    if (!matchmaking_ || !utils_ || !api_.mm_create_lobby || !api_.utils_call_completed || !api_.utils_call_result ||
        !report_.logged_on) {
        Finish();
        return;
    }
    call_ = api_.mm_create_lobby(matchmaking_, kLobbyPrivate, 4);
    if (call_ == 0) {
        report_.lobby = LobbyTest::Failed;
        Finish();
        return;
    }
    report_.lobby = LobbyTest::Waiting;
    lobby_deadline_ms_ = now_ms + kLobbyTimeoutMs;
}

void SteamProbe::Inspect() {
    report_.dll = api_.get_user != nullptr || api_.is_steam_running != nullptr;
    if (!report_.dll) {
        Finish();
        return;
    }
    report_.running = api_.is_steam_running && api_.is_steam_running();
    report_.initialized = api_.get_user && api_.get_user() != 0;
    if (!report_.initialized || !api_.find_interface) {
        Finish();
        return;
    }
    const int32_t h = api_.get_user();
    user_ = api_.find_interface(h, kUser);
    utils_ = api_.find_interface(h, kUtils);
    matchmaking_ = api_.find_interface(h, kMatchmaking);
    void* networking = api_.find_interface(h, kNetworking);
    report_.user = user_ != nullptr;
    report_.utils = utils_ != nullptr;
    report_.matchmaking = matchmaking_ != nullptr;
    report_.networking = networking != nullptr;
    report_.friends = api_.find_interface(h, kFriends) != nullptr;
    report_.logged_on = user_ && api_.user_logged_on && api_.user_logged_on(user_);
    if (utils_) {
        if (api_.utils_app_id) report_.app_id = api_.utils_app_id(utils_);
        if (api_.utils_overlay_enabled) report_.overlay = api_.utils_overlay_enabled(utils_);
    }
    if (networking && api_.net_packet_available) {
        uint32_t size = 0;
        (void)api_.net_packet_available(networking, &size, 0); // reachable: nothing is read
    }
}

void SteamProbe::PollLobby(uint64_t now_ms) {
    bool failed = false;
    if (!api_.utils_call_completed(utils_, call_, &failed)) {
        if (now_ms >= lobby_deadline_ms_) {
            report_.lobby = LobbyTest::TimedOut;
            Finish();
        }
        return;
    }
    LobbyCreated created{};
    if (failed || !api_.utils_call_result(utils_, call_, &created, sizeof(created), kLobbyCreatedCallback, &failed) ||
        failed) {
        report_.lobby = LobbyTest::Failed;
        Finish();
        return;
    }
    report_.lobby_result = created.result;
    report_.lobby = created.result == 1 && created.lobby != 0 ? LobbyTest::Created : LobbyTest::Failed;
    if (created.lobby != 0 && api_.mm_leave_lobby) api_.mm_leave_lobby(matchmaking_, created.lobby);
    Finish();
}

void SteamProbe::Finish() {
    report_.done = true;
    lines_.push_back(Summary(report_));
}

std::vector<std::string> SteamProbe::TakeLines() {
    auto out = std::move(lines_);
    lines_.clear();
    return out;
}

std::string SteamProbe::Summary(const SteamProbeReport& r) {
    if (!r.dll) return "Steam probe: steam_api.dll is not in the game (not the Steam version, or Steam not used).";
    if (!r.initialized) {
        return std::string("Steam probe: steam_api.dll present, Steam running: ") + YesNo(r.running) +
               ", but the game has no Steam session (SteamAPI_Init not done).";
    }
    std::string s = "Steam probe: session of AppID " + std::to_string(r.app_id) + "; logged on: " + YesNo(r.logged_on) +
                    "; overlay: " + YesNo(r.overlay) + "; interfaces user " + YesNo(r.user) + ", utils " + YesNo(r.utils) +
                    ", matchmaking " + YesNo(r.matchmaking) + ", networking " + YesNo(r.networking) + ", friends " +
                    YesNo(r.friends) + "; private lobby: " + LobbyText(r.lobby);
    if (r.lobby == LobbyTest::Created || r.lobby == LobbyTest::Failed) s += " (EResult " + std::to_string(r.lobby_result) + ")";
    return s + ".";
}

#ifdef _MSC_VER
namespace {
int StepSeh(SteamProbe* probe, uint64_t now_ms) noexcept {
    __try {
        probe->Tick(now_ms);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}
} // namespace
#endif

bool TickGuarded(SteamProbe& probe, uint64_t now_ms) noexcept {
#ifdef _MSC_VER
    return StepSeh(&probe, now_ms) != 0;
#else
    try {
        probe.Tick(now_ms);
        return true;
    } catch (...) {
        return false;
    }
#endif
}

} // namespace ivcoop::net::steam
