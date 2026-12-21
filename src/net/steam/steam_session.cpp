#include "net/steam/steam_session.hpp"

#include "common/logging/log.hpp"

#include <algorithm>
#include <charconv>
#include <cstring>
#include <string>
#include <type_traits>

#ifdef _WIN32
#include <windows.h>
#endif

namespace ivcoop::net::steam {

namespace {
using common::logging::LogError;
using common::logging::LogInfo;
using common::logging::LogWarn;

// Steam's structures as it lays them out on Windows (packed to 8).
struct LobbyCreated {
    int32_t result;
    uint32_t pad;
    uint64_t lobby;
};
static_assert(sizeof(LobbyCreated) == kLobbyCreatedSize);
struct LobbyEnter {
    uint64_t lobby;
    uint32_t permissions;
    bool locked;
    uint32_t response; // 1 = k_EChatRoomEnterResponseSuccess
    uint32_t pad;
};
static_assert(sizeof(LobbyEnter) == kLobbyEnterSize);
struct JoinRequested {
    uint64_t lobby;
    uint64_t friend_id;
};
struct SessionRequest {
    uint64_t remote;
};

constexpr int kLobbyPrivate = 0;  // only invited players can join
constexpr int kLobbyMembers = 4;  // the co-op limit
constexpr int kSendUnreliable = 0; // k_EP2PSendUnreliable: ENet does its own resends
constexpr int kChannel = 0;
constexpr uint32_t kMaxDatagram = 4096;
constexpr const char* kKeyProtocol = "ivcoop";
constexpr const char* kKeyEpisode = "ivcoop_episode";
constexpr const char* kKeyToken = "ivcoop_token";

template <class T>
class Callback final : public CallbackBase {
public:
    using Handler = void (*)(SteamSession&, const T&);
    Callback(SteamSession& owner, Handler handler) : owner_(owner), handler_(handler) {}
    void Run(void* param) override {
        if (param) handler_(owner_, *static_cast<const T*>(param));
    }
    void Run(void* param, bool io_failure, uint64_t) override {
        if (!io_failure) Run(param);
    }
    int GetCallbackSizeBytes() override { return static_cast<int>(sizeof(T)); }

private:
    SteamSession& owner_;
    Handler handler_;
};

template <class F>
bool SehInvoke(F& f) noexcept {
#ifdef _MSC_VER
    __try {
        f();
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
#else
    try {
        f();
        return true;
    } catch (...) {
        return false;
    }
#endif
}

uint64_t ParseU64(std::string_view s) {
    uint64_t v = 0;
    const auto r = std::from_chars(s.data(), s.data() + s.size(), v);
    return r.ec == std::errc() && r.ptr == s.data() + s.size() ? v : 0;
}
} // namespace

uint64_t ParseConnectLobby(std::string_view command_line) {
    constexpr std::string_view kFlag = "+connect_lobby";
    const auto at = command_line.find(kFlag);
    if (at == std::string_view::npos) return 0;
    auto rest = command_line.substr(at + kFlag.size());
    if (rest.empty() || (rest.front() != ' ' && rest.front() != '\t')) return 0;
    const auto start = rest.find_first_not_of(" \t");
    if (start == std::string_view::npos) return 0;
    rest = rest.substr(start);
    return ParseU64(rest.substr(0, rest.find_first_of(" \t\"")));
}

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
    get(api.register_callback, "SteamAPI_RegisterCallback");
    get(api.unregister_callback, "SteamAPI_UnregisterCallback");
    get(api.user_steam_id, "SteamAPI_ISteamUser_GetSteamID");
    get(api.user_logged_on, "SteamAPI_ISteamUser_BLoggedOn");
    get(api.utils_app_id, "SteamAPI_ISteamUtils_GetAppID");
    get(api.utils_overlay_enabled, "SteamAPI_ISteamUtils_IsOverlayEnabled");
    get(api.utils_call_completed, "SteamAPI_ISteamUtils_IsAPICallCompleted");
    get(api.utils_call_result, "SteamAPI_ISteamUtils_GetAPICallResult");
    get(api.mm_create_lobby, "SteamAPI_ISteamMatchmaking_CreateLobby");
    get(api.mm_join_lobby, "SteamAPI_ISteamMatchmaking_JoinLobby");
    get(api.mm_leave_lobby, "SteamAPI_ISteamMatchmaking_LeaveLobby");
    get(api.mm_get_lobby_data, "SteamAPI_ISteamMatchmaking_GetLobbyData");
    get(api.mm_set_lobby_data, "SteamAPI_ISteamMatchmaking_SetLobbyData");
    get(api.mm_lobby_owner, "SteamAPI_ISteamMatchmaking_GetLobbyOwner");
    get(api.mm_member_count, "SteamAPI_ISteamMatchmaking_GetNumLobbyMembers");
    get(api.mm_member_at, "SteamAPI_ISteamMatchmaking_GetLobbyMemberByIndex");
    get(api.friends_invite_dialog, "SteamAPI_ISteamFriends_ActivateGameOverlayInviteDialog");
    get(api.net_send, "SteamAPI_ISteamNetworking_SendP2PPacket");
    get(api.net_available, "SteamAPI_ISteamNetworking_IsP2PPacketAvailable");
    get(api.net_read, "SteamAPI_ISteamNetworking_ReadP2PPacket");
    get(api.net_accept, "SteamAPI_ISteamNetworking_AcceptP2PSessionWithUser");
    get(api.net_close, "SteamAPI_ISteamNetworking_CloseP2PSessionWithUser");
#endif
    return api;
}

SteamSession::~SteamSession() {
    if (api_.unregister_callback) {
        for (auto* cb : callbacks_) {
            auto unregister = [&] { api_.unregister_callback(cb); };
            SehInvoke(unregister);
        }
    }
    for (auto* cb : callbacks_) delete cb;
}

template <class F>
bool SteamSession::Call(F&& f) {
    if (broken_.load()) return false;
    std::lock_guard<std::recursive_mutex> lock(api_mutex_);
    if (SehInvoke(f)) return true;
    if (!broken_.exchange(true)) LogError("Steam: a Steam call faulted; co-op through Steam is off for this game.");
    return false;
}

bool SteamSession::Start(std::string_view command_line) {
    if (started_) return Available();
    const auto& a = api_;
    if (!a.get_user || !a.find_interface) {
        LogInfo("Steam: the game has no steam_api.dll (not the Steam version); co-op through Steam is off.");
        return false;
    }
    bool running = false, logged_on = false, overlay = false;
    uint32_t app_id = 0;
    const bool ok = Call([&] {
        running = a.is_steam_running && a.is_steam_running();
        const int32_t h = a.get_user();
        if (h == 0) return;
        user_ = a.find_interface(h, kSteamUser);
        utils_ = a.find_interface(h, kSteamUtils);
        mm_ = a.find_interface(h, kSteamMatchmaking);
        net_ = a.find_interface(h, kSteamNetworking);
        friends_ = a.find_interface(h, kSteamFriends);
        if (user_ && a.user_logged_on) logged_on = a.user_logged_on(user_);
        if (user_ && a.user_steam_id) self_ = a.user_steam_id(user_);
        if (utils_ && a.utils_app_id) app_id = a.utils_app_id(utils_);
        if (utils_ && a.utils_overlay_enabled) overlay = a.utils_overlay_enabled(utils_);
    });
    const bool complete = ok && user_ && utils_ && mm_ && net_ && friends_ && self_ != 0 && a.register_callback &&
                          a.utils_call_completed && a.utils_call_result && a.mm_create_lobby && a.mm_join_lobby &&
                          a.mm_leave_lobby && a.mm_get_lobby_data && a.mm_set_lobby_data && a.mm_lobby_owner &&
                          a.mm_member_count && a.mm_member_at && a.net_send && a.net_available && a.net_read &&
                          a.net_accept;
    if (!complete || !logged_on) {
        LogInfo(std::string("Steam: co-op through Steam is off (Steam running: ") + (running ? "yes" : "no") +
                ", session: " + (user_ ? "yes" : "no") + ", logged on: " + (logged_on ? "yes" : "no") +
                ", functions: " + (complete ? "all" : "missing") + ").");
        return false;
    }
    auto* join = new Callback<JoinRequested>(*this, [](SteamSession& s, const JoinRequested& r) { s.OnJoinRequested(r.lobby); });
    auto* request = new Callback<SessionRequest>(*this, [](SteamSession& s, const SessionRequest& r) { s.OnSessionRequest(r.remote); });
    callbacks_ = {join, request};
    if (!Call([&] {
            a.register_callback(join, kGameLobbyJoinRequestedId);
            a.register_callback(request, kP2PSessionRequestId);
        })) {
        return false;
    }
    started_ = true;
    LogInfo("Steam: GTA IV's Steam session is ready (AppID " + std::to_string(app_id) + ", overlay " +
            (overlay ? "on" : "off") + "): hosts can invite Steam friends with 8 in the F9 menu.");
    if (const auto lobby = ParseConnectLobby(command_line)) {
        LogInfo("Steam: the game was started for a Steam invite; joining it.");
        OnJoinRequested(lobby);
    }
    return true;
}

void SteamSession::OnJoinRequested(uint64_t lobby) {
    if (lobby == 0) return;
    std::lock_guard<std::mutex> lock(queue_mutex_);
    queued_lobbies_.push_back(lobby);
}

void SteamSession::OnSessionRequest(uint64_t remote) {
    if (remote == 0) return;
    std::lock_guard<std::mutex> lock(queue_mutex_);
    queued_requests_.push_back(remote);
}

void SteamSession::Tick(uint64_t now_ms) {
    if (!Available()) return;
    std::vector<uint64_t> lobbies, remotes;
    {
        std::lock_guard<std::mutex> lock(queue_mutex_);
        lobbies.swap(queued_lobbies_);
        remotes.swap(queued_requests_);
    }
    for (const auto remote : remotes) requests_.push_back({remote, now_ms + kSessionRequestWindowMs});

    PollCreate(now_ms);
    if (lobby_state_.load() == LobbyState::Ready && now_ms >= next_members_ms_) {
        next_members_ms_ = now_ms + kMembersRefreshMs;
        RefreshMembers();
    }
    // Steam asks before it lets a player's packets reach us: only our lobby's members and the host we join.
    std::erase_if(requests_, [&](const Request& r) {
        if (Admits(r.remote) || r.remote == joined_host_.load()) {
            Call([&] { api_.net_accept(net_, r.remote); });
            return true;
        }
        return now_ms >= r.until_ms;
    });

    if (!lobbies.empty() && join_call_ == 0) {
        const uint64_t lobby = lobbies.back(); // the latest invite wins
        if (lobby != hosted_lobby_) JoinLobbyOf(lobby, now_ms);
    }
    PollJoin(now_ms);
}

void SteamSession::JoinLobbyOf(uint64_t lobby, uint64_t now_ms) {
    {
        LeaveJoinedLobby();
        uint64_t call = 0;
        if (Call([&] { call = api_.mm_join_lobby(mm_, lobby); }) && call != 0) {
            LogInfo("Steam: invite accepted; entering the host's lobby.");
            join_call_ = call;
            joining_lobby_ = lobby;
            join_deadline_ms_ = now_ms + kJoinTimeoutMs;
        } else {
            LogError("Steam: could not enter the invite's lobby.");
        }
    }
}

void SteamSession::PollCreate(uint64_t now_ms) {
    (void)now_ms;
    if (lobby_state_.load() != LobbyState::Creating || create_call_ == 0) return;
    bool done = false, failed = false;
    LobbyCreated created{};
    bool got = false;
    if (!Call([&] {
            done = api_.utils_call_completed(utils_, create_call_, &failed);
            if (done && !failed) {
                got = api_.utils_call_result(utils_, create_call_, &created, sizeof(created), kLobbyCreatedId, &failed);
            }
        })) {
        lobby_state_.store(LobbyState::Failed);
        return;
    }
    if (!done) return;
    create_call_ = 0;
    if (failed || !got || created.result != 1 || created.lobby == 0) {
        lobby_state_.store(LobbyState::Failed);
        LogError("Steam: the session's Steam lobby could not be made (EResult " + std::to_string(created.result) +
                 "); friends can still join with the invite code.");
        return;
    }
    hosted_lobby_ = created.lobby;
    const auto protocol = std::to_string(host_protocol_);
    const auto episode = std::to_string(host_episode_);
    const auto token = std::to_string(host_token_);
    Call([&] {
        api_.mm_set_lobby_data(mm_, hosted_lobby_, kKeyProtocol, protocol.c_str());
        api_.mm_set_lobby_data(mm_, hosted_lobby_, kKeyEpisode, episode.c_str());
        api_.mm_set_lobby_data(mm_, hosted_lobby_, kKeyToken, token.c_str());
    });
    next_members_ms_ = 0;
    lobby_state_.store(LobbyState::Ready);
    LogInfo("Steam: the session's private lobby is ready; invite friends with 8 in the F9 menu.");
}

void SteamSession::PollJoin(uint64_t now_ms) {
    if (join_call_ == 0) return;
    bool done = false, failed = false, got = false;
    LobbyEnter enter{};
    if (!Call([&] {
            done = api_.utils_call_completed(utils_, join_call_, &failed);
            if (done && !failed) {
                got = api_.utils_call_result(utils_, join_call_, &enter, sizeof(enter), kLobbyEnterId, &failed);
            }
        })) {
        join_call_ = 0;
        return;
    }
    if (!done) {
        if (now_ms >= join_deadline_ms_) {
            join_call_ = 0;
            LogError("Steam: no answer from Steam for the invite's lobby.");
        }
        return;
    }
    join_call_ = 0;
    const uint64_t lobby = joining_lobby_;
    if (failed || !got || enter.response != 1 || enter.lobby != lobby) {
        LogError("Steam: the invite's lobby is closed or full (response " + std::to_string(enter.response) + ").");
        return;
    }
    SteamJoin join;
    std::string protocol, episode, token;
    Call([&] {
        join.host = api_.mm_lobby_owner(mm_, lobby);
        const char* p = api_.mm_get_lobby_data(mm_, lobby, kKeyProtocol);
        const char* e = api_.mm_get_lobby_data(mm_, lobby, kKeyEpisode);
        const char* t = api_.mm_get_lobby_data(mm_, lobby, kKeyToken);
        protocol = p ? p : "";
        episode = e ? e : "";
        token = t ? t : "";
    });
    join.protocol = static_cast<int>(ParseU64(protocol));
    join.episode = episode.empty() ? -1 : static_cast<int>(ParseU64(episode));
    join.token = static_cast<uint32_t>(ParseU64(token));
    if (join.host == 0 || join.host == self_ || join.token == 0 || join.protocol == 0) {
        LogError("Steam: the invite's lobby is not an IV-COOP session.");
        Call([&] { api_.mm_leave_lobby(mm_, lobby); });
        return;
    }
    joined_lobby_ = lobby;
    joined_host_.store(join.host);
    ready_join_ = join;
    LogInfo("Steam: in the host's lobby; joining the co-op session through Steam.");
}

void SteamSession::RefreshMembers() {
    std::set<uint64_t> members;
    const uint64_t lobby = hosted_lobby_;
    Call([&] {
        const int count = api_.mm_member_count(mm_, lobby);
        for (int i = 0; i < count && i < 16; ++i) {
            const uint64_t id = api_.mm_member_at(mm_, lobby, i);
            if (id != 0 && id != self_) members.insert(id);
        }
    });
    std::lock_guard<std::mutex> lock(members_mutex_);
    members_.swap(members);
}

void SteamSession::HostLobby(uint32_t token, int protocol, int episode) {
    if (!Available()) return;
    LeaveHostedLobby();
    LeaveJoinedLobby();
    host_token_ = token;
    host_protocol_ = protocol;
    host_episode_ = episode;
    uint64_t call = 0;
    if (Call([&] { call = api_.mm_create_lobby(mm_, kLobbyPrivate, kLobbyMembers); }) && call != 0) {
        create_call_ = call;
        lobby_state_.store(LobbyState::Creating);
    } else {
        lobby_state_.store(LobbyState::Failed);
        LogError("Steam: could not ask Steam for a lobby; friends can still join with the invite code.");
    }
}

void SteamSession::LeaveHostedLobby() {
    if (!started_) return;
    std::vector<uint64_t> peers;
    {
        std::lock_guard<std::mutex> lock(members_mutex_);
        peers.assign(members_.begin(), members_.end());
        members_.clear();
    }
    const uint64_t hosted = hosted_lobby_;
    Call([&] {
        if (hosted) api_.mm_leave_lobby(mm_, hosted);
        if (api_.net_close) {
            for (const auto p : peers) api_.net_close(net_, p);
        }
    });
    hosted_lobby_ = 0;
    create_call_ = 0;
    lobby_state_.store(LobbyState::None);
}

void SteamSession::LeaveJoinedLobby() {
    if (!started_) return;
    const uint64_t joined = joined_lobby_, host = joined_host_.exchange(0);
    Call([&] {
        if (joined) api_.mm_leave_lobby(mm_, joined);
        if (host && api_.net_close) api_.net_close(net_, host);
    });
    joined_lobby_ = 0;
    join_call_ = 0;
    ready_join_.reset();
}

bool SteamSession::OpenInviteDialog() {
    if (!Available() || lobby_state_.load() != LobbyState::Ready || !api_.friends_invite_dialog) return false;
    bool overlay = false;
    const uint64_t lobby = hosted_lobby_;
    Call([&] {
        overlay = !api_.utils_overlay_enabled || api_.utils_overlay_enabled(utils_);
        if (overlay) api_.friends_invite_dialog(friends_, lobby);
    });
    return overlay && !broken_.load();
}

std::optional<SteamJoin> SteamSession::TakeJoin() {
    auto join = ready_join_;
    ready_join_.reset();
    return join;
}

bool SteamSession::SendTo(uint64_t key, const uint8_t* data, size_t size) {
    if (!Available() || size == 0 || size > kMaxDatagram) return false;
    bool sent = false;
    Call([&] { sent = api_.net_send(net_, key, data, static_cast<uint32_t>(size), kSendUnreliable, kChannel); });
    return sent;
}

bool SteamSession::ReceiveFrom(uint64_t& key, std::vector<uint8_t>& out) {
    if (!Available()) return false;
    bool got = false;
    Call([&] {
        uint32_t size = 0;
        if (!api_.net_available(net_, &size, kChannel) || size == 0) return;
        receive_buffer_.resize(std::min<uint32_t>(size, kMaxDatagram));
        uint32_t read = 0;
        uint64_t from = 0;
        if (!api_.net_read(net_, receive_buffer_.data(), static_cast<uint32_t>(receive_buffer_.size()), &read, &from,
                           kChannel)) {
            return;
        }
        key = from;
        out.assign(receive_buffer_.begin(), receive_buffer_.begin() + std::min<uint32_t>(read, kMaxDatagram));
        got = true;
    });
    return got;
}

bool SteamSession::Admits(uint64_t key) {
    std::lock_guard<std::mutex> lock(members_mutex_);
    return members_.count(key) != 0;
}

} // namespace ivcoop::net::steam
