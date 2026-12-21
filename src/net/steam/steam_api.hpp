#pragma once
// The functions of the game's own steam_api.dll (GTA IV from Steam loads it and starts Steam as GTA IV, AppID 12210;
// SDK 1.46/1.47 flat API, cdecl; CSteamID passed and returned as uint64). Found, never loaded, by FindGameSteamApi;
// a test fills the table with fakes. Any entry may be missing.
#include <cstdint>

namespace ivcoop::net::steam {

// Steam's CCallbackBase as the SDK declares it (MSVC lays out the same vtable): steam_api.dll writes the flags and
// the callback id into it and calls Run on the thread that runs the game's SteamAPI_RunCallbacks.
class CallbackBase {
public:
    virtual void Run(void* param) = 0;
    virtual void Run(void* param, bool io_failure, uint64_t call) = 0;
    virtual int GetCallbackSizeBytes() = 0;
    virtual ~CallbackBase() = default; // after Steam's three entries: Steam never calls it

protected:
    uint8_t callback_flags_ = 0;
    int callback_id_ = 0;
};

struct SteamApi {
    bool (*is_steam_running)() = nullptr;
    int32_t (*get_user)() = nullptr; // 0: the game started no Steam session
    void* (*find_interface)(int32_t user, const char* version) = nullptr;
    void (*register_callback)(CallbackBase* callback, int id) = nullptr;
    void (*unregister_callback)(CallbackBase* callback) = nullptr;

    uint64_t (*user_steam_id)(void* user) = nullptr;
    bool (*user_logged_on)(void* user) = nullptr;
    uint32_t (*utils_app_id)(void* utils) = nullptr;
    bool (*utils_overlay_enabled)(void* utils) = nullptr;
    bool (*utils_call_completed)(void* utils, uint64_t call, bool* failed) = nullptr;
    bool (*utils_call_result)(void* utils, uint64_t call, void* out, int size, int expected, bool* failed) = nullptr;

    uint64_t (*mm_create_lobby)(void* mm, int type, int max_members) = nullptr;
    uint64_t (*mm_join_lobby)(void* mm, uint64_t lobby) = nullptr;
    void (*mm_leave_lobby)(void* mm, uint64_t lobby) = nullptr;
    const char* (*mm_get_lobby_data)(void* mm, uint64_t lobby, const char* key) = nullptr;
    bool (*mm_set_lobby_data)(void* mm, uint64_t lobby, const char* key, const char* value) = nullptr;
    uint64_t (*mm_lobby_owner)(void* mm, uint64_t lobby) = nullptr;
    int (*mm_member_count)(void* mm, uint64_t lobby) = nullptr;
    uint64_t (*mm_member_at)(void* mm, uint64_t lobby, int index) = nullptr;

    void (*friends_invite_dialog)(void* friends, uint64_t lobby) = nullptr;

    bool (*net_send)(void* net, uint64_t to, const void* data, uint32_t size, int send_type, int channel) = nullptr;
    bool (*net_available)(void* net, uint32_t* size, int channel) = nullptr;
    bool (*net_read)(void* net, void* out, uint32_t capacity, uint32_t* size, uint64_t* from, int channel) = nullptr;
    bool (*net_accept)(void* net, uint64_t remote) = nullptr;
    bool (*net_close)(void* net, uint64_t remote) = nullptr;
};

// The game's steam_api.dll when the game loaded it, else an empty table.
SteamApi FindGameSteamApi();

// Interface versions of the game's steam_api.dll (SDK 1.46/1.47).
inline constexpr const char* kSteamUser = "SteamUser020";
inline constexpr const char* kSteamUtils = "SteamUtils009";
inline constexpr const char* kSteamMatchmaking = "SteamMatchMaking009";
inline constexpr const char* kSteamNetworking = "SteamNetworking005";
inline constexpr const char* kSteamFriends = "SteamFriends017";

// Callback ids and sizes (Windows: callbacks packed to 8).
inline constexpr int kLobbyEnterId = 504;             // LobbyEnter_t (call result of JoinLobby)
inline constexpr int kLobbyEnterSize = 24;
inline constexpr int kLobbyCreatedId = 513;           // LobbyCreated_t (call result of CreateLobby)
inline constexpr int kLobbyCreatedSize = 16;
inline constexpr int kGameLobbyJoinRequestedId = 333; // GameLobbyJoinRequested_t: an invite accepted in Steam
inline constexpr int kP2PSessionRequestId = 1202;     // P2PSessionRequest_t: a player wants to talk to us

} // namespace ivcoop::net::steam
