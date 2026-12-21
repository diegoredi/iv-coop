#pragma once
// Steam probe (stage 1 of the Steam way): GTA IV from Steam starts Steam itself (GTAIV.exe calls SteamAPI_Init as GTA IV),
// so the mod can use that session instead of a second one as Valve's Spacewar (one AppID per process). This finds out,
// once per game start and only into ivcoop.log, whether that session is there and what it offers: running, logged on,
// the AppID, the overlay (Steam's invite dialog), the interfaces a Steam transport needs, and whether a private lobby
// can be made (it is left at once). Nothing is sent to anyone; no Steam id or name is logged.
#include <cstdint>
#include <string>
#include <vector>

namespace ivcoop::net::steam {

// The functions of the game's steam_api.dll (SDK 1.46/1.47 flat API, cdecl). Any of them may be missing.
struct SteamApi {
    bool (*is_steam_running)() = nullptr;
    int32_t (*get_user)() = nullptr;                                     // SteamAPI_GetHSteamUser: 0 = not initialized
    void* (*find_interface)(int32_t user, const char* version) = nullptr; // SteamInternal_FindOrCreateUserInterface
    uint32_t (*utils_app_id)(void* utils) = nullptr;
    bool (*utils_overlay_enabled)(void* utils) = nullptr;
    bool (*utils_call_completed)(void* utils, uint64_t call, bool* failed) = nullptr;
    bool (*utils_call_result)(void* utils, uint64_t call, void* out, int size, int expected, bool* failed) = nullptr;
    bool (*user_logged_on)(void* user) = nullptr;
    uint64_t (*mm_create_lobby)(void* mm, int type, int max_members) = nullptr;
    void (*mm_leave_lobby)(void* mm, uint64_t lobby) = nullptr;
    bool (*net_packet_available)(void* net, uint32_t* size, int channel) = nullptr;
};

// The game's steam_api.dll when the game loaded it (never loaded here), else an empty table.
SteamApi FindGameSteamApi();

enum class LobbyTest : uint8_t { NotTried, Waiting, Created, Failed, TimedOut };

struct SteamProbeReport {
    bool dll = false;          // steam_api.dll in the game
    bool running = false;      // the Steam client runs
    bool initialized = false;  // the game started its Steam session
    bool logged_on = false;
    bool overlay = false;      // the overlay is on: Steam's invite dialog can open in game
    uint32_t app_id = 0;
    bool user = false, utils = false, matchmaking = false, networking = false, friends = false;
    LobbyTest lobby = LobbyTest::NotTried;
    int lobby_result = 0;      // EResult of the lobby (1 = OK)
    bool done = false;
};

class SteamProbe {
public:
    explicit SteamProbe(SteamApi api) : api_(api) {}
    // The game's thread, every tick once the game is ready; steps at most every 500 ms and ends by itself.
    void Tick(uint64_t now_ms);
    const SteamProbeReport& Report() const noexcept { return report_; }
    // What Tick found, one line per finding, for the log (taken once).
    std::vector<std::string> TakeLines();
    static std::string Summary(const SteamProbeReport& report);

    // Interface versions of SDK 1.46/1.47, the game's steam_api.dll.
    static constexpr const char* kUser = "SteamUser020";
    static constexpr const char* kUtils = "SteamUtils009";
    static constexpr const char* kMatchmaking = "SteamMatchMaking009";
    static constexpr const char* kNetworking = "SteamNetworking005";
    static constexpr const char* kFriends = "SteamFriends017";
    static constexpr int kLobbyCreatedCallback = 513; // k_iSteamMatchmakingCallbacks + 13: LobbyCreated_t
    static constexpr uint64_t kLobbyTimeoutMs = 15000;

private:
    void Inspect();
    void PollLobby(uint64_t now_ms);
    void Finish();

    SteamApi api_;
    SteamProbeReport report_{};
    void* user_ = nullptr;
    void* utils_ = nullptr;
    void* matchmaking_ = nullptr;
    uint64_t call_ = 0;
    uint64_t lobby_deadline_ms_ = 0;
    uint64_t next_step_ms_ = 0;
    std::vector<std::string> lines_;
};

// One step of the probe with Steam's faults caught (a fault ends the probe): false when it faulted.
bool TickGuarded(SteamProbe& probe, uint64_t now_ms) noexcept;

} // namespace ivcoop::net::steam
