#pragma once
// SteamLink over the game's own Steam session (see steam_api.hpp). Threads: Start, Tick and the lobby calls on the
// game's thread; SendTo/ReceiveFrom/Admits on the transport's poll thread; Steam's callbacks on the thread of the
// game's SteamAPI_RunCallbacks (they only queue). Every Steam call is made under one lock with its faults caught: a
// fault turns the Steam way off for the rest of the game, and the game goes on.
#include "net/steam/steam_api.hpp"
#include "net/steam/steam_link.hpp"

#include <atomic>
#include <mutex>
#include <optional>
#include <set>
#include <string_view>
#include <vector>

namespace ivcoop::net::steam {

// The lobby of "+connect_lobby <id>" on the game's command line (Steam starts a game that way for an invite
// accepted while it was not running), else 0.
uint64_t ParseConnectLobby(std::string_view command_line);

class SteamSession final : public SteamLink {
public:
    explicit SteamSession(SteamApi api) : api_(api) {}
    ~SteamSession() override;
    SteamSession(const SteamSession&) = delete;
    SteamSession& operator=(const SteamSession&) = delete;

    // Once, on the game's thread when the game is ready: false (and logged why) when there is no Steam way.
    bool Start(std::string_view command_line = {});

    bool Available() const override { return started_ && !broken_.load(); }
    void Tick(uint64_t now_ms) override;
    void HostLobby(uint32_t token, int protocol, int episode) override;
    void LeaveHostedLobby() override;
    void LeaveJoinedLobby() override;
    LobbyState HostedLobby() const override { return lobby_state_.load(); }
    bool OpenInviteDialog() override;
    std::optional<SteamJoin> TakeJoin() override;

    bool SendTo(uint64_t key, const uint8_t* data, size_t size) override;
    bool ReceiveFrom(uint64_t& key, std::vector<uint8_t>& out) override;
    bool Admits(uint64_t key) override;

    // Steam's callbacks (public for the callback objects and tests).
    void OnJoinRequested(uint64_t lobby);
    void OnSessionRequest(uint64_t remote);

    static constexpr uint64_t kSessionRequestWindowMs = 10000;
    static constexpr uint64_t kJoinTimeoutMs = 15000;
    static constexpr uint64_t kMembersRefreshMs = 1000;

private:
    template <class F>
    bool Call(F&& f);
    void PollCreate(uint64_t now_ms);
    void PollJoin(uint64_t now_ms);
    void JoinLobbyOf(uint64_t lobby, uint64_t now_ms);
    void RefreshMembers();

    SteamApi api_;
    bool started_ = false;
    std::atomic<bool> broken_{false};
    std::recursive_mutex api_mutex_;
    void* user_ = nullptr;
    void* utils_ = nullptr;
    void* mm_ = nullptr;
    void* net_ = nullptr;
    void* friends_ = nullptr;
    uint64_t self_ = 0;
    std::vector<CallbackBase*> callbacks_;

    // Hosting
    std::atomic<LobbyState> lobby_state_{LobbyState::None};
    uint64_t create_call_ = 0;
    uint64_t hosted_lobby_ = 0;
    uint32_t host_token_ = 0;
    int host_protocol_ = 0;
    int host_episode_ = -1;
    uint64_t next_members_ms_ = 0;
    std::mutex members_mutex_;
    std::set<uint64_t> members_;

    // Joining
    uint64_t join_call_ = 0;
    uint64_t joining_lobby_ = 0;
    uint64_t join_deadline_ms_ = 0;
    uint64_t joined_lobby_ = 0;
    std::atomic<uint64_t> joined_host_{0};
    std::optional<SteamJoin> ready_join_;

    // From Steam's callbacks
    std::mutex queue_mutex_;
    std::vector<uint64_t> queued_lobbies_;
    std::vector<uint64_t> queued_requests_;
    struct Request {
        uint64_t remote;
        uint64_t until_ms;
    };
    std::vector<Request> requests_;
    std::vector<uint8_t> receive_buffer_;
};

} // namespace ivcoop::net::steam
